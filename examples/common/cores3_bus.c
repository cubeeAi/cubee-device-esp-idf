// SPDX-License-Identifier: MIT
#include "cores3_bus.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// 写入 AXP2101 电源和 AW9523 扩展口，释放功放复位。配置只适用于本板。
static void power(i2c_master_bus_handle_t bus, uint8_t address, const uint8_t (*regs)[2], size_t count)
{
    i2c_master_dev_handle_t dev;
    i2c_device_config_t cfg = {.device_address = address, .scl_speed_hz = 100000};
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &cfg, &dev));
    for (size_t i = 0; i < count; ++i)
        ESP_ERROR_CHECK(i2c_master_transmit(dev, regs[i], 2, 100));
    ESP_ERROR_CHECK(i2c_master_bus_rm_device(dev));
}

i2c_master_bus_handle_t cubee_cores3_bus_init(void)
{
    i2c_master_bus_handle_t bus;
    i2c_master_bus_config_t cfg = {.i2c_port = 1, .sda_io_num = 12, .scl_io_num = 11,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7, .flags.enable_internal_pullup = true};
    ESP_ERROR_CHECK(i2c_new_master_bus(&cfg, &bus));
    const uint8_t pmic[][2] = {{0x99,25},{0x97,28},{0x69,0x35},{0x30,63},{0x90,0xbf},{0x94,28},{0x95,28}};
    const uint8_t io[][2] = {{2,7},{3,0x8f},{4,0x18},{5,12},{0x11,16},{0x12,255},{0x13,255}};
    power(bus, 0x34, pmic, sizeof(pmic)/2);
    power(bus, 0x58, io, sizeof(io)/2);
    vTaskDelay(pdMS_TO_TICKS(50));
    return bus;
}
