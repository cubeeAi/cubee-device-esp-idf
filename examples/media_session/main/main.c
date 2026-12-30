// SPDX-License-Identifier: Apache-2.0
#include "cubee_camera.h"
#include "cubee_media_session.h"
#include "cores3_bus.h"
#include "esp_camera.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// CoreS3 的 GC0308 使用外部晶振与已有 SCCB 总线。只声明本示例配置的模式。
static const cubee_video_mode_t mode = {CUBEE_RGB565, 320, 240};
static camera_fb_t *fb;
static cubee_camera_t camera;
static unsigned returned;

static bool start(void *ctx, cubee_video_mode_t requested)
{
    const camera_config_t cfg = {
        .pin_pwdn = -1, .pin_reset = -1, .pin_xclk = -1, .xclk_freq_hz = 20000000,
        .pin_sccb_sda = -1, .pin_sccb_scl = -1, .sccb_i2c_port = 1,
        .pin_d0 = 39, .pin_d1 = 40, .pin_d2 = 41, .pin_d3 = 42,
        .pin_d4 = 15, .pin_d5 = 16, .pin_d6 = 48, .pin_d7 = 47,
        .pin_vsync = 46, .pin_href = 38, .pin_pclk = 45,
        .pixel_format = PIXFORMAT_RGB565, .frame_size = FRAMESIZE_QVGA,
        .fb_count = 1, .fb_location = CAMERA_FB_IN_PSRAM};
    return esp_camera_init(&cfg) == ESP_OK;
}

static cubee_media_err_t take(void *ctx, cubee_video_frame_t *frame)
{
    fb = esp_camera_fb_get();
    if (!fb) return CUBEE_MEDIA_TIMEOUT;
    *frame = (cubee_video_frame_t){.data = fb->buf, .size = fb->len,
        .mode = {fb->format == PIXFORMAT_RGB565 ? CUBEE_RGB565 : CUBEE_JPEG, fb->width, fb->height},
        .timestamp_us = (uint64_t)fb->timestamp.tv_sec * 1000000 + fb->timestamp.tv_usec,
        .keyframe = true};
    return CUBEE_MEDIA_OK;
}

static void give(void *ctx)
{
    esp_camera_fb_return(fb);
    fb = NULL;
    ++returned;
}

static bool stop(void *ctx) { return esp_camera_deinit() == ESP_OK; }
static bool cleanup(void *ctx) { return cubee_camera_stop(&camera) == CUBEE_MEDIA_OK; }

// 故意模拟消费者忙，检验失败路径不会占住唯一帧缓冲。
static cubee_media_err_t busy(void *ctx, const cubee_video_frame_t *frame)
{
    return CUBEE_MEDIA_BUSY;
}

static void stats(unsigned round)
{
    ESP_LOGI("preview", "round=%u internal=%u psram=%u tasks=%u returned=%u", round,
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (unsigned)uxTaskGetNumberOfTasks(), returned);
}

// 真实预览和第二路采集争用同一摄像头，关闭后才允许下一轮。
void app_main(void)
{
    i2c_master_bus_handle_t bus = cubee_cores3_bus_init();
    const cubee_camera_driver_t driver = {NULL, &mode, 1, start, take, give, stop};
    const cubee_board_t board = {.camera = &driver};
    cubee_media_session_t manager = {0};
    stats(0);
    for (unsigned i = 1; i <= 20; ++i) {
        uint64_t id, other, now = esp_timer_get_time() / 1000;
        ESP_ERROR_CHECK(cubee_media_acquire(&manager, CUBEE_CAMERA, now, 10000, cleanup, NULL, &id));
        cubee_media_err_t rc = cubee_camera_start(&camera, &board, mode);
        if (!rc && cubee_media_acquire(&manager, CUBEE_CAMERA | CUBEE_MIC, now, 10000,
                                       cleanup, NULL, &other) != CUBEE_MEDIA_BUSY) rc = CUBEE_MEDIA_IO;
        if (!rc) {
            rc = cubee_camera_forward(&camera, busy, NULL);
            if (rc == CUBEE_MEDIA_BUSY && returned == i) rc = CUBEE_MEDIA_OK;
            else if (!rc) rc = CUBEE_MEDIA_IO;
        }
        ESP_ERROR_CHECK(cubee_media_release(&manager, id));
        vTaskDelay(pdMS_TO_TICKS(100));
        stats(i);
        if (rc) {
            ESP_LOGE("preview", "capture failed: %d", rc);
            break;
        }
    }
    ESP_ERROR_CHECK(i2c_del_master_bus(bus));
}
