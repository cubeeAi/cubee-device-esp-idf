// SPDX-License-Identifier: MIT
// 基于 Cubee CoreS3 的 Opus、esp_capture 和 AVRender 接口适配。每轮独占队列和回调上下文。
#include "cubee_rtc.h"
#include "audio_render.h"
#include "esp_audio_dec_default.h"
#include "esp_audio_enc_default.h"
#include "esp_capture_advance.h"
#include "esp_capture_audio_src_if.h"
#include "esp_gmf_audio_enc.h"
#include "esp_opus_enc.h"
#include "esp_log.h"
#include "livekit.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <new>

namespace {
constexpr char kTag[] = "CubeeRTC";
// 在自动管线池内注册明确的 Opus 配置；仅改变应用模式，保留现有 20 ms 帧与码率。
static bool ConfigureOpusCapture(esp_capture_handle_t capture) {
    esp_opus_enc_config_t opus = ESP_OPUS_ENC_CONFIG_DEFAULT();
    opus.sample_rate = 16000;
    opus.channel = 1;
    opus.bits_per_sample = 16;
    opus.bitrate = 64000;
    opus.frame_duration = ESP_OPUS_ENC_FRAME_DURATION_20_MS;
    opus.application_mode = ESP_OPUS_ENC_APPLICATION_AUDIO;
    opus.complexity = 0;
    esp_audio_enc_config_t config{};
    config.type = ESP_AUDIO_TYPE_OPUS;
    config.cfg = &opus;
    config.cfg_sz = sizeof(opus);
    esp_gmf_element_handle_t encoder = nullptr;
    if (esp_gmf_audio_enc_init(&config, &encoder) != ESP_GMF_ERR_OK) {
        ESP_LOGE(kTag, "OPUS_CAPTURE_CONFIG_FAILED phase=create");
        return false;
    }
    // 注册成功后 capture 拥有元素；失败时仍由本层释放，不能默默退回未验证的配置。
    if (esp_capture_register_element(capture, ESP_CAPTURE_STREAM_TYPE_AUDIO, encoder) !=
        ESP_CAPTURE_ERR_OK) {
        esp_gmf_obj_delete(encoder);
        ESP_LOGE(kTag, "OPUS_CAPTURE_CONFIG_FAILED phase=register");
        return false;
    }
    return true;
}



// 上行源按 SDK 请求的字节数拆装 20 ms PCM，超时补静音，退出无需等待 I²S。
struct Source : esp_capture_audio_src_if_t {
    QueueHandle_t queue = nullptr;
    std::atomic<bool> active{false};
    cubee_pcm_t part{};
    size_t offset = sizeof(part);
    uint32_t samples = 0;

    Source() : esp_capture_audio_src_if_t{} {
        open = [](auto *) { return ESP_CAPTURE_ERR_OK; };
        get_support_codecs = [](esp_capture_audio_src_if_t *, const esp_capture_format_id_t **out,
                                uint8_t *count) {
            static const esp_capture_format_id_t pcm = ESP_CAPTURE_FMT_ID_PCM;
            *out = &pcm;
            *count = 1;
            return ESP_CAPTURE_ERR_OK;
        };
        set_fixed_caps = [](esp_capture_audio_src_if_t *, const esp_capture_audio_info_t *info) {
            return info && info->format_id == ESP_CAPTURE_FMT_ID_PCM && info->sample_rate == 16000 &&
                   info->channel == 1 && info->bits_per_sample == 16
                ? ESP_CAPTURE_ERR_OK : ESP_CAPTURE_ERR_NOT_SUPPORTED;
        };
        negotiate_caps = [](esp_capture_audio_src_if_t *, esp_capture_audio_info_t *req,
                            esp_capture_audio_info_t *out) {
            if (req->format_id != ESP_CAPTURE_FMT_ID_PCM) return ESP_CAPTURE_ERR_NOT_SUPPORTED;
            *out = {};
            out->format_id = ESP_CAPTURE_FMT_ID_PCM;
            out->sample_rate = 16000;
            out->channel = 1;
            out->bits_per_sample = 16;
            return ESP_CAPTURE_ERR_OK;
        };
        start = [](esp_capture_audio_src_if_t *base) {
            auto &src = *static_cast<Source *>(base);
            src.samples = 0;
            src.offset = sizeof(src.part);
            src.active = true;
            return ESP_CAPTURE_ERR_OK;
        };
        stop = close = [](esp_capture_audio_src_if_t *base) {
            static_cast<Source *>(base)->active = false;
            return ESP_CAPTURE_ERR_OK;
        };
        read_frame = Read;
    }

