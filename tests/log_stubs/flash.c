#include "esp_partition.h"
#include <assert.h>
#include <string.h>

// 记录实际写入次数并允许在任意提交头之前模拟掉电。
static uint8_t memory[65536];
static const esp_partition_t partition = {sizeof(memory), 4096, false};
int test_flash_writes_left;
unsigned test_flash_erases;

void test_flash_reset(void)
{
    memset(memory, 0xff, sizeof(memory));
    test_flash_writes_left = -1;
    test_flash_erases = 0;
}

const esp_partition_t *esp_partition_find_first(int type, int subtype, const char *label)
{
    assert(type == ESP_PARTITION_TYPE_DATA && subtype == 0x40 && !strcmp(label, "diag_log"));
    return &partition;
}

int esp_partition_read(const esp_partition_t *p, size_t at, void *out, size_t size)
{
    assert(p == &partition && at <= p->size && size <= p->size - at);
    memcpy(out, memory + at, size);
    return ESP_OK;
}

// 严格模拟对齐和先擦后写，禁止在半写记录上直接重写。
int esp_partition_write(const esp_partition_t *p, size_t at, const void *data, size_t size)
{
    assert(p == &partition && at + size <= p->size && at % 16 == 0 && size % 16 == 0);
    if (!test_flash_writes_left) return -1;
    if (test_flash_writes_left > 0) --test_flash_writes_left;
    for (size_t i = 0; i < size; ++i) assert(memory[at + i] == 0xff);
    memcpy(memory + at, data, size);
    return ESP_OK;
}

int esp_partition_erase_range(const esp_partition_t *p, size_t at, size_t size)
{
    assert(p == &partition && at + size <= p->size && at % p->erase_size == 0 && size == p->erase_size);
    memset(memory + at, 0xff, size);
    ++test_flash_erases;
    return ESP_OK;
}
