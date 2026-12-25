// 积雪规则的单元测试，不依赖 Windows，几毫秒内跑完。
#include "../src/snow_sim.h"

#include <cmath>
#include <cstdio>

static int failures = 0;
#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            std::printf("FAIL line %d: %s\n", __LINE__, #cond);        \
            ++failures;                                                \
        }                                                              \
    } while (0)

static double SecondsToFill(double fillSeconds, double dt) {
    snow::Accumulation a;
    double t = 0;
    while (a.Progress() < 1.0 && t < fillSeconds * 2) {
        a.Step(dt, fillSeconds);
        t += dt;
    }
    return t;
}

int main() {
    // 默认 5 分钟积满，与帧率无关，其他时长同理。
    for (double dt : {1.0 / 144, 1.0 / 60, 0.2}) {
        CHECK(std::fabs(SecondsToFill(300, dt) - 300) <= dt * 2);
        CHECK(std::fabs(SecondsToFill(60, dt) - 60) <= dt * 2);
    }

    // 积满后不再增加。
    snow::Accumulation a;
    for (int i = 0; i < 1000; ++i) a.Step(1.0, 300);
    CHECK(a.Progress() == 1.0);
    CHECK(a.Shown() == 1.0);

    // 中途改时长保留当前厚度，只改变后续速度。
    snow::Accumulation b;
    for (int i = 0; i < 150; ++i) b.Step(1.0, 300);
    CHECK(std::fabs(b.Progress() - 0.5) < 1e-6);
    for (int i = 0; i < 30; ++i) b.Step(1.0, 60);
    CHECK(std::fabs(b.Progress() - 1.0) < 1e-6);

    // 重置后从零重新计时，旧积雪平滑化掉。
    a.Reset();
    CHECK(a.Progress() == 0.0);
    CHECK(a.Shown() == 1.0);
    double last = a.Shown();
    for (int i = 0; i < 50; ++i) {
        a.Step(0.02, 300);
        CHECK(a.Shown() <= last + 1e-4);
        last = a.Shown();
    }
    CHECK(a.Shown() < 0.01);

    // 雪堆高度随进度单调增加且不超过上限。
    snow::DriftProfile d;
    d.Init(1920, 52.0f, 1.0f, 7);
    float peak = 0;
    for (float x = 0; x <= 1920; x += 1.7f) {
        CHECK(d.HeightAt(x, 0.0) == 0.0f);
        float prev = 0;
        for (int i = 1; i <= 100; ++i) {
            const float h = d.HeightAt(x, i / 100.0);
            CHECK(h >= prev);
            prev = h;
        }
        CHECK(d.HeightAt(x, 5.0) == prev);
        CHECK(prev <= 52.001f && prev > 20.0f);
        CHECK(d.FrontHeightAt(x, 1.0) < prev);
        if (prev > peak) peak = prev;
    }
    CHECK(peak > 51.0f);

    // 雪花数量固定，落点始终不低于地面。
    snow::FlakeField f;
    f.Init(1920, 1032, 1.0f, true, 3);
    const size_t count = f.Flakes().size();
    int landed = 0;
    for (int i = 0; i < 60 * 60; ++i) {
        f.Step(1.0f / 60, d, 0.5, 1.0f);
        for (const auto& s : f.Flakes()) {
            CHECK(s.y <= 1032.0f);
            CHECK(std::isfinite(s.x) && std::isfinite(s.y));
            landed += s.landed == 0.0f;
        }
    }
    CHECK(f.Flakes().size() == count && count > 400 && count < 700);
    CHECK(landed > 200);

    std::printf(failures ? "%d failures\n" : "all passed\n", failures);
    return failures != 0;
}
