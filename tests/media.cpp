// SPDX-License-Identifier: Apache-2.0
// 主机只替换 MQTT 传输、硬件和 LiveKit 后端，运行实际会话、帧管理和协议代码。
#include "cubee_voice.h"
#include "cubee_camera.h"
#include "cubee_media_session.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <deque>
#include <string>

static uint64_t epoch = 1;
static std::string request;
static unsigned opened, closed, played, first, interrupted, releases, returned;
static bool fail_close, reject_ack, invalid_frame;
static int16_t sample;
static cubee_rtc_state_t connection;
static std::deque<std::string> packets;
static std::string ack;
static bool pending;
static int context;
static const cubee_video_mode_t mode{CUBEE_RGB565, 2, 1};

// 固定测试时钟、逐轮变化的请求标识；不需要真实凭证。
void esp_fill_random(void *dst, size_t size)
{
    static int value;
    memset(dst, ++value, size);
}
uint64_t cubee_session_ready(cubee_session_t *) { return epoch; }
cubee_status_t cubee_session_send(cubee_session_t *, uint64_t gen, cubee_channel_t ch,
                                 const char *json, size_t len, int qos, uint64_t ticket)
{
    assert(gen == epoch && ch == CUBEE_CHANNEL_REQUEST && qos == 1 && !ticket);
    cJSON *root = cJSON_ParseWithLength(json, len);
    assert(root && !strcmp(cJSON_GetObjectItem(root, "type")->valuestring, "startVoiceSession"));
    request = cJSON_GetObjectItem(root, "reqId")->valuestring;
    assert(!cJSON_GetObjectItem(root, "token"));
    cJSON_Delete(root);
    return CUBEE_OK;
}

static const cubee_audio_driver_t audio{
    nullptr, true, [](void *, unsigned) { ++opened; return true; },
    [](void *, cubee_pcm_t *pcm, cubee_pcm_t *ref) {
        *pcm = {};
        pcm->samples[0] = 100;
        if (ref) ref->samples[0] = 40;
        return true;
    },
    [](void *, const cubee_pcm_t *pcm) { ++played; sample = pcm->samples[0]; return true; },
    [](void *) { ++closed; return true; }
};
static const cubee_camera_driver_t camera{
    nullptr, &mode, 1, [](void *, cubee_video_mode_t) { return true; },
    [](void *, cubee_video_frame_t *frame) {
        static uint8_t data[4];
        *frame = {data, invalid_frame ? 1u : 4u, 1000, true, mode};
        return CUBEE_MEDIA_OK;
    },
    [](void *) { ++returned; }, [](void *) { return true; }
};
static const cubee_board_t board{&audio, &camera};

static const cubee_rtc_driver_t rtc{
    [](void **ctx, const char *, const char *, const char *room) {
        assert(!strcmp(room, "default/dev/vs_1"));
        *ctx = &context;
        connection = CUBEE_RTC_JOINING;
        return true;
    },
    [](void *) {
        if (fail_close) return false;
        packets.clear();
        pending = false;
        connection = CUBEE_RTC_OFF;
        return true;
    },
    [](void *) { return connection; },
    [](void *, const char *topic, const char *target, const void *data, size_t len) {
        assert(!strcmp(topic, "cubee.voice.control.v1") && !strcmp(target, "agent-worker"));
        ack.assign(static_cast<const char *>(data), len);
        return !reject_ack;
    },
    [](void *, cubee_rtc_packet_t *p) {
        if (packets.empty()) return false;
        strcpy(p->topic, "cubee.voice.control.v1");
        strcpy(p->sender, "agent-worker");
        p->size = packets.front().size();
        assert(p->size <= sizeof(p->bytes));
        memcpy(p->bytes, packets.front().data(), p->size);
        packets.pop_front();
        return true;
    },
    [](void *, const cubee_pcm_t *) { return true; },
    [](void *, cubee_pcm_t *p) { if (!pending) return false; pending = false; *p = {}; p->samples[0] = 5; return true; },
    [](void *) { pending = false; return true; },
    [](void *) { return pending; },
    [](void *, const cubee_video_frame_t *p) { assert(p->size == 4); return CUBEE_MEDIA_BUSY; }
};

// 借用指针在回调后立即失效，验证以后入房不依赖原 JSON 的存活期。
static bool respond(cubee_voice_t *v, const std::string &id, const char *identity = "device:dev",
                    const char *expires = "2030-01-01T00:00:00Z")
{
    auto *root = cJSON_Parse(R"({"ok":true,"code":"DONE","payload":{
        "sessionId":"vs_1","room":"default/dev/vs_1","livekitUrl":"wss://test.invalid",
        "token":"fixture","identityVersion":"1","scope":"USER_CONFIRMED","prepared":false,
        "capabilityRevision":"2","interaction":{"duplexMode":"HALF_DUPLEX","interruptSources":["BUTTON"]},
        "webrtc":{"publishAudio":true,"subscribeAudio":true,"publishData":true,"subscribeData":true}}})");
    auto *payload = cJSON_GetObjectItem(root, "payload");
    cJSON_AddStringToObject(payload, "identity", identity);
    cJSON_AddStringToObject(payload, "expiresAt", expires);
    cubee_message_t message{};
    message.root = root;
    message.payload = payload;
    message.req_id = id.c_str();
    message.type = "startVoiceSession";
    bool accepted = cubee_voice_response(v, &message);
    cJSON_Delete(root);
    return accepted;
}

