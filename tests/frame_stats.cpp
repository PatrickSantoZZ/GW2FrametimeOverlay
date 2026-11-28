#include "FrameStats.h"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
static int checks = 0;
static void require(bool ok) { ++checks; if (!ok) throw std::runtime_error("check " + std::to_string(checks)); }
static bool near(float x, float y) { return std::abs(x-y) < .01f; }
int main() {
    FrameStats f;
    for (int i=0; i<100; ++i) f.RecordMs(10);
    require(near(f.Fps(), 100) && near(f.OnePercentLow(), 100));
    f.RecordMs(2000);
    require(f.FrameTimeMs() >= 2000 && f.GraphMax() >= 2000);
    f.RecordMs(std::numeric_limits<float>::quiet_NaN());
    f.RecordMs(std::numeric_limits<float>::infinity()); f.RecordMs(-1); f.RecordMs(0);
    require(f.FrameTimeMs() >= 2000);
    for (int i=0; i<9000; ++i) f.RecordMs(20);
    require(near(f.Fps(), 50) && near(f.OnePercentLow(), 50));
    f.ResetClock(); const int offset = f.GraphOffset(); f.Tick();
    require(f.GraphOffset() == offset);
    FrameStats extreme;
    extreme.RecordMs(std::numeric_limits<float>::max());
    require(std::isfinite(extreme.GraphMax()) && std::isfinite(extreme.FrameTimeMs()));
    FrameStats percentile;
    for (int i=0;i<100;++i) percentile.RecordMs(i == 98 ? 40 : i == 99 ? 68 : 4);
    require(near(percentile.OnePercentLow(), 25));

    std::cout << checks << " checks passed\n";
}
