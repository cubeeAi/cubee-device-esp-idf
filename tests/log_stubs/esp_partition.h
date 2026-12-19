#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define ESP_PARTITION_TYPE_DATA 1
#define ESP_OK 0
// 主机只模拟日志分区，所有偏移量相对该分区起点。
typedef struct { uint32_t size, erase_size; bool readonly; } esp_partition_t;
const esp_partition_t *esp_partition_find_first(int type, int subtype, const char *label);
int esp_partition_read(const esp_partition_t *p, size_t at, void *out, size_t size);
int esp_partition_write(const esp_partition_t *p, size_t at, const void *data, size_t size);
int esp_partition_erase_range(const esp_partition_t *p, size_t at, size_t size);

void test_flash_reset(void);
extern int test_flash_writes_left;
extern unsigned test_flash_erases;
