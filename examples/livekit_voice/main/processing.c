// SPDX-License-Identifier: Apache-2.0
#include "processing.h"
#include "esp_aec.h"
#include "esp_vad.h"
#include "esp_heap_caps.h"

#ifdef CONFIG_CUBEE_EXAMPLE_AEC
// 算法块长由实际库给出，与 320 点媒体帧独立。三个缓冲均按 SIMD 要求对齐。
enum { MAX_CHUNK = 512 };
static struct {
    int16_t mic[MAX_CHUNK], ref[MAX_CHUNK], out[MAX_CHUNK];
    aec_handle_t *aec;
    int used, chunk;
} *filter;

static bool cancel_echo(void *ctx, cubee_pcm_t *mic, const cubee_pcm_t *ref)
{
    if (!filter || !filter->aec || !ref) return false;
    // 边收集同步的 MR 边输出上一个完整算法块，首块为静音，固定增加一个块的延迟。
    for (size_t i = 0; i < CUBEE_PCM_SAMPLES; ++i) {
        int n = filter->used++;
        filter->mic[n] = mic->samples[i];
        filter->ref[n] = ref->samples[i];
        mic->samples[i] = filter->out[n];
        if (filter->used == filter->chunk) {
            aec_process(filter->aec, filter->mic, filter->ref, filter->out);
            filter->used = 0;
        }
    }
    return true;
}
#endif

#ifdef CONFIG_CUBEE_EXAMPLE_VAD
static vad_handle_t vad;

static bool speech(void *ctx, const cubee_pcm_t *pcm)
{
    cubee_pcm_t input = *pcm;
    return vad_process_with_trigger(vad, input.samples) == VAD_SPEECH;
}
#endif

// 配置仅绑定算法入口，未开启的能力不分配运行内存。
cubee_dsp_t processing_callbacks(void)
{
    cubee_dsp_t dsp = {0};
#ifdef CONFIG_CUBEE_EXAMPLE_AEC
    dsp.aec = cancel_echo;
#endif
#ifdef CONFIG_CUBEE_EXAMPLE_VAD
    dsp.vad = speech;
#endif
    return dsp;
}

void processing_stop(void)
{
#ifdef CONFIG_CUBEE_EXAMPLE_VAD
    if (vad) vad_destroy(vad);
    vad = NULL;
#endif
#ifdef CONFIG_CUBEE_EXAMPLE_AEC
    if (filter && filter->aec) aec_destroy(filter->aec);
    heap_caps_free(filter);
    filter = NULL;
#endif
}

bool processing_start(void)
{
#ifdef CONFIG_CUBEE_EXAMPLE_AEC
    filter = heap_caps_aligned_calloc(16, 1, sizeof(*filter), MALLOC_CAP_8BIT);
    if (!filter) return false;
    filter->aec = aec_create(16000, 4, 1, AEC_MODE_FD_LOW_COST);
    if (filter->aec) filter->chunk = aec_get_chunksize(filter->aec);
    if (filter->chunk < 1 || filter->chunk > MAX_CHUNK) {
        processing_stop();
        return false;
    }
#endif
#ifdef CONFIG_CUBEE_EXAMPLE_VAD
    vad = vad_create_with_param(VAD_MODE_2, 16000, 20, 60, 200);
    if (!vad) {
        processing_stop();
        return false;
    }
#endif
    return true;
}
