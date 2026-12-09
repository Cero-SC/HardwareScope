#include "hardwarescope/diagnostics_report.hpp"
#include "hardwarescope/sensor_view_model.hpp"

#include <windows.h>
#include <intrin.h>

#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <string_view>

namespace hardwarescope {
namespace {

std::string WideToUtf8(const std::wstring_view text) {
    if (text.empty()) return {};
    const auto required = WideCharToMultiByte(
        CP_UTF8, 0U, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (required <= 0) return {};
    std::string result(static_cast<std::size_t>(required), '\0');
    static_cast<void>(WideCharToMultiByte(
        CP_UTF8, 0U, text.data(), static_cast<int>(text.size()), result.data(), required, nullptr, nullptr));
    return result;
}

std::string CpuBrandString() {
    std::array<int, 4> registers{};
    __cpuid(registers.data(), static_cast<int>(0x80000000U));
    if (static_cast<std::uint32_t>(registers[0]) < 0x80000004U) return "Unknown CPU";
    std::array<char, 49> name{};
    for (std::uint32_t leaf = 0U; leaf < 3U; ++leaf) {
        __cpuid(registers.data(), static_cast<int>(0x80000002U + leaf));
        std::memcpy(name.data() + leaf * 16U, registers.data(), 16U);
    }
    std::string_view text{name.data()};
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1U);
    while (!text.empty() && text.back() == ' ') text.remove_suffix(1U);
    return text.empty() ? "Unknown CPU" : std::string{text};
}

std::string CpuVendorString() {
    std::array<int, 4> registers{};
    __cpuid(registers.data(), 0);
    std::array<char, 13> vendor{};
    std::memcpy(vendor.data(), &registers[1], 4U);
    std::memcpy(vendor.data() + 4U, &registers[3], 4U);
    std::memcpy(vendor.data() + 8U, &registers[2], 4U);
    return vendor.data();
}

const char* UnitText(const SensorUnit unit) noexcept {
    switch (unit) {
    case SensorUnit::celsius: return "C";
    case SensorUnit::percent: return "%";
    case SensorUnit::megahertz: return "MHz";
    case SensorUnit::revolutions_per_minute: return "RPM";
    case SensorUnit::watts: return "W";
    case SensorUnit::volts: return "V";
    case SensorUnit::megabytes: return "MB";
    case SensorUnit::frames_per_second: return "FPS";
    case SensorUnit::milliseconds: return "ms";
    }
    return "";
}

const char* AlertText(const SensorAlertLevel level) noexcept {
    switch (level) {
    case SensorAlertLevel::none: return "ok";
    case SensorAlertLevel::warning: return "warning";
    case SensorAlertLevel::critical: return "critical";
    }
    return "ok";
}

} // namespace

std::string BuildDiagnosticsReport(const DiagnosticsContext& context) {
    SYSTEM_INFO sys_info{};
    GetNativeSystemInfo(&sys_info);

    std::ostringstream out;
    out << "# HardwareScope Diagnostics Report\n\n";
    out << "Sanitized technical summary (no file paths, usernames, or personal data).\n\n";

    out << "## System\n";
    out << "- App version: " << (context.app_version.empty() ? "unknown" : WideToUtf8(context.app_version)) << '\n';
    out << "- CPU vendor: " << CpuVendorString() << '\n';
    out << "- CPU brand: " << CpuBrandString() << '\n';
    out << "- Logical processors: " << sys_info.dwNumberOfProcessors << '\n';
    out << "- Sensor service status: "
        << (context.privileged_status.empty() ? "unknown" : WideToUtf8(context.privileged_status)) << '\n';
    out << "- FPS capture status: "
        << (context.fps_status.empty() ? "unknown" : WideToUtf8(context.fps_status)) << '\n';

    out << "\n## Settings Summary\n";
    out << "- Refresh interval: " << context.settings.refresh_interval_ms << " ms\n";
    out << "- OSD enabled: " << (context.settings.show_osd ? "yes" : "no") << '\n';
    out << "- FPS enabled: " << (context.settings.fps_enabled ? "yes" : "no")
        << " (game-only: " << (context.settings.fps_game_only ? "yes" : "no") << ")\n";
    out << "- Temperature alerts: " << (context.settings.temperature_alerts_enabled ? "enabled" : "disabled")
        << " (warn >= " << context.settings.temperature_warning_celsius
        << " C, crit >= " << context.settings.temperature_critical_celsius << " C)\n";
    out << "- Favorites: " << context.settings.favorite_sensor_count
        << " | Pinned OSD: " << context.settings.pinned_sensor_count << '\n';

    out << "\n## Snapshot\n";
    out << "- Sequence: " << context.snapshot.sequence << '\n';
    out << "- Collection duration: " << context.snapshot.collection_microseconds << " us\n";
    out << "- Sensor count: " << context.snapshot.count << '\n';

    out << "\n## Sensors\n";
    if (context.snapshot.count == 0U) {
        out << "(no sensors in snapshot)\n";
    } else {
        out << "| Section | ID | Sensor | Hardware | Current | Min | Max | Alert |\n";
        out << "|---|---|---|---|---:|---:|---:|---|\n";
        const auto count = std::min<std::uint32_t>(
            context.snapshot.count,
            static_cast<std::uint32_t>(context.snapshot.sensors.size()));
        for (std::uint32_t index = 0U; index < count; ++index) {
            const auto& sensor = context.snapshot.sensors[index];
            const auto section = ClassifySensor(sensor);
            const auto alert = EvaluateSensorAlert(sensor, context.settings);
            out << "| " << WideToUtf8(SensorSectionName(section))
                << " | 0x" << std::uppercase << std::hex << sensor.id << std::dec
                << " | " << WideToUtf8(sensor.name.data())
                << " | " << WideToUtf8(sensor.hardware.data()) << " | ";
            if (!sensor.available || !std::isfinite(sensor.current)) {
                out << "unavailable | - | -";
            } else {
                out << std::fixed << std::setprecision(1)
                    << sensor.current << ' ' << UnitText(sensor.unit) << " | "
                    << sensor.minimum << ' ' << UnitText(sensor.unit) << " | "
                    << sensor.maximum << ' ' << UnitText(sensor.unit);
            }
            out << " | " << AlertText(alert) << " |\n";
        }
    }
    return out.str();
}

bool WriteDiagnosticsReport(
    const std::filesystem::path& destination,
    const DiagnosticsContext& context) noexcept {
    try {
        const auto content = BuildDiagnosticsReport(context);
        const auto parent = destination.parent_path();
        if (!parent.empty()) std::filesystem::create_directories(parent);
        auto temporary = destination;
        temporary += L".tmp." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetCurrentThreadId());

        {
            std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
            if (!stream) return false;
            stream.write(content.data(), static_cast<std::streamsize>(content.size()));
            if (!stream.good()) return false;
        }
        if (MoveFileExW(temporary.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == FALSE) {
            std::error_code ignored;
            std::filesystem::remove(temporary, ignored);
            return false;
        }
        return true;
    } catch (...) {
        return false;
    }
}

} // namespace hardwarescope
