#include "desktop.h"

#include <dwmapi.h>
#include <shellscalingapi.h>

#include <algorithm>
#include <cwchar>

namespace {

constexpr wchar_t kLayerClass[] = L"TaskbarSnowLayer";
constexpr DWORD kPollMilliseconds = 200;
constexpr ULONGLONG kRetryMilliseconds = 1000;

// 雪层在桌面窗口树中的位置：作为 parent 的子窗口，紧跟在 above 之后。
struct Slot {
    HWND parent = nullptr;
    HWND above = nullptr;  // 为空表示放在所有同级窗口的最上面
};

// 桌面窗口有两种结构。
//
// Windows 10 和 Windows 11 23H2 及更早版本：
//   WorkerW            含 SHELLDLL_DefView，即桌面图标
//   WorkerW            壁纸所在层，Wallpaper Engine 的窗口也放在这里
//   Progman
//
// Windows 11 24H2 起：
//   Progman
//     SHELLDLL_DefView 桌面图标
//     （Wallpaper Engine 的窗口）
//     WorkerW          壁纸，收到通知后才会出现，此前壁纸由图标层自己绘制
bool IsRaisedDesktop(HWND progman) {
    return (GetWindowLongPtrW(progman, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP) != 0;
}

bool HasWallpaperChild(HWND progman) { return FindWindowExW(progman, nullptr, L"WorkerW", nullptr) != nullptr; }

// 通知资源管理器把壁纸和图标拆成两层。已经拆分时不会有任何影响。
void SplitDesktop(HWND progman) {
    DWORD_PTR ignored = 0;
    SendMessageTimeoutW(progman, 0x052C, 0xD, 0, SMTO_ABORTIFHUNG, 1000, &ignored);
    SendMessageTimeoutW(progman, 0x052C, 0xD, 1, SMTO_ABORTIFHUNG, 1000, &ignored);
}

Slot FindSlot() {
    const HWND progman = FindWindowW(L"Progman", nullptr);
    if (!progman) return {};

    const auto locate = [&]() -> Slot {
        const HWND inner = FindWindowExW(progman, nullptr, L"SHELLDLL_DefView", nullptr);
        if (inner) {
            return IsRaisedDesktop(progman) ? Slot{progman, inner} : Slot{};
        }
        for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, L"WorkerW", nullptr)) != nullptr;) {
            if (FindWindowExW(w, nullptr, L"SHELLDLL_DefView", nullptr)) {
                return {FindWindowExW(nullptr, w, L"WorkerW", nullptr), nullptr};
            }
        }
        return {};
    };

    Slot slot = locate();
    if (!slot.parent || (slot.above && !HasWallpaperChild(progman))) {
        SplitDesktop(progman);
        slot = locate();
    }
    return slot;
}

struct MonitorInfo {
    HMONITOR handle;
    RECT bounds;
    int ground;
    float scale;
};

std::vector<MonitorInfo> ListMonitors() {
    std::vector<MonitorInfo> list;
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR m, HDC, LPRECT, LPARAM p) -> BOOL {
            MONITORINFO mi{sizeof(mi)};
            if (!GetMonitorInfoW(m, &mi)) return TRUE;
            UINT dpi = 96, dpiY = 96;
            GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &dpi, &dpiY);
            // 工作区下沿就是任务栏上沿。任务栏自动隐藏或不在底部时，则是屏幕下沿。
            reinterpret_cast<std::vector<MonitorInfo>*>(p)->push_back(
                {m, mi.rcMonitor, static_cast<int>(mi.rcWork.bottom - mi.rcMonitor.top), dpi / 96.0f});
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&list));
    return list;
}

bool IsShellClass(HWND w) {
    wchar_t name[64] = L"";
    GetClassNameW(w, name, 64);
    // 桌面、任务栏、开始菜单和任务视图不算应用窗口。
    for (const wchar_t* c : {L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd",
                             L"Windows.UI.Core.CoreWindow", L"XamlExplorerHostIslandWindow",
                             L"MultitaskingViewFrame", L"ForegroundStaging"}) {
        if (wcscmp(name, c) == 0) return true;
    }
    return false;
}