static std::string control(const char *type, const char *payload, unsigned seq)
{
    return std::string(R"({"schemaVersion":1,"topic":"cubee.voice.control.v1","source":"agent",)") +
        R"("target":"device","sessionId":"vs_1","deviceId":"dev","ts":1800000000,)" +
        R"("expiresAt":1800000060,"reqId":"cmd","type":")" + type + R"(","seq":)" +
        std::to_string(seq) + R"(,"payload":)" + payload + "}";
}

static void join(cubee_voice_t *v, uint64_t t)
{
    assert(!cubee_voice_start(v, t));
    assert(cubee_voice_start(v, t) == CUBEE_MEDIA_BUSY);
    assert(respond(v, request) && respond(v, request, "bad"));
    assert(!cubee_voice_poll(v, t + 1));
    assert(!respond(v, request));
    connection = CUBEE_RTC_ONLINE;
    assert(!cubee_voice_poll(v, t + 2));
    assert(cubee_voice_state(v) == CUBEE_VOICE_STREAMING);
}

static void voice_test()
{
    cubee_voice_config_t cfg{};
    cfg.session = reinterpret_cast<cubee_session_t *>(&context);
    cfg.device_id = "dev";
    cfg.board = &board;
    cfg.rtc = &rtc;
    cfg.clock_ms = [](void *) -> uint64_t { return 1800000000000ULL; };
    cfg.event = [](void *, cubee_voice_event_t event, cubee_voice_state_t) {
        if (event == CUBEE_VOICE_FIRST_PLAY) ++first;
        if (event == CUBEE_VOICE_INTERRUPTED) ++interrupted;
    };
    auto *v = cubee_voice_create(&cfg);
    assert(v && !cubee_voice_start(v, 0));
    const auto stale = request;
    assert(cubee_voice_poll(v, 10000) == CUBEE_MEDIA_TIMEOUT);
    assert(!cubee_voice_start(v, 11000) && !respond(v, stale));
    assert(respond(v, request, "device:other"));
    assert(cubee_voice_poll(v, 11001) == CUBEE_MEDIA_INVALID);
    assert(!cubee_voice_start(v, 12000) && respond(v, request, "device:dev", "2024-01-01T00:00:00Z"));
    assert(cubee_voice_poll(v, 12001) == CUBEE_MEDIA_INVALID);
    assert(!cubee_voice_start(v, 13000) && respond(v, request));
    assert(!cubee_voice_poll(v, 13001));
    assert(cubee_voice_poll(v, 43001) == CUBEE_MEDIA_TIMEOUT);
    join(v, 44000);
    epoch = 0;
    assert(cubee_voice_poll(v, 44003) == CUBEE_MEDIA_STALE);
    assert(cubee_voice_start(v, 44004) == CUBEE_MEDIA_AGAIN);
    epoch = 2;
    join(v, 45000);
    // 数据通道的 JSON 必须在递归构树之前拒绝异常嵌套。
    packets.push_back(std::string(500, '[') + std::string(500, ']'));
    assert(!cubee_voice_poll(v, 45002) && ack.empty());
    auto intent = control("output.intent", R"({"outputSegmentId":"a"})", 1);
    auto cut = control("output.ended", R"({"outputSegmentId":"a","status":"interrupted"})", 2);
    packets.push_back(intent);
    pending = true;
    assert(!cubee_voice_poll(v, 45003) && first == 1);
    pending = true;
    packets = {cut, cut};
    assert(!cubee_voice_poll(v, 45004) && interrupted == 1 && !pending);
    auto unavailable = control("session.end", R"({"mode":"drain","outputSegmentId":"stale","reason":"user_farewell"})", 3);
    unavailable.replace(unavailable.find("cmd"), 3, "unavailable");
    packets.push_back(unavailable);
    assert(!cubee_voice_poll(v, 45004) && ack.find("DRAIN_UNAVAILABLE") != std::string::npos);
    auto end = control("session.end", R"({"mode":"immediate","inputMessageId":"b","reason":"user_cancel"})", 3);
    reject_ack = true;
    packets.push_back(end);
    assert(!cubee_voice_poll(v, 45005) && cubee_voice_state(v) == CUBEE_VOICE_STREAMING);
    const auto saved = ack;
    assert(saved.find("ACCEPTED") != std::string::npos);
    reject_ack = false;
    packets = {end, end};
    assert(cubee_voice_poll(v, 45006) == CUBEE_MEDIA_AGAIN && ack == saved);
    assert(cubee_voice_state(v) == CUBEE_VOICE_DRAINING && connection == CUBEE_RTC_ONLINE);
    assert(!cubee_voice_poll(v, 45106) && connection == CUBEE_RTC_OFF);

    // 排空只对已完成的输出段生效，尾帧尚未提交时不得退出。
    join(v, 46000);
    packets = {intent, control("output.ended", R"({"outputSegmentId":"a","status":"completed"})", 2),
        control("session.end", R"({"mode":"drain","outputSegmentId":"a","reason":"user_farewell"})", 3)};
    pending = true;
    assert(!cubee_voice_poll(v, 46003) && first == 2);
    assert(!cubee_voice_poll(v, 46150) && connection == CUBEE_RTC_ONLINE);
    assert(!cubee_voice_poll(v, 46203) && connection == CUBEE_RTC_OFF);
    join(v, 47000);
    fail_close = true;
    assert(cubee_voice_stop(v) == CUBEE_MEDIA_IO);
    assert(cubee_voice_start(v, 47003) == CUBEE_MEDIA_BUSY);
    fail_close = false;
    assert(!cubee_voice_stop(v));
    for (unsigned i = 0; i < 100; i++) {
        join(v, 48000 + 10 * i);
        assert(!cubee_voice_stop(v) && !cubee_voice_stop(v));
    }
    assert(opened == closed && !cubee_voice_destroy(v));
}

