// SPDX-License-Identifier: Apache-2.0
#include <assert.h>
#include "cubee_device.h"
#include "cubee_low_latency.h"
#include "cubee_net_diag.h"
#include "cubee_ota.h"
#include "cubee_provisioning.h"

// 队满时让产品立即使用自己的 ACK 发送器，不经过普通命令的 ACCEPTED/DONE 队列。
typedef struct {
    void *ctx;
    bool (*reject_busy)(void *ctx, const char *req_id);
} example_ota_route_t;

static bool on_switch(void *context, const cubee_message_t *m)
{
    const example_ota_route_t *route = context;
    if (cubee_ota_submit(m->wire, m->size)) return true;
    return route->reject_busy(route->ctx, m->req_id);
}

// 先初始化 OTA 并确认启动自检结果，再在会话开始前注册。route 存活至核心销毁。
cubee_status_t example_register_ota(cubee_device_t *device, example_ota_route_t *route)
{
    if (!route || !route->reject_busy || !cubee_ota_version()) return CUBEE_INVALID;
    const cubee_route_t command = {.type = "ota.switch", .ctx = route, .handoff = on_switch};
    return cubee_device_register_command(device, &command);
}

// 配网与升级窗口须由产品串行切换，保存回调沿用产品的凭据格式。
esp_err_t example_start_portal(const cubee_provisioning_config_t *config)
{
    if (cubee_ota_busy()) return ESP_ERR_INVALID_STATE;
    return cubee_provisioning_start(config);
}

// 通过无副作用的参数检查，保证真机组件和低延迟配置都参与最终链接。
void app_main(void)
{
    esp_mqtt_client_config_t cfg = {0};
    assert(cubee_low_latency_configure(&cfg) == ESP_OK);
    assert(cfg.session.keepalive == 60 && cfg.outbox.limit == 16384 && cfg.network.disable_auto_reconnect);
    cubee_net_diag_t diagnostics = {0};
    assert(cubee_net_diag_ready(&diagnostics, 0));
    assert(!cubee_ota_init(NULL));
    assert(example_register_ota(NULL, NULL) == CUBEE_INVALID);
    assert(example_start_portal(NULL) == ESP_ERR_INVALID_ARG);
}
