// 各线程之间共享的状态。
#pragma once

#include <windows.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

// 单个显示器上的雪层。
struct Layer {
    HWND hwnd = nullptr;
    HMONITOR monitor = nullptr;
    RECT bounds{};      // 显示器范围，屏幕坐标
    int ground = 0;     // 地面相对显示器顶部的位置，即任务栏上沿
    float scale = 1.0f; // DPI 缩放
    std::atomic<bool> covered{false};  // 该显示器上有最大化或全屏的应用
};

using Scene = std::vector<std::shared_ptr<Layer>>;

struct SharedState {
    std::atomic<int> fillMinutes{5};
    std::atomic<int> sizePercent{100};
    std::atomic<unsigned> resetCount{0};
    std::atomic<int> shownPercent{0};  // 当前积雪进度，供托盘显示
    std::atomic<bool> locked{false};   // 系统已锁屏
    std::atomic<bool> quit{false};
    HANDLE wake = nullptr;             // 唤醒渲染线程

    void SetScene(Scene scene) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            scene_ = std::move(scene);
            ++generation_;
        }
        SetEvent(wake);
    }
    // 场景有变化时返回真并取出新场景。
    bool TakeScene(unsigned& seen, Scene& out) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (seen == generation_) return false;
        seen = generation_;
        out = scene_;
        return true;
    }

private:
    std::mutex mutex_;
    Scene scene_;
    unsigned generation_ = 0;
};
