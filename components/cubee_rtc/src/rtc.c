// SPDX-License-Identifier: Apache-2.0
#include "cubee_rtc.h"
#include <string.h>

// 房间销毁失败不覆盖上下文，允许调用方继续清理。
cubee_media_err_t cubee_rtc_leave(cubee_rtc_t *r)
{
    if (!r) return CUBEE_MEDIA_INVALID;
    r->state = CUBEE_RTC_OFF;
    if (r->ctx && !r->driver->leave(r->ctx)) return CUBEE_MEDIA_IO;
    r->driver = NULL;
    r->ctx = NULL;
    return CUBEE_MEDIA_OK;
}

// 连接只接受短期凭证和 TLS 地址；此层不缓存 token。
cubee_media_err_t cubee_rtc_join(cubee_rtc_t *r, const cubee_rtc_driver_t *driver,
                                 const char *url, const char *token, const char *room)
{
    if (!r || !driver || !driver->join || !driver->leave || !driver->state ||
        !driver->send || !driver->receive || !driver->publish || !driver->subscribe ||
        !driver->flush || !driver->pending || !url || strncmp(url, "wss://", 6) ||
        !url[6] || url[6] == '/' || strpbrk(url, "@?# \t\r\n") || strlen(url) > 512 ||
        !token || !*token || strpbrk(token, " \t\r\n") ||
        strlen(token) > 4096 || !room || !*room || strlen(room) > 512) return CUBEE_MEDIA_INVALID;
    if (r->ctx) return CUBEE_MEDIA_BUSY;
    r->driver = driver;
    if (!driver->join(&r->ctx, url, token, room) || !r->ctx) {
        cubee_rtc_leave(r);
        return CUBEE_MEDIA_IO;
    }
    r->state = CUBEE_RTC_JOINING;
    return CUBEE_MEDIA_OK;
}

cubee_rtc_state_t cubee_rtc_poll(cubee_rtc_t *r)
{
    if (!r || !r->ctx || r->state == CUBEE_RTC_OFF) return CUBEE_RTC_OFF;
    return r->state = r->driver->state(r->ctx);
}

// 数据使用可靠通道，发送成功只表示后端接收，不等于对端业务已处理。
cubee_media_err_t cubee_rtc_send(cubee_rtc_t *r, const char *topic, const char *target,
                                 const void *data, size_t size)
{
    if (!r || !topic || !*topic || strlen(topic) > 64 || !target || !*target ||
        strlen(target) > 128 || !data || !size || size > 1024) return CUBEE_MEDIA_INVALID;
    if (r->state != CUBEE_RTC_ONLINE) return CUBEE_MEDIA_STALE;
    return r->driver->send(r->ctx, topic, target, data, size) ? CUBEE_MEDIA_OK : CUBEE_MEDIA_IO;
}

bool cubee_rtc_receive(cubee_rtc_t *r, cubee_rtc_packet_t *p)
{
    return r && p && r->state == CUBEE_RTC_ONLINE && r->driver->receive(r->ctx, p) &&
           p->size && p->size <= sizeof(p->bytes) && memchr(p->topic, 0, sizeof(p->topic)) &&
           memchr(p->sender, 0, sizeof(p->sender));
}

cubee_media_err_t cubee_rtc_publish(cubee_rtc_t *r, const cubee_pcm_t *pcm)
{
    if (!r || !pcm) return CUBEE_MEDIA_INVALID;
    if (r->state != CUBEE_RTC_ONLINE) return CUBEE_MEDIA_STALE;
    return r->driver->publish(r->ctx, pcm) ? CUBEE_MEDIA_OK : CUBEE_MEDIA_BUSY;
}

bool cubee_rtc_subscribe(cubee_rtc_t *r, cubee_pcm_t *pcm)
{
    return r && pcm && r->state == CUBEE_RTC_ONLINE && r->driver->subscribe(r->ctx, pcm);
}

bool cubee_rtc_flush(cubee_rtc_t *r)
{
    return r && r->state == CUBEE_RTC_ONLINE && r->driver->flush(r->ctx);
}

bool cubee_rtc_pending(cubee_rtc_t *r)
{
    return r && r->state == CUBEE_RTC_ONLINE && r->driver->pending(r->ctx);
}

cubee_media_err_t cubee_rtc_video(void *ctx, const cubee_video_frame_t *frame)
{
    cubee_rtc_t *r = ctx;
    if (!r || !frame || !frame->data || !frame->size) return CUBEE_MEDIA_INVALID;
    if (r->state != CUBEE_RTC_ONLINE) return CUBEE_MEDIA_STALE;
    if (!r->driver->video) return CUBEE_MEDIA_UNSUPPORTED;
    return r->driver->video(r->ctx, frame);
}