static void peripherals()
{
    cubee_audio_t a{};
    cubee_dsp_t dsp{nullptr, [](void *, cubee_pcm_t *p, const cubee_pcm_t *r) {
        p->samples[0] -= r->samples[0]; return true;
    }, [](void *, const cubee_pcm_t *p) { return p->samples[0] == 60; }};
    assert(!cubee_audio_start(&a, &board, CUBEE_MIC | CUBEE_SPEAKER, &dsp));
    cubee_pcm_t pcm{};
    bool speech = false;
    assert(!cubee_audio_capture(&a, &pcm, &speech) && speech);
    for (int i = 0; i < CUBEE_PCM_DEPTH; i++) assert(!cubee_audio_queue(&a, &pcm));
    assert(cubee_audio_queue(&a, &pcm) == CUBEE_MEDIA_BUSY);
    assert(!cubee_audio_volume(&a, 50, false) && !cubee_audio_play(&a) && sample == 30);
    assert(!cubee_audio_volume(&a, 50, true) && !cubee_audio_play(&a) && !sample);
    cubee_audio_flush(&a);
    assert(cubee_audio_play(&a) == CUBEE_MEDIA_AGAIN && !cubee_audio_stop(&a));

    cubee_media_session_t manager{};
    auto release = [](void *) { ++releases; return !fail_close; };
    uint64_t old, next;
    assert(!cubee_media_acquire(&manager, CUBEE_MIC, 0, 50, release, nullptr, &old));
    assert(cubee_media_acquire(&manager, CUBEE_MIC | CUBEE_SPEAKER, 1, 50, release, nullptr, &next) == CUBEE_MEDIA_BUSY);
    assert(!cubee_media_poll(&manager, 50) && releases == 1);
    assert(!cubee_media_acquire(&manager, CUBEE_MIC, 51, 50, release, nullptr, &next));
    assert(cubee_media_release(&manager, old) == CUBEE_MEDIA_STALE && cubee_media_current(&manager, next, 52));
    fail_close = true;
    assert(cubee_media_release(&manager, next) == CUBEE_MEDIA_IO && !cubee_media_current(&manager, next, 53));
    assert(cubee_media_acquire(&manager, CUBEE_MIC, 54, 1, release, nullptr, &old) == CUBEE_MEDIA_BUSY);
    fail_close = false;
    assert(!cubee_media_release(&manager, next));

    cubee_camera_t c{};
    cubee_video_frame_t frame{};
    assert(cubee_camera_start(&c, &board, {CUBEE_JPEG, 2, 1}) == CUBEE_MEDIA_UNSUPPORTED);
    assert(!cubee_camera_start(&c, &board, mode));
    assert(!cubee_camera_take(&c, &frame, &old) && cubee_camera_stop(&c) == CUBEE_MEDIA_BUSY);
    assert(!cubee_camera_give(&c, old) && !cubee_camera_take(&c, &frame, &next));
    assert(cubee_camera_give(&c, old) == CUBEE_MEDIA_STALE && !cubee_camera_give(&c, next));
    invalid_frame = true;
    assert(cubee_camera_take(&c, &frame, &next) == CUBEE_MEDIA_IO && returned == 3);
    invalid_frame = false;
    cubee_rtc_t invalid{};
    assert(cubee_rtc_join(&invalid, &rtc, "ws://test.invalid", "fixture", "room") == CUBEE_MEDIA_INVALID);
    assert(cubee_rtc_join(&invalid, &rtc, "wss://test.invalid", "bad\r\n", "room") == CUBEE_MEDIA_INVALID);
    cubee_rtc_t room{&rtc, &context, CUBEE_RTC_ONLINE};
    assert(cubee_camera_forward(&c, cubee_rtc_video, &room) == CUBEE_MEDIA_BUSY && returned == 4);
    assert(!cubee_camera_stop(&c));
}

int main()
{
    peripherals();
    voice_test();
    puts("PASS: media ownership, PCM, camera, voice credentials, ACK replay, drain and 100 restarts");
}
