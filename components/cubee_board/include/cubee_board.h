// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

// 媒体层独立于 MQTT 和 JSON。AGAIN 表示当前没有完整帧，调用方稍后再试。
typedef enum {
    CUBEE_MEDIA_OK, CUBEE_MEDIA_INVALID, CUBEE_MEDIA_BUSY, CUBEE_MEDIA_STALE,
    CUBEE_MEDIA_AGAIN, CUBEE_MEDIA_IO, CUBEE_MEDIA_UNSUPPORTED, CUBEE_MEDIA_TIMEOUT
} cubee_media_err_t;

enum {
    CUBEE_MIC = 1, CUBEE_SPEAKER = 2, CUBEE_CAMERA = 4,
    // 所有音频边界使用 16 kHz 单声道有符号 PCM，每帧 20 ms。
    CUBEE_PCM_SAMPLES = 320
};
typedef struct { int16_t samples[CUBEE_PCM_SAMPLES]; } cubee_pcm_t;

// 产品持有 ctx。start 失败须回滚，stop 失败须可重试；读写一次只处理一帧。
// reference 非空时返回与麦克风同步的硬件回采，不能用网络下行代替。
typedef struct {
    void *ctx;
    bool has_reference;
    bool (*start)(void *ctx, unsigned mask);
    bool (*read)(void *ctx, cubee_pcm_t *mic, cubee_pcm_t *reference);
    bool (*write)(void *ctx, const cubee_pcm_t *speaker);
    bool (*stop)(void *ctx);
} cubee_audio_driver_t;

typedef enum { CUBEE_RGB565, CUBEE_JPEG, CUBEE_H264 } cubee_pixel_t;
typedef struct {
    cubee_pixel_t format;
    uint16_t width, height;
} cubee_video_mode_t;
// 只借用一帧。H264 必须是完整 Annex B access unit，关键帧携带参数集。
typedef struct {
    const uint8_t *data;
    size_t size;
    uint64_t timestamp_us;
    bool keyframe;
    cubee_video_mode_t mode;
} cubee_video_frame_t;
typedef struct {
    void *ctx;
    const cubee_video_mode_t *modes;
    size_t count;
    bool (*start)(void *ctx, cubee_video_mode_t mode);
    cubee_media_err_t (*take)(void *ctx, cubee_video_frame_t *frame);
    void (*give)(void *ctx);
    bool (*stop)(void *ctx);
} cubee_camera_driver_t;

// 未装配的驱动置空，能力由完整的回调表推导。驱动与模式表借用至所有使用者停止。
typedef struct {
    const cubee_audio_driver_t *audio;
    const cubee_camera_driver_t *camera;
} cubee_board_t;
unsigned cubee_board_capabilities(const cubee_board_t *board);

#ifdef __cplusplus
}
#endif
