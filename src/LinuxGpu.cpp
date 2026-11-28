#include "LinuxGpu.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iterator>
#include <sstream>
#include <utility>

namespace fs = std::filesystem;
namespace
{
    std::string Trim(std::string v)
    {
        const auto first = v.find_first_not_of(" \r\n\t");
        if (first == std::string::npos) return {};
        return v.substr(first, v.find_last_not_of(" \r\n\t") - first + 1);
    }
    bool Unsigned(const std::string& text, uint64_t& result)
    {
        const auto value = Trim(text);
        const auto size = value.size();
        if (!size) return false;
        auto parsed = std::from_chars(value.data(), value.data() + size, result);
        return parsed.ec == std::errc() && parsed.ptr == value.data() + size;
    }
    bool NumberName(const std::string& value)
    {
        return !value.empty() && value.find_first_not_of("0123456789") == std::string::npos;
    }
    std::string Text(const fs::path& path, size_t limit = 65536)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file) return {};
        // procfs/sysfs files report size zero: read without seeking/tellg.
        std::string result;
        char buffer[4096];
        while (file && result.size() < limit)
        {
            file.read(buffer, static_cast<std::streamsize>(std::min(sizeof(buffer), limit - result.size())));
            result.append(buffer, static_cast<size_t>(file.gcount()));
        }
        return result;
    }
    std::vector<fs::path> Children(const fs::path& path)
    {
        std::vector<fs::path> result;
        std::error_code ec;
        fs::directory_iterator it(path, fs::directory_options::skip_permission_denied, ec), end;
        while (!ec && it != end && result.size() < 32768)
        {
            result.push_back(it->path());
            it.increment(ec);
        }
        // Refuse a truncated enumeration rather than selecting from a partial set.
        if (it != end) return {};
        return result;
    }
    bool GraphicsEngine(const std::string& engine)
    {
        return engine == "gfx" || engine == "render" || engine == "compute"
            || engine.starts_with("rcs") || engine.starts_with("ccs")
            || engine.starts_with("compute");
    }
    std::string Lower(std::string value)
    {
        for (char& c : value) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        return value;
    }
}

namespace LinuxGpu
{
    bool ParseClient(const std::string& text, Client& result)
    {
        result = {};
        std::istringstream input(text);
        std::string line;
        bool driver = false;
        while (std::getline(input, line))
        {
            const auto split = line.find(':');
            if (split == std::string::npos) continue;
            const auto key = Trim(line.substr(0, split)), value = Trim(line.substr(split + 1));
            if (key == "drm-driver") driver = !value.empty();
            else if (key == "drm-pdev") result.device = value;
            else if (key == "drm-client-id") result.id = value;
            else if (key.starts_with("drm-engine-capacity-"))
            {
                uint64_t count;
                if (Unsigned(value, count) && count > 0) result.capacity[key.substr(20)] = count;
            }
            else if (key.starts_with("drm-engine-"))
            {
                const auto name = key.substr(11);
                uint64_t count;
                if (GraphicsEngine(name) && value.ends_with(" ns") && Unsigned(value.substr(0, value.size() - 3), count))
                    result.engines[name] = count;
            }
        }
        // Without client identity duplicates cannot be safely deduplicated.
        uint64_t id = 0;
        return driver && Unsigned(result.id, id);
    }

    bool ParseStart(const std::string& text, uint64_t& ticks, std::string& name)
    {
        const auto lo = text.find('('), hi = text.rfind(')');
        if (lo == std::string::npos || hi == std::string::npos || hi <= lo) return false;
        name = text.substr(lo + 1, hi - lo - 1);
        std::istringstream fields(text.substr(hi + 1));
        std::string value;
        for (int i = 0; i <= 19; ++i) if (!(fields >> value)) return false;
        return Unsigned(value, ticks);
    }

    float ParsePercent(const std::string& text)
    {
        uint64_t value;
        return Unsigned(text, value) && value <= 100 ? static_cast<float>(value) : -1.0f;
    }

    float EngineUsage::Update(const std::vector<Client>& clients, uint64_t nowNs)
    {
        std::map<std::string, Client> current;
        for (const auto& c : clients)
        {
            const auto key = c.device + ":" + c.id;
            auto& merged = current[key];
            merged.device = c.device;
            merged.id = c.id;
            for (const auto& [engine, count] : c.engines)
                merged.engines[engine] = std::max(merged.engines[engine], count);
            for (const auto& [engine, count] : c.capacity) merged.capacity[engine] = count;
        }
        const uint64_t elapsed = nowNs > lastNs ? nowNs - lastNs : 0;
        std::map<std::string, long double> active;
        bool valid = false;
        if (lastNs && elapsed)
        {
            for (auto& [key, c] : current)
            {
                const auto prev = previous.find(key);
                if (prev == previous.end()) continue;
                for (auto& [engine, count] : c.engines)
                {
                    const auto old = prev->second.engines.find(engine);
                    if (old == prev->second.engines.end()) continue;
                    // DRM permits temporary regression. Retain the high-water
                    // mark until it catches up, rather than wrapping unsigned.
                    count = std::max(count, old->second);
                    const auto capacity = c.capacity.contains(engine) ? c.capacity[engine] : 1;
                    active[c.device + ":" + engine] += static_cast<long double>(count - old->second) / capacity;
                    valid = true;
                }
            }
        }
        previous = std::move(current);
        lastNs = nowNs;
        long double busiest = 0;
        for (const auto& [key, count] : active) busiest = std::max(busiest, count);
        // Engines may overlap; report busiest graphics/compute engine, not sum.
        return valid ? static_cast<float>(std::clamp(busiest / elapsed * 100, 0.0L, 100.0L)) : -1.0f;
    }

