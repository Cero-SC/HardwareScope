#pragma once

#include "hardwarescope/app_settings.hpp"

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <thread>

namespace hardwarescope {

struct GameOverlayProfile final {
    std::array<wchar_t, 64U> application{};
    OsdPosition osd_position{OsdPosition::top_left};
    OsdLayout osd_layout{OsdLayout::vertical};
    bool fps_separate_position{};
    OsdPosition fps_osd_position{OsdPosition::top_right};
    bool graph_enabled{};
    bool frame_budget_guide_enabled{};
    std::uint32_t target_frames_per_second{60U};
    std::array<std::uint64_t, AppSettings::kMaximumPinnedSensors> pinned_sensor_ids{};
    std::uint32_t pinned_sensor_count{};
    std::array<std::uint64_t, AppSettings::kMaximumGraphSensors> graph_sensor_ids{};
    std::uint32_t graph_sensor_count{};

    [[nodiscard]] static GameOverlayProfile Capture(const wchar_t* application, const AppSettings& settings) noexcept;
    void Apply(AppSettings& settings) const noexcept;
    [[nodiscard]] bool Matches(const wchar_t* candidate) const noexcept;
};

class GameProfileStore final {
public:
    static constexpr std::size_t kMaximumProfiles = 16U;
    explicit GameProfileStore(std::filesystem::path path = DefaultPath()) noexcept : path_(std::move(path)) {}
    [[nodiscard]] static std::filesystem::path DefaultPath() noexcept;
    [[nodiscard]] bool Load(std::array<GameOverlayProfile, kMaximumProfiles>& profiles, std::uint32_t& count) const noexcept;
    [[nodiscard]] bool Save(const std::array<GameOverlayProfile, kMaximumProfiles>& profiles, std::uint32_t count) const noexcept;
private:
    std::filesystem::path path_;
};

class AsyncGameProfileWriter final {
public:
    AsyncGameProfileWriter();
    ~AsyncGameProfileWriter();
    void Request(
        const std::array<GameOverlayProfile, GameProfileStore::kMaximumProfiles>& profiles,
        std::uint32_t count) noexcept;
    [[nodiscard]] bool Pending() const noexcept { return requested_.load() != completed_.load(); }
    [[nodiscard]] bool TakeFailure() noexcept { return failed_.exchange(false); }
private:
    struct RequestValue final {
        std::array<GameOverlayProfile, GameProfileStore::kMaximumProfiles> profiles{};
        std::uint32_t count{};
    };
    void Run(std::stop_token stop_token) noexcept;
    GameProfileStore store_{};
    std::mutex mutex_;
    std::condition_variable_any wake_;
    std::optional<RequestValue> pending_;
    std::atomic<std::uint64_t> requested_{};
    std::atomic<std::uint64_t> completed_{};
    std::atomic<bool> failed_{};
    std::jthread thread_;
};

[[nodiscard]] const GameOverlayProfile* FindGameProfile(
    const std::array<GameOverlayProfile, GameProfileStore::kMaximumProfiles>& profiles,
    std::uint32_t count,
    const wchar_t* application) noexcept;
[[nodiscard]] bool UpsertGameProfile(
    std::array<GameOverlayProfile, GameProfileStore::kMaximumProfiles>& profiles,
    std::uint32_t& count,
    const GameOverlayProfile& profile) noexcept;
[[nodiscard]] bool RemoveGameProfile(
    std::array<GameOverlayProfile, GameProfileStore::kMaximumProfiles>& profiles,
    std::uint32_t& count,
    const wchar_t* application) noexcept;

} // namespace hardwarescope
