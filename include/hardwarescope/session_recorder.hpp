#pragma once

#include "hardwarescope/frame_telemetry.hpp"
#include "hardwarescope/sensor_snapshot.hpp"

#include <windows.h>

#include <atomic>
#include <array>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <thread>

namespace hardwarescope {

struct SessionRecordingLimits final {
    std::uint64_t maximum_bytes{64ULL * 1024ULL * 1024ULL};
    std::uint64_t maximum_duration_milliseconds{15ULL * 60ULL * 1'000ULL};
};

struct SessionRecordingOptions final {
    bool include_frame_samples{};
    std::uint32_t target_frames_per_second{60U};
    std::uint32_t process_id{};
    std::array<wchar_t, 64U> application{};
};

// Short, bounded diagnostic capture. The UI copies into eight preallocated
// slots; all filesystem work happens only on the recorder thread.
class SessionRecorder final {
public:
    explicit SessionRecorder(SessionRecordingLimits limits = {});
    ~SessionRecorder();
    SessionRecorder(const SessionRecorder&) = delete;
    SessionRecorder& operator=(const SessionRecorder&) = delete;

    [[nodiscard]] static std::filesystem::path DefaultDirectory() noexcept;
    [[nodiscard]] bool Start(
        const std::filesystem::path& directory,
        const SessionRecordingOptions& options = {}) noexcept;
    void Submit(const SensorSnapshot& snapshot, const FrameSampleBatch* frames = nullptr) noexcept;
    void Stop() noexcept;
    [[nodiscard]] bool Recording() const noexcept { return recording_.load(std::memory_order_acquire); }
    [[nodiscard]] std::filesystem::path LastPath() const;
    [[nodiscard]] std::filesystem::path LastFramePath() const;
    [[nodiscard]] std::filesystem::path LastMetadataPath() const;
    [[nodiscard]] std::uint64_t DroppedSnapshots() const noexcept { return dropped_.load(std::memory_order_acquire); }
    [[nodiscard]] bool TakeFailure() noexcept { return failure_.exchange(false); }

private:
    struct PendingSnapshot final {
        SensorSnapshot snapshot{};
        FrameSampleBatch frames{};
        std::uint64_t elapsed_milliseconds{};
        bool has_frames{};
    };
    struct StartRequest final {
        std::filesystem::path sensor_path;
        std::filesystem::path frame_path;
        std::filesystem::path metadata_path;
        SessionRecordingOptions options{};
        std::uint64_t started_tick{};
    };

    void Run(std::stop_token stop_token) noexcept;
    static constexpr std::size_t kMaximumQueuedSnapshots = 8U;
    static constexpr std::uint64_t kMinimumSessionBytes = 4'096U;

    SessionRecordingLimits limits_{};
    mutable std::mutex mutex_;
    std::condition_variable_any wake_;
    std::array<std::unique_ptr<PendingSnapshot>, kMaximumQueuedSnapshots> slots_{};
    std::array<bool, kMaximumQueuedSnapshots> occupied_{};
    std::array<std::size_t, kMaximumQueuedSnapshots> queue_{};
    std::size_t queue_first_{};
    std::size_t queue_count_{};
    StartRequest start_request_{};
    std::filesystem::path last_path_;
    std::filesystem::path last_frame_path_;
    std::filesystem::path last_metadata_path_;
    std::atomic<bool> recording_{};
    std::atomic<bool> accepting_{};
    std::atomic<bool> failure_{};
    std::atomic<std::uint64_t> dropped_{};
    std::uint64_t started_tick_{};
    bool start_requested_{};
    bool stop_requested_{};
    std::jthread thread_;
};

} // namespace hardwarescope