// 返回被该窗口以最大化或全屏方式占据的显示器，没有则返回空。
HMONITOR CoveredMonitor(HWND w) {
    if (!IsWindowVisible(w) || IsIconic(w)) return nullptr;

    const bool zoomed = IsZoomed(w);
    const HMONITOR monitor = MonitorFromWindow(w, MONITOR_DEFAULTTONULL);
    if (!monitor) return nullptr;
    if (!zoomed) {
        MONITORINFO mi{sizeof(mi)};
        RECT r;
        if (!GetMonitorInfoW(monitor, &mi) || !GetWindowRect(w, &r)) return nullptr;
        if (r.left > mi.rcMonitor.left || r.top > mi.rcMonitor.top || r.right < mi.rcMonitor.right ||
            r.bottom < mi.rcMonitor.bottom) {
            return nullptr;
        }
    }

    // 排除显卡驱动、录屏工具等铺满屏幕却点不到的透明叠加层。
    const LONG_PTR ex = GetWindowLongPtrW(w, GWL_EXSTYLE);
    if (ex & WS_EX_TRANSPARENT) return nullptr;
    if (!zoomed && (ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE))) return nullptr;
    BYTE alpha = 255;
    DWORD flags = 0;
    if ((ex & WS_EX_LAYERED) && GetLayeredWindowAttributes(w, nullptr, &alpha, &flags) && (flags & LWA_ALPHA) &&
        alpha == 0) {
        return nullptr;
    }

    // 其他虚拟桌面上的窗口和挂起的应用商店应用处于隐藏状态。
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return nullptr;
    return IsShellClass(w) ? nullptr : monitor;
}

std::vector<HMONITOR> ListCoveredMonitors() {
    std::vector<HMONITOR> covered;
    EnumWindows(
        [](HWND w, LPARAM p) -> BOOL {
            if (const HMONITOR m = CoveredMonitor(w)) reinterpret_cast<std::vector<HMONITOR>*>(p)->push_back(m);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&covered));
    return covered;
}

class Desktop {
public:
    Desktop(HINSTANCE instance, SharedState& state) : instance_(instance), state_(state) {}

    void Tick() {
        const auto monitors = ListMonitors();
        if (!Matches(monitors)) Attach(monitors);
        if (layers_.empty()) return;
        KeepOrder();

        const auto covered = ListCoveredMonitors();
        for (const auto& l : layers_) {
            const bool now = std::find(covered.begin(), covered.end(), l->monitor) != covered.end();
            if (l->covered.exchange(now) != now) SetEvent(state_.wake);
        }
    }

    void Detach() {
        if (layers_.empty()) return;
        state_.SetScene({});
        for (const auto& l : layers_) DestroyWindow(l->hwnd);
        layers_.clear();
    }

private:
    // 现有雪层是否仍然有效且与当前显示器布局一致。
    bool Matches(const std::vector<MonitorInfo>& monitors) const {
        if (layers_.empty() || layers_.size() != monitors.size()) return false;
        for (size_t i = 0; i < monitors.size(); ++i) {
            const Layer& l = *layers_[i];
            const MonitorInfo& m = monitors[i];
            // 资源管理器重启后，雪层会随父窗口一起被系统销毁。
            if (!IsWindow(l.hwnd) || GetAncestor(l.hwnd, GA_PARENT) != slot_.parent) return false;
            if (l.monitor != m.handle || !EqualRect(&l.bounds, &m.bounds) || l.ground != m.ground ||
                l.scale != m.scale) {
                return false;
            }
        }
        // 图标层被移走时需要重新定位。
        return !slot_.above || GetAncestor(slot_.above, GA_PARENT) == slot_.parent;
    }

