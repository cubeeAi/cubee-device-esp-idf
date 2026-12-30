// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "cubee_board.h"
#ifdef __cplusplus
extern "C" {
#endif

// 三种物理资源最多容纳三个不重叠的业务。所有接口由同一任务串行调用。
// 清理回调须幂等且不可重入。关闭失败保留占用，禁止下一业务接管运行中的硬件。
typedef bool (*cubee_release_fn)(void *ctx);
typedef struct {
    uint64_t id, deadline;
    unsigned mask;
    void *ctx;
    cubee_release_fn cleanup;
    bool closing;
} cubee_lease_t;
typedef struct {
    uint64_t next;
    cubee_lease_t slots[3];
} cubee_media_session_t;

// 管理器首次使用清零。申请成功后再启动业务，启动失败也须调用 release 回滚。
cubee_media_err_t cubee_media_acquire(cubee_media_session_t *m, unsigned mask,
    uint64_t now_ms, uint32_t ttl_ms, cubee_release_fn cleanup, void *ctx, uint64_t *id);
// 异步通知携带原 id，处理前检查仍属当前租约；禁止仅按资源位释放。
bool cubee_media_current(const cubee_media_session_t *m, uint64_t id, uint64_t now_ms);
cubee_media_err_t cubee_media_release(cubee_media_session_t *m, uint64_t id);
cubee_media_err_t cubee_media_poll(cubee_media_session_t *m, uint64_t now_ms);

#ifdef __cplusplus
}
#endif
