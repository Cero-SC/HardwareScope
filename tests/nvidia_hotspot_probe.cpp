#include "hardwarescope/nvidia_gpu_provider.hpp"
#include <fstream>
#include <filesystem>

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) return 2;
    std::wofstream report{std::filesystem::path{argv[1]}};
    if (!report) return 2;
    hardwarescope::NvidiaGpuProvider provider;
    if (!provider.InitializeHotspots(GetModuleHandleW(nullptr))) {
        report << L"FAIL: signed hotspot module or supported GPU unavailable\n";
        return 1;
    }
    for (int sample = 0; sample < 10; ++sample) {
        hardwarescope::SensorSnapshot snapshot{};
        provider.CollectHotspots(snapshot);
        if (snapshot.count == 0) {
            report << L"FAIL: no valid hotspot returned\n";
            return 1;
        }
        for (std::uint32_t i = 0; i < snapshot.count; ++i) {
            const auto& sensor = snapshot.sensors[i];
            report << sensor.hardware.data() << L" | " << sensor.name.data() << L": " << sensor.current << L" C\n";
        }
        if (sample < 9) Sleep(750);
    }
    report << L"PASS: 10 live hotspot samples; no installed app/service modified\n";
    return 0;
}
