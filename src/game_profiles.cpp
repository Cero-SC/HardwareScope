#include "hardwarescope/game_profiles.hpp"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <fstream>
#include <type_traits>

namespace hardwarescope {
namespace {
constexpr std::uint32_t kMagic = 0x46505348U; // HSPF
constexpr std::uint32_t kVersion = 1U;
#pragma pack(push, 1)
struct DiskProfile final {
    std::array<wchar_t, 64U> application{};
    std::uint8_t osd_position{};
    std::uint8_t osd_layout{};
    std::uint8_t fps_separate_position{};
    std::uint8_t fps_osd_position{};
    std::uint8_t graph_enabled{};
    std::uint8_t frame_budget_guide_enabled{};
    std::uint16_t target_frames_per_second{};
    std::array<std::uint64_t, AppSettings::kMaximumPinnedSensors> pinned_sensor_ids{};
    std::uint32_t pinned_sensor_count{};
    std::array<std::uint64_t, AppSettings::kMaximumGraphSensors> graph_sensor_ids{};
    std::uint32_t graph_sensor_count{};
};
#pragma pack(pop)
struct Header final {
    std::uint32_t magic{kMagic};
    std::uint32_t version{kVersion};
    std::uint32_t record_size{sizeof(DiskProfile)};
    std::uint32_t count{};
};
static_assert(std::is_trivially_copyable_v<GameOverlayProfile>);

DiskProfile ToDisk(const GameOverlayProfile& profile) noexcept {
    return DiskProfile{
        .application = profile.application,
        .osd_position = static_cast<std::uint8_t>(profile.osd_position),
        .osd_layout = static_cast<std::uint8_t>(profile.osd_layout),
        .fps_separate_position = static_cast<std::uint8_t>(profile.fps_separate_position),
        .fps_osd_position = static_cast<std::uint8_t>(profile.fps_osd_position),
        .graph_enabled = static_cast<std::uint8_t>(profile.graph_enabled),
        .frame_budget_guide_enabled = static_cast<std::uint8_t>(profile.frame_budget_guide_enabled),
        .target_frames_per_second = static_cast<std::uint16_t>(std::min(profile.target_frames_per_second, 1'000U)),
        .pinned_sensor_ids = profile.pinned_sensor_ids,
        .pinned_sensor_count = profile.pinned_sensor_count,
        .graph_sensor_ids = profile.graph_sensor_ids,
        .graph_sensor_count = profile.graph_sensor_count,
    };
}

GameOverlayProfile FromDisk(const DiskProfile& disk) noexcept {
    GameOverlayProfile profile{};
    profile.application = disk.application;
    profile.application.back() = L'\0';
    profile.osd_position = disk.osd_position <= static_cast<std::uint8_t>(OsdPosition::bottom_right)
        ? static_cast<OsdPosition>(disk.osd_position) : OsdPosition::top_left;
    profile.osd_layout = disk.osd_layout <= static_cast<std::uint8_t>(OsdLayout::horizontal)
        ? static_cast<OsdLayout>(disk.osd_layout) : OsdLayout::vertical;
    profile.fps_separate_position = disk.fps_separate_position != 0U;
    profile.fps_osd_position = disk.fps_osd_position <= static_cast<std::uint8_t>(OsdPosition::bottom_right)
        ? static_cast<OsdPosition>(disk.fps_osd_position) : OsdPosition::top_right;
    profile.graph_enabled = disk.graph_enabled != 0U;
    profile.frame_budget_guide_enabled = disk.frame_budget_guide_enabled != 0U;
    profile.target_frames_per_second = std::clamp<std::uint32_t>(
        disk.target_frames_per_second == 0U ? 60U : disk.target_frames_per_second, 15U, 1'000U);
    profile.pinned_sensor_ids = disk.pinned_sensor_ids;
    profile.pinned_sensor_count = std::min<std::uint32_t>(disk.pinned_sensor_count, AppSettings::kMaximumPinnedSensors);
    profile.graph_sensor_ids = disk.graph_sensor_ids;
    profile.graph_sensor_count = std::min<std::uint32_t>(disk.graph_sensor_count, AppSettings::kMaximumGraphSensors);
    return profile;
}
}

GameOverlayProfile GameOverlayProfile::Capture(const wchar_t* const application, const AppSettings& settings) noexcept {
    GameOverlayProfile result{};
    if (application != nullptr) static_cast<void>(wcsncpy_s(result.application.data(), result.application.size(), application, _TRUNCATE));
    result.osd_position = settings.osd_position;
    result.osd_layout = settings.osd_layout;
    result.fps_separate_position = settings.fps_separate_position;
    result.fps_osd_position = settings.fps_osd_position;
    result.graph_enabled = settings.osd_graph_enabled;
    result.frame_budget_guide_enabled = settings.frame_budget_guide_enabled;
    result.target_frames_per_second = settings.target_frames_per_second;
    result.pinned_sensor_ids = settings.pinned_sensor_ids;
    result.pinned_sensor_count = settings.pinned_sensor_count;
    result.graph_sensor_ids = settings.osd_graph_sensor_ids;
    result.graph_sensor_count = settings.osd_graph_sensor_count;
    return result;
}

void GameOverlayProfile::Apply(AppSettings& settings) const noexcept {
    settings.osd_position = osd_position;
    settings.osd_layout = osd_layout;
    settings.fps_separate_position = fps_separate_position;
    settings.fps_osd_position = fps_osd_position;
    settings.osd_graph_enabled = graph_enabled;
    settings.frame_budget_guide_enabled = frame_budget_guide_enabled;
    settings.target_frames_per_second = target_frames_per_second;
    settings.pinned_sensor_ids = pinned_sensor_ids;
    settings.pinned_sensor_count = pinned_sensor_count;
    settings.osd_graph_sensor_ids = graph_sensor_ids;
    settings.osd_graph_sensor_count = graph_sensor_count;
    settings.Normalize();
}

bool GameOverlayProfile::Matches(const wchar_t* const candidate) const noexcept {
    return candidate != nullptr && *candidate != L'\0' && _wcsicmp(application.data(), candidate) == 0;
}

std::filesystem::path GameProfileStore::DefaultPath() noexcept {
    PWSTR local_app_data{};
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &local_app_data))) return {};
    std::filesystem::path result{local_app_data};
    CoTaskMemFree(local_app_data);
    result /= L"HardwareScope";
    result /= L"game-profiles-v1.bin";
    return result;
}

bool GameProfileStore::Load(std::array<GameOverlayProfile, kMaximumProfiles>& profiles, std::uint32_t& count) const noexcept {
    count = 0U;
    try {
        std::ifstream stream(path_, std::ios::binary);
        Header header{};
        if (!stream.read(reinterpret_cast<char*>(&header), sizeof(header)) || header.magic != kMagic
            || header.version != kVersion || header.record_size != sizeof(DiskProfile)
            || header.count > profiles.size()) return false;
        for (std::uint32_t index{}; index < header.count; ++index) {
            DiskProfile disk{};
            if (!stream.read(reinterpret_cast<char*>(&disk), sizeof(disk))) return false;
            profiles[index] = FromDisk(disk);
        }
        count = header.count;
        return true;
    } catch (...) {
        count = 0U;
        return false;
    }
}

bool GameProfileStore::Save(const std::array<GameOverlayProfile, kMaximumProfiles>& profiles, const std::uint32_t count) const noexcept {
    try {
        if (path_.empty() || count > profiles.size()) return false;
        std::filesystem::create_directories(path_.parent_path());
        auto temporary = path_;
        temporary += L".tmp";
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        const Header header{.count = count};
        stream.write(reinterpret_cast<const char*>(&header), sizeof(header));
        for (std::uint32_t index{}; index < count; ++index) {
            const auto disk = ToDisk(profiles[index]);
            stream.write(reinterpret_cast<const char*>(&disk), sizeof(disk));
        }
        stream.flush();
        if (!stream) return false;
        stream.close();
        if (!MoveFileExW(temporary.c_str(), path_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            DeleteFileW(temporary.c_str());
            return false;
        }
        return true;
    } catch (...) {
        return false;
    }
}

const GameOverlayProfile* FindGameProfile(
    const std::array<GameOverlayProfile, GameProfileStore::kMaximumProfiles>& profiles,
    const std::uint32_t count,
    const wchar_t* const application) noexcept {
    const auto end = profiles.begin() + std::min<std::size_t>(count, profiles.size());
    const auto found = std::find_if(profiles.begin(), end, [application](const GameOverlayProfile& profile) {
        return profile.Matches(application);
    });
    return found == end ? nullptr : &*found;
}

bool UpsertGameProfile(
    std::array<GameOverlayProfile, GameProfileStore::kMaximumProfiles>& profiles,
    std::uint32_t& count,
    const GameOverlayProfile& profile) noexcept {
    for (std::uint32_t index{}; index < count; ++index) {
        if (profiles[index].Matches(profile.application.data())) {
            profiles[index] = profile;
            return true;
        }
    }
    if (count >= profiles.size() || profile.application[0] == L'\0') return false;
    profiles[count++] = profile;
    return true;
}

bool RemoveGameProfile(
    std::array<GameOverlayProfile, GameProfileStore::kMaximumProfiles>& profiles,
    std::uint32_t& count,
    const wchar_t* const application) noexcept {
    for (std::uint32_t index{}; index < count; ++index) {
        if (!profiles[index].Matches(application)) continue;
        std::move(profiles.begin() + index + 1U, profiles.begin() + count, profiles.begin() + index);
        profiles[--count] = {};
        return true;
    }
    return false;
}

AsyncGameProfileWriter::AsyncGameProfileWriter()
    : thread_([this](const std::stop_token stop) { Run(stop); }) {}

AsyncGameProfileWriter::~AsyncGameProfileWriter() {
    thread_.request_stop();
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void AsyncGameProfileWriter::Request(
    const std::array<GameOverlayProfile, GameProfileStore::kMaximumProfiles>& profiles,
    const std::uint32_t count) noexcept {
    {
        const std::scoped_lock lock(mutex_);
        pending_ = RequestValue{profiles, count};
        ++requested_;
    }
    wake_.notify_all();
}

void AsyncGameProfileWriter::Run(const std::stop_token stop_token) noexcept {
    for (;;) {
        RequestValue value{};
        std::uint64_t request{};
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, stop_token, [this] { return pending_.has_value(); });
            if (!pending_) return;
            value = *pending_;
            pending_.reset();
            request = requested_.load();
        }
        if (!store_.Save(value.profiles, value.count)) failed_.store(true);
        completed_.store(request);
    }
}

} // namespace hardwarescope