    static esp_capture_err_t Read(esp_capture_audio_src_if_t *base, esp_capture_stream_frame_t *frame) {
        auto &src = *static_cast<Source *>(base);
        if (!frame->data || frame->size <= 0 || frame->size % 2) return ESP_CAPTURE_ERR_INVALID_ARG;
        frame->pts = src.samples / 16;
        for (size_t n = 0; n < size_t(frame->size);) {
            if (!src.active) return ESP_CAPTURE_ERR_INVALID_STATE;
            if (src.offset == sizeof(src.part)) {
                if (!xQueueReceive(src.queue, &src.part, pdMS_TO_TICKS(20))) src.part = {};
                src.offset = 0;
            }
            const size_t len = std::min(sizeof(src.part) - src.offset, size_t(frame->size) - n);
            memcpy(frame->data + n, reinterpret_cast<uint8_t *>(&src.part) + src.offset, len);
            src.offset += len;
            n += len;
        }
        src.samples += frame->size / 2;
        return ESP_CAPTURE_ERR_OK;
    }
};

struct Room {
    Source source;
    QueueHandle_t down = nullptr, packets = nullptr;
    livekit_room_handle_t room = nullptr;
    esp_capture_handle_t capture = nullptr;
    audio_render_handle_t sink = nullptr;
    av_render_handle_t renderer = nullptr;
    char expected[513]{};
    std::atomic<cubee_rtc_state_t> state{CUBEE_RTC_JOINING};
    std::atomic<bool> failed{false};
    cubee_pcm_t partial{};
    size_t used = 0;

    // 解码线程只做有界复制。下行拥塞丢弃整帧，控制消息走独立队列。
    static int Write(audio_render_handle_t ctx, av_render_audio_frame_t *frame) {
        auto &r = *static_cast<Room *>(ctx);
        if (!frame->size) return 0;
        if (!frame->data || frame->size < 0 || frame->size % 2) return -1;
        for (size_t n = 0; n < size_t(frame->size);) {
            size_t len = std::min(sizeof(r.partial) - r.used, size_t(frame->size) - n);
            memcpy(reinterpret_cast<uint8_t *>(&r.partial) + r.used, frame->data + n, len);
            n += len;
            r.used += len;
            if (r.used == sizeof(r.partial)) {
                xQueueSend(r.down, &r.partial, 0);
                r.used = 0;
            }
        }
        return 0;
    }

    // 发送方取自 LiveKit 的实际参与者，不信任 JSON 自称的角色。
    static void Data(const livekit_data_received_t *data, void *ctx) {
        auto &r = *static_cast<Room *>(ctx);
        cubee_rtc_packet_t p{};
        if (!data || !data->topic || !data->sender_identity || !data->payload.bytes ||
            !data->payload.size || data->payload.size > sizeof(p.bytes) ||
            strlen(data->topic) >= sizeof(p.topic) || strlen(data->sender_identity) >= sizeof(p.sender)) return;
        strcpy(p.topic, data->topic);
        strcpy(p.sender, data->sender_identity);
        p.size = data->payload.size;
        memcpy(p.bytes, data->payload.bytes, p.size);
        xQueueSend(r.packets, &p, 0);
    }

