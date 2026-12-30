// SPDX-License-Identifier: Apache-2.0
#include "cubee_media_session.h"

bool cubee_media_current(const cubee_media_session_t *m, uint64_t id, uint64_t now)
{
    if (!m || !id) return false;
    for (size_t i = 0; i < 3; i++) {
        const cubee_lease_t *s = &m->slots[i];
        if (s->id == id) return !s->closing && now < s->deadline;
    }
    return false;
}

// 先撤销回调资格，再清理硬件。失败后可显式重试，不会误释放后来申请的租约。
cubee_media_err_t cubee_media_release(cubee_media_session_t *m, uint64_t id)
{
    if (!m || !id) return CUBEE_MEDIA_INVALID;
    for (size_t i = 0; i < 3; i++) {
        cubee_lease_t *s = &m->slots[i];
        if (s->id != id) continue;
        s->closing = true;
        if (!s->cleanup(s->ctx)) return CUBEE_MEDIA_IO;
        *s = (cubee_lease_t){0};
        return CUBEE_MEDIA_OK;
    }
    return CUBEE_MEDIA_STALE;
}

// 每轮最多处理三个超时业务，某个设备故障不阻止其他独立设备退出。
cubee_media_err_t cubee_media_poll(cubee_media_session_t *m, uint64_t now)
{
    if (!m) return CUBEE_MEDIA_INVALID;
    cubee_media_err_t rc = CUBEE_MEDIA_OK;
    for (size_t i = 0; i < 3; i++) {
        cubee_lease_t *s = &m->slots[i];
        if (s->id && !s->closing && now >= s->deadline && cubee_media_release(m, s->id))
            rc = CUBEE_MEDIA_IO;
    }
    return rc;
}

// 组合申请要么全部成功，要么不占任何资源。单调毫秒与平台时间无关。
cubee_media_err_t cubee_media_acquire(cubee_media_session_t *m, unsigned mask,
    uint64_t now, uint32_t ttl, cubee_release_fn cleanup, void *ctx, uint64_t *id)
{
    if (!m || !cleanup || !id || !ttl || ttl > UINT64_MAX - now ||
        !mask || (mask & ~(CUBEE_MIC | CUBEE_SPEAKER | CUBEE_CAMERA))) return CUBEE_MEDIA_INVALID;
    cubee_media_err_t rc = cubee_media_poll(m, now);
    if (rc) return rc;
    cubee_lease_t *free_slot = NULL;
    for (size_t i = 0; i < 3; i++) {
        if (mask & m->slots[i].mask) return CUBEE_MEDIA_BUSY;
        if (!m->slots[i].id) free_slot = &m->slots[i];
    }
    if (!free_slot || m->next == UINT64_MAX) return CUBEE_MEDIA_BUSY;
    *id = ++m->next;
    *free_slot = (cubee_lease_t){*id, now + ttl, mask, ctx, cleanup, false};
    return CUBEE_MEDIA_OK;
}
