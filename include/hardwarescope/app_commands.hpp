#pragma once

namespace hardwarescope {

constexpr int kCommandOpen = 1'001;
constexpr int kCommandToggleOsd = 1'002;
constexpr int kCommandExit = 1'003;
constexpr int kCommandSettings = 1'004;
constexpr int kCommandInstallUpdate = 1'005;
constexpr int kCommandResetMinMax = 1'006;
constexpr int kOsdVisibilityHotkey = 1'007;
constexpr int kCommandToggleRecording = 1'008;
constexpr int kCommandOpenRecordings = 1'009;
constexpr int kCommandSaveGameProfile = 1'010;
constexpr int kCommandRemoveGameProfile = 1'011;
constexpr int kSettingsCheckUpdatesCommand = 3;
constexpr int kSettingsExportCommand = 4;
constexpr int kSettingsImportCommand = 5;
constexpr int kSettingsResetMinMaxCommand = 6;
constexpr int kSettingsExportDiagnosticsCommand = 7;
constexpr int kSettingsSensorListControl = 20;
constexpr int kUpdateNowButton = 1'001;
constexpr int kUpdateLaterButton = 1'002;
constexpr int kUpdateIn24HoursRadio = 2'001;
constexpr int kUpdateIn3DaysRadio = 2'002;
constexpr int kUpdateIn1WeekRadio = 2'003;
constexpr int kSkipUpdateRadio = 2'004;
constexpr unsigned int kQueryTooltipVisibleMessage = 0x8000U + 60U;
constexpr unsigned int kArmTooltipTestMessage = 0x8000U + 61U;
constexpr unsigned int kQueryPaintP95Message = 0x8000U + 62U;
constexpr unsigned int kDisableAutomaticUpdateTestMessage = 0x8000U + 63U;
constexpr unsigned int kQuerySensorWorkerRunningMessage = 0x8000U + 64U;
constexpr unsigned int kQueryResumeWaitingMessage = 0x8000U + 65U;
constexpr unsigned int kRestoreTrayIconTestMessage = 0x8000U + 66U;
constexpr unsigned int kQueryTrayIconAddedMessage = 0x8000U + 67U;
constexpr unsigned int kApplyMainDpiTestMessage = 0x8000U + 68U;
constexpr unsigned int kApplySettingsDpiTestMessage = 0x8000U + 69U;
constexpr unsigned int kQuerySnapshotSequenceMessage = 0x8000U + 70U;
constexpr unsigned int kShowUpdatePromptTestMessage = 0x8000U + 71U;
constexpr unsigned int kQueueAutomaticUpdateNotificationTestMessage = 0x8000U + 72U;
constexpr unsigned int kSelectSettingsTabTestMessage = 0x8000U + 73U;
constexpr unsigned int kConfigureOsdGraphTestMessage = 0x8000U + 74U;
constexpr unsigned int kGraphWindowClosedMessage = 0x8000U + 75U;
constexpr unsigned int kGraphWindowPlacementChangedMessage = 0x8000U + 76U;
constexpr unsigned int kConfigureFloatingGraphTestMessage = 0x8000U + 77U;
constexpr unsigned int kToggleTrayPanelTestMessage = 0x8000U + 78U;
constexpr unsigned int kQueryTrayPanelVisibleMessage = 0x8000U + 79U;
constexpr unsigned int kQueryUpdatePromptChoicesMessage = 0x8000U + 80U;
constexpr unsigned int kQueryUpdatePromptSelectionMessage = 0x8000U + 81U;
constexpr unsigned int kConfigurePausedFrameGraphTestMessage = 0x8000U + 82U;

} // namespace hardwarescope
