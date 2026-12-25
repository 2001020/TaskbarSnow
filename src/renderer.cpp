#include "renderer.h"

#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwmapi.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <memory>

#include "snow_sim.h"

using Microsoft::WRL::ComPtr;

namespace {

constexpr float kDriftHeight = 50.0f;       // 积雪上限，96 DPI 下的像素
constexpr double kMinFrameSeconds = 0.0125; // 高刷新率屏幕上隔帧绘制，约 60 到 75 帧
constexpr float kFadeSeconds = 0.3f;
constexpr int kSpriteSizes[] = {4, 8, 16, 32, 64};

struct Failure {
    HRESULT hr;
};
void Check(HRESULT hr) {
    if (FAILED(hr)) throw Failure{hr};
}

double Now() {
    static const double period = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return 1.0 / static_cast<double>(f.QuadPart);
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) * period;
}

D2D1_COLOR_F Color(unsigned rgb, float a = 1.0f) { return D2D1::ColorF(rgb, a); }

// D3D11、Direct2D 和 DirectComposition 设备。
struct Graphics {
    ComPtr<ID3D11Device> d3d;
    ComPtr<IDXGIFactory2> factory;
    ComPtr<ID2D1Factory1> d2dFactory;
    ComPtr<ID2D1DeviceContext> dc;
    ComPtr<IDCompositionDevice> dcomp;
    // 近景和远景两种圆形粒子，各有多级尺寸。贴图与绘制大小接近，移动时才不会闪烁。
    std::vector<ComPtr<ID2D1Bitmap1>> hard, soft;

    Graphics() {
        const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, nullptr, 0,
                                     D3D11_SDK_VERSION, &d3d, nullptr, nullptr))) {
            Check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, nullptr, 0,
                                    D3D11_SDK_VERSION, &d3d, nullptr, nullptr));
        }
        ComPtr<IDXGIDevice> dxgi;
        Check(d3d.As(&dxgi));
        ComPtr<IDXGIAdapter> adapter;
        Check(dxgi->GetAdapter(&adapter));
        Check(adapter->GetParent(IID_PPV_ARGS(&factory)));

        Check(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), nullptr,
                                reinterpret_cast<void**>(d2dFactory.GetAddressOf())));
        ComPtr<ID2D1Device> d2dDevice;
        Check(d2dFactory->CreateDevice(dxgi.Get(), &d2dDevice));
        Check(d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc));
        dc->SetUnitMode(D2D1_UNIT_MODE_PIXELS);

        Check(DCompositionCreateDevice(dxgi.Get(), IID_PPV_ARGS(&dcomp)));

        for (const int size : kSpriteSizes) {
            hard.push_back(MakeSprite(size, 0.55f));
            soft.push_back(MakeSprite(size, 0.0f));
        }
    }

    // 选取不小于绘制直径的最小一级贴图。
    ID2D1Bitmap1* Sprite(const snow::Flake& f, float diameter) const {
        const auto& levels = f.softness > 0.5f ? soft : hard;
        size_t i = 0;
        while (i + 1 < levels.size() && static_cast<float>(kSpriteSizes[i]) < diameter) ++i;
        return levels[i].Get();
    }

    // 白色圆点，core 以内为实心，向外柔和淡出。外缘略带蓝灰，浅色壁纸上也能看清。
    ComPtr<ID2D1Bitmap1> MakeSprite(int size, float core) {
        constexpr int kSub = 8;  // 每个像素取 8 x 8 个采样点求平均
        std::vector<uint32_t> px(static_cast<size_t>(size) * size);
        const float half = size / 2.0f;
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                float sum[4] = {};
                for (int i = 0; i < kSub * kSub; ++i) {
                    const float sx = x + (i % kSub + 0.5f) / kSub - half, sy = y + (i / kSub + 0.5f) / kSub - half;
                    const float k = std::clamp((std::hypot(sx, sy) / half - core) / (1.0f - core), 0.0f, 1.0f);
                    const float a = (1.0f - k) * (1.0f - k) * (1.0f + 2.0f * k);
                    const float tint = k * 0.30f;
                    sum[0] += a * (1.0f - 0.14f * tint);  // 蓝
                    sum[1] += a * (1.0f - 0.32f * tint);  // 绿
                    sum[2] += a * (1.0f - 0.45f * tint);  // 红
                    sum[3] += a;
                }
                uint32_t value = 0;
                for (int c = 0; c < 4; ++c) {
                    value |= static_cast<uint32_t>(sum[c] / (kSub * kSub) * 255.0f + 0.5f) << (c * 8);
                }
                px[static_cast<size_t>(y) * size + x] = value;
            }
        }
        ComPtr<ID2D1Bitmap1> bitmap;
        Check(dc->CreateBitmap(D2D1::SizeU(size, size), px.data(), size * 4,
                               D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, PixelFormat()), &bitmap));
        return bitmap;
    }

    static D2D1_PIXEL_FORMAT PixelFormat() {
        return D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
    }
};

