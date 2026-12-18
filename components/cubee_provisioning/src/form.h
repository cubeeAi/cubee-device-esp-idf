// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdbool.h>
#include <stddef.h>

// 额外一个字节仅用于 C 终止符，Wi-Fi 驱动字段允许恰好填满。
typedef struct { char ssid[33]; char pass[65]; } cubee_credentials_t;
bool cubee_parse_credentials(const char *body, size_t len, cubee_credentials_t *result);
