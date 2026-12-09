#include "settings_window_internal.hpp"

#include "hardwarescope/osd_model.hpp"

#include <commctrl.h>
#include <commdlg.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <thread>
#include <utility>

namespace hardwarescope::settings_window_internal {
std::optional<std::filesystem::path> SelectSettingsPath(const HWND owner, const bool save) noexcept {
    std::array<wchar_t, MAX_PATH> path{};
    if (save) static_cast<void>(wcscpy_s(path.data(), path.size(), L"HardwareScope-settings.ini"));
    constexpr wchar_t filter[] = L"HardwareScope settings (*.ini)\0*.ini\0All files (*.*)\0*.*\0\0";
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = filter;
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrDefExt = L"ini";
    dialog.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR
        | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    const auto accepted = save ? GetSaveFileNameW(&dialog) : GetOpenFileNameW(&dialog);
    return accepted ? std::optional<std::filesystem::path>{path.data()} : std::nullopt;
}

std::optional<std::filesystem::path> SelectDiagnosticsPath(const HWND owner) noexcept {
    std::array<wchar_t, MAX_PATH> path{};
    static_cast<void>(wcscpy_s(path.data(), path.size(), L"HardwareScope-diagnostics.md"));
    constexpr wchar_t filter[] = L"Markdown report (*.md)\0*.md\0Text file (*.txt)\0*.txt\0All files (*.*)\0*.*\0\0";
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = filter;
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrDefExt = L"md";
    dialog.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_OVERWRITEPROMPT;
    return GetSaveFileNameW(&dialog) ? std::optional<std::filesystem::path>{path.data()} : std::nullopt;
}

void DrawControlText(
    const DialogState& state,
    const HDC dc,
    std::wstring& text,
    RECT bounds,
    const COLORREF color,
    const UINT alignment) noexcept {
    const auto previous_font = SelectObject(dc, state.font);
    const auto previous_mode = SetBkMode(dc, TRANSPARENT);
    const auto previous_color = SetTextColor(dc, color);
    bounds.left += Scale(state, 9);
    bounds.right -= Scale(state, 9);
    DrawTextW(dc, text.data(), static_cast<int>(text.size()), &bounds, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | alignment);
    SetTextColor(dc, previous_color);
    SetBkMode(dc, previous_mode);
    SelectObject(dc, previous_font);
}

COLORREF PreviewColor(const std::uint32_t rgb, const std::uint32_t opacity, const std::uint32_t background) noexcept {
    const auto blend = [&](const unsigned shift) {
        const auto foreground_component = (rgb >> shift) & 0xFFU;
        const auto background_component = (background >> shift) & 0xFFU;
        return (foreground_component * opacity + background_component * (100U - opacity)) / 100U;
    };
    return RGB(blend(16U), blend(8U), blend(0U));
}

void DrawOsdPreview(DialogState& state, const DRAWITEMSTRUCT& item) noexcept {
    auto bounds = item.rcItem;
    FillRect(item.hDC, &bounds, state.background_brush);
    InflateRect(&bounds, -Scale(state, 7), -Scale(state, 7));
    const auto monitor_brush = CreateSolidBrush(RGB(4, 7, 10));
    FillRect(item.hDC, &bounds, monitor_brush);
    DeleteObject(monitor_brush);

    std::vector<OsdDisplayItem> hardware_items;
    std::vector<OsdDisplayItem> fps_items;
    if (state.snapshot != nullptr) {
        for (auto& display_item : BuildOsdDisplayItems(*state.snapshot, state.draft)) {
            (display_item.fps ? fps_items : hardware_items).push_back(std::move(display_item));
        }
    }
    if (state.draft.fps_enabled && fps_items.empty()) {
        fps_items.push_back(OsdDisplayItem{kFpsSensorId, L"FPS 144", OsdHardwareGroup::fps, state.draft.fps_color_rgb, true});
        if (state.draft.fps_one_percent_low_enabled) {
            fps_items.push_back(OsdDisplayItem{kFpsOnePercentLowSensorId, L"1% Low 112", OsdHardwareGroup::fps, state.draft.fps_color_rgb, true});
        }
    }
    if (!state.draft.fps_separate_position) {
        hardware_items.insert(hardware_items.begin(), fps_items.begin(), fps_items.end());
        fps_items.clear();
    }

    const auto draw_surface = [&](const std::vector<OsdDisplayItem>& items, const OsdPosition position, const bool fps_surface) {
        if (items.empty()) return;
        const auto scale_percent = fps_surface ? state.draft.fps_scale_percent : state.draft.osd_scale_percent;
        const auto font_height = std::clamp(MulDiv(11, static_cast<int>(scale_percent), 100), 8, 22);
        const auto font = CreateFontW(-Scale(state, font_height), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        const auto previous_font = SelectObject(item.hDC, font);
        const auto previous_mode = SetBkMode(item.hDC, TRANSPARENT);
        const auto gap = std::clamp(Scale(state, static_cast<int>(state.draft.osd_spacing_px / 2U)), 1, Scale(state, 12));
        const auto line_height = Scale(state, font_height + 4);
        const auto graph_height = !fps_surface && state.draft.osd_graph_enabled ? Scale(state, 46) : 0;
        int surface_width = state.draft.osd_layout == OsdLayout::horizontal
            ? std::max(120, static_cast<int>(bounds.right - bounds.left) - Scale(state, 16))
            : Scale(state, 190);
        surface_width = std::min(surface_width, static_cast<int>(bounds.right - bounds.left) - Scale(state, 8));

        struct PreviewPlacement final {
            const OsdDisplayItem* item{};
            std::wstring text;
            int offset_x{};
            int row{};
        };
        std::vector<PreviewPlacement> placements;
        placements.reserve(items.size());
        const auto content_width = std::max(Scale(state, 40), surface_width - Scale(state, 12));
        int row{};
        int cursor_x{};
        OsdHardwareGroup previous_group = OsdHardwareGroup::other;
        bool first = true;
        for (const auto& display_item : items) {
            auto text = display_item.text;
            const auto group_changed = !first && display_item.group != previous_group;
            if (state.draft.osd_layout == OsdLayout::horizontal
                && state.draft.osd_group_separators && group_changed) {
                text = L"|  " + text;
            }

            SIZE size{};
            GetTextExtentPoint32W(item.hDC, text.data(), static_cast<int>(text.size()), &size);
            if (state.draft.osd_layout == OsdLayout::horizontal
                && cursor_x != 0 && cursor_x + size.cx > content_width) {
                ++row;
                cursor_x = 0;
                // A wrapped row is already visually separated, so do not begin it with a divider.
                text = display_item.text;
                GetTextExtentPoint32W(item.hDC, text.data(), static_cast<int>(text.size()), &size);
            }

            placements.push_back(PreviewPlacement{&display_item, std::move(text), cursor_x, row});
            if (state.draft.osd_layout == OsdLayout::horizontal) {
                cursor_x += std::min(static_cast<int>(size.cx), content_width) + gap;
            } else {
                ++row;
            }
            previous_group = display_item.group;
            first = false;
        }

        const auto row_count = state.draft.osd_layout == OsdLayout::horizontal
            ? (placements.empty() ? 0 : placements.back().row + 1)
            : static_cast<int>(placements.size());
        int surface_height = row_count * line_height
            + std::max(0, row_count - 1) * gap + Scale(state, 12) + graph_height;
        surface_height = std::min(surface_height, static_cast<int>(bounds.bottom - bounds.top) - Scale(state, 8));
        RECT surface{bounds.left + Scale(state, 5), bounds.top + Scale(state, 5), 0, 0};
        if (position == OsdPosition::top_right || position == OsdPosition::bottom_right) surface.left = bounds.right - surface_width - Scale(state, 5);
        if (position == OsdPosition::bottom_left || position == OsdPosition::bottom_right) surface.top = bounds.bottom - surface_height - Scale(state, 5);
        surface.right = surface.left + surface_width;
        surface.bottom = surface.top + surface_height;
        if (state.draft.osd_background) FillRect(item.hDC, &surface, state.surface_brush);

        for (const auto& placement : placements) {
            const auto& display_item = *placement.item;
            SetTextColor(item.hDC, PreviewColor(
                display_item.fps ? state.draft.fps_color_rgb : display_item.color_rgb,
                state.draft.osd_opacity_percent,
                0x04070AU));
            const auto x = surface.left + Scale(state, 6) + placement.offset_x;
            const auto y = surface.top + Scale(state, 4) + placement.row * (line_height + gap);
            RECT text_bounds{x, y, surface.right - Scale(state, 5), y + line_height};
            DrawTextW(item.hDC, placement.text.data(), static_cast<int>(placement.text.size()), &text_bounds,
                DT_SINGLELINE | DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
        }
        if (graph_height != 0) {
            const auto graph_top = surface.bottom - graph_height + Scale(state, 4);
            const auto grid_pen = CreatePen(PS_SOLID, 1, WinColor(state.palette.line));
            const auto old_pen = SelectObject(item.hDC, grid_pen);
            for (int grid{}; grid < 3; ++grid) {
                const auto gy = graph_top + grid * std::max(1, graph_height / 3);
                MoveToEx(item.hDC, surface.left + Scale(state, 6), gy, nullptr);
                LineTo(item.hDC, surface.right - Scale(state, 6), gy);
            }
            SelectObject(item.hDC, old_pen);
            DeleteObject(grid_pen);
            const auto graph_pen = CreatePen(PS_SOLID, Scale(state, static_cast<int>(state.draft.osd_graph_line_thickness_px)), WinColor(state.draft.osd_graph_colors_rgb[0]));
            const auto previous_pen = SelectObject(item.hDC, graph_pen);
            const auto left = surface.left + Scale(state, 6);
            const auto width = std::max(1, static_cast<int>(surface.right - left) - Scale(state, 6));
            for (int px{}; px < width; ++px) {
                const auto wave = std::sin(static_cast<double>(px) * 0.12) * static_cast<double>(graph_height) * 0.22;
                const auto gy = graph_top + graph_height / 2 - static_cast<int>(wave);
                if (px == 0) MoveToEx(item.hDC, left, gy, nullptr); else LineTo(item.hDC, left + px, gy);
            }
            SelectObject(item.hDC, previous_pen);
            DeleteObject(graph_pen);
        }
        SetBkMode(item.hDC, previous_mode);
        SelectObject(item.hDC, previous_font);
        DeleteObject(font);
    };

    draw_surface(hardware_items, state.draft.osd_position, false);
    draw_surface(fps_items, state.draft.fps_osd_position, true);
}

void DrawOwnerItem(DialogState& state, const DRAWITEMSTRUCT& item) noexcept {
    if (item.hDC == nullptr) return;
    const auto selected = (item.itemState & ODS_SELECTED) != 0U;
    const auto focused = (item.itemState & ODS_FOCUS) != 0U;
    const auto disabled = (item.itemState & ODS_DISABLED) != 0U;
    auto bounds = item.rcItem;
    std::wstring text;

    if (item.CtlType == ODT_STATIC && item.hwndItem == state.osd_preview) {
        DrawOsdPreview(state, item);
        return;
    }

    if (item.CtlType == ODT_TAB) {
        std::array<wchar_t, 128U> buffer{};
        TCITEMW tab{};
        tab.mask = TCIF_TEXT;
        tab.pszText = buffer.data();
        tab.cchTextMax = static_cast<int>(buffer.size());
        if (TabCtrl_GetItem(item.hwndItem, static_cast<int>(item.itemID), &tab)) text = buffer.data();
        FillRect(item.hDC, &bounds, selected ? state.surface_brush : state.background_brush);
        if (selected) {
            auto accent_line = bounds;
            accent_line.top = accent_line.bottom - Scale(state, 3);
            FillRect(item.hDC, &accent_line, state.accent_brush);
        }
        DrawControlText(state, item.hDC, text, bounds, WinColor(selected ? state.palette.accent : state.palette.muted), DT_CENTER);
        return;
    }

    if (item.CtlType == ODT_COMBOBOX || item.CtlType == ODT_LISTBOX) {
        if (item.itemID != static_cast<UINT>(-1)) {
            const auto length_message = item.CtlType == ODT_COMBOBOX ? CB_GETLBTEXTLEN : LB_GETTEXTLEN;
            const auto text_message = item.CtlType == ODT_COMBOBOX ? CB_GETLBTEXT : LB_GETTEXT;
            const auto length = SendMessageW(item.hwndItem, length_message, item.itemID, 0);
            if (length >= 0) {
                text.resize(static_cast<std::size_t>(length) + 1U);
                SendMessageW(item.hwndItem, text_message, item.itemID, reinterpret_cast<LPARAM>(text.data()));
                text.resize(static_cast<std::size_t>(length));
            }
        } else {
            std::array<wchar_t, 256U> buffer{};
            GetWindowTextW(item.hwndItem, buffer.data(), static_cast<int>(buffer.size()));
            text = buffer.data();
        }
        FillRect(item.hDC, &bounds, selected ? state.selection_brush : state.field_brush);
        DrawControlText(
            state,
            item.hDC,
            text,
            bounds,
            WinColor(disabled ? state.palette.disabled : selected ? state.palette.selection_text : state.palette.text),
            DT_LEFT);
        if (focused) FrameRect(item.hDC, &bounds, state.accent_brush);
        return;
    }

    if (item.CtlType == ODT_BUTTON && IsPushButton(state, item.hwndItem)) {
        std::array<wchar_t, 256U> buffer{};
        GetWindowTextW(item.hwndItem, buffer.data(), static_cast<int>(buffer.size()));
        text = buffer.data();
        FillRect(item.hDC, &bounds, state.background_brush);
        auto face = bounds;
        InflateRect(&face, -1, -1);
        const auto is_primary = GetDlgCtrlID(item.hwndItem) == kSave;
        FillRect(item.hDC, &face, selected ? state.selection_brush : is_primary ? state.accent_brush : focused ? state.hover_brush : state.surface_brush);
        FrameRect(item.hDC, &face, focused ? state.accent_brush : state.line_brush);
        DrawControlText(
            state,
            item.hDC,
            text,
            bounds,
            WinColor(disabled ? state.palette.disabled : is_primary ? state.palette.selection_text : state.palette.text),
            DT_CENTER);
        return;
    }
}

void StartSettingsTransfer(DialogState& state, const std::filesystem::path& path, const TransferKind kind) noexcept {
    if (state.transfer) return;
    try {
        auto job = std::make_shared<SettingsTransfer>();
        job->settings = state.draft;
        job->kind = kind;
        if (kind == TransferKind::export_diagnostics) {
            job->diagnostics.app_version = HARDWARESCOPE_VERSION;
            job->diagnostics.privileged_status = state.gaming.privileged_status;
            job->diagnostics.fps_status = state.gaming.capture_status;
            job->diagnostics.settings = state.draft;
            if (state.snapshot != nullptr) CopySnapshot(*state.snapshot, job->diagnostics.snapshot);
        }
        // The worker owns only a copied path and independent result, never the
        // dialog or HWND. Closing the dialog during I/O cannot dangle a callback.
        std::thread([job, path] {
            if (job->kind == TransferKind::export_diagnostics) {
                job->success = WriteDiagnosticsReport(path, job->diagnostics);
            } else {
                const SettingsStore store(path);
                job->success = job->kind == TransferKind::export_settings
                    ? store.Save(job->settings)
                    : store.Load(job->settings);
            }
            job->done.store(true, std::memory_order_release);
        }).detach();
        state.transfer = std::move(job);
        EnableWindow(state.import_settings, FALSE);
        EnableWindow(state.export_settings, FALSE);
        EnableWindow(state.export_diagnostics, FALSE);
        EnableWindow(GetDlgItem(state.window, kSave), FALSE);
        SetTimer(state.window, kSettingsTransferTimer, 100U, nullptr);
    } catch (...) {
        MessageBoxW(state.window, L"Could not start the file operation.", L"Settings", MB_OK | MB_ICONWARNING);
    }
}

} // namespace hardwarescope::settings_window_internal
