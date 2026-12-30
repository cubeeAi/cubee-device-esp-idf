// SPDX-License-Identifier: Apache-2.0
#include "cubee_audio.h"
#include <string.h>

// 所有能力在打开硬件前检查，避免没有参考通道仍启动 AEC。
cubee_media_err_t cubee_audio_start(cubee_audio_t *a, const cubee_board_t *board,
                                    unsigned mask, const cubee_dsp_t *dsp)
{
    if (!a || !mask || mask & ~(CUBEE_MIC | CUBEE_SPEAKER)) return CUBEE_MEDIA_INVALID;
    if (a->driver) return CUBEE_MEDIA_BUSY;
    if ((cubee_board_capabilities(board) & mask) != mask ||
        (dsp && dsp->aec && (!board->audio->has_reference || !(mask & CUBEE_MIC))))
        return CUBEE_MEDIA_UNSUPPORTED;
    if (!board->audio->start(board->audio->ctx, mask)) return CUBEE_MEDIA_IO;
    a->driver = board->audio;
    a->mask = mask;
    a->volume = 100;
    if (dsp) a->dsp = *dsp;
    return CUBEE_MEDIA_OK;
}

cubee_media_err_t cubee_audio_volume(cubee_audio_t *a, unsigned percent, bool mute)
{
    if (!a || !(a->mask & CUBEE_SPEAKER) || percent > 100) return CUBEE_MEDIA_INVALID;
    a->mute = mute;
    a->volume = percent;
    return CUBEE_MEDIA_OK;
}

// 读失败时调用方不得使用输出，也不向算法重复投递上帧。
cubee_media_err_t cubee_audio_capture(cubee_audio_t *a, cubee_pcm_t *pcm, bool *speech)
{
    if (!a || !(a->mask & CUBEE_MIC) || !pcm) return CUBEE_MEDIA_INVALID;
    cubee_pcm_t ref;
    if (!a->driver->read(a->driver->ctx, pcm, a->dsp.aec ? &ref : NULL)) return CUBEE_MEDIA_IO;
    if (a->dsp.aec && !a->dsp.aec(a->dsp.ctx, pcm, &ref)) return CUBEE_MEDIA_IO;
    if (speech) *speech = a->dsp.vad && a->dsp.vad(a->dsp.ctx, pcm);
    return CUBEE_MEDIA_OK;
}

cubee_media_err_t cubee_audio_queue(cubee_audio_t *a, const cubee_pcm_t *pcm)
{
    if (!a || !(a->mask & CUBEE_SPEAKER) || !pcm) return CUBEE_MEDIA_INVALID;
    if (a->count == CUBEE_PCM_DEPTH) return CUBEE_MEDIA_BUSY;
    a->queue[(a->head + a->count) % CUBEE_PCM_DEPTH] = *pcm;
    ++a->count;
    return CUBEE_MEDIA_OK;
}

// 输出端才应用增益。写失败保留原帧，便于上层决定重试或丢弃。
cubee_media_err_t cubee_audio_play(cubee_audio_t *a)
{
    if (!a || !(a->mask & CUBEE_SPEAKER)) return CUBEE_MEDIA_INVALID;
    if (!a->count) return CUBEE_MEDIA_AGAIN;
    cubee_pcm_t out = a->queue[a->head];
    int gain = a->mute ? 0 : (int)a->volume;
    for (size_t i = 0; i < CUBEE_PCM_SAMPLES; i++) out.samples[i] = out.samples[i] * gain / 100;
    if (!a->driver->write(a->driver->ctx, &out)) return CUBEE_MEDIA_IO;
    a->head = (a->head + 1) % CUBEE_PCM_DEPTH;
    --a->count;
    return CUBEE_MEDIA_OK;
}

void cubee_audio_flush(cubee_audio_t *a)
{
    if (a) a->head = a->count = 0;
}

cubee_media_err_t cubee_audio_stop(cubee_audio_t *a)
{
    if (!a) return CUBEE_MEDIA_INVALID;
    if (a->driver && !a->driver->stop(a->driver->ctx)) return CUBEE_MEDIA_IO;
    memset(a, 0, sizeof(*a));
    return CUBEE_MEDIA_OK;
}
