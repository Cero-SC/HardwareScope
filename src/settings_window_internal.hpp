#pragma once

#include "hardwarescope/app_commands.hpp"
#include "hardwarescope/diagnostics_report.hpp"
#include "hardwarescope/settings_window.hpp"
#include "hardwarescope/ui_palette.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

namespace hardwarescope::settings_window_internal {

inline constexpr int kSave = 1;
inline constexpr int kCancel = 2;
inline constexpr int kTabs = 10;
inline constexpr int kOsdPreviewControl = 21;
inline constexpr int kOsdOrderListControl = 22;
inline constexpr UINT_PTR kSettingsTransferTimer = 0x48535452U;

enum class TransferKind : std::uint8_t {
    export_settings,
    import_settings,
    export_diagnostics,
};

struct SettingsTransfer final {
    AppSettings settings;
    DiagnosticsContext diagnostics;
    TransferKind kind{TransferKind::export_settings};
    bool success{};
    std::atomic<bool> done{};
};

struct DialogState final {
    struct ControlRecord final {
        HWND window{};
        int page{};
        int x{};
        int y{};
        int width{};
        int height{};
    };

    HWND owner{};
    HWND window{};
    AppSettings draft{};
    const SensorSnapshot* snapshot{};
    GamingSettingsContext gaming{};
    HFONT font{};
    HBRUSH background_brush{};
    HBRUSH field_brush{};
    HBRUSH surface_brush{};
    HBRUSH hover_brush{};
    HBRUSH selection_brush{};
    HBRUSH line_brush{};
    HBRUSH accent_brush{};
    UiPalette palette{};
    bool done{};
    bool saved{};
    UINT dpi{96U};
    int scroll_x{};
    int scroll_y{};
    bool relayout_active{};
    std::vector<ControlRecord> paged_controls;
    std::vector<HWND> push_buttons;

    HWND tabs{};
    HWND theme{};
    HWND color{};
    HWND refresh{};
    HWND text_scale{};
    HWND high_contrast{};
    HWND start_windows{};
    HWND start_minimized{};
    HWND reset_on_startup{};
    HWND reset_on_game_launch{};
    HWND reset_interval{};
    HWND updates{};
    HWND check_updates{};
    HWND export_diagnostics{};
    HWND export_settings{};
    HWND import_settings{};
    std::shared_ptr<SettingsTransfer> transfer;
    HWND show_osd{};
    HWND osd_hotkey{};
    HWND temp_alerts_enabled{};
    HWND temp_warning_celsius{};
    HWND temp_critical_celsius{};
    HWND position{};
    HWND layout{};
    HWND opacity{};
    HWND scale{};
    HWND spacing{};
    HWND separators{};
    HWND background{};
    HWND fps_enabled{};
    HWND fps_game_only{};
    HWND fps_separate_position{};
    HWND fps_position{};
    HWND fps_refresh{};
    HWND fps_smoothing{};
    HWND fps_color{};
    HWND fps_scale{};
    HWND fps_one_percent_low{};
    HWND frame_budget_guide{};
    HWND target_fps{};
    HWND record_frame_samples{};
    HWND graph_enabled{};
    HWND graph_sources{};
    HWND graph_help{};
    HWND graph_scale_mode{};
    HWND graph_custom_minimum{};
    HWND graph_custom_maximum{};
    HWND graph_history{};
    HWND graph_refresh{};
    HWND graph_width{};
    HWND graph_height{};
    HWND graph_line_thickness{};
    HWND graph_grid{};
    HWND graph_labels{};
    HWND floating_graph{};
    HWND floating_graph_topmost{};
    HWND sensor_list{};
    HWND osd_preview{};
    HWND osd_order_list{};
    int osd_drag_index{-1};
    std::array<HWND, 8U> section_colors{};
    std::array<HWND, AppSettings::kMaximumGraphSensors> graph_colors{};
};

inline COLORREF WinColor(const std::uint32_t rgb) noexcept {
    return RGB((rgb >> 16U) & 0xFFU, (rgb >> 8U) & 0xFFU, rgb & 0xFFU);
}

inline int Scale(const DialogState& state, const int value) noexcept {
    return MulDiv(value, static_cast<int>(state.dpi), 96);
}

inline bool IsPushButton(const DialogState& state, const HWND control) noexcept {
    return std::find(state.push_buttons.begin(), state.push_buttons.end(), control) != state.push_buttons.end();
}

[[nodiscard]] std::optional<std::filesystem::path> SelectSettingsPath(HWND owner, bool save) noexcept;
[[nodiscard]] std::optional<std::filesystem::path> SelectDiagnosticsPath(HWND owner) noexcept;
void DrawOwnerItem(DialogState& state, const DRAWITEMSTRUCT& item) noexcept;
void StartSettingsTransfer(DialogState& state, const std::filesystem::path& path, TransferKind kind) noexcept;

} // namespace hardwarescope::settings_window_internal
