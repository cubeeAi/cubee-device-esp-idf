// SPDX-License-Identifier: Apache-2.0
#include "cubee_voice.h"
#include "voice_connection.h"
#include "voice_session_control.h"
#include "esp_random.h"
#include <cstdio>
#include <cstring>
#include <mutex>
#include <new>

struct cubee_voice {
    cubee_voice_config_t cfg{};
    cubee_voice_state_t state = CUBEE_VOICE_IDLE;
    cubee_audio_t audio{};
    cubee_rtc_t rtc{};
    cubee::VoiceSessionControl controls;
    uint64_t epoch = 0, since = 0, last_audio = 0;
    int64_t expires = 0;
    bool full_duplex = false, first = true, drain = false, speech = false;
    // 只有请求标识和响应槽在两个任务间共享。锁内禁止发网络包或操作硬件。
    std::mutex mutex;
    std::string request;
    cubee::VoiceConnection pending;
    cubee::ResponseResult result = cubee::ResponseResult::kUnrelated;

    void notify(cubee_voice_event_t event) {
        if (cfg.event) cfg.event(cfg.ctx, event, state);
    }
    void transition(cubee_voice_state_t next) {
        state = next;
        notify(CUBEE_VOICE_STATE);
    }
};

cubee_voice_t *cubee_voice_create(const cubee_voice_config_t *cfg)
{
    if (!cfg || !cfg->session || !cfg->device_id || !*cfg->device_id ||
        strlen(cfg->device_id) > 128 || !cfg->board || !cfg->rtc || !cfg->clock_ms) return nullptr;
    auto *v = new (std::nothrow) cubee_voice;
    if (v) v->cfg = *cfg;
    return v;
}

cubee_voice_state_t cubee_voice_state(const cubee_voice_t *v)
{
    return v ? v->state : CUBEE_VOICE_IDLE;
}

// 撤销旧请求，关闭 RTC 并等回调结束，再停板级通道。失败不开放下一轮。
cubee_media_err_t cubee_voice_stop(cubee_voice_t *v)
{
    if (!v) return CUBEE_MEDIA_INVALID;
    if (v->state == CUBEE_VOICE_IDLE) return CUBEE_MEDIA_OK;
    {
        std::lock_guard lock(v->mutex);
        v->request.clear();
        v->pending = {};
        v->result = cubee::ResponseResult::kUnrelated;
    }
    v->transition(CUBEE_VOICE_CLOSING);
    v->controls.Stop();
    if (cubee_rtc_leave(&v->rtc) || cubee_audio_stop(&v->audio)) return CUBEE_MEDIA_IO;
    v->transition(CUBEE_VOICE_IDLE);
    return CUBEE_MEDIA_OK;
}

cubee_media_err_t cubee_voice_destroy(cubee_voice_t *v)
{
    auto rc = cubee_voice_stop(v);
    if (!rc) delete v;
    return rc;
}

static cubee_media_err_t fail(cubee_voice_t *v, cubee_media_err_t error)
{
    v->notify(CUBEE_VOICE_ERROR);
    auto rc = cubee_voice_stop(v);
    return rc ? rc : error;
}

