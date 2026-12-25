// 测试用的动态壁纸：以 Wallpaper Engine 的方式把 D3D11 窗口放进桌面层并持续绘制纯绿色。
// 用法：fake_wallpaper.exe flip|blt
#include <windows.h>

#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <cwchar>

using Microsoft::WRL::ComPtr;

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR args, int) {
    const bool flip = wcsstr(args, L"flip") != nullptr;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    const HWND progman = FindWindowW(L"Progman", nullptr);
    const HWND view = FindWindowExW(progman, nullptr, L"SHELLDLL_DefView", nullptr);
    HWND parent = view ? progman : nullptr;
    for (HWND w = nullptr; !parent && (w = FindWindowExW(nullptr, w, L"WorkerW", nullptr)) != nullptr;) {
        if (FindWindowExW(w, nullptr, L"SHELLDLL_DefView", nullptr)) parent = FindWindowExW(nullptr, w, L"WorkerW", nullptr);
    }
    if (!parent) return 1;

    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = instance;
    wc.lpszClassName = L"FakeWallpaper";
    RegisterClassW(&wc);
    const int w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN);
    // 新的桌面结构要求壁纸窗口是分层窗口，旧结构下则是普通子窗口。
    const HWND hwnd = CreateWindowExW(view ? WS_EX_LAYERED : 0, wc.lpszClassName, L"SmokeWallpaper", WS_CHILD, 0, 0, w, h,
                                      parent, nullptr, instance, nullptr);
    if (!hwnd) return 2;
    if (view) SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
    SetWindowPos(hwnd, view ? view : HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);

    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device,
                                 nullptr, &context)) &&
        FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device,
                                 nullptr, &context))) {
        return 3;
    }
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> factory;
    device.As(&dxgi);
    dxgi->GetAdapter(&adapter);
    adapter->GetParent(IID_PPV_ARGS(&factory));
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = flip ? DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL : DXGI_SWAP_EFFECT_DISCARD;
    ComPtr<IDXGISwapChain1> swapChain;
    if (FAILED(factory->CreateSwapChainForHwnd(device.Get(), hwnd, &desc, nullptr, nullptr, &swapChain))) return 4;

    for (MSG msg;;) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        ComPtr<ID3D11Texture2D> buffer;
        ComPtr<ID3D11RenderTargetView> rtv;
        swapChain->GetBuffer(0, IID_PPV_ARGS(&buffer));
        device->CreateRenderTargetView(buffer.Get(), nullptr, &rtv);
        const float green[] = {0.08f, 0.33f, 0.16f, 1.0f};
        context->ClearRenderTargetView(rtv.Get(), green);
        if (FAILED(swapChain->Present(1, 0))) return 5;
        Sleep(10);
    }
}