// 一个显示器的绘制目标及其模拟状态。
class Target {
public:
    Target(Graphics& g, std::shared_ptr<Layer> layer, bool fromTop) : g_(g), layer_(std::move(layer)) {
        width_ = layer_->bounds.right - layer_->bounds.left;
        height_ = layer_->bounds.bottom - layer_->bounds.top;

        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = width_;
        desc.Height = height_;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        Check(g_.factory->CreateSwapChainForComposition(g_.d3d.Get(), &desc, nullptr, &swapChain_));

        ComPtr<IDXGISurface> surface;
        Check(swapChain_->GetBuffer(0, IID_PPV_ARGS(&surface)));
        Check(g_.dc->CreateBitmapFromDxgiSurface(
            surface.Get(),
            D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                    Graphics::PixelFormat()),
            &backBuffer_));

        Check(g_.dcomp->CreateTargetForHwnd(layer_->hwnd, TRUE, &target_));
        Check(g_.dcomp->CreateVisual(&visual_));
        Check(visual_->SetContent(swapChain_.Get()));
        Check(target_->SetRoot(visual_.Get()));
        Check(g_.dcomp->Commit());

        const uint32_t seed = static_cast<uint32_t>(GetTickCount64()) ^ static_cast<uint32_t>(layer_->bounds.left * 31);
        const float maxHeight = std::min(kDriftHeight * layer_->scale, layer_->ground * 0.15f);
        drift_.Init(width_, maxHeight, layer_->scale, seed);
        field_.Init(width_, layer_->ground, layer_->scale, fromTop, seed + 1);

        driftHeight_ = static_cast<int>(std::ceil(maxHeight + 3.0f * layer_->scale));
        Check(g_.dc->CreateBitmap(D2D1::SizeU(width_, driftHeight_), nullptr, 0,
                                  D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, Graphics::PixelFormat()),
                                  &driftBitmap_));
    }

    // 返回是否提交了新的一帧。
    bool Frame(float dt, double progress, float size, bool locked) {
        const bool hide = locked || layer_->covered.load(std::memory_order_relaxed);
        visible_ = std::clamp(visible_ + (hide ? -dt : dt) / kFadeSeconds, 0.0f, 1.0f);
        if (hide && visible_ <= 0.0f) {
            if (blank_) return false;  // 已经隐藏，不再占用显卡
            blank_ = true;
        } else {
            blank_ = false;
        }

        field_.Step(dt, drift_, progress, size);
        if (!blank_) UpdateDrift(progress);

        ID2D1DeviceContext* dc = g_.dc.Get();
        dc->SetTarget(backBuffer_.Get());
        dc->BeginDraw();
        dc->Clear(Color(0, 0.0f));
        if (!blank_) {
            for (const snow::Flake& f : field_.Flakes()) {
                // 柔边粒子的可见部分小于贴图，绘制时放大一些。
                const float r = f.radius * size * (1.25f + 0.35f * f.softness);
                if (f.y < -r) continue;
                const float a = f.alpha * visible_ * snow::FlakeField::LandedAlpha(f);
                dc->DrawBitmap(g_.Sprite(f, r * 2.0f), D2D1::RectF(f.x - r, f.y - r, f.x + r, f.y + r), a,
                               D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }
            const float bottom = static_cast<float>(layer_->ground);
            dc->DrawBitmap(driftBitmap_.Get(),
                           D2D1::RectF(0, bottom - driftHeight_, static_cast<float>(width_), bottom), visible_,
                           D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        }
        Check(dc->EndDraw());
        dc->SetTarget(nullptr);
        Check(swapChain_->Present(0, 0));
        return true;
    }

private:
    // 雪堆变化很慢，画到缓存位图里，高度变化超过十分之一像素才重画。
    void UpdateDrift(double progress) {
        if (std::fabs(progress - drawnProgress_) * drift_.MaxHeight() < 0.1 && !(progress >= 1.0 && drawnProgress_ < 1.0))
            return;
        drawnProgress_ = progress;

        ID2D1DeviceContext* dc = g_.dc.Get();
        dc->SetTarget(driftBitmap_.Get());
        dc->BeginDraw();
        dc->Clear(Color(0, 0.0f));
        if (progress > 0.0) {
            const float s = layer_->scale;
            const float bottom = static_cast<float>(driftHeight_);
            const float top = bottom - drift_.MaxHeight();

            ComPtr<ID2D1GradientStopCollection> stops;
            const D2D1_GRADIENT_STOP body[] = {{0.0f, Color(0xFFFFFF)}, {0.55f, Color(0xF4F8FD)}, {1.0f, Color(0xDCE8F5)}};
            Check(dc->CreateGradientStopCollection(body, 3, &stops));
            ComPtr<ID2D1LinearGradientBrush> bodyBrush;
            Check(dc->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, top), D2D1::Point2F(0, bottom)), stops.Get(),
                &bodyBrush));
            ComPtr<ID2D1SolidColorBrush> brush;
            Check(dc->CreateSolidColorBrush(Color(0xC4D7EC, 0.38f), &brush));

            // 轮廓向外扩出一圈很淡的蓝灰色，浅色壁纸上也能分辨边缘。
            const auto back = Outline([&](float x) { return drift_.HeightAt(x, progress); });
            const auto front = Outline([&](float x) { return drift_.FrontHeightAt(x, progress); });
            brush->SetColor(Color(0x8FA9C8, 0.30f * static_cast<float>(std::min(1.0, progress * 12.0))));
            dc->DrawGeometry(back.Get(), brush.Get(), 1.4f * s);
            dc->FillGeometry(back.Get(), bodyBrush.Get());
            brush->SetColor(Color(0xC4D7EC, 0.38f));
            dc->FillGeometry(front.Get(), brush.Get());
        }
        Check(dc->EndDraw());
        dc->SetTarget(nullptr);
    }

    template <class HeightFn>
    ComPtr<ID2D1PathGeometry> Outline(HeightFn height) {
        ComPtr<ID2D1PathGeometry> path;
        Check(g_.d2dFactory->CreatePathGeometry(static_cast<ID2D1PathGeometry**>(path.GetAddressOf())));
        ComPtr<ID2D1GeometrySink> sink;
        Check(path->Open(&sink));
        const float bottom = static_cast<float>(driftHeight_);
        const float step = std::max(1.0f, 2.0f * layer_->scale);
        const float margin = 8.0f * layer_->scale;
        // 左右和底边都伸出位图之外，描边只留下上沿。
        sink->BeginFigure(D2D1::Point2F(-margin, bottom + margin), D2D1_FIGURE_BEGIN_FILLED);
        for (float x = -margin; x <= width_ + margin; x += step) {
            sink->AddLine(D2D1::Point2F(x, bottom - height(x)));
        }
        sink->AddLine(D2D1::Point2F(width_ + margin * 2, bottom + margin));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        Check(sink->Close());
        return path;
    }

    Graphics& g_;
    std::shared_ptr<Layer> layer_;
    ComPtr<IDXGISwapChain1> swapChain_;
    ComPtr<ID2D1Bitmap1> backBuffer_, driftBitmap_;
    ComPtr<IDCompositionTarget> target_;
    ComPtr<IDCompositionVisual> visual_;
    snow::DriftProfile drift_;
    snow::FlakeField field_;
    int width_ = 0, height_ = 0, driftHeight_ = 0;
    double drawnProgress_ = -1.0;
    float visible_ = 1.0f;
    bool blank_ = false;
};

