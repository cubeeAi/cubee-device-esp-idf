// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

// 只记录本次启动中已完成过订阅的会话。由调用方持有网络锁，锁内不分配内存、不发包。
typedef enum {
    CUBEE_NET_LOSS_NONE, CUBEE_NET_LOSS_WIFI, CUBEE_NET_LOSS_STOP, CUBEE_NET_LOSS_IP, CUBEE_NET_LOSS_MQTT
} cubee_net_loss_t;

// 首个失效信号决定起点。后续错误只补充本轮尚缺的证据，不把重试失败当成新的掉线。
typedef struct {
    cubee_net_loss_t cause;
    int wifi_reason;
    int mqtt_error;
    int socket_errno;
    int tls_error;
    int connack;
    uint64_t offline_ms;
    uint32_t sequence;
    uint64_t timestamp; // 第一次发送时冻结 UTC，补发不重新计时。
} cubee_net_report_t;

typedef struct {
    bool armed;
    uint64_t started_ms;
    uint64_t error_ms;
    cubee_net_report_t current;
    uint32_t sequence;
    // 最多暂存两次已恢复的事件。发送方只在 MQTT outbox 接管后移除队首。
    cubee_net_report_t pending[2];
    unsigned count;
    uint64_t retry_ms;
} cubee_net_diag_t;

// TCP 错误可能先于 DISCONNECTED 到达。没有实际掉线的错误本身不启动计时。
static inline void cubee_net_diag_error(cubee_net_diag_t *d, uint64_t now, int type, int sock, int tls, int connack)
{
    if (!d->armed || !type) return;
    if (d->current.cause != CUBEE_NET_LOSS_NONE && d->current.mqtt_error) return;
    d->current.mqtt_error = type;
    d->current.socket_errno = sock;
    d->current.tls_error = tls;
    d->current.connack = connack;
    d->error_ms = now;
}

// 使用单调时钟，避免 SNTP 校时导致负时长。只关联紧邻断开前的 MQTT 错误。
static inline void cubee_net_diag_lost(cubee_net_diag_t *d, uint64_t now, cubee_net_loss_t cause, int reason)
{
    if (!d->armed) return;
    if (d->current.cause == CUBEE_NET_LOSS_NONE) {
        if (now - d->error_ms > 2000) memset(&d->current, 0, sizeof(d->current));
        d->started_ms = now;
        d->current.cause = cause;
    }
    if (cause == CUBEE_NET_LOSS_WIFI && !d->current.wifi_reason) d->current.wifi_reason = reason;
}

// 首次上线仅启用记录。重复 SUBACK 不生成事件，队列满时返回 false 供锁外告警。
static inline bool cubee_net_diag_ready(cubee_net_diag_t *d, uint64_t now)
{
    bool stored = true;
    if (d->current.cause != CUBEE_NET_LOSS_NONE) {
        d->current.offline_ms = now >= d->started_ms ? now - d->started_ms : 0;
        d->current.sequence = ++d->sequence;
        if (d->count < 2) d->pending[d->count++] = d->current;
        else stored = false;
    }
    memset(&d->current, 0, sizeof(d->current));
    d->armed = true;
    return stored;
}

// 仅主循环取走副本。入队失败至少等待两秒再试，避免内存紧张时持续分配报文。
static inline bool cubee_net_diag_peek(cubee_net_diag_t *d, uint64_t now, uint64_t utc_ms, cubee_net_report_t *out)
{
    if (!utc_ms || !d->count || now < d->retry_ms || d->current.cause != CUBEE_NET_LOSS_NONE) return false;
    if (!d->pending[0].timestamp) d->pending[0].timestamp = utc_ms;
    *out = d->pending[0];
    d->retry_ms = now + 2000;
    return true;
}

// 只能确认刚刚成功入队的记录，保留发送期间到达的新故障。
static inline void cubee_net_diag_sent(cubee_net_diag_t *d, uint32_t sequence)
{
    if (d->count && d->pending[0].sequence == sequence) {
        if (--d->count) d->pending[0] = d->pending[1];
        d->retry_ms = 0;
    }
}

// 所有文本取自固定枚举，数值只来自 SDK。重试沿用启动随机数和序号，不包含地址或凭据。
static inline bool cubee_net_diag_json(const cubee_net_report_t *r, uint64_t nonce,
                                 char *buffer, size_t capacity)
{
    if (!r->timestamp) return false;
    const char *cause;
    switch (r->cause) {
    case CUBEE_NET_LOSS_WIFI: cause = "WIFI_DISCONNECTED"; break;
    case CUBEE_NET_LOSS_STOP: cause = "WIFI_STOPPED"; break;
    case CUBEE_NET_LOSS_IP: cause = "IP_LOST"; break;
    case CUBEE_NET_LOSS_MQTT: cause = "MQTT_DISCONNECTED"; break;
    default: return false;
    }
    const int size = snprintf(buffer, capacity,
        "{\"eventId\":\"networkRecovered\",\"eventType\":\"info\","
        "\"messageId\":\"net-%016llx-%lu\",\"timestamp\":%llu,\"params\":{"
        "\"reason\":\"%s\",\"offlineMs\":%llu,\"wifiReason\":%d,\"mqttErrorType\":%d,"
        "\"socketErrno\":%d,\"tlsError\":%d,\"connackCode\":%d}}",
        (unsigned long long)nonce, (unsigned long)r->sequence, (unsigned long long)r->timestamp,
        cause, (unsigned long long)r->offline_ms, r->wifi_reason, r->mqtt_error,
        r->socket_errno, r->tls_error, r->connack);
    return size > 0 && (size_t)size < capacity;
}