    bool Open(const char *url, const char *token) {
        source.queue = xQueueCreate(4, sizeof(cubee_pcm_t));
        down = xQueueCreate(6, sizeof(cubee_pcm_t));
        packets = xQueueCreate(4, sizeof(cubee_rtc_packet_t));
        if (!source.queue || !down || !packets) return false;
        audio_render_cfg_t output{};
        output.cfg = this;
        output.cfg_size = sizeof(*this);
        output.ops = {
            [](void *p, int) { return p; },
            [](void *, av_render_audio_frame_info_t *f) {
                return f && f->channel == 1 && f->sample_rate == 16000 && f->bits_per_sample == 16 ? 0 : -1;
            }, Write,
            [](void *, uint32_t *latency) { *latency = 0; return 0; },
            [](void *, av_render_audio_frame_info_t *f) { *f = {1,16,16000}; return 0; },
            [](void *, float speed) { return speed == 1 ? 0 : -1; },
            [](void *) { return 0; }, [](void *) {}};
        sink = audio_render_alloc_handle(&output);
        if (!sink) return false;
        av_render_cfg_t render{};
        render.audio_render = sink;
        render.audio_raw_fifo_size = 8192;
        render.allow_drop_data = true;
        render.nonblocking_audio = true;
        render.opus_decode_to_fixed_output = true;
        render.audio_max_residence_ms = 200;
        renderer = av_render_open(&render);
        if (!renderer) return false;
        av_render_audio_frame_info_t format{1,16,16000};
        // 固定补丁版在保存格式后仍返回 WRONG_STATE，实际格式在 sink.open 再核验。
        av_render_set_fixed_frame_info(renderer, &format);
        av_render_set_event_cb(renderer, [](av_render_event_t event, void *ctx) {
            if (event == AV_RENDER_EVENT_AUDIO_DECODE_ERR) static_cast<Room *>(ctx)->failed = true;
            return 0;
        }, this);
        esp_capture_cfg_t cfg{};
        cfg.audio_src = &source;
        cfg.sync_mode = ESP_CAPTURE_SYNC_MODE_AUDIO;
        if (esp_capture_open(&cfg, &capture) != ESP_CAPTURE_ERR_OK || !ConfigureOpusCapture(capture))
            return false;
        livekit_room_options_t options{};
        options.publish.kind = options.subscribe.kind = LIVEKIT_MEDIA_TYPE_AUDIO;
        options.publish.audio_encode = {LIVEKIT_AUDIO_CODEC_OPUS, 16000, 1};
        options.publish.capturer = capture;
        options.subscribe.renderer = renderer;
        options.on_data_received = Data;
        options.on_room_info = [](const livekit_room_info_t *info, void *ctx) {
            auto &r = *static_cast<Room *>(ctx);
            if (!info || !info->name || strcmp(info->name, r.expected)) r.failed = true;
        };
        options.on_state_changed = [](livekit_connection_state_t state, void *ctx) {
            auto &r = *static_cast<Room *>(ctx);
            if (state == LIVEKIT_CONNECTION_STATE_CONNECTED) r.state = CUBEE_RTC_ONLINE;
            if (state == LIVEKIT_CONNECTION_STATE_FAILED || state == LIVEKIT_CONNECTION_STATE_DISCONNECTED)
                r.failed = true;
        };
        options.ctx = this;
        return !livekit_room_create(&room, &options) && !livekit_room_connect(room, url, token);
    }
};

bool Join(void **ctx, const char *url, const char *token, const char *room) {
    static const bool ready = !livekit_system_init() && !esp_audio_enc_register_default() &&
                              !esp_audio_dec_register_default();
    if (!ready) return false;
    auto *r = new (std::nothrow) Room;
    if (!r) return false;
    *ctx = r;
    strcpy(r->expected, room);
    return r->Open(url, token);
}

// 阻止新回调后按逆序撤销房间、采集、解码器、队列。半初始化也走同一路径。
bool Leave(void *ctx) {
    auto *r = static_cast<Room *>(ctx);
    r->source.active = false;
    if (r->room && livekit_room_destroy(r->room)) return false;
    r->room = nullptr;
    if (r->capture && esp_capture_close(r->capture)) return false;
    r->capture = nullptr;
    if (r->renderer && av_render_close(r->renderer)) return false;
    if (r->sink) audio_render_free_handle(r->sink);
    if (r->source.queue) vQueueDelete(r->source.queue);
    if (r->down) vQueueDelete(r->down);
    if (r->packets) vQueueDelete(r->packets);
    delete r;
    return true;
}

bool Send(void *ctx, const char *topic, const char *target, const void *data, size_t size) {
    livekit_data_payload_t payload{(uint8_t *)data, size};
    char *destination = const_cast<char *>(target);
    livekit_data_publish_options_t options{};
    options.topic = const_cast<char *>(topic);
    options.payload = &payload;
    options.destination_identities = &destination;
    options.destination_identities_count = 1;
    return !livekit_room_publish_data(static_cast<Room *>(ctx)->room, &options);
}
} // namespace

const cubee_rtc_driver_t *cubee_livekit(void) {
    static const cubee_rtc_driver_t driver = {
        Join, Leave,
        [](void *ctx) {
            auto *r = static_cast<Room *>(ctx);
            return r->failed ? CUBEE_RTC_FAILED : r->state.load();
        }, Send,
        [](void *ctx, cubee_rtc_packet_t *p) { return xQueueReceive(static_cast<Room *>(ctx)->packets, p, 0) == pdTRUE; },
        [](void *ctx, const cubee_pcm_t *p) { return xQueueSend(static_cast<Room *>(ctx)->source.queue, p, 0) == pdTRUE; },
        [](void *ctx, cubee_pcm_t *p) { return xQueueReceive(static_cast<Room *>(ctx)->down, p, 0) == pdTRUE; },
        [](void *ctx) {
            auto *r = static_cast<Room *>(ctx);
            // 解码入口关停并确认在途回调退出后，才能清理残帧并重新放行。
            if (av_render_close_audio_input(r->renderer) || av_render_flush_audio_timeout(r->renderer, 1000))
                return false;
            r->used = 0;
            xQueueReset(r->down);
            return !av_render_open_audio_input(r->renderer);
        },
        [](void *ctx) {
            auto *r = static_cast<Room *>(ctx);
            av_render_fifo_stat_t level{};
            return uxQueueMessagesWaiting(r->down) || av_render_get_audio_fifo_level(r->renderer, &level) ||
                   level.q_num || level.render_q_num;
        }, nullptr};
    return &driver;
}
