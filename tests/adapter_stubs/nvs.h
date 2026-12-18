#pragma once
#include "esp_err.h"
#include <stdint.h>
#include <stddef.h>
// 只声明允许的只读入口。误用写入或擦除 API 会使主机测试编译失败。
#define NVS_READONLY 1
typedef int nvs_handle_t;
esp_err_t nvs_open_from_partition(const char *, const char *, int, nvs_handle_t *);
esp_err_t nvs_get_str(nvs_handle_t, const char *, char *, size_t *);
esp_err_t nvs_get_u32(nvs_handle_t, const char *, uint32_t *);
void nvs_close(nvs_handle_t);
