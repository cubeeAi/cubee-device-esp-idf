// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "cubee_session.h"

// 复用 product 的出厂身份、可信时钟和网络维护循环。
bool product_response(void *ctx, const cubee_message_t *message);
void product_init(cubee_session_t *session, const char *id, uint64_t (*clock_ms)(void *));
unsigned product_tick(void);
