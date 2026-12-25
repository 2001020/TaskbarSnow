// 程序入口：单实例、托盘图标、右键菜单和设置窗口。
#include <windows.h>

#include <commctrl.h>
#include <shellapi.h>
#include <windowsx.h>
#include <wtsapi32.h>

#include <algorithm>
#include <cwchar>
#include <thread>

#include "desktop.h"
#include "renderer.h"
#include "resource.h"
#include "state.h"

namespace {

constexpr wchar_t kAppName[] = L"TaskbarSnow";
constexpr wchar_t kControllerClass[] = L"TaskbarSnowController";
constexpr wchar_t kRegistryKey[] = L"Software\\TaskbarSnow";
constexpr UINT WM_TRAY = WM_APP + 1;
constexpr UINT WM_ALREADY_RUNNING = WM_APP + 2;
constexpr UINT_PTR kTrayTimer = 1;

constexpr int kMinMinutes = 1, kMaxMinutes = 1440, kDefaultMinutes = 5;
constexpr int kMinSize = 50, kMaxSize = 400, kDefaultSize = 100;

SharedState g_state;
HINSTANCE g_instance;
HWND g_controller;
HWND g_settings;
UINT g_taskbarCreated;
bool g_trayAdded;
int g_trayPercent = -1;

int LoadSetting(const wchar_t* name, int fallback, int lo, int hi) {
    DWORD value = 0, size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegistryKey, name, RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS)
        return fallback;
    return static_cast<int>(std::clamp<DWORD>(value, lo, hi));
}

void SaveSetting(const wchar_t* name, int value) {
    const DWORD v = value;
    RegSetKeyValueW(HKEY_CURRENT_USER, kRegistryKey, name, REG_DWORD, &v, sizeof(v));
}

NOTIFYICONDATAW TrayData() {
    NOTIFYICONDATAW n{};
    n.cbSize = sizeof(n);
    n.hWnd = g_controller;
    n.uID = 1;
    return n;
}

// 添加托盘图标或更新提示文字。
void UpdateTray() {
    const int percent = g_state.shownPercent;
    if (g_trayAdded && percent == g_trayPercent) return;

    NOTIFYICONDATAW n = TrayData();
    n.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    n.uCallbackMessage = WM_TRAY;
    static HICON icon = [] {
        HICON h = nullptr;
        LoadIconMetric(g_instance, MAKEINTRESOURCEW(IDI_APP), LIM_SMALL, &h);
        return h;
    }();
    n.hIcon = icon;
    swprintf(n.szTip, ARRAYSIZE(n.szTip), L"%ls\n积雪 %d%%", kAppName, percent);

    if (!g_trayAdded) {
        // 开机时资源管理器可能尚未就绪，失败后由定时器重试。
        if (!Shell_NotifyIconW(NIM_ADD, &n)) return;
        n.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &n);
        g_trayAdded = true;
    } else {
        Shell_NotifyIconW(NIM_MODIFY, &n);
    }
    g_trayPercent = percent;
}

void ShowBalloon(const wchar_t* text) {
    NOTIFYICONDATAW n = TrayData();
    n.uFlags = NIF_INFO;
    n.dwInfoFlags = NIIF_NONE;
    wcscpy(n.szInfoTitle, kAppName);
    wcsncpy(n.szInfo, text, ARRAYSIZE(n.szInfo) - 1);
    Shell_NotifyIconW(NIM_MODIFY, &n);
}

void ShowSizeLabel(HWND dialog) {
    wchar_t text[32];
    swprintf(text, ARRAYSIZE(text), L"%d%%", g_state.sizePercent.load());
    SetDlgItemTextW(dialog, IDC_FLAKE_SIZE_LABEL, text);
}

INT_PTR CALLBACK SettingsProc(HWND dialog, UINT msg, WPARAM wp, LPARAM lp) {
    static int originalSize;
    switch (msg) {
        case WM_INITDIALOG: {
            g_settings = dialog;
            originalSize = g_state.sizePercent;
            SendMessageW(dialog, WM_SETICON, ICON_SMALL,
                         reinterpret_cast<LPARAM>(LoadIconW(g_instance, MAKEINTRESOURCEW(IDI_APP))));
            SendDlgItemMessageW(dialog, IDC_MINUTES_SPIN, UDM_SETRANGE32, kMinMinutes, kMaxMinutes);
            SendDlgItemMessageW(dialog, IDC_MINUTES_SPIN, UDM_SETPOS32, 0, g_state.fillMinutes);
            SendDlgItemMessageW(dialog, IDC_MINUTES, EM_SETLIMITTEXT, 4, 0);
            SendDlgItemMessageW(dialog, IDC_FLAKE_SIZE, TBM_SETRANGE, FALSE, MAKELPARAM(kMinSize, kMaxSize));
            SendDlgItemMessageW(dialog, IDC_FLAKE_SIZE, TBM_SETTICFREQ, 50, 0);
            SendDlgItemMessageW(dialog, IDC_FLAKE_SIZE, TBM_SETLINESIZE, 0, 10);
            SendDlgItemMessageW(dialog, IDC_FLAKE_SIZE, TBM_SETPAGESIZE, 0, 50);
            SendDlgItemMessageW(dialog, IDC_FLAKE_SIZE, TBM_SETPOS, TRUE, originalSize);
            ShowSizeLabel(dialog);
            return TRUE;
        }
        case WM_HSCROLL:
            // 拖动时立即生效，便于边看边调。
            if (reinterpret_cast<HWND>(lp) == GetDlgItem(dialog, IDC_FLAKE_SIZE)) {
                g_state.sizePercent = static_cast<int>(SendDlgItemMessageW(dialog, IDC_FLAKE_SIZE, TBM_GETPOS, 0, 0));
                ShowSizeLabel(dialog);
            }
            return TRUE;
        case WM_COMMAND:
            if (LOWORD(wp) == IDOK) {
                BOOL valid = FALSE;
                const int minutes = static_cast<int>(GetDlgItemInt(dialog, IDC_MINUTES, &valid, FALSE));
                if (!valid || minutes < kMinMinutes || minutes > kMaxMinutes) {
                    EDITBALLOONTIP tip{sizeof(tip), L"数值无效", L"请输入 1 到 1440 之间的整数。", TTI_NONE};
                    SetFocus(GetDlgItem(dialog, IDC_MINUTES));
                    SendDlgItemMessageW(dialog, IDC_MINUTES, EM_SHOWBALLOONTIP, 0, reinterpret_cast<LPARAM>(&tip));
                    return TRUE;
                }
                g_state.fillMinutes = minutes;
                SaveSetting(L"FillMinutes", minutes);
                SaveSetting(L"SizePercent", g_state.sizePercent);
                EndDialog(dialog, IDOK);
            } else if (LOWORD(wp) == IDCANCEL) {
                g_state.sizePercent = originalSize;
                EndDialog(dialog, IDCANCEL);
            }
            return TRUE;
        case WM_DESTROY:
            g_settings = nullptr;
            return TRUE;
    }
    return FALSE;
}

