#include <windows.h>
#include "Sampler.h"
#include <atomic>
#include <thread>
#include <iostream>
#include <cmath>
int main() {
    std::atomic<bool> done{false};
    std::thread busy([&] { volatile double v=1; while (!done) v=std::sqrt(v+1.1); });
    bool ok = true;
    for (int round=0;round<2;++round) {
        Sampler::SetPaused(false); Sampler::Start(); Sleep(2400);
        const float cpu=Sampler::MaxThreadUtil();
        std::cout << "active cpu=" << cpu << " gpu=" << Sampler::GpuUtil() << std::endl;
        ok &= cpu >= 20 && cpu <= 100;
        Sampler::SetPaused(true); Sleep(650);
        ok &= Sampler::GpuUtil() < 0 && Sampler::MaxThreadUtil() < 0;
        Sampler::SetPaused(false); Sleep(1800);
        ok &= Sampler::MaxThreadUtil() >= 0;
        Sampler::Stop(); Sampler::Stop();
    }
    done=true; busy.join();
    std::cout << (ok ? "sampler lifecycle passed" : "sampler lifecycle FAILED") << std::endl;
    return ok ? 0 : 1;
}
