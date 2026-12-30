// SPDX-License-Identifier: Apache-2.0
#include "cubee_audio.h"
#include "cubee_cores3.h"
#include "esp_log.h"

// 录一秒再播放，避免直通造成啸叫。采样仅留在内存，不启动网络或写入 Flash。
void app_main(void)
{
    static cubee_audio_t audio;
    static cubee_pcm_t samples[50];
    const cubee_board_t *board = cubee_cores3_init();
    cubee_media_err_t rc = cubee_audio_start(&audio, board, CUBEE_MIC, NULL);
    for (int i = 0; !rc && i < 50; ++i) rc = cubee_audio_capture(&audio, &samples[i], NULL);
    if (cubee_audio_stop(&audio)) rc = CUBEE_MEDIA_IO;
    if (!rc) rc = cubee_audio_start(&audio, board, CUBEE_SPEAKER, NULL);
    if (!rc) rc = cubee_audio_volume(&audio, 60, false);
    for (int i = 0; !rc && i < 50; ++i) {
        rc = cubee_audio_queue(&audio, &samples[i]);
        if (!rc) rc = cubee_audio_play(&audio);
    }
    if (cubee_audio_stop(&audio)) rc = CUBEE_MEDIA_IO;
    ESP_LOGI("local_audio", "record/play result=%d", rc);
}