    void Attach(const std::vector<MonitorInfo>& monitors) {
        const ULONGLONG now = GetTickCount64();
        if (now < nextAttach_) return;
        nextAttach_ = now + kRetryMilliseconds;

        Detach();
        slot_ = FindSlot();
        if (!slot_.parent) return;

        Scene scene;
        for (const MonitorInfo& m : monitors) {
            RECT r = m.bounds;
            MapWindowPoints(nullptr, slot_.parent, reinterpret_cast<POINT*>(&r), 2);
            // 鼠标可穿透、不接受焦点，也不出现在任务栏和 Alt+Tab 中。
            const HWND hwnd = CreateWindowExW(
                WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP | WS_EX_NOPARENTNOTIFY,
                kLayerClass, L"", WS_CHILD | WS_DISABLED, r.left, r.top, r.right - r.left, r.bottom - r.top,
                slot_.parent, nullptr, instance_, nullptr);
            if (!hwnd) {
                for (const auto& l : scene) DestroyWindow(l->hwnd);
                return;
            }
            SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);

            auto layer = std::make_shared<Layer>();
            layer->hwnd = hwnd;
            layer->monitor = m.handle;
            layer->bounds = m.bounds;
            layer->ground = m.ground;
            layer->scale = m.scale;
            scene.push_back(std::move(layer));
        }
        layers_ = scene;
        Reorder();
        for (const auto& l : layers_) ShowWindow(l->hwnd, SW_SHOWNA);
        state_.SetScene(std::move(scene));
    }

    void Reorder() {
        for (const auto& l : layers_) {
            SetWindowPos(l->hwnd, slot_.above ? slot_.above : HWND_TOP, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        lastReorder_ = GetTickCount64();
    }

    // Wallpaper Engine 可能在本程序之后启动或重建窗口，保证雪层始终在它上面。
    void KeepOrder() {
        // 更换壁纸等操作可能让资源管理器收回壁纸层，需要再次通知它拆分。
        if (slot_.above && !HasWallpaperChild(slot_.parent) && GetTickCount64() - lastSplit_ >= kRetryMilliseconds) {
            SplitDesktop(slot_.parent);
            lastSplit_ = GetTickCount64();
        }
        HWND w = slot_.above ? GetWindow(slot_.above, GW_HWNDNEXT) : GetTopWindow(slot_.parent);
        for (size_t i = 0; i < layers_.size(); ++i) {
            const bool ours = std::any_of(layers_.begin(), layers_.end(), [&](const auto& l) { return l->hwnd == w; });
            if (!ours) {
                if (GetTickCount64() - lastReorder_ >= kRetryMilliseconds) Reorder();
                return;
            }
            w = GetWindow(w, GW_HWNDNEXT);
        }
    }

    HINSTANCE instance_;
    SharedState& state_;
    Slot slot_;
    Scene layers_;
    ULONGLONG nextAttach_ = 0, lastReorder_ = 0, lastSplit_ = 0;
};

LRESULT CALLBACK LayerProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_NCHITTEST:
            return HTTRANSPARENT;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            ValidateRect(hwnd, nullptr);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

void RunDesktop(HINSTANCE instance, SharedState& state) {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = LayerProc;
    wc.hInstance = instance;
    wc.lpszClassName = kLayerClass;
    RegisterClassExW(&wc);

    // 雪层窗口挂在资源管理器的窗口之下，两边的输入队列相连。
    // 因此本线程只做轻量工作并及时处理消息，绘制全部放在渲染线程。
    Desktop desktop(instance, state);
    ULONGLONG next = 0;
    while (!state.quit) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);

        const ULONGLONG now = GetTickCount64();
        if (now >= next) {
            desktop.Tick();
            next = GetTickCount64() + kPollMilliseconds;
        }
        const ULONGLONG after = GetTickCount64();
        MsgWaitForMultipleObjectsEx(0, nullptr, next > after ? static_cast<DWORD>(next - after) : 0, QS_ALLINPUT,
                                    MWMO_INPUTAVAILABLE);
    }
    desktop.Detach();
}