void OpenSettings() {
    if (g_settings) {
        SetForegroundWindow(g_settings);
        return;
    }
    DialogBoxParamW(g_instance, MAKEINTRESOURCEW(IDD_SETTINGS), nullptr, SettingsProc, 0);
}

void ShowMenu(int x, int y) {
    const HMENU menu = CreatePopupMenu();
    wchar_t status[64];
    swprintf(status, ARRAYSIZE(status), L"当前积雪：%d%%", g_state.shownPercent.load());
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, status);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_RESET, L"重置积雪厚度");
    AppendMenuW(menu, MF_STRING, ID_SETTINGS, L"设置");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_EXIT, L"退出");

    // 先取得前台，点击菜单外部时菜单才会自动关闭。
    SetForegroundWindow(g_controller);
    TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | (GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : TPM_LEFTALIGN), x, y,
                     g_controller, nullptr);
    PostMessageW(g_controller, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

LRESULT CALLBACK ControllerProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == g_taskbarCreated && msg != 0) {
        // 资源管理器重启后托盘图标会丢失，需要重新添加。
        g_trayAdded = false;
        UpdateTray();
        return 0;
    }
    switch (msg) {
        case WM_TIMER:
            UpdateTray();
            return 0;
        case WM_TRAY:
            if (LOWORD(lp) == WM_CONTEXTMENU) ShowMenu(GET_X_LPARAM(wp), GET_Y_LPARAM(wp));
            return 0;
        case WM_ALREADY_RUNNING:
            ShowBalloon(L"已经在下雪了。右键点击托盘图标可以重置积雪或打开设置。");
            return 0;
        case WM_WTSSESSION_CHANGE:
            if (wp == WTS_SESSION_LOCK) g_state.locked = true;
            if (wp == WTS_SESSION_UNLOCK) g_state.locked = false;
            SetEvent(g_state.wake);
            return 0;
        case WM_COMMAND:
            switch (LOWORD(wp)) {
                case ID_RESET:
                    ++g_state.resetCount;
                    SetEvent(g_state.wake);
                    break;
                case ID_SETTINGS:
                    OpenSettings();
                    break;
                case ID_EXIT:
                    DestroyWindow(hwnd);
                    break;
            }
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int) {
    const HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\TaskbarSnow.SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (const HWND running = FindWindowW(kControllerClass, nullptr)) PostMessageW(running, WM_ALREADY_RUNNING, 0, 0);
        return 0;
    }

    g_instance = instance;
    g_state.wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_state.fillMinutes = LoadSetting(L"FillMinutes", kDefaultMinutes, kMinMinutes, kMaxMinutes);
    g_state.sizePercent = LoadSetting(L"SizePercent", kDefaultSize, kMinSize, kMaxSize);

    const INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES | ICC_BAR_CLASSES | ICC_UPDOWN_CLASS};
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = ControllerProc;
    wc.hInstance = instance;
    wc.lpszClassName = kControllerClass;
    RegisterClassExW(&wc);
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    // 不可见的普通顶层窗口，这样才能收到资源管理器重启的广播。
    g_controller = CreateWindowExW(WS_EX_TOOLWINDOW, kControllerClass, kAppName, WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                                   instance, nullptr);
    if (!g_controller) return 1;
    // 以管理员身份运行时也能收到该广播。
    ChangeWindowMessageFilterEx(g_controller, g_taskbarCreated, MSGFLT_ALLOW, nullptr);
    WTSRegisterSessionNotification(g_controller, NOTIFY_FOR_THIS_SESSION);
    UpdateTray();
    SetTimer(g_controller, kTrayTimer, 1000, nullptr);

    std::thread renderer([] { RunRenderer(g_state); });
    std::thread desktop([instance] { RunDesktop(instance, g_state); });

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    NOTIFYICONDATAW n = TrayData();
    Shell_NotifyIconW(NIM_DELETE, &n);
    g_state.quit = true;
    SetEvent(g_state.wake);
    renderer.join();
    desktop.join();
    CloseHandle(mutex);
    return 0;
}
