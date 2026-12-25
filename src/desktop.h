// 桌面图层线程：把雪层窗口放到壁纸之上、桌面图标之下，并跟踪显示器和窗口状态。
#pragma once

#include "state.h"

void RunDesktop(HINSTANCE instance, SharedState& state);
