#include "LinuxGpu.h"
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>

static int checks = 0;
static void require(bool ok) { ++checks; if (!ok) throw std::runtime_error("check " + std::to_string(checks)); }
static bool near(float x, float y) { return std::abs(x-y) < .01f; }
static void put(const std::filesystem::path& p, const std::string& s) {
    std::filesystem::create_directories(p.parent_path()); std::ofstream(p, std::ios::binary) << s;
}
static std::string stat(const std::string& name, unsigned ticks) {
    std::string s = "1 (" + name + ") S";
    for (int i = 0; i < 18; ++i) s += " 0";
    return s + " " + std::to_string(ticks);
}
int main() {
    using namespace LinuxGpu;
    Client c;
    require(ParseClient("drm-driver: amdgpu\ndrm-pdev: 0000:03:00.0\ndrm-client-id: 1\ndrm-engine-gfx: 100 ns\ndrm-engine-capacity-gfx: 2\n", c));
    require(c.engines["gfx"] == 100 && c.capacity["gfx"] == 2);
    require(!ParseClient("drm-driver: amdgpu\ndrm-engine-gfx: 1 ns", c));
    require(ParseClient("drm-driver: amdgpu\ndrm-client-id: 1\ndrm-engine-gfx: -1 ns\ndrm-engine-compute: 5 garbage ns", c));
    require(c.engines.empty());
    require(ParsePercent("100\n") == 100 && ParsePercent("101") < 0 && ParsePercent("30 junk") < 0);
    uint64_t ticks = 0; std::string name;
    require(ParseStart(stat("Gw2-64.exe", 700), ticks, name) && ticks == 700 && name == "Gw2-64.exe");
    require(!ParseStart("1 (bad", ticks, name));
    require(!ParseStart("1 (bad)", ticks, name));
    EngineUsage u;
    Client a{"pci", "1", {{"gfx", 0}, {"compute", 0}}, {}};
    require(u.Update({a,a}, 1000000000) < 0);
    a.engines["gfx"] = 500000000; a.engines["compute"] = 300000000;
    require(near(u.Update({a,a}, 2000000000), 50)); // duplicated fds, overlapping engines
    Client b = a; b.id = "2";
    require(near(u.Update({a,b}, 3000000000), 0)); // new client needs baseline
    a.engines["gfx"] += 200000000; b.engines["gfx"] += 400000000;
    require(near(u.Update({a,b}, 4000000000), 60)); // clients add
    a.engines["gfx"] -= 100000000; b.engines["gfx"] -= 100000000;
    require(near(u.Update({a,b}, 5000000000), 0)); // regressions retain high watermark
    a.engines["gfx"] += 200000000; b.engines["gfx"] += 200000000;
    require(near(u.Update({a,b}, 6000000000), 20));
    u.Reset(); a.capacity["gfx"] = 2;
    require(u.Update({a}, 1000000000) < 0);
    a.engines["gfx"] += 1000000000;
    require(near(u.Update({a}, 2000000000), 50));
    require(u.Update({}, 3000000000) < 0);
    require(u.Update({a}, 4000000000) < 0);
    // Synthetic proc/sys roots exercise identity, reuse, ambiguity and fallback.
    const auto root = std::filesystem::temp_directory_path() / "ft-core-fixture";
    std::filesystem::remove_all(root);
    const auto proc = root / "proc", sys = root / "sys";
    put(proc/"stat", "btime 1000\n");
    std::string aux(32, '\0'); aux[0]=17; aux[8]=100;
    put(proc/"self/auxv", aux);
    put(proc/"123/stat", stat("Gw2-64.exe", 1000));
    const auto fd = proc/"123/fdinfo/7";
    const auto client = [](unsigned ns) { return "drm-driver: amdgpu\ndrm-pdev: 0000:03:00.0\ndrm-client-id: 1\ndrm-engine-gfx: " + std::to_string(ns) + " ns\n"; };
    put(fd, client(0));
    put(sys/"class/drm/card0/device/uevent", "PCI_SLOT_NAME=0000:03:00.0\n");
    put(sys/"class/drm/card0/device/gpu_busy_percent", "70\n");
    Reader reader({"Gw2-64.exe",1011},proc,sys);
    require(reader.Read(1000000000).source == GpuSource::LinuxDevice && reader.UnixPid() == 123);
    put(fd, client(200000000));
    auto sample=reader.Read(2000000000);
    require(sample.source == GpuSource::LinuxProcess && near(sample.percent,20));
    put(proc/"123/stat", stat("Gw2-64.exe", 1200)); // PID reused
    require(reader.Read(3000000000).source != GpuSource::LinuxProcess);
    put(proc/"124/stat", stat("Gw2-64.exe", 1100));
    reader.Reset(); reader.Read(4000000000);
    require(reader.UnixPid() == 0); // two plausible processes
    put(sys/"class/drm/card1/device/uevent", "PCI_SLOT_NAME=0000:04:00.0\n");
    reader.Reset();
    require(reader.Read(5000000000).source == GpuSource::Unavailable); // even unreadable second card is ambiguous
    std::filesystem::remove_all(root);
    std::cout << checks << " checks passed\n";
}
