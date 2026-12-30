// SPDX-License-Identifier: MIT
#pragma once
#include "driver/i2c_master.h"

// 板级供电和扩展口初始化只执行一次。总线由调用方持有到全部外设关闭。
i2c_master_bus_handle_t cubee_cores3_bus_init(void);
