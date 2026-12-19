#pragma once
#include <stdint.h>

// 主机使用同一反射 CRC32 多项式，目标端调用 IDF ROM 接口。
static inline uint32_t esp_crc32_le(uint32_t crc, const uint8_t *bytes, uint32_t length)
{
    crc = ~crc;
    while (length--) {
        crc ^= *bytes++;
        for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ (crc & 1 ? 0xedb88320u : 0);
    }
    return ~crc;
}
