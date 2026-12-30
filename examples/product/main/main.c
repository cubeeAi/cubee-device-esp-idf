// SPDX-License-Identifier: Apache-2.0
// 新产品启动入口。仅连接出厂配置指定的服务，STA 凭据由产品预先配置。
// 不擦除分区、不启动配网或 OTA，不替产品声明硬件能力。
#include "cubee_identity.h"
#include "cubee_session.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#ifdef CUBEE_PRODUCT_HOOKS
#include "product_hooks.h"
#endif
#include <stdatomic.h>
#include <sys/time.h>
#ifdef CONFIG_CUBEE_DEVICE_LOW_LATENCY
#include "cubee_low_latency.h"
#endif

// 会话借用出厂身份和通知目标，均存活到本次启动结束。
static cubee_identity_t identity;
static cubee_session_t *session;
static TaskHandle_t worker;
static atomic_bool synced, stopped, start_time;
static const char *TAG = "product";

// 收包路径只通知，业务在主任务执行。未从指定时间源同步前不放行 TLS。
static void wake(void *ctx)
{
    (void)ctx;
    xTaskNotifyGive(worker);
}

static void synchronized_time(struct timeval *tv)
{
    (void)tv;
    synced = true;
    wake(NULL);
}

static uint64_t clock_ms(void *ctx)
{
    (void)ctx;
    struct timeval tv;
    if (!synced || gettimeofday(&tv, NULL) || tv.tv_sec <= 0) return 0;
    return (uint64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

// Wi-Fi 驱动重建后也要在启动前重新应用常供电配置。不会写入或替换 STA 凭据。
static esp_err_t start_wifi(void)
{
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&cfg);
    if (!err) err = esp_wifi_set_mode(WIFI_MODE_STA);
#ifdef CONFIG_CUBEE_DEVICE_LOW_LATENCY
    if (!err) err = cubee_low_latency_apply_sta();
#endif
    return err ? err : esp_wifi_start();
}

// Wi-Fi 事件只更新核心并唤醒主任务，重启操作等待真实 STOP 事件后再继续。
static void network_event(void *ctx, esp_event_base_t base, int32_t id, void *data)
{
    (void)ctx;
    (void)data;
    cubee_wifi_event_t event;
    if (base == WIFI_EVENT) {
        switch (id) {
        case WIFI_EVENT_STA_START: event = CUBEE_WIFI_STARTED; break;
        case WIFI_EVENT_STA_CONNECTED: event = CUBEE_WIFI_ASSOCIATED; break;
        case WIFI_EVENT_STA_DISCONNECTED: event = CUBEE_WIFI_DOWN; break;
        case WIFI_EVENT_STA_STOP: event = CUBEE_WIFI_STOPPED; break;
        default: return;
        }
    } else if (id == IP_EVENT_STA_GOT_IP) event = CUBEE_WIFI_GOT_IP;
    else if (id == IP_EVENT_STA_LOST_IP) event = CUBEE_WIFI_LOST_IP;
    else return;
    if (cubee_device_wifi(cubee_session_device(session), event) != CUBEE_OK) return;
    if (event == CUBEE_WIFI_STOPPED) stopped = true;
    if (event == CUBEE_WIFI_GOT_IP) start_time = true;
    if (event == CUBEE_WIFI_DOWN || event == CUBEE_WIFI_LOST_IP) start_time = false;
    wake(NULL);
}

// 网络恢复动作只由主任务执行。产品增加配网或升级时也应在这里检查互斥窗口。
static void service_network(void)
{
    static cubee_action_t pending;
    if (pending != CUBEE_IDLE) {
        if (!atomic_exchange(&stopped, false)) return;
        if (pending == CUBEE_REBUILD_WIFI) {
            ESP_ERROR_CHECK(esp_wifi_deinit());
            ESP_ERROR_CHECK(start_wifi());
        } else ESP_ERROR_CHECK(esp_wifi_start());
        pending = CUBEE_IDLE;
    }
    // 有地址后再解析出厂授时域名，不在系统事件任务或 MQTT 回调等待网络。
    if (atomic_exchange(&start_time, false)) ESP_ERROR_CHECK(esp_netif_sntp_start());
    cubee_action_t action;
    cubee_status_t rc = cubee_session_service(session, false, &action);
    if (rc != CUBEE_OK && rc != CUBEE_AGAIN) ESP_LOGW(TAG, "MQTT service status %d", rc);
    if (action == CUBEE_CONNECT_WIFI && esp_wifi_connect() != ESP_OK)
        cubee_device_wifi(cubee_session_device(session), CUBEE_WIFI_DOWN);
    if (action == CUBEE_RESTART_WIFI || action == CUBEE_REBUILD_WIFI) {
        stopped = false;
        ESP_ERROR_CHECK(esp_wifi_stop());
        pending = action;
    }
}

// 未配置产品标识或出厂身份校验失败时保持离线。产品可在此进入自己的本地功能。
void app_main(void)
{
    worker = xTaskGetCurrentTaskHandle();
    if (cubee_identity_load(CONFIG_CUBEE_PRODUCT_KEY, &identity) != ESP_OK ||
        !identity.mqtt_host[0] || !identity.mqtt_port || !identity.ntp_host[0]) {
        cubee_identity_clear(&identity);
        ESP_LOGE(TAG, "Factory identity or endpoint missing, MQTT disabled");
        return;
    }
    // 默认 NVS 可能已有配网和业务数据。初始化错误保留现场，不自动擦除或重启。
    if (nvs_flash_init() != ESP_OK) {
        cubee_identity_clear(&identity);
        ESP_LOGE(TAG, "Runtime storage unavailable, MQTT disabled");
        return;
    }
    const cubee_session_config_t cfg = {
        .device_id = identity.device_id, .secret = identity.secret,
        .host = identity.mqtt_host, .port = identity.mqtt_port,
        .clock_ms = clock_ms, .wake = wake,
#ifdef CUBEE_PRODUCT_HOOKS
        .on_response = product_response,
#endif
    };
    if (cubee_session_create(&cfg, &session) != CUBEE_OK) {
        cubee_identity_clear(&identity);
        ESP_LOGE(TAG, "Session configuration rejected");
        return;
    }
#ifdef CUBEE_PRODUCT_HOOKS
    product_init(session, identity.device_id, clock_ms);
#endif
    cubee_device_t *device = cubee_session_device(session);
    // 在这里调用 cubee_device_register_command 注册产品路由，参见 SDK 的 examples/command。
    // 未注册的命令由协议核心明确拒绝，不能假报硬件执行成功。
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    if (!esp_netif_create_default_wifi_sta()) ESP_ERROR_CHECK(ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, network_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, network_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_LOST_IP, network_event, NULL));
    esp_sntp_config_t time = ESP_NETIF_SNTP_DEFAULT_CONFIG(identity.ntp_host);
    time.start = false;
    time.wait_for_sync = false;
    time.sync_cb = synchronized_time;
    ESP_ERROR_CHECK(esp_netif_sntp_init(&time));
    ESP_ERROR_CHECK(start_wifi());

    // 有命令时立即处理，空闲才等待网络维护周期。每轮有界，给其他任务让出时间。
    for (;;) {
        service_network();
        int remaining = CUBEE_PENDING + 2 * CUBEE_RECORDS;
        while (remaining && cubee_device_poll(device) == CUBEE_OK) --remaining;
#ifdef CUBEE_PRODUCT_HOOKS
        // 选配示例自行安排采集节拍，基础工程保持原来的网络维护周期。
        unsigned wait_ms = product_tick();
#else
        unsigned wait_ms = 200;
#endif
        if (remaining) ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait_ms));
        else taskYIELD();
    }
}
