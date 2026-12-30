// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "cubee_board.h"
#ifdef __cplusplus
extern "C" {
#endif

// 单任务、零初始化。每次只允许借出一个驱动缓冲，序号跨启停保留。
typedef struct {
    const cubee_camera_driver_t *driver;
    cubee_video_mode_t mode;
    uint64_t sequence;
    bool borrowed;
} cubee_camera_t;
const cubee_video_mode_t *cubee_camera_modes(const cubee_board_t *board, size_t *count);
cubee_media_err_t cubee_camera_start(cubee_camera_t *c, const cubee_board_t *board,
                                    cubee_video_mode_t mode);
// 帧数据在归还前有效，使用原票据归还。持有期间 stop 返回 BUSY。
cubee_media_err_t cubee_camera_take(cubee_camera_t *c, cubee_video_frame_t *frame, uint64_t *ticket);
cubee_media_err_t cubee_camera_give(cubee_camera_t *c, uint64_t ticket);
cubee_media_err_t cubee_camera_stop(cubee_camera_t *c);
// 同步投递给 RTC 或本地消费者；消费者返回后无论成功失败都会归还缓冲。
typedef cubee_media_err_t (*cubee_video_sink_fn)(void *ctx, const cubee_video_frame_t *frame);
cubee_media_err_t cubee_camera_forward(cubee_camera_t *c, cubee_video_sink_fn sink, void *ctx);

#ifdef __cplusplus
}
#endif
