// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "cubee_audio.h"

// 每一轮独立 DSP 状态，避免上一轮的参考信号或残帧进入新会话。
cubee_dsp_t processing_callbacks(void);
bool processing_start(void);
void processing_stop(void);
