// 与平台无关的下雪和积雪模拟，不依赖任何 Windows 头文件，便于单独测试。
#pragma once

#include <cstdint>
#include <random>
#include <vector>

namespace snow {

// 积雪进度。0 表示没有积雪，1 表示达到上限，之后不再增加。
class Accumulation {
public:
    // dt 为经过的秒数，fillSeconds 为从零到上限所需的秒数。
    void Step(double dt, double fillSeconds);
    // 重新从零开始计时，已有的积雪会在很短的时间内化掉。
    void Reset();

    double Progress() const { return progress_; }
    // 用于绘制的进度，包含重置时正在融化的部分。
    double Shown() const;

private:
    double progress_ = 0.0;
    double melting_ = 0.0;   // 重置瞬间残留的积雪
    double meltTime_ = 0.0;  // 融化剩余时间，单位秒
};

// 雪堆表面的起伏轮廓。
class DriftProfile {
public:
    void Init(int width, float maxHeight, float scale, uint32_t seed);

    // 指定横坐标处的积雪高度（像素）。随 progress 单调增加，且不会超过 MaxHeight。
    float HeightAt(float x, double progress) const;
    // 靠前的一层较矮的雪堆，用来表现层次。
    float FrontHeightAt(float x, double progress) const;
    float MaxHeight() const { return maxHeight_; }

private:
    struct Sample {
        float full;   // 积满时的相对高度
        float early;  // 刚开始积雪时的相对高度，斑驳不均
        float front;  // 前层雪堆的相对高度
    };
    Sample At(float x) const;

    std::vector<Sample> samples_;
    float spacing_ = 1.0f;
    float maxHeight_ = 0.0f;
};

struct Flake {
    float x = 0, y = 0;
    float radius = 1;  // 基准半径，绘制时再乘以用户设置的大小倍率
    float speed = 0;
    float swayAmp = 0, swayFreq = 0, phase = 0;
    float alpha = 1;
    float softness = 0;  // 0 为较实的近景粒子，1 为较虚的远景粒子
    float landed = -1;  // 小于 0 表示仍在空中，否则为落地后经过的秒数
};

// 单个显示器上的雪花。
class FlakeField {
public:
    // fromTop 为真时雪花从屏幕上方开始飘入，否则直接铺满屏幕。
    void Init(int width, int ground, float scale, bool fromTop, uint32_t seed);
    // size 为粒子大小倍率，1 为默认大小。
    void Step(float dt, const DriftProfile& drift, double progress, float size);

    const std::vector<Flake>& Flakes() const { return flakes_; }
    // 落地后逐渐隐去的不透明度。
    static float LandedAlpha(const Flake& f);

private:
    void Spawn(Flake& f);
    float Rand(float lo, float hi);

    std::vector<Flake> flakes_;
    std::mt19937 rng_;
    float width_ = 0, ground_ = 0, scale_ = 1;
    double time_ = 0;
};

}  // namespace snow
