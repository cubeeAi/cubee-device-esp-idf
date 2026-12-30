// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "cubee_board.h"
#ifdef __cplusplus
extern "C" {
#endif

// 仅用于 CoreS3 示例。I²C、电源、触摸与编解码器对象在启动时创建一次。
const cubee_board_t *cubee_cores3_init(void);
bool cubee_cores3_pressed(void);
#ifdef __cplusplus
}
#endif
