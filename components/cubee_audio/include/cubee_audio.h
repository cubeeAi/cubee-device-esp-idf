// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "cubee_board.h"
#ifdef __cplusplus
extern "C" {
#endif

// 可选 DSP 由产品提供。AEC 原地处理，VAD 在处理后的帧上判定，不自动丢帧。
typedef struct {
    void *ctx;
    bool (*aec)(void *ctx, cubee_pcm_t *mic, const cubee_pcm_t *reference);
    bool (*vad)(void *ctx, const cubee_pcm_t *mic);
} cubee_dsp_t;

enum { CUBEE_PCM_DEPTH = 6 };
// 实例由单一业务任务持有，首次使用清零。队列最大 120 ms，满时拒绝新帧。
typedef struct {
    const cubee_audio_driver_t *driver;
    cubee_dsp_t dsp;
    unsigned mask, volume, head, count;
    bool mute;
    cubee_pcm_t queue[CUBEE_PCM_DEPTH];
} cubee_audio_t;

// 申请录音、播放或两者。重复启动返回 BUSY，停止失败时仍保留驱动所有权。
cubee_media_err_t cubee_audio_start(cubee_audio_t *a, const cubee_board_t *board,
                                    unsigned mask, const cubee_dsp_t *dsp);
cubee_media_err_t cubee_audio_stop(cubee_audio_t *a);
// 软件音量 0～100，静音只作用于扬声器，保持麦克风和回采时钟。
cubee_media_err_t cubee_audio_volume(cubee_audio_t *a, unsigned percent, bool mute);
cubee_media_err_t cubee_audio_capture(cubee_audio_t *a, cubee_pcm_t *pcm, bool *speech);
cubee_media_err_t cubee_audio_queue(cubee_audio_t *a, const cubee_pcm_t *pcm);
// 一次只写一帧，OK 表示硬件驱动接受。清空仅丢弃尚未提交的 PCM。
cubee_media_err_t cubee_audio_play(cubee_audio_t *a);
void cubee_audio_flush(cubee_audio_t *a);

#ifdef __cplusplus
}
#endif
