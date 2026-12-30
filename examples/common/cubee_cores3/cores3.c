// SPDX-License-Identifier: MIT
// 参考 Cubee CoreS3 的供电、ES7210 槽序和功放时钟设置，许可见 THIRD_PARTY_NOTICES.md。
#include "cubee_cores3.h"
#include "cores3_bus.h"
#include "driver/i2s_std.h"
#include "driver/i2s_tdm.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static i2c_master_dev_handle_t touch;
static esp_codec_dev_handle_t adc, dac;
static const audio_codec_if_t *amp;
static unsigned opened;

// 应用启动失败直接终止，运行期录放失败交给上层撤销会话。
static i2c_master_dev_handle_t peripheral(i2c_master_bus_handle_t bus, uint8_t addr)
{
    i2c_master_dev_handle_t dev;
    i2c_device_config_t cfg = {.device_address = addr, .scl_speed_hz = 100000};
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &cfg, &dev));
    return dev;
}

bool cubee_cores3_pressed(void)
{
    uint8_t reg = 2, points;
    return i2c_master_transmit_receive(touch, &reg, 1, &points, 1, 30) == ESP_OK && (points & 15);
}

// 按实际打开的通道逆序关闭；关闭失败保留标记，阻止再次争用。
static bool stop(void *ctx)
{
    if ((opened & CUBEE_SPEAKER) && esp_codec_dev_close(dac) == ESP_OK) opened &= ~CUBEE_SPEAKER;
    if ((opened & CUBEE_MIC) && esp_codec_dev_close(adc) == ESP_OK) opened &= ~CUBEE_MIC;
    return !opened;
}

static bool start(void *ctx, unsigned mask)
{
    if (opened) return false;
    esp_codec_dev_sample_info_t fs = {.sample_rate = 16000, .bits_per_sample = 16,
                                      .channel = 4, .channel_mask = 3};
    if (mask & CUBEE_MIC) {
        if (esp_codec_dev_open(adc, &fs)) return false;
        opened |= CUBEE_MIC;
        // MIC1 是近端，MIC3 是硬件回采。增益按物理编号设置。
        if (esp_codec_dev_set_in_channel_gain(adc, 1, 30) ||
            esp_codec_dev_set_in_channel_gain(adc, 4, 0)) goto fail;
    }
    if (mask & CUBEE_SPEAKER) {
        fs.channel = 1;
        fs.channel_mask = 0;
        if (esp_codec_dev_open(dac, &fs)) goto fail;
        opened |= CUBEE_SPEAKER;
        // 共享四槽 TDM 时功放按 64 BCLK 解码，单独播放时为 32 BCLK。
        int reg;
        if (amp->get_reg(amp, 6, &reg) ||
            amp->set_reg(amp, 6, (reg & ~0x30) | ((mask & CUBEE_MIC) ? 0x20 : 0)) ||
            esp_codec_dev_set_out_vol(dac, 60)) goto fail;
    }
    return true;
fail:
    ESP_ERROR_CHECK(stop(ctx) ? ESP_OK : ESP_FAIL);
    return false;
}

// ES7210 的 TDM 槽 0、1 经驱动紧凑交付为 MIC1、MIC3。
static bool capture(void *ctx, cubee_pcm_t *pcm, cubee_pcm_t *ref)
{
    int16_t raw[CUBEE_PCM_SAMPLES][2];
    if (esp_codec_dev_read(adc, raw, sizeof(raw))) return false;
    for (size_t i = 0; i < CUBEE_PCM_SAMPLES; i++) {
        pcm->samples[i] = raw[i][0];
        if (ref) ref->samples[i] = raw[i][1];
    }
    return true;
}

static bool play(void *ctx, const cubee_pcm_t *pcm)
{
    return esp_codec_dev_write(dac, (void *)pcm->samples, sizeof(pcm->samples)) == ESP_OK;
}

// 音频外设随应用常驻，业务只开关 codec；多轮会话不重新分配总线、DMA 和控制接口。
const cubee_board_t *cubee_cores3_init(void)
{
    static const cubee_audio_driver_t audio = {
        .has_reference = true, .start = start, .stop = stop, .read = capture, .write = play};
    static const cubee_board_t board = {.audio = &audio};
    if (dac) return &board;
    i2c_master_bus_handle_t bus = cubee_cores3_bus_init();
    touch = peripheral(bus, 0x38);

    i2s_chan_handle_t tx, rx;
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan.auto_clear_after_cb = true;
    ESP_ERROR_CHECK(i2s_new_channel(&chan, &tx, &rx));
    i2s_std_config_t out = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(16000),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = 0, .bclk = 34, .ws = 33, .dout = 13, .din = -1}};
    i2s_tdm_config_t in = {
        .clk_cfg = I2S_TDM_CLK_DEFAULT_CONFIG(16000),
        .slot_cfg = I2S_TDM_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO, 15),
        .gpio_cfg = {.mclk = 0, .bclk = 34, .ws = 33, .din = 14, .dout = -1}};
    in.slot_cfg.left_align = false;
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(tx, &out));
    ESP_ERROR_CHECK(i2s_channel_init_tdm_mode(rx, &in));
    ESP_ERROR_CHECK(i2s_channel_enable(tx));
    ESP_ERROR_CHECK(i2s_channel_enable(rx));

    audio_codec_i2s_cfg_t data = {.port = 0, .rx_handle = rx, .tx_handle = tx};
    audio_codec_i2c_cfg_t ctrl = {.port = 1, .bus_handle = bus, .addr = AW88298_CODEC_DEFAULT_ADDR};
    aw88298_codec_cfg_t aw = {.ctrl_if = audio_codec_new_i2c_ctrl(&ctrl),
        .gpio_if = audio_codec_new_gpio(), .reset_pin = -1,
        .hw_gain = {.pa_voltage = 5, .codec_dac_voltage = 3.3, .pa_gain = 1}};
    ctrl.addr = ES7210_CODEC_DEFAULT_ADDR;
    es7210_codec_cfg_t es = {.ctrl_if = audio_codec_new_i2c_ctrl(&ctrl),
        .mic_selected = ES7210_SEL_MIC1 | ES7210_SEL_MIC2 | ES7210_SEL_MIC3};
    ESP_ERROR_CHECK(aw.ctrl_if && aw.gpio_if && es.ctrl_if ? ESP_OK : ESP_ERR_NO_MEM);
    amp = aw88298_codec_new(&aw);
    esp_codec_dev_cfg_t dev = {.data_if = audio_codec_new_i2s_data(&data), .dev_type = ESP_CODEC_DEV_TYPE_IN,
                              .codec_if = es7210_codec_new(&es)};
    ESP_ERROR_CHECK(amp && dev.data_if && dev.codec_if ? ESP_OK : ESP_FAIL);
    adc = esp_codec_dev_new(&dev);
    dev.dev_type = ESP_CODEC_DEV_TYPE_OUT;
    dev.codec_if = amp;
    dac = esp_codec_dev_new(&dev);
    ESP_ERROR_CHECK(adc && dac ? ESP_OK : ESP_ERR_NO_MEM);
    return &board;
}
