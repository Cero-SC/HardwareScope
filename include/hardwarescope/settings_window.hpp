#pragma once

#include "hardwarescope/app_settings.hpp"
#include "hardwarescope/sensor_snapshot.hpp"

#include <windows.h>

#include <string>

namespace hardwarescope {

struct GamingSettingsContext final {
    std::wstring selected_game;
    std::wstring capture_status;
    std::wstring privileged_status;
    std::wstring recording_directory;
    bool preset_active{};
    bool recording{};
};

[[nodiscard]] bool ShowSettingsWindow(
    HWND owner,
    AppSettings& settings,
    const SensorSnapshot& snapshot,
    const GamingSettingsContext& gaming) noexcept;

} // namespace hardwarescope
