// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "cubee_board.h"
#ifdef __cplusplus
extern "C" {
#endif

// 连接与数据在业务任务领取。后端必须同步复制发送内容，关闭成功后不得再访问旧上下文。
typedef enum { CUBEE_RTC_OFF, CUBEE_RTC_JOINING, CUBEE_RTC_ONLINE, CUBEE_RTC_FAILED } cubee_rtc_state_t;
typedef struct {
    char topic[65], sender[129];
    uint8_t bytes[1024];
    size_t size;
} cubee_rtc_packet_t;
typedef struct {
    // 失败时若有待回收资源，仍须设置 *ctx，交给 leave 统一释放。
    bool (*join)(void **ctx, const char *url, const char *token, const char *room);
    bool (*leave)(void *ctx);
    cubee_rtc_state_t (*state)(void *ctx);
    bool (*send)(void *ctx, const char *topic, const char *target, const void *data, size_t size);
    bool (*receive)(void *ctx, cubee_rtc_packet_t *packet);
    bool (*publish)(void *ctx, const cubee_pcm_t *pcm);
    bool (*subscribe)(void *ctx, cubee_pcm_t *pcm);
    bool (*flush)(void *ctx);
    bool (*pending)(void *ctx);
    // 可选视频轨。同步消费或复制整帧，不保留摄像头指针。
    cubee_media_err_t (*video)(void *ctx, const cubee_video_frame_t *frame);
} cubee_rtc_driver_t;

// 零初始化，每次连接拥有独立上下文。应用在同一任务中调用所有入口。
typedef struct {
    const cubee_rtc_driver_t *driver;
    void *ctx;
    cubee_rtc_state_t state;
} cubee_rtc_t;
const cubee_rtc_driver_t *cubee_livekit(void);
cubee_media_err_t cubee_rtc_join(cubee_rtc_t *r, const cubee_rtc_driver_t *driver,
                                 const char *url, const char *token, const char *room);
cubee_media_err_t cubee_rtc_leave(cubee_rtc_t *r);
cubee_rtc_state_t cubee_rtc_poll(cubee_rtc_t *r);
cubee_media_err_t cubee_rtc_send(cubee_rtc_t *r, const char *topic, const char *target,
                                 const void *data, size_t size);
bool cubee_rtc_receive(cubee_rtc_t *r, cubee_rtc_packet_t *packet);
cubee_media_err_t cubee_rtc_publish(cubee_rtc_t *r, const cubee_pcm_t *pcm);
bool cubee_rtc_subscribe(cubee_rtc_t *r, cubee_pcm_t *pcm);
bool cubee_rtc_flush(cubee_rtc_t *r);
bool cubee_rtc_pending(cubee_rtc_t *r);
// 可直接作为 cubee_camera_forward 的 sink，ctx 为当前 cubee_rtc_t。
cubee_media_err_t cubee_rtc_video(void *ctx, const cubee_video_frame_t *frame);

#ifdef __cplusplus
}
#endif