// 唯一请求在 send 前登记，允许 MQTT 极快应答。重连后由产品显式开启新一轮。
cubee_media_err_t cubee_voice_start(cubee_voice_t *v, uint64_t mono)
{
    if (!v) return CUBEE_MEDIA_INVALID;
    if (v->state != CUBEE_VOICE_IDLE) return CUBEE_MEDIA_BUSY;
    auto now = v->cfg.clock_ms(v->cfg.ctx) / 1000;
    v->epoch = cubee_session_ready(v->cfg.session);
    if (!v->epoch || now < 1704067200) return CUBEE_MEDIA_AGAIN;
    uint32_t random[4];
    esp_fill_random(random, sizeof(random));
    char id[40], body[160];
    snprintf(id, sizeof(id), "voice-%08x%08x%08x%08x", (unsigned)random[0], (unsigned)random[1],
             (unsigned)random[2], (unsigned)random[3]);
    int n = snprintf(body, sizeof(body),
        R"({"schemaVersion":1,"reqId":"%s","type":"startVoiceSession","ts":%llu,"payload":{}})",
        id, (unsigned long long)now);
    if (n <= 0 || size_t(n) >= sizeof(body)) return CUBEE_MEDIA_INVALID;
    {
        std::lock_guard lock(v->mutex);
        v->request = id;
    }
    v->first = true;
    v->drain = false;
    v->speech = false;
    v->since = mono;
    v->last_audio = 0;
    v->transition(CUBEE_VOICE_REQUESTING);
    if (cubee_session_send(v->cfg.session, v->epoch, CUBEE_CHANNEL_REQUEST, body, n, 1, 0) != CUBEE_OK)
        return fail(v, CUBEE_MEDIA_IO);
    return CUBEE_MEDIA_OK;
}

// 复用协议核心已验证的信封。只接收匹配的首个响应，晚到的旧消息不覆盖待处理凭证。
bool cubee_voice_response(cubee_voice_t *v, const cubee_message_t *m)
{
    if (!v || !m || !m->req_id || !m->type || strcmp(m->type, "startVoiceSession")) return false;
    const auto now = v->cfg.clock_ms(v->cfg.ctx) / 1000;
    std::lock_guard lock(v->mutex);
    if (v->request.empty() || v->request != m->req_id) return false;
    if (v->result == cubee::ResponseResult::kUnrelated)
        v->result = cubee::ParseVoiceConnection(*m, v->cfg.device_id, v->request, now, v->pending);
    return true;
}

// 申请和连接分别计时。等待期间不打开麦克风；连接前再核对一次短期凭证。
static cubee_media_err_t connect_room(cubee_voice_t *v, uint64_t mono, int64_t now)
{
    if (mono - v->since >= 10000) return fail(v, CUBEE_MEDIA_TIMEOUT);
    cubee::VoiceConnection room;
    {
        std::lock_guard lock(v->mutex);
        if (v->result == cubee::ResponseResult::kUnrelated) return CUBEE_MEDIA_AGAIN;
        v->request.clear();
        room = std::move(v->pending);
    }
    if (room.expires_epoch <= now + 5) return fail(v, CUBEE_MEDIA_INVALID);
    v->expires = room.expires_epoch;
    v->full_duplex = room.full_duplex;
    v->controls.Start(room.session_id, v->cfg.device_id);
    auto rc = cubee_rtc_join(&v->rtc, v->cfg.rtc, room.livekit_url.c_str(), room.token.c_str(), room.room.c_str());
    if (rc) return fail(v, rc);
    v->since = mono;
    v->transition(CUBEE_VOICE_CONNECTING);
    return CUBEE_MEDIA_OK;
}

// 控制 ACK 只回实际发送方。发送失败保留缓存，等待对端重投同一 reqId。
// ACK 已交给可靠通道才进入退出窗口，重复投递不延长排空期限。
static cubee_media_err_t control(cubee_voice_t *v, uint64_t mono, double now)
{
    cubee_rtc_packet_t p;
    for (int i = 0; i < 4 && cubee_rtc_receive(&v->rtc, &p); i++) {
        auto action = v->controls.Handle(p.topic, p.sender,
            std::string_view(reinterpret_cast<char *>(p.bytes), p.size), now, mono);
        if (action.output_started) v->first = true;
        if (action.output_interrupted) {
            if (!cubee_rtc_flush(&v->rtc)) return CUBEE_MEDIA_IO;
            cubee_audio_flush(&v->audio);
            v->last_audio = 0;
            v->notify(CUBEE_VOICE_INTERRUPTED);
        }
        if (action.ack.empty()) continue;
        if (cubee_rtc_send(&v->rtc, p.topic, p.sender, action.ack.data(), action.ack.size())) {
            v->notify(CUBEE_VOICE_ERROR);
            continue;
        }
        if (action.end_session && v->state == CUBEE_VOICE_STREAMING) {
            v->since = mono;
            v->drain = action.drain;
            v->transition(CUBEE_VOICE_DRAINING);
        }
    }
    return CUBEE_MEDIA_OK;
}

