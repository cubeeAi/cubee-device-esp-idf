#include <stddef.h>
#include <stdint.h>
uint32_t esp_random();
void esp_fill_random(void *dst, size_t size);
