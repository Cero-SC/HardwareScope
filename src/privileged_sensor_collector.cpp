#include "hardwarescope/privileged_sensor_collector.hpp"

#include <array>
#include <cwchar>

namespace hardwarescope {
namespace {

void AppendSensor(
    SensorSnapshot& snapshot,
    const std::uint64_t id,
    const wchar_t* const name,
    const wchar_t* const hardware,
    const double celsius) noexcept {
    if (snapshot.count >= snapshot.sensors.size()) return;
    auto& sensor = snapshot.sensors[snapshot.count++];
    sensor.id = id;
    sensor.kind = SensorKind::temperature;
    sensor.unit = SensorUnit::celsius;
    sensor.available = true;
    static_cast<void>(wcsncpy_s(sensor.name.data(), sensor.name.size(), name, _TRUNCATE));
    static_cast<void>(wcsncpy_s(sensor.hardware.data(), sensor.hardware.size(), hardware, _TRUNCATE));
    sensor.current = celsius;
    sensor.minimum = celsius;
    sensor.maximum = celsius;
}

} // namespace

PrivilegedSensorCollector::~PrivilegedSensorCollector() {
    Close();
}

bool PrivilegedSensorCollector::Initialize(const HINSTANCE resources) noexcept {
    Close();
    const auto amd = amd_provider_.Initialize(resources);
    const auto intel = intel_provider_.Initialize(resources);
    const auto motherboard = motherboard_provider_.Initialize(resources);
    const auto memory = ddr5_provider_.Initialize(resources);
    const auto hotspot = nvidia_hotspot_provider_.InitializeHotspots(resources);
    return amd || intel || motherboard || memory || hotspot;
}

void PrivilegedSensorCollector::Collect(SensorSnapshot& snapshot) noexcept {
    nvidia_hotspot_provider_.CollectHotspots(snapshot);
    motherboard_provider_.Collect(snapshot);
    ddr5_provider_.Collect(snapshot);
    if (amd_provider_.Available()) {
        AmdZenTemperatures temperatures{};
        if (amd_provider_.ReadTemperatures(temperatures)) {
            const auto* const hardware = amd_provider_.ProcessorName().empty() ? L"AMD Ryzen CPU" : amd_provider_.ProcessorName().c_str();
            AppendAmdZenTemperatures(snapshot, temperatures, hardware);
        }
    }
    if (intel_provider_.Available()) {
        IntelCpuTemperatures temperatures{};
        if (intel_provider_.ReadTemperatures(temperatures)) {
            const auto* const hardware = intel_provider_.ProcessorName().empty() ? L"Intel CPU" : intel_provider_.ProcessorName().c_str();
            AppendIntelCpuTemperatures(snapshot, temperatures, hardware);
        }
    }
}

void AppendAmdZenTemperatures(SensorSnapshot& snapshot, const AmdZenTemperatures& temperatures, const wchar_t* hardware) noexcept {
    AppendSensor(snapshot, 0x0100'0000'0000'0001ULL, L"Core (Tctl/Tdie)", hardware, temperatures.package_celsius);
    for (std::size_t index = 0U; index < temperatures.ccd_celsius.size(); ++index) {
        if (temperatures.ccd_celsius[index] <= 0.0) continue;
        std::array<wchar_t, 32U> name{};
        static_cast<void>(swprintf_s(name.data(), name.size(), L"CCD%zu (Tdie)", index + 1U));
        AppendSensor(snapshot, 0x0100'0000'0000'0100ULL + index, name.data(), hardware, temperatures.ccd_celsius[index]);
    }
}

void AppendIntelCpuTemperatures(SensorSnapshot& snapshot, const IntelCpuTemperatures& temperatures, const wchar_t* hardware) noexcept {
    if (temperatures.package_valid && temperatures.package_celsius > 0.0) {
        AppendSensor(snapshot, 0x0101'0000'0000'0001ULL, L"CPU Package", hardware, temperatures.package_celsius);
    }
    double core_max = 0.0;
    bool has_core = false;
    const auto count = temperatures.core_count < temperatures.core_celsius.size()
        ? temperatures.core_count
        : temperatures.core_celsius.size();
    for (std::size_t index = 0U; index < count; ++index) {
        const auto value = temperatures.core_celsius[index];
        if (value <= 0.0) continue;
        if (!has_core || value > core_max) {
            core_max = value;
            has_core = true;
        }
    }
    if (has_core) {
        AppendSensor(snapshot, 0x0101'0000'0000'0002ULL, L"Core Max", hardware, core_max);
    }
    for (std::size_t index = 0U; index < count; ++index) {
        const auto value = temperatures.core_celsius[index];
        if (value <= 0.0) continue;
        std::array<wchar_t, 32U> name{};
        static_cast<void>(swprintf_s(name.data(), name.size(), L"Core #%zu", index + 1U));
        AppendSensor(snapshot, 0x0101'0000'0000'0100ULL + index, name.data(), hardware, value);
    }
}

void PrivilegedSensorCollector::Close() noexcept {
    nvidia_hotspot_provider_.Close();
    amd_provider_.Close();
    intel_provider_.Close();
    ddr5_provider_.Close();
    motherboard_provider_.Close();
}

bool PrivilegedSensorCollector::Available() const noexcept {
    return amd_provider_.Available() || intel_provider_.Available() || ddr5_provider_.Available()
        || motherboard_provider_.Available() || nvidia_hotspot_provider_.HotspotsAvailable();
}

} // namespace hardwarescope
