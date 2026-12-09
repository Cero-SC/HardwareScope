#include "hardwarescope/native_window.hpp"

#include "native_window_internal.hpp"

#include "hardwarescope/app_commands.hpp"
#include "hardwarescope/osd_model.hpp"
#include "hardwarescope/settings_window.hpp"
#include "hardwarescope/startup_registration.hpp"
#include "hardwarescope/update_prompt_window.hpp"

#include <dwmapi.h>
#include <shellapi.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <string>

namespace hardwarescope {
namespace {

using native_window_internal::IsIsolatedTest;
using native_window_internal::kSettingsWriteTimer;
using native_window_internal::kTrayIconGuid;
using native_window_internal::LoadHardwareScopeIcon;
using native_window_internal::SkippedUpdateVersion;

std::uint64_t CurrentUnixSeconds() noexcept {
    const auto count = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    return count > 0 ? static_cast<std::uint64_t>(count) : 0U;
}

bool SameVersion(const SemanticVersion& left, const SemanticVersion& right) noexcept {
    return left.major == right.major && left.minor == right.minor && left.patch == right.patch;
}

} // namespace
bool NativeWindow::AddTrayIcon() noexcept {
    if (tray_icon_added_ || window_ == nullptr) return tray_icon_added_;
    NOTIFYICONDATAW icon{};
    icon.cbSize = sizeof(icon);
    icon.hWnd = window_;
    icon.uID = 1U;
    icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_GUID | NIF_SHOWTIP;
    icon.uCallbackMessage = kTrayMessage;
    icon.hIcon = LoadHardwareScopeIcon(instance_, dpi_, SM_CXSMICON, SM_CYSMICON);
    if (icon.hIcon == nullptr) icon.hIcon = LoadIconW(instance_, MAKEINTRESOURCEW(101));
    icon.guidItem = kTrayIconGuid;
    static_cast<void>(wcscpy_s(icon.szTip, L"HardwareScope"));
    if (!Shell_NotifyIconW(NIM_ADD, &icon)) return false;
    icon.uVersion = NOTIFYICON_VERSION_4;
    static_cast<void>(Shell_NotifyIconW(NIM_SETVERSION, &icon));
    tray_icon_added_ = true;
    return true;
}

void NativeWindow::RemoveTrayIcon() noexcept {
    tray_panel_.Hide();
    if (!tray_icon_added_) return;
    NOTIFYICONDATAW icon{};
    icon.cbSize = sizeof(icon);
    icon.hWnd = window_;
    icon.uID = 1U;
    icon.uFlags = NIF_GUID;
    icon.guidItem = kTrayIconGuid;
    static_cast<void>(Shell_NotifyIconW(NIM_DELETE, &icon));
    tray_icon_added_ = false;
}

void NativeWindow::MinimizeToTray() noexcept {
    static_cast<void>(AddTrayIcon());
    tray_panel_.Hide();
    ShowWindow(window_, SW_HIDE);
}

void NativeWindow::RestoreFromTray() noexcept {
    tray_panel_.Hide();
    if (IsIconic(window_)) ShowWindow(window_, SW_RESTORE);
    else ShowWindow(window_, SW_SHOW);
    static_cast<void>(SetForegroundWindow(window_));
}

void NativeWindow::ShowTrayMenu() noexcept {
    tray_panel_.Hide();
    const auto menu = CreatePopupMenu();
    if (menu == nullptr) return;
    static_cast<void>(AppendMenuW(menu, MF_STRING, kCommandOpen, L"Open HardwareScope"));
    if (pending_update_) {
        wchar_t update_text[96]{};
        static_cast<void>(swprintf_s(
            update_text,
            L"Install update %u.%u.%u…",
            pending_update_->manifest.version.major,
            pending_update_->manifest.version.minor,
            pending_update_->manifest.version.patch));
        static_cast<void>(AppendMenuW(menu, MF_STRING, kCommandInstallUpdate, update_text));
    }
    static_cast<void>(AppendMenuW(menu, MF_STRING | (settings_.show_osd ? MF_CHECKED : MF_UNCHECKED), kCommandToggleOsd, L"Show on-screen display"));
    if (settings_.osd_hotkey_enabled && !osd_hotkey_registered_) {
        static_cast<void>(AppendMenuW(menu, MF_STRING | MF_DISABLED, 0U, L"Ctrl+Shift+O unavailable (shortcut conflict)"));
    }
    static_cast<void>(AppendMenuW(menu, MF_STRING | (session_recorder_.Recording() ? MF_CHECKED : MF_UNCHECKED),
        kCommandToggleRecording, session_recorder_.Recording() ? L"Stop session recording" : L"Start 15-minute session recording"));
    static_cast<void>(AppendMenuW(menu, MF_STRING, kCommandOpenRecordings, L"Open session recordings"));
    const auto monitoring = sensor_worker_.Status();
    if (monitoring.game_application[0] != L'\0') {
        std::wstring save_profile = L"Save overlay preset for ";
        save_profile += monitoring.game_application.data();
        static_cast<void>(AppendMenuW(menu, MF_STRING, kCommandSaveGameProfile, save_profile.c_str()));
        if (FindGameProfile(game_profiles_, game_profile_count_, monitoring.game_application.data()) != nullptr) {
            std::wstring remove_profile = L"Remove overlay preset for ";
            remove_profile += monitoring.game_application.data();
            static_cast<void>(AppendMenuW(menu, MF_STRING, kCommandRemoveGameProfile, remove_profile.c_str()));
        }
    }
    static_cast<void>(AppendMenuW(menu, MF_STRING, kCommandResetMinMax, L"Reset Min/Max"));
    static_cast<void>(AppendMenuW(menu, MF_STRING, kCommandSettings, L"Settings…"));
    static_cast<void>(AppendMenuW(menu, MF_SEPARATOR, 0U, nullptr));
    static_cast<void>(AppendMenuW(menu, MF_STRING, kCommandExit, L"Exit"));
    POINT cursor{};
    static_cast<void>(GetCursorPos(&cursor));
    static_cast<void>(SetForegroundWindow(window_));
    const auto command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, cursor.x, cursor.y, 0, window_, nullptr);
    DestroyMenu(menu);
    if (command != 0) HandleCommand(command);
    static_cast<void>(PostMessageW(window_, WM_NULL, 0, 0));
}

