// 纯 C 消费示例。向协议核心注入本地消息，无密钥、无联网及硬件操作。
// 主机测试和 ESP-IDF 共用这一入口，演示如何把 ACK 与属性通知分开。
#include "cubee_device.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "cubee_low_latency.h"
#endif

// 示例不依赖发布版中可能被禁用的 assert。
#define CHECK(test) do { if (!(test)) abort(); } while (0)

typedef struct {
    cubee_device_t *device;
    unsigned step;
    int value;
} demo_t;

// 此处不伪造真实设备时间。产品需提供自己的 Unix 毫秒时钟。
static uint64_t clock_ms(void *ctx)
{
    (void)ctx;
    return 0;
}

// 模拟一个立即确认的 QoS 1 发件箱，仅供离线次序检查。
// 实际 MQTT 适配器在收到对应的 PUBLISHED 事件后才提交传输票据。
static bool enqueue(void *ctx, uint64_t session, const char *topic,
                    const char *json, size_t len, uint64_t ticket)
{
    demo_t *demo = ctx;
    CHECK(session && ticket && strlen(json) == len);
    CHECK(strcmp(topic, "cubee/example/cmd/ack") == 0);
    CHECK((demo->step == 0 && strstr(json, "\"ACCEPTED\"")) ||
          (demo->step == 2 && strstr(json, "\"DONE\"")));
    ++demo->step;
    CHECK(cubee_device_puback(demo->device, ticket) == CUBEE_OK);
    return true;
}

// 属性 type 与范围由产品声明，组件不内置亮度等物模型字段。
static cubee_result_t validate(void *ctx, const cubee_message_t *message)
{
    (void)ctx;
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(message->payload, "identifier");
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(message->payload, "value");
    return cJSON_IsString(name) && !strcmp(name->valuestring, "brightness") &&
           cJSON_IsNumber(v) && v->valuedouble >= 0 && v->valuedouble <= 100 &&
           v->valueint == v->valuedouble ? CUBEE_DONE : CUBEE_BAD_PAYLOAD;
}

// 在产品 worker 上应用设置。本例只写入内存中的演示状态。
static cubee_result_t execute(void *ctx, uint64_t handle, const cubee_message_t *message)
{
    demo_t *demo = ctx;
    CHECK(handle && demo->step == 1);
    demo->value = cJSON_GetObjectItemCaseSensitive(message->payload, "value")->valueint;
    ++demo->step;
    return CUBEE_DONE;
}

// 属性增量只能在 DONE 进入发件箱之后触发。
static void changed(void *ctx, const char *id)
{
    demo_t *demo = ctx;
    CHECK(!strcmp(id, "demo-1") && demo->step == 3 && demo->value == 42);
    ++demo->step;
}

// 通过同一条会话的两个 SUBACK 解锁 worker。
void app_main(void)
{
#ifdef ESP_PLATFORM
    // 仅验证配置写入。示例不启动无线驱动，也不要求真实设备凭据。
    esp_mqtt_client_config_t mqtt = {0};
    CHECK(cubee_low_latency_configure(&mqtt) == ESP_OK);
    CHECK(mqtt.network.disable_auto_reconnect && mqtt.session.keepalive == 60);
    CHECK(mqtt.outbox.limit == 16 * 1024);
#endif
    demo_t demo = {0};
    const cubee_config_t config = {
        .device_id = "example", .ctx = &demo, .enqueue = enqueue,
        .clock_ms = clock_ms, .after_done = changed
    };
    const cubee_route_t route = {
        .type = "writeProperty", .ctx = &demo, .validate = validate, .execute = execute
    };
    CHECK(cubee_device_create(&config, &demo.device) == CUBEE_OK);
    CHECK(cubee_device_register_command(demo.device, &route) == CUBEE_OK);
    CHECK(cubee_device_wifi(demo.device, CUBEE_WIFI_STARTED) == CUBEE_OK);
    CHECK(cubee_device_wifi(demo.device, CUBEE_WIFI_ASSOCIATED) == CUBEE_OK);
    CHECK(cubee_device_wifi(demo.device, CUBEE_WIFI_GOT_IP) == CUBEE_OK);
    uint64_t session = cubee_device_begin(demo.device);
    CHECK(cubee_device_connected(demo.device, session, 1, 2) == CUBEE_OK);
    CHECK(cubee_device_suback(demo.device, session, 1, 1) == CUBEE_AGAIN);
    CHECK(cubee_device_suback(demo.device, session, 2, 1) == CUBEE_OK);

    const char topic[] = "cubee/example/cmd";
    const char body[] = "{\"schemaVersion\":1,\"ts\":1,\"reqId\":\"demo-1\","
                        "\"type\":\"writeProperty\",\"payload\":{\"identifier\":\"brightness\",\"value\":42}}";
    const cubee_fragment_t frame = {
        topic, sizeof(topic)-1, body, sizeof(body)-1, 0, sizeof(body)-1
    };
    CHECK(cubee_device_receive(demo.device, session, &frame) == CUBEE_OK);
    CHECK(cubee_device_poll(demo.device) == CUBEE_OK);
    CHECK(demo.step == 4);
    CHECK(cubee_device_destroy(demo.device) == CUBEE_OK);
    puts("PASS C: ACCEPTED -> execute -> DONE -> delta");
}

#ifndef ESP_PLATFORM
int main(void)
{
    app_main();
    return 0;
}
#endif
