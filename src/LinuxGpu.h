#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

enum class GpuSource { Unavailable, WindowsProcess, LinuxProcess, LinuxDevice };
struct GpuSample { float percent = -1.0f; GpuSource source = GpuSource::Unavailable; };

namespace LinuxGpu
{
    struct Client
    {
        std::string device, id;
        std::map<std::string, uint64_t> engines, capacity;
    };
    bool ParseClient(const std::string& text, Client& result);
    bool ParseStart(const std::string& text, uint64_t& ticks, std::string& name);
    float ParsePercent(const std::string& text);

    class EngineUsage
    {
    public:
        float Update(const std::vector<Client>& clients, uint64_t nowNs);
        void Reset() { previous.clear(); lastNs = 0; }
    private:
        std::map<std::string, Client> previous;
        uint64_t lastNs = 0;
    };

    // Identity must describe this Windows process, not Wine's /proc/self.
    struct Identity { std::string executable; double createdUnixSeconds = 0; };
    class Reader
    {
    public:
        Reader(Identity identity, std::filesystem::path proc = "Z:/proc",
               std::filesystem::path sys = "Z:/sys");
        GpuSample Read(uint64_t nowNs);
        void Reset();
        unsigned UnixPid() const { return pid; }
    private:
        void DiscoverProcess();
        void DiscoverClients();
        float ReadDevice();
        Identity identity;
        std::filesystem::path proc, sys;
        unsigned pid = 0;
        uint64_t startTicks = 0, nextDiscoveryNs = 0;
        std::vector<std::filesystem::path> files, deviceFiles;
        std::vector<std::string> devices;
        EngineUsage usage;
    };
}
