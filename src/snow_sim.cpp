#include "snow_sim.h"

#include <algorithm>
#include <cmath>

namespace snow {
namespace {

constexpr double kMeltSeconds = 0.8;
constexpr float kLandedSeconds = 0.7f;
constexpr float kPi = 3.14159265f;

float Smooth(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

float Mix(float a, float b, float t) { return a + (b - a) * t; }

// 一维平滑噪声，返回 0 到 1。
class Noise {
public:
    explicit Noise(std::mt19937& rng) {
        std::uniform_real_distribution<float> d(0.0f, 1.0f);
        for (float& v : values_) v = d(rng);
    }
    float operator()(float x) const {
        const float cell = std::floor(x);
        const int i = static_cast<int>(cell);
        return Mix(values_[i & 255], values_[(i + 1) & 255], Smooth(x - cell));
    }

private:
    float values_[256];
};

}  // namespace

void Accumulation::Step(double dt, double fillSeconds) {
    if (dt <= 0) return;
    progress_ = fillSeconds > 0 ? std::min(1.0, progress_ + dt / fillSeconds) : 1.0;
    meltTime_ = std::max(0.0, meltTime_ - dt);
}

void Accumulation::Reset() {
    melting_ = Shown();
    meltTime_ = kMeltSeconds;
    progress_ = 0.0;
}

double Accumulation::Shown() const {
    if (meltTime_ <= 0) return progress_;
    const double k = meltTime_ / kMeltSeconds;
    return std::max(progress_, melting_ * k * k * (3.0 - 2.0 * k));
}

void DriftProfile::Init(int width, float maxHeight, float scale, uint32_t seed) {
    std::mt19937 rng(seed);
    const Noise wide(rng), mid(rng), fine(rng), patch(rng), front(rng);

    maxHeight_ = maxHeight;
    spacing_ = std::max(1.0f, 3.0f * scale);
    samples_.resize(static_cast<size_t>(std::ceil(width / spacing_)) + 2);

    float peak = 0.0f;
    for (size_t i = 0; i < samples_.size(); ++i) {
        const float u = i * spacing_ / scale;  // 换算成 96 DPI 下的长度
        Sample& s = samples_[i];
        s.full = 0.55f + 0.28f * wide(u / 310.0f) + 0.13f * mid(u / 105.0f) + 0.04f * fine(u / 26.0f);
        s.early = Smooth(1.5f * patch(u / 17.0f) - 0.25f) * (0.5f + 0.5f * mid(u / 60.0f + 40.0f));
        s.front = 0.34f + 0.34f * front(u / 190.0f) + 0.08f * front(u / 62.0f + 90.0f);
        peak = std::max(peak, s.full);
    }
    // 让最高点正好等于上限。
    for (Sample& s : samples_) s.full /= peak;
}

DriftProfile::Sample DriftProfile::At(float x) const {
    if (samples_.size() < 2) return {0, 0, 0};
    const float pos = std::clamp(x / spacing_, 0.0f, static_cast<float>(samples_.size() - 1));
    const size_t i = std::min(static_cast<size_t>(pos), samples_.size() - 2);
    const float t = pos - i;
    const Sample &a = samples_[i], &b = samples_[i + 1];
    return {Mix(a.full, b.full, t), Mix(a.early, b.early, t), Mix(a.front, b.front, t)};
}

float DriftProfile::HeightAt(float x, double progress) const {
    const float p = static_cast<float>(std::clamp(progress, 0.0, 1.0));
    const Sample s = At(x);
    // 开始时零星斑驳，积到三成左右连成一片。early 不大于 1，因此高度单调增加。
    return maxHeight_ * p * s.full * Mix(s.early, 1.0f, Smooth(p / 0.3f));
}

float DriftProfile::FrontHeightAt(float x, double progress) const {
    return HeightAt(x, progress) * At(x).front;
}

float FlakeField::Rand(float lo, float hi) {
    return std::uniform_real_distribution<float>(lo, hi)(rng_);
}

void FlakeField::Init(int width, int ground, float scale, bool fromTop, uint32_t seed) {
    rng_.seed(seed);
    width_ = static_cast<float>(width);
    ground_ = static_cast<float>(ground);
    scale_ = scale;
    time_ = 0;

    const float area = (width_ / scale) * (ground_ / scale);
    flakes_.assign(static_cast<size_t>(std::clamp(area / 6000.0f, 40.0f, 1200.0f)), Flake{});
    for (Flake& f : flakes_) {
        Spawn(f);
        f.y = fromTop ? Rand(-ground_, 0.0f) : Rand(0.0f, ground_ * 0.9f);
    }
}

void FlakeField::Spawn(Flake& f) {
    f = Flake{};
    const float depth = Rand(0.0f, 1.0f);  // 0 为远景，1 为近景
    f.radius = Mix(0.8f, 2.1f, depth * depth) * Rand(0.9f, 1.1f);
    f.alpha = Mix(0.5f, 0.95f, depth) * Rand(0.85f, 1.0f);
    f.softness = 1.0f - depth;
    f.radius *= scale_;
    f.speed = Mix(32.0f, 88.0f, depth) * Rand(0.85f, 1.15f) * scale_;
    f.swayAmp = Rand(6.0f, 22.0f) * scale_;
    f.swayFreq = Rand(0.3f, 0.9f);
    f.phase = Rand(0.0f, 2.0f * kPi);
    const float margin = 40.0f * scale_;
    f.x = Rand(-margin, width_ + margin);
    f.y = -f.radius * 2.0f;
}

void FlakeField::Step(float dt, const DriftProfile& drift, double progress, float size) {
    time_ += dt;
    const float t = static_cast<float>(time_);
    const float wind = (std::sin(t * 0.11f) * 9.0f + std::sin(t * 0.043f + 1.7f) * 12.0f) * scale_;
    const float margin = 40.0f * scale_;

    for (Flake& f : flakes_) {
        if (f.landed >= 0.0f) {
            f.landed += dt;
            if (f.landed >= kLandedSeconds) Spawn(f);
            continue;
        }
        f.phase += f.swayFreq * dt * 2.0f;
        f.x += (wind + std::cos(f.phase) * f.swayAmp * f.swayFreq * 2.0f) * dt;
        f.y += f.speed * dt;
        if (f.x < -margin) f.x += width_ + 2.0f * margin;
        if (f.x > width_ + margin) f.x -= width_ + 2.0f * margin;

        const float surface = ground_ - drift.HeightAt(f.x, progress);
        const float rest = surface - f.radius * size * 0.5f;
        if (f.y >= rest) {
            f.y = rest;
            f.landed = 0.0f;
        }
    }
}

float FlakeField::LandedAlpha(const Flake& f) {
    return f.landed < 0.0f ? 1.0f : 1.0f - Smooth(f.landed / kLandedSeconds);
}

}  // namespace snow
