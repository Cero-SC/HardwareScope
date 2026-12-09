#pragma once

#include "hardwarescope/app_settings.hpp"
#include "hardwarescope/update_manifest.hpp"

#include <windows.h>

#include <algorithm>
#include <optional>

namespace hardwarescope::native_window_internal {

inline constexpr UINT_PTR kSettingsWriteTimer = 0x48535057U;

#if HARDWARESCOPE_INTERNAL_TEST_HOOKS
inline constexpr GUID kTrayIconGuid{0xC937D2E1, 0x3FC1, 0x4F21, {0xA9, 0x77, 0x48, 0x46, 0x26, 0x19, 0x7D, 0x91}};
#else
inline constexpr GUID kTrayIconGuid{0xE58BB907, 0x9AEF, 0x4E50, {0x9D, 0x2F, 0x5A, 0x65, 0xB4, 0xB4, 0x2D, 0x40}};
#endif

inline bool IsIsolatedTest() noexcept {
#if HARDWARESCOPE_INTERNAL_TEST_HOOKS
    return GetEnvironmentVariableW(L"HARDWARESCOPE_TEST_SETTINGS", nullptr, 0U) > 1U;
#else
    return false;
#endif
}

inline HICON LoadHardwareScopeIcon(
    const HINSTANCE instance,
    const UINT dpi,
    const int width_metric,
    const int height_metric) noexcept {
    const auto effective_dpi = dpi == 0U ? 96U : dpi;
    const auto width = std::max(1, GetSystemMetricsForDpi(width_metric, effective_dpi));
    const auto height = std::max(1, GetSystemMetricsForDpi(height_metric, effective_dpi));
    return static_cast<HICON>(LoadImageW(
        instance,
        MAKEINTRESOURCEW(101),
        IMAGE_ICON,
        width,
        height,
        LR_DEFAULTCOLOR | LR_SHARED));
}

inline std::optional<SemanticVersion> SkippedUpdateVersion(const AppSettings& settings) noexcept {
    if (settings.skipped_update_major == 0U
        && settings.skipped_update_minor == 0U
        && settings.skipped_update_patch == 0U) return std::nullopt;
    return SemanticVersion{
        settings.skipped_update_major,
        settings.skipped_update_minor,
        settings.skipped_update_patch};
}

} // namespace hardwarescope::native_window_internal
