// SPDX-License-Identifier: Apache-2.0
#include "cubee_identity.h"
#include "nvs.h"
#include "nvs_flash.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const char *device, *host, *secret;
static uint32_t port;
static unsigned opens, closes;
static int error;
enum { INIT = 1, OPEN, WRONG_TYPE, EMBEDDED, MISSING_PORT };

// 只允许访问工厂命名空间。错误注入覆盖打开前、读取中、凭据已读取之后的清理。
esp_err_t nvs_flash_init_partition(const char *p)
{
    assert(!strcmp(p, "factory_nvs"));
    return error == INIT ? ESP_FAIL : ESP_OK;
}
esp_err_t nvs_open_from_partition(const char *p, const char *ns, int mode, nvs_handle_t *h)
{
    assert(!strcmp(p, "factory_nvs") && !strcmp(ns, "factory_cfg") && mode == NVS_READONLY);
    if (error == OPEN) return ESP_FAIL;
    ++opens;
    *h = 1;
    return ESP_OK;
}
void nvs_close(nvs_handle_t h) { assert(h == 1); ++closes; }
esp_err_t nvs_get_u32(nvs_handle_t h, const char *k, uint32_t *out)
{
    assert(h == 1 && !strcmp(k, "mqtt_port"));
    if (error == WRONG_TYPE) return ESP_FAIL;
    if (error == MISSING_PORT) return ESP_ERR_NVS_NOT_FOUND;
    *out = port;
    return ESP_OK;
}
esp_err_t nvs_get_str(nvs_handle_t h, const char *k, char *dst, size_t *capacity)
{
    assert(h == 1);
    const char *v = NULL;
    if (!strcmp(k, "mqtt_device_id")) v = device;
    else if (!strcmp(k, "mqtt_host")) v = host;
    else if (!strcmp(k, "product_key")) v = "fixture";
    else if (!strcmp(k, "mqtt_secret")) v = secret;
    else assert(!strcmp(k, "ntp_host"));
    if (!v) return ESP_ERR_NVS_NOT_FOUND;
    size_t size = strlen(v) + 1;
    if (*capacity < size) return ESP_FAIL;
    memcpy(dst, v, size);
    if (error == EMBEDDED && v == device) dst[1] = 0;
    *capacity = size;
    return ESP_OK;
}

// 校验读取失败后输出的每个字节。禁止沿用上次读取的密钥或部分新数据。
static void rejected(const char *product)
{
    cubee_identity_t id, empty = {0};
    memset(&id, 0xaa, sizeof(id));
    assert(cubee_identity_load(product, &id) != ESP_OK && !memcmp(&id, &empty, sizeof(id)));
    assert(opens == closes);
}

int main(void)
{
    cubee_identity_t id;
    device = "device-1"; host = "broker.invalid"; secret = "fixture"; port = 8883;
    assert(cubee_identity_load("fixture", &id) == ESP_OK);
    assert(!strcmp(id.device_id, device) && id.mqtt_port == 8883 && !id.ntp_host[0]);
    cubee_identity_clear(&id);
    assert(!id.secret[0] && !id.device_id[0]);
    rejected("other");
    rejected(NULL);
    for (error = INIT; error <= EMBEDDED; ++error) rejected("fixture");
    host = NULL;
    error = MISSING_PORT;
    assert(cubee_identity_load("fixture", &id) == ESP_OK && !id.mqtt_host[0] && !id.mqtt_port);
    error = 0;
    port = 65536; rejected("fixture");
    port = 1883; rejected("fixture");
    port = 0; rejected("fixture");
    port = 8883;
    host = "name@host"; rejected("fixture");
    host = "broker.invalid";
    device = "a/+"; rejected("fixture");
    device = "a#"; rejected("fixture");
    device = NULL; rejected("fixture");
    char large[130];
    memset(large, 'x', sizeof(large) - 1);
    large[129] = 0; device = large; rejected("fixture");
    large[128] = 0;
    assert(cubee_identity_load("fixture", &id) == ESP_OK);
    secret = ""; rejected("fixture");
    secret = "REPLACE_WITH_DEVICE_SECRET"; rejected("fixture");
    puts("PASS: read-only identity, product check, invalid NVS, endpoint and secret cleanup");
}