    Reader::Reader(Identity value, fs::path procRoot, fs::path sysRoot)
        : identity(std::move(value)), proc(std::move(procRoot)), sys(std::move(sysRoot)) {}

    void Reader::Reset()
    {
        pid = 0; startTicks = 0; nextDiscoveryNs = 0;
        files.clear(); deviceFiles.clear(); devices.clear(); usage.Reset();
    }

    void Reader::DiscoverProcess()
    {
        // Wine opens /proc/self in wineserver. Enumerate explicit PIDs instead.
        std::istringstream stat(Text(proc / "stat"));
        std::string key, value;
        uint64_t boot = 0, hz = 0;
        while (stat >> key)
        {
            std::getline(stat, value);
            if (key == "btime") Unsigned(value, boot);
        }
        const auto aux = Text(proc / "self/auxv");
        for (size_t i = 0; i + 16 <= aux.size(); i += 16)
        {
            uint64_t type = 0, number = 0;
            for (int j = 0; j < 8; ++j)
            {
                type |= uint64_t(static_cast<unsigned char>(aux[i + j])) << (j * 8);
                number |= uint64_t(static_cast<unsigned char>(aux[i + 8 + j])) << (j * 8);
            }
            if (type == 17) hz = number; // Linux AT_CLKTCK; never assume kernel HZ.
        }
        if (!boot || !hz || identity.createdUnixSeconds <= 0) return;
        std::vector<std::pair<unsigned, uint64_t>> matches;
        const auto expected = Lower(identity.executable.substr(0, 15));
        for (const auto& path : Children(proc))
        {
            const auto number = path.filename().string();
            if (!NumberName(number)) continue;
            uint64_t ticks = 0;
            std::string name;
            if (!ParseStart(Text(path / "stat"), ticks, name) || Lower(name) != expected) continue;
            const double created = double(boot) + double(ticks) / double(hz);
            // Wine creates its Windows process after the host process starts.
            const double delay = identity.createdUnixSeconds - created;
            if (delay >= -2 && delay <= 30)
                matches.emplace_back(static_cast<unsigned>(std::stoul(number)), ticks);
        }
        // Multi-client/startup ambiguity stays unavailable. Never pick newest.
        if (matches.size() == 1) { pid = matches[0].first; startTicks = matches[0].second; }
    }

    void Reader::DiscoverClients()
    {
        files.clear(); deviceFiles.clear(); devices.clear();
        if (pid) for (const auto& path : Children(proc / std::to_string(pid) / "fdinfo"))
        {
            Client c;
            if (!ParseClient(Text(path), c)) continue;
            files.push_back(path);
            if (!c.device.empty() && std::find(devices.begin(), devices.end(), c.device) == devices.end())
                devices.push_back(c.device);
        }
        // Cache enumeration; only read the selected busy counter per sample.
        for (const auto& card : Children(sys / "class/drm"))
        {
            const auto name = card.filename().string();
            if (!name.starts_with("card") || !NumberName(name.substr(4))) continue;
            if (!devices.empty())
            {
                std::string pci;
                std::istringstream uevent(Text(card / "device/uevent"));
                std::string line;
                while (std::getline(uevent, line))
                    if (line.starts_with("PCI_SLOT_NAME=")) pci = line.substr(14);
                if (std::find(devices.begin(), devices.end(), pci) == devices.end()) continue;
            }
            deviceFiles.push_back(card / "device/gpu_busy_percent");
        }
        // An unidentifiable multi-GPU system must not select an arbitrary GPU.
    }

    float Reader::ReadDevice()
    {
        return deviceFiles.size() == 1 ? ParsePercent(Text(deviceFiles[0])) : -1.0f;
    }

    GpuSample Reader::Read(uint64_t nowNs)
    {
        if (pid)
        {
            uint64_t ticks = 0;
            std::string name;
            if (!ParseStart(Text(proc / std::to_string(pid) / "stat"), ticks, name)
                || ticks != startTicks || Lower(name) != Lower(identity.executable.substr(0, 15)))
                Reset();
        }
        if (nowNs >= nextDiscoveryNs)
        {
            if (!pid) DiscoverProcess();
            DiscoverClients();
            nextDiscoveryNs = nowNs + 5000000000ULL;
        }
        std::vector<Client> current;
        for (const auto& file : files)
        {
            Client c;
            if (ParseClient(Text(file), c)) current.push_back(std::move(c));
        }
        const float process = usage.Update(current, nowNs);
        if (process >= 0) return { process, GpuSource::LinuxProcess };
        const float device = ReadDevice();
        return device >= 0 ? GpuSample{ device, GpuSource::LinuxDevice } : GpuSample{};
    }
}