// 按麦克风时钟驱动上行。半双工在下行期间送静音，队列满时丢弃当前采集帧。
static cubee_media_err_t transfer(cubee_voice_t *v, uint64_t mono)
{
    cubee_pcm_t pcm;
    if (v->state == CUBEE_VOICE_STREAMING) {
        bool speech = false;
        if (cubee_audio_capture(&v->audio, &pcm, &speech)) return CUBEE_MEDIA_IO;
        if (speech && !v->speech) v->notify(CUBEE_VOICE_SPEECH_START);
        v->speech = speech;
        if (!v->full_duplex && (cubee_rtc_pending(&v->rtc) ||
            (v->last_audio && mono - v->last_audio < 100))) pcm = {};
        auto rc = cubee_rtc_publish(&v->rtc, &pcm);
        if (rc != CUBEE_MEDIA_BUSY && rc) return rc;
    }
    if (cubee_rtc_subscribe(&v->rtc, &pcm)) {
        if (cubee_audio_queue(&v->audio, &pcm) || cubee_audio_play(&v->audio)) return CUBEE_MEDIA_IO;
        v->last_audio = mono;
        if (v->first) {
            v->first = false;
            v->notify(CUBEE_VOICE_FIRST_PLAY);
        }
    }
    return CUBEE_MEDIA_OK;
}

cubee_media_err_t cubee_voice_poll(cubee_voice_t *v, uint64_t mono)
{
    if (!v) return CUBEE_MEDIA_INVALID;
    if (v->state == CUBEE_VOICE_IDLE) return CUBEE_MEDIA_AGAIN;
    if (v->state == CUBEE_VOICE_CLOSING) return CUBEE_MEDIA_IO;
    const auto ms = v->cfg.clock_ms(v->cfg.ctx);
    const int64_t now = ms / 1000;
    if (v->epoch != cubee_session_ready(v->cfg.session) || now < 1704067200)
        return fail(v, CUBEE_MEDIA_STALE);
    if (v->state == CUBEE_VOICE_REQUESTING) return connect_room(v, mono, now);
    if (now + 5 >= v->expires) return fail(v, CUBEE_MEDIA_TIMEOUT);
    const auto state = cubee_rtc_poll(&v->rtc);
    if (state == CUBEE_RTC_FAILED || state == CUBEE_RTC_OFF) return fail(v, CUBEE_MEDIA_IO);
    if (v->state == CUBEE_VOICE_CONNECTING) {
        if (mono - v->since >= 30000) return fail(v, CUBEE_MEDIA_TIMEOUT);
        if (state != CUBEE_RTC_ONLINE) return CUBEE_MEDIA_AGAIN;
        auto rc = cubee_audio_start(&v->audio, v->cfg.board, CUBEE_MIC | CUBEE_SPEAKER, &v->cfg.dsp);
        if (rc) return fail(v, rc);
        v->transition(CUBEE_VOICE_STREAMING);
    }
    if (state != CUBEE_RTC_ONLINE) return fail(v, CUBEE_MEDIA_IO);
    if (control(v, mono, ms / 1000.0)) return fail(v, CUBEE_MEDIA_IO);
    if (v->state == CUBEE_VOICE_DRAINING) {
        // immediate 不再提交音频。drain 要求输出已结束，等待解码队列清空及尾帧播放。
        if (mono - v->since >= 3000) return fail(v, CUBEE_MEDIA_TIMEOUT);
        if (mono - v->since >= 100 && (!v->drain || (!cubee_rtc_pending(&v->rtc) &&
            mono - v->last_audio >= 200))) return cubee_voice_stop(v);
        if (!v->drain) return CUBEE_MEDIA_AGAIN;
    }
    auto rc = transfer(v, mono);
    return rc ? fail(v, rc) : CUBEE_MEDIA_OK;
}
