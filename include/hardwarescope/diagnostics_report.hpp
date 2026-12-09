#pragma once

#include "hardwarescope/app_settings.hpp"
#include "hardwarescope/sensor_snapshot.hpp"

#include <filesystem>
#include <string>

namespace hardwarescope {

struct DiagnosticsContext final {
    std::wstring app_version;
    std::wstring privileged_status;
    std::wstring fps_status;
    AppSettings settings{};
    SensorSnapshot snapshot{};
};

[[nodiscard]] std::string BuildDiagnosticsReport(const DiagnosticsContext& context);
[[nodiscard]] bool WriteDiagnosticsReport(
    const std::filesystem::path& destination,
    const DiagnosticsContext& context) noexcept;

} // namespace hardwarescope
