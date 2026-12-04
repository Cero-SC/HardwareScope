#pragma once

#include "hardwarescope/app_settings.hpp"
#include "hardwarescope/frame_telemetry.hpp"
#include "hardwarescope/graph_model.hpp"
#include "hardwarescope/sensor_snapshot.hpp"
#include "hardwarescope/ui_palette.hpp"

#include <windows.h>
#include <memory>
#include <vector>

namespace hardwarescope {

class GraphWindow final {
public:
    explicit GraphWindow(HINSTANCE instance, const FrameGraphHistory* frame_history = nullptr) noexcept
        : instance_(instance), frame_history_(frame_history) {}
    ~GraphWindow();

    GraphWindow(const GraphWindow&) = delete;
    GraphWindow& operator=(const GraphWindow&) = delete;

    [[nodiscard]] bool Initialize(HWND owner, const AppSettings& settings) noexcept;
    void ApplySettings(const AppSettings& settings) noexcept;
    void Update(const SensorSnapshot& snapshot) noexcept;
    void CapturePlacement(AppSettings& settings) const noexcept;
    void DisplayChanged() noexcept;
    [[nodiscard]] HWND Handle() const noexcept { return window_; }
    [[nodiscard]] bool Paused() const noexcept { return history_.Paused(); }

    static constexpr wchar_t kWindowClass[] = L"HardwareScope.Native.GraphWindow";

private:
    static LRESULT CALLBACK StaticWindowProcedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam) noexcept;
    LRESULT WindowProcedure(UINT message, WPARAM wparam, LPARAM lparam) noexcept;
    [[nodiscard]] bool RegisterWindowClass() const noexcept;
    void Render(HDC destination, const RECT& client) noexcept;
    void HandleClick(POINT point) noexcept;
    void RecreateFont() noexcept;
    void TogglePause() noexcept;
    void ClearView() noexcept;
    [[nodiscard]] bool UsesFrameTelemetry() const noexcept;

    HINSTANCE instance_{};
    HWND owner_{};
    HWND window_{};
    UINT dpi_{96U};
    HFONT font_{};
    AppSettings settings_{};
    UiPalette palette_{};
    GraphHistory history_{};
    const FrameGraphHistory* frame_history_{};
    std::unique_ptr<FrameGraphHistory> paused_frame_history_{};
    std::vector<FrameEnvelopeBucket> frame_envelope_{};
    std::uint64_t frame_pause_qpc_{};
    std::uint64_t frame_clear_after_qpc_{};
    std::uint32_t view_history_seconds_{30U};
};

} // namespace hardwarescope