void NativeWindow::HandleCommand(const int command, const bool use_settings_game) noexcept {
    if (command == kCommandOpen) RestoreFromTray();
    else if (command == kCommandInstallUpdate) PromptForPendingUpdate();
    else if (command == kCommandSettings) ShowSettings();
    else if (command == kCommandResetMinMax) {
        sensor_worker_.RequestMinMaxReset();
    }
    else if (command == kCommandToggleOsd) {
        ToggleOsdVisibility();
    } else if (command == kCommandToggleRecording) {
        if (session_recorder_.Recording()) {
            session_recorder_.Stop();
            const auto path = session_recorder_.LastPath();
            auto message = path.empty()
                ? std::wstring{L"The recording is finishing on the background writer."}
                : L"The bounded CSV recording is finishing at:\n\n" + path.wstring();
            if (session_recorder_.DroppedSnapshots() != 0U) {
                message += L"\n\nStorage could not keep up; "
                    + std::to_wstring(session_recorder_.DroppedSnapshots()) + L" snapshots were dropped rather than blocking monitoring.";
            }
            ShowUpdateNoticeWindow(window_, instance_, settings_, L"Session recording stopped", message.c_str());
        } else {
            const auto monitoring = sensor_worker_.Status();
            SessionRecordingOptions options{};
            options.include_frame_samples = EffectiveSettings().record_frame_samples;
            options.target_frames_per_second = EffectiveSettings().target_frames_per_second;
            options.process_id = monitoring.game_process_id;
            options.application = monitoring.game_application;
            if (session_recorder_.Start(SessionRecorder::DefaultDirectory(), options)) {
            SetTimer(window_, kSettingsWriteTimer, 1'000U, nullptr);
            ShowUpdateNoticeWindow(window_, instance_, settings_, L"Session recording is starting",
                options.include_frame_samples
                    ? L"HardwareScope is opening compatible sensor CSV plus a versioned per-frame stream and replay metadata on a background thread. Recording stops after 15 minutes or 64 MB, whichever comes first."
                    : L"HardwareScope is opening a compatible sensor CSV on a background thread. Enable per-frame hitch data in Gaming settings when you need replayable frame context. Recording stops after 15 minutes or 64 MB.");
            } else {
                ShowUpdateNoticeWindow(window_, instance_, settings_, L"Session recording could not start",
                    L"HardwareScope could not prepare the Documents\\HardwareScope Sessions folder.", true);
            }
        }
        InvalidateRect(window_, nullptr, FALSE);
    } else if (command == kCommandOpenRecordings) {
        const auto directory = SessionRecorder::DefaultDirectory();
        static_cast<void>(ShellExecuteW(window_, L"open", directory.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    } else if (command == kCommandSaveGameProfile) {
        const auto monitoring = sensor_worker_.Status();
        const auto* const application = use_settings_game
            ? settings_game_application_.data() : monitoring.game_application.data();
        const auto profile = GameOverlayProfile::Capture(application,
            use_settings_game ? settings_ : EffectiveSettings());
        if (UpsertGameProfile(game_profiles_, game_profile_count_, profile)) {
            game_profile_writer_.Request(game_profiles_, game_profile_count_);
            SetTimer(window_, kSettingsWriteTimer, 1'000U, nullptr);
            RefreshGameProfile(true);
            ShowUpdateNoticeWindow(window_, instance_, settings_, L"Game preset saved",
                L"This game's overlay sensors, graph, layout and positions will be applied automatically when it is detected.");
        } else {
            ShowUpdateNoticeWindow(window_, instance_, settings_, L"Game preset could not be saved",
                L"The preset store is full or could not be written.", true);
        }
    } else if (command == kCommandRemoveGameProfile) {
        const auto monitoring = sensor_worker_.Status();
        const auto* const application = use_settings_game
            ? settings_game_application_.data() : monitoring.game_application.data();
        if (RemoveGameProfile(game_profiles_, game_profile_count_, application)) {
            game_profile_writer_.Request(game_profiles_, game_profile_count_);
            SetTimer(window_, kSettingsWriteTimer, 1'000U, nullptr);
            RefreshGameProfile(true);
            ShowUpdateNoticeWindow(window_, instance_, settings_, L"Game preset removed",
                L"The global overlay configuration is active again.");
        }
    } else if (command == kCommandExit) {
        static_cast<void>(PostMessageW(window_, WM_CLOSE, 0, 0));
    }
}

void NativeWindow::ShowSettings() noexcept {
    auto updated = settings_;
    graph_window_.CapturePlacement(updated);
    snapshots_.ReadLatest(ui_snapshot_);
    const auto monitoring = sensor_worker_.Status();
    GamingSettingsContext gaming{};
    gaming.selected_game = monitoring.game_application.data();
    static_cast<void>(wcsncpy_s(settings_game_application_.data(), settings_game_application_.size(),
        monitoring.game_application.data(), _TRUNCATE));
    gaming.preset_active = game_profile_active_;
    gaming.recording = session_recorder_.Recording();
    gaming.recording_directory = SessionRecorder::DefaultDirectory().wstring();
    switch (monitoring.fps) {
    case FpsCaptureState::disabled: gaming.capture_status = L"disabled"; break;
    case FpsCaptureState::looking_for_game: gaming.capture_status = L"looking for game"; break;
    case FpsCaptureState::waiting_for_frames: gaming.capture_status = L"waiting / unavailable"; break;
    case FpsCaptureState::live: gaming.capture_status = L"live"; break;
    }
    switch (sensor_worker_.PrivilegedStatus()) {
    case PrivilegedSensorStatus::service_connected: gaming.privileged_status = L"service connected"; break;
    case PrivilegedSensorStatus::direct_access: gaming.privileged_status = L"direct access"; break;
    case PrivilegedSensorStatus::starting: gaming.privileged_status = L"starting"; break;
    case PrivilegedSensorStatus::unavailable: gaming.privileged_status = L"unavailable"; break;
    }
    if (!ShowSettingsWindow(window_, updated, ui_snapshot_, gaming)) return;
    const auto hotkey_was_enabled = settings_.osd_hotkey_enabled;
    settings_ = updated;
    if (hotkey_was_enabled != settings_.osd_hotkey_enabled) {
        if (osd_hotkey_registered_) {
            UnregisterHotKey(window_, kOsdVisibilityHotkey);
            osd_hotkey_registered_ = false;
        }
        if (settings_.osd_hotkey_enabled) {
            osd_hotkey_registered_ = RegisterHotKey(
                window_, kOsdVisibilityHotkey, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, 'O') != FALSE;
            if (!osd_hotkey_registered_) {
                ShowUpdateNoticeWindow(window_, instance_, settings_, L"Overlay shortcut unavailable",
                    L"Ctrl+Shift+O is already registered by another application. Choose a different shortcut there or disable this HardwareScope option.", true);
            }
        }
    }
    palette_ = PaletteFor(settings_.theme, settings_.text_color_rgb, settings_.high_contrast || SystemHighContrastEnabled());
    SaveSettings();
    if (!IsIsolatedTest()) static_cast<void>(ApplyStartupRegistration(settings_.start_with_windows, settings_.start_minimized));
    RefreshGameProfile(true);
    osd_window_.ApplySettings(EffectiveSettings());
    fps_osd_window_.ApplySettings(EffectiveSettings());
    graph_window_.ApplySettings(EffectiveSettings());
    tray_panel_.ApplySettings(settings_);
    sensor_worker_.ConfigureInterval(std::chrono::milliseconds{settings_.refresh_interval_ms});
    sensor_worker_.ConfigureFps(
        settings_.fps_enabled,
        settings_.fps_game_only,
        settings_.fps_refresh_interval_ms,
        settings_.fps_smoothing_interval_ms);
    sensor_worker_.ConfigureMinMaxReset(
        settings_.reset_min_max_on_game_launch,
        settings_.reset_min_max_interval_minutes);
    if (!suspended_) sensor_worker_.Start(std::chrono::milliseconds{settings_.refresh_interval_ms});
    ScheduleAutomaticUpdateCheck();
    DiscardDeviceResources();
    ApplyDwmAppearance();
    InvalidateRect(window_, nullptr, FALSE);
}

void NativeWindow::ShowFirstRunSetup() noexcept {
    constexpr int use_recommended = 4'001;
    constexpr int customize = 4'002;
    constexpr TASKDIALOG_BUTTON buttons[]{
        {use_recommended, L"Use recommended settings\nFavorites, stable updates, game-only FPS, and a balanced 750 ms hardware refresh."},
        {customize, L"Customize settings\nChoose appearance, accessibility, monitoring, and on-screen-display options."},
    };
    TASKDIALOGCONFIG configuration{};
    configuration.cbSize = sizeof(configuration);
    configuration.hwndParent = window_;
    configuration.dwFlags = TDF_USE_COMMAND_LINKS | TDF_POSITION_RELATIVE_TO_WINDOW | TDF_SIZE_TO_CONTENT;
    configuration.pszWindowTitle = L"Welcome to HardwareScope";
    configuration.pszMainIcon = TD_INFORMATION_ICON;
    configuration.pszMainInstruction = L"Set up HardwareScope";
    SensorSnapshot detected{};
    snapshots_.ReadLatest(detected);
    std::wstring setup_content = L"Start with the recommended lightweight configuration or review every option now. ";
    if (detected.sequence == 0U) {
        setup_content += L"Monitoring is still starting; detected readings will appear automatically.";
    } else {
        const auto available = static_cast<unsigned>(std::count_if(
            detected.sensors.begin(), detected.sensors.begin() + detected.count,
            [](const SensorValue& sensor) { return sensor.available; }));
        setup_content += L"HardwareScope has already found " + std::to_wstring(available) + L" live readings on this system.";
    }
    setup_content += L" You can change these choices later from Settings.";
    configuration.pszContent = setup_content.c_str();
    configuration.cButtons = static_cast<UINT>(std::size(buttons));
    configuration.pButtons = buttons;
    configuration.nDefaultButton = use_recommended;

    int selected = use_recommended;
    using TaskDialogIndirectFunction = HRESULT(WINAPI*)(const TASKDIALOGCONFIG*, int*, int*, BOOL*);
    auto controls = GetModuleHandleW(L"comctl32.dll");
    if (controls == nullptr) controls = LoadLibraryW(L"comctl32.dll");
    const auto task_dialog = controls == nullptr
        ? nullptr
        : reinterpret_cast<TaskDialogIndirectFunction>(GetProcAddress(controls, "TaskDialogIndirect"));
    if (task_dialog == nullptr || FAILED(task_dialog(&configuration, &selected, nullptr, nullptr))) {
        selected = MessageBoxW(
            window_,
            L"Use HardwareScope's recommended lightweight settings?\n\nChoose No to open Settings and customize the app.",
            L"Welcome to HardwareScope",
            MB_YESNO | MB_ICONINFORMATION) == IDNO
            ? customize
            : use_recommended;
    }

    settings_.onboarding_completed = true;
    first_run_ = false;
    SaveSettings();
    if (selected == customize) ShowSettings();
    else {
        ScheduleAutomaticUpdateCheck();
        const auto* const workflow = osd_hotkey_registered_
            ? L"Use Search to find a reading, press F to Favorite it, and press Space to add it to the on-screen display. Ctrl+Shift+O toggles the overlay from any application."
            : L"Use Search to find a reading, press F to Favorite it, and press Space to add it to the on-screen display. Ctrl+Shift+O is unavailable because another application registered it.";
        ShowUpdateNoticeWindow(window_, instance_, settings_, L"Monitoring is ready", workflow);
    }
}

void NativeWindow::ScheduleAutomaticUpdateCheck(const std::uint32_t default_delay_ms) noexcept {
    KillTimer(window_, kStartupUpdateTimer);
    if (!settings_.automatic_updates) return;
    const auto now = CurrentUnixSeconds();
    auto delay = static_cast<std::uint64_t>(default_delay_ms);
    if (settings_.update_snooze_until_unix_seconds > now) {
        const auto seconds = settings_.update_snooze_until_unix_seconds - now;
        delay = std::clamp<std::uint64_t>(seconds * 1'000ULL, 1'000ULL, static_cast<std::uint64_t>(UINT_MAX));
    }
    static_cast<void>(SetTimer(window_, kStartupUpdateTimer, static_cast<UINT>(delay), nullptr));
}

bool NativeWindow::ShowUpdateNotification(const UpdateCompletion& completion) noexcept {
    if (!AddTrayIcon()) return false;
    NOTIFYICONDATAW icon{};
    icon.cbSize = sizeof(icon);
    icon.hWnd = window_;
    icon.uID = 1U;
    icon.uFlags = NIF_INFO | NIF_GUID;
    icon.guidItem = kTrayIconGuid;
    static_cast<void>(wcscpy_s(icon.szInfoTitle, L"HardwareScope update available"));
    static_cast<void>(swprintf_s(
        icon.szInfo,
        L"Version %u.%u.%u is available. Click here to update or choose a reminder time.",
        completion.manifest.version.major,
        completion.manifest.version.minor,
        completion.manifest.version.patch));
    icon.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND | NIIF_RESPECT_QUIET_TIME;
    return Shell_NotifyIconW(NIM_MODIFY, &icon) != FALSE;
}

void NativeWindow::PromptForPendingUpdate() noexcept {
    if (!pending_update_) return;
    const auto completion = *pending_update_;
    pending_update_.reset();
    PromptForUpdate(completion);
}

void NativeWindow::PromptForUpdate(const UpdateCompletion& completion) noexcept {
    const auto popup = GetLastActivePopup(window_);
    const auto choice = ShowUpdatePromptWindow(popup, instance_, completion.manifest, settings_);
    if (choice.action == UpdatePromptAction::remind_later) {
        settings_.update_snooze_until_unix_seconds = CurrentUnixSeconds()
            + static_cast<std::uint64_t>(choice.delay.count());
        settings_.skipped_update_major = 0U;
        settings_.skipped_update_minor = 0U;
        settings_.skipped_update_patch = 0U;
        SaveSettings();
        ScheduleAutomaticUpdateCheck();
        return;
    }
    if (choice.action == UpdatePromptAction::skip_version) {
        settings_.update_snooze_until_unix_seconds = CurrentUnixSeconds() + 24ULL * 60ULL * 60ULL;
        settings_.skipped_update_major = completion.manifest.version.major;
        settings_.skipped_update_minor = completion.manifest.version.minor;
        settings_.skipped_update_patch = completion.manifest.version.patch;
        SaveSettings();
        ScheduleAutomaticUpdateCheck();
        return;
    }
    settings_.update_snooze_until_unix_seconds = 0U;
    settings_.skipped_update_major = 0U;
    settings_.skipped_update_minor = 0U;
    settings_.skipped_update_patch = 0U;
    SaveSettings();

    if (!BeginNativeUpdateDownload(window_, completion.manifest)) {
        ShowUpdateNoticeWindow(popup, instance_, settings_, L"Update busy",
            L"Another update operation is running. Please try again shortly.", true);
    } else if (popup != nullptr && popup != window_) {
        if (const auto button = GetDlgItem(popup, kSettingsCheckUpdatesCommand); button != nullptr) {
            EnableWindow(button, FALSE);
            SetWindowTextW(button, L"Downloading update...");
        }
    }
}

void NativeWindow::InstallVerifiedUpdate(const UpdateCompletion& completion) noexcept {
    const auto popup = GetLastActivePopup(window_);
    if (completion.installer.empty()) return;
    std::array<wchar_t, 32'768U> module_path{};
    const auto length = GetModuleFileNameW(nullptr, module_path.data(), static_cast<DWORD>(module_path.size()));
    if (length == 0U || length >= module_path.size()) {
        ShowUpdateNoticeWindow(
            popup, instance_, settings_,
            L"Update could not start",
            L"The verified update could not be handed to Setup. Nothing was changed.",
            true);
        return;
    }
    const std::filesystem::path application{module_path.data()};
    auto updater = application.parent_path() / L"HardwareScopeUpdater.exe";
    if (!std::filesystem::exists(updater)) updater = application.parent_path() / L"HardwareScopeNativeUpdater.exe";
    if (!LaunchUpdateHandoff(updater, completion.installer, completion.manifest, GetCurrentProcessId(), application)) {
        ShowUpdateNoticeWindow(
            popup, instance_, settings_,
            L"Update could not start",
            L"The verified update could not be handed to Setup. Nothing was changed.",
            true);
        return;
    }
    if (popup != nullptr && popup != window_) static_cast<void>(PostMessageW(popup, WM_CLOSE, 0U, 0));
    static_cast<void>(PostMessageW(window_, WM_CLOSE, 0U, 0));
}

void NativeWindow::HandleUpdateCompletion(const UpdateCompletion& completion) noexcept {
    const auto popup = GetLastActivePopup(window_);
    if (popup != nullptr && popup != window_) {
        if (const auto button = GetDlgItem(popup, kSettingsCheckUpdatesCommand); button != nullptr) {
            EnableWindow(button, TRUE);
            SetWindowTextW(button, L"Check for updates");
        }
    }
    if (completion.status == UpdateCompletionStatus::ready) {
        InstallVerifiedUpdate(completion);
        return;
    }
    if (completion.status == UpdateCompletionStatus::failed) {
        if (!completion.automatic) {
            wchar_t message[256]{};
            static_cast<void>(swprintf_s(message, L"HardwareScope could not verify an update. Nothing was installed.\n\nWindows error: %u", completion.system_error));
            ShowUpdateNoticeWindow(
                popup, instance_, settings_,
                L"Update check failed",
                message,
                true);
        }
        return;
    }
    if (completion.status == UpdateCompletionStatus::current) {
        if (completion.automatic) {
            if (const auto skipped = SkippedUpdateVersion(settings_); skipped && SameVersion(*skipped, completion.manifest.version)) {
                settings_.update_snooze_until_unix_seconds = CurrentUnixSeconds() + 24ULL * 60ULL * 60ULL;
                SaveSettings();
                ScheduleAutomaticUpdateCheck();
            }
        }
        if (!completion.automatic) {
            ShowUpdateNoticeWindow(
                popup, instance_, settings_,
                L"HardwareScope is up to date",
                L"You already have the newest verified stable release.");
        }
        return;
    }

    if (completion.automatic) {
        pending_update_ = completion;
        settings_.update_snooze_until_unix_seconds = CurrentUnixSeconds() + 24ULL * 60ULL * 60ULL;
        SaveSettings();
        ScheduleAutomaticUpdateCheck();
        static_cast<void>(ShowUpdateNotification(completion));
        return;
    }
    pending_update_.reset();
    PromptForUpdate(completion);
}

void NativeWindow::ApplyDwmAppearance() noexcept {
    constexpr DWORD immersive_dark_mode_attribute = 20;
    constexpr DWORD corner_preference_attribute = 33;
    constexpr DWORD rounded_corner_preference = 2;
    const BOOL dark = settings_.theme != Theme::light ? TRUE : FALSE;
    static_cast<void>(DwmSetWindowAttribute(window_, immersive_dark_mode_attribute, &dark, sizeof(dark)));
    static_cast<void>(DwmSetWindowAttribute(window_, corner_preference_attribute, &rounded_corner_preference, sizeof(rounded_corner_preference)));
}

} // namespace hardwarescope
