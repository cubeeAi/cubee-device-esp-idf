// SPDX-License-Identifier: Apache-2.0
#include "cubee_camera.h"

// 返回板级常量表，查询不启动传感器。
const cubee_video_mode_t *cubee_camera_modes(const cubee_board_t *board, size_t *count)
{
    if (!count) return NULL;
    *count = 0;
    if (!(cubee_board_capabilities(board) & CUBEE_CAMERA)) return NULL;
    *count = board->camera->count;
    return board->camera->modes;
}

static bool same(cubee_video_mode_t a, cubee_video_mode_t b)
{
    return a.format == b.format && a.width == b.width && a.height == b.height;
}

cubee_media_err_t cubee_camera_start(cubee_camera_t *c, const cubee_board_t *board,
                                    cubee_video_mode_t mode)
{
    if (!c || !mode.width || !mode.height || (unsigned)mode.format > CUBEE_H264)
        return CUBEE_MEDIA_INVALID;
    if (c->driver) return CUBEE_MEDIA_BUSY;
    size_t count;
    const cubee_video_mode_t *modes = cubee_camera_modes(board, &count);
    for (size_t i = 0; i < count; ++i) {
        if (!same(mode, modes[i])) continue;
        if (!board->camera->start(board->camera->ctx, mode)) return CUBEE_MEDIA_IO;
        c->driver = board->camera;
        c->mode = mode;
        return CUBEE_MEDIA_OK;
    }
    return CUBEE_MEDIA_UNSUPPORTED;
}

// 仅驱动成功交接后才有归还义务。格式漂移和空帧也必须立即回收。
cubee_media_err_t cubee_camera_take(cubee_camera_t *c, cubee_video_frame_t *frame, uint64_t *ticket)
{
    if (!c || !c->driver || !ticket || !frame) return CUBEE_MEDIA_INVALID;
    if (c->borrowed || c->sequence == UINT64_MAX) return CUBEE_MEDIA_BUSY;
    *frame = (cubee_video_frame_t){0};
    cubee_media_err_t rc = c->driver->take(c->driver->ctx, frame);
    if (rc) return rc;
    if (!frame->data || !frame->size || !same(frame->mode, c->mode) ||
        (frame->mode.format == CUBEE_RGB565 &&
         frame->size != (uint64_t)c->mode.width * c->mode.height * 2)) {
        c->driver->give(c->driver->ctx);
        *frame = (cubee_video_frame_t){0};
        return CUBEE_MEDIA_IO;
    }
    c->borrowed = true;
    *ticket = ++c->sequence;
    return CUBEE_MEDIA_OK;
}

cubee_media_err_t cubee_camera_give(cubee_camera_t *c, uint64_t ticket)
{
    if (!c || !c->borrowed || c->sequence != ticket) return CUBEE_MEDIA_STALE;
    c->driver->give(c->driver->ctx);
    c->borrowed = false;
    return CUBEE_MEDIA_OK;
}

cubee_media_err_t cubee_camera_forward(cubee_camera_t *c, cubee_video_sink_fn sink, void *ctx)
{
    if (!sink) return CUBEE_MEDIA_INVALID;
    cubee_video_frame_t frame;
    uint64_t ticket;
    cubee_media_err_t rc = cubee_camera_take(c, &frame, &ticket);
    if (rc) return rc;
    rc = sink(ctx, &frame);
    cubee_media_err_t release = cubee_camera_give(c, ticket);
    return release ? release : rc;
}

cubee_media_err_t cubee_camera_stop(cubee_camera_t *c)
{
    if (!c) return CUBEE_MEDIA_INVALID;
    if (c->borrowed) return CUBEE_MEDIA_BUSY;
    if (c->driver && !c->driver->stop(c->driver->ctx)) return CUBEE_MEDIA_IO;
    c->driver = NULL;
    return CUBEE_MEDIA_OK;
}
