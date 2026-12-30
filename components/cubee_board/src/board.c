// SPDX-License-Identifier: Apache-2.0
#include "cubee_board.h"

// 查询能力不触发总线操作。单向设备可以只提供 read 或 write。
unsigned cubee_board_capabilities(const cubee_board_t *board)
{
    if (!board) return 0;
    unsigned mask = 0;
    const cubee_audio_driver_t *a = board->audio;
    if (a && a->start && a->stop) {
        if (a->read) mask |= CUBEE_MIC;
        if (a->write) mask |= CUBEE_SPEAKER;
    }
    const cubee_camera_driver_t *c = board->camera;
    if (c && c->modes && c->count && c->start && c->take && c->give && c->stop)
        mask |= CUBEE_CAMERA;
    return mask;
}
