// SPDX-License-Identifier: Apache-2.0
#include "cubee_cores3.h"
#include "cubee_voice.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "product_hooks.h"
#include "processing.h"

// 仅在 Wi-Fi 启动前绑定一次，会话和出厂身份在整个示例期间有效。
static cubee_voice_t *voice;

// 比较联网空闲基线与每轮会话释放后的资源，不输出设备身份或音频内容。
static void stats(void)
{
    ESP_LOGI("voice", "internal=%u psram=%u tasks=%u",
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (unsigned)uxTaskGetNumberOfTasks());
}

static void event(void *ctx, cubee_voice_event_t e, cubee_voice_state_t state)
{
    if (state == CUBEE_VOICE_IDLE) {
        processing_stop();
        stats();
    }
    ESP_LOGI("voice", "event=%d state=%d", e, state);
}

bool product_response(void *ctx, const cubee_message_t *message)
{
    return cubee_voice_response(voice, message);
}

void product_init(cubee_session_t *session, const char *id, uint64_t (*clock_ms)(void *))
{
    const cubee_voice_config_t cfg = {.session = session, .device_id = id,
        .board = cubee_cores3_init(), .rtc = cubee_livekit(), .dsp = processing_callbacks(), .clock_ms = clock_ms, .event = event};
    voice = cubee_voice_create(&cfg);
    ESP_ERROR_CHECK(voice ? ESP_OK : ESP_FAIL);
}

// 触摸上升沿启动或取消，按住不重复触发。GPIO0 已用于 I²S MCLK。
unsigned product_tick(void)
{
    static bool held;
    static uint64_t next_touch;
    uint64_t now = esp_timer_get_time() / 1000;
    if (now >= next_touch) {
        bool pressed = cubee_cores3_pressed();
        if (pressed && !held) {
            cubee_media_err_t rc;
            if (cubee_voice_state(voice) == CUBEE_VOICE_IDLE) {
                stats();
                rc = processing_start() ? cubee_voice_start(voice, now) : CUBEE_MEDIA_IO;
                if (rc) processing_stop();
            } else {
                rc = cubee_voice_stop(voice);
            }
            if (rc) ESP_LOGW("voice", "touch result=%d", rc);
        }
        held = pressed;
        next_touch = now + 50;
    }
    cubee_voice_state_t state = cubee_voice_state(voice);
    if (state == CUBEE_VOICE_CLOSING || state == CUBEE_VOICE_IDLE) return 50;
    cubee_voice_poll(voice, now);
    // 录音期间由每帧硬件读取节拍驱动，其余阶段等待通知或超时。
    return cubee_voice_state(voice) == CUBEE_VOICE_STREAMING ? 0 : 10;
}