// 等待下一次屏幕合成。DwmFlush 失效时退回普通休眠，避免空转。
void WaitForNextComposition() {
    const double start = Now();
    const HRESULT hr = DwmFlush();
    if (FAILED(hr) || Now() - start < 0.0005) Sleep(5);
}

}  // namespace

void RunRenderer(SharedState& state) {
    // 低于普通优先级，系统繁忙时优先让其他程序运行。
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);

    std::unique_ptr<Graphics> graphics;
    std::vector<std::unique_ptr<Target>> targets;
    Scene scene;
    snow::Accumulation accumulation;
    unsigned seenGeneration = 0, seenReset = state.resetCount;
    bool rebuild = false, firstScene = true;
    double last = Now();

    while (!state.quit) {
        const double now = Now();
        // 单步限制在一秒以内，睡眠唤醒后不会突然积满。
        const double dt = std::clamp(now - last, 0.0, 1.0);
        last = now;

        const unsigned resets = state.resetCount;
        if (resets != seenReset) {
            seenReset = resets;
            accumulation.Reset();
        }
        accumulation.Step(dt, state.fillMinutes * 60.0);
        state.shownPercent = static_cast<int>(accumulation.Progress() * 100.0);

        if (state.TakeScene(seenGeneration, scene)) rebuild = true;

        bool drew = false;
        try {
            if (rebuild) {
                targets.clear();
                if (!scene.empty()) {
                    if (!graphics) graphics = std::make_unique<Graphics>();
                    for (const auto& layer : scene) {
                        targets.push_back(std::make_unique<Target>(*graphics, layer, firstScene));
                    }
                    firstScene = false;
                }
                rebuild = false;
            }
            const float size = state.sizePercent / 100.0f;
            for (auto& t : targets) {
                drew |= t->Frame(static_cast<float>(std::min(dt, 0.1)), accumulation.Shown(), size, state.locked);
            }
        } catch (const Failure&) {
            // 显卡驱动重置或窗口刚被销毁，稍后重建所有资源。
            targets.clear();
            graphics.reset();
            rebuild = true;
            drew = false;
        }

        if (drew) {
            do {
                WaitForNextComposition();
            } while (Now() - now < kMinFrameSeconds);
        } else {
            WaitForSingleObject(state.wake, rebuild ? 1000 : 200);
        }
    }
}
