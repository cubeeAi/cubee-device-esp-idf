// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "cubee_session.h"
#include "cubee_audio.h"
#include "cubee_rtc.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct cubee_voice cubee_voice_t;
typedef enum {
    CUBEE_VOICE_IDLE, CUBEE_VOICE_REQUESTING, CUBEE_VOICE_CONNECTING,
    CUBEE_VOICE_STREAMING, CUBEE_VOICE_DRAINING, CUBEE_VOICE_CLOSING
} cubee_voice_state_t;
typedef enum {
    CUBEE_VOICE_STATE, CUBEE_VOICE_FIRST_PLAY, CUBEE_VOICE_INTERRUPTED, CUBEE_VOICE_ERROR,
    CUBEE_VOICE_SPEECH_START
} cubee_voice_event_t;

typedef struct {
    cubee_session_t *session;
    const char *device_id;
    const cubee_board_t *board;
    const cubee_rtc_driver_t *rtc;
    cubee_dsp_t dsp;
    void *ctx;
    // 可信 Unix 毫秒。在业务任务通知状态、首播与打断，不允许重入。
    uint64_t (*clock_ms)(void *ctx);
    void (*event)(void *ctx, cubee_voice_event_t event, cubee_voice_state_t state);
} cubee_voice_config_t;

// 配置按值复制，指针借用至销毁。除 response 外，仅由同一业务任务调用。
// 销毁前先停止 MQTT 回调转发，停止失败时保留对象以便重试。
cubee_voice_t *cubee_voice_create(const cubee_voice_config_t *cfg);
cubee_media_err_t cubee_voice_destroy(cubee_voice_t *v);
cubee_voice_state_t cubee_voice_state(const cubee_voice_t *v);
cubee_media_err_t cubee_voice_start(cubee_voice_t *v, uint64_t mono_ms);
bool cubee_voice_response(cubee_voice_t *v, const cubee_message_t *response);
// poll 每次最多处理四个控制包、一帧采集及一帧播放。等待期间按单调时间执行超时回收。
cubee_media_err_t cubee_voice_poll(cubee_voice_t *v, uint64_t mono_ms);
cubee_media_err_t cubee_voice_stop(cubee_voice_t *v);

#ifdef __cplusplus
}
#endif
