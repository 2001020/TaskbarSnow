// 渲染线程：推进模拟并把每个显示器的雪画到各自的窗口上。
#pragma once

#include "state.h"

void RunRenderer(SharedState& state);
