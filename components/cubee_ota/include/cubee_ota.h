// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include "cubee_version.h"

#ifdef __cplusplus
extern "C" {
#endif

// 由已有客户端分别发布到 cmd/ack、event、telemetry，均为 QoS 1 且不保留。
typedef enum { CUBEE_OTA_ACK, CUBEE_OTA_EVENT, CUBEE_OTA_VERSION } cubee_ota_kind_t;

typedef struct {
    const char *device_id, *product_key, *hardware_model, *chip_model;
    const char *public_key_pem; // 产品预置的 SPKI P-256 公钥，禁止从下行获取
    uint32_t slot_limit;       // 产品上限，仍会核对实际非活动分区
    void *ctx;
    // 每次客户端或连接变化均须换代。未完成订阅时返回 0，已校时前 utc_ms 返回 0。
    uint64_t (*session)(void *ctx);
    int64_t (*utc_ms)(void *ctx);
    // 校验会话仍有效后立即复制并入队，不能保留 json 指针。非零 ticket 须关联 PUBACK。
    bool (*publish)(void *ctx, uint64_t session, cubee_ota_kind_t kind, const char *json, uint32_t ticket);
    // 原子地与产品动作、配网、普通重启互斥。失败时不持有产品资源。
    bool (*acquire)(void *ctx);
    void (*release)(void *ctx);
    // 待确认镜像必须通过产品自检。不可依赖平台在线。
    bool (*self_test)(void *ctx);
} cubee_ota_config_t;

// 启动任务初始化一次，先于开放产品控制。配置中的指针和上下文须存活到重启。
// OTA 持有本次启动的版本快照，使用专用 ota_state 分区和一个常驻工作任务。
bool cubee_ota_init(const cubee_ota_config_t *config);
const cubee_version_t *cubee_ota_version(void);
bool cubee_ota_busy(void);
bool cubee_ota_version_report_ready(void);

// 专项 handoff 仅复制原文并零等待入队，true 不表示已接单。
// false 由调用方用收到的 reqId 快速回复 BUSY 或拒绝，不能转入普通执行队列。
bool cubee_ota_submit(const char *wire, size_t length);

// 仅投递当前客户端对应的非零票据。确认是传输层信号，不能代替安装结果。
void cubee_ota_puback(uint64_t session, uint32_t ticket);

#ifdef __cplusplus
}
#endif
