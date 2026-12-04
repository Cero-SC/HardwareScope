#include "hardwarescope/session_recorder.hpp"

#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>

namespace hardwarescope {
namespace {

std::atomic<std::uint32_t> session_suffix{};

std::string Utf8(const wchar_t* value) {
    if (value == nullptr || *value == L'\0') return {};
    const auto length = static_cast<int>(wcslen(value));
    const auto bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value, length, nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) return {};
    std::string result(static_cast<std::size_t>(bytes), '\0');
    static_cast<void>(WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, value, length, result.data(), bytes, nullptr, nullptr));
    return result;
}

std::string Csv(std::string value) {
    std::string result{"\""};
    for (const auto character : value) {
        if (character == '"') result.push_back('"');
        result.push_back(character);
    }
    result.push_back('"');
    return result;
}

const char* Unit(const SensorUnit unit) noexcept {
    switch (unit) {
    case SensorUnit::celsius: return "C";
    case SensorUnit::percent: return "%";
    case SensorUnit::megahertz: return "MHz";
    case SensorUnit::revolutions_per_minute: return "RPM";
    case SensorUnit::watts: return "W";
    case SensorUnit::volts: return "V";
    case SensorUnit::megabytes: return "MB";
    case SensorUnit::frames_per_second: return "FPS";
    case SensorUnit::milliseconds: return "ms";
    }
    return "";
}

std::wstring UniqueStem() noexcept {
    SYSTEMTIME time{};
    GetLocalTime(&time);
    const auto suffix = session_suffix.fetch_add(1U, std::memory_order_relaxed);
    wchar_t name[128]{};
    static_cast<void>(swprintf_s(name,
        L"HardwareScope-%04u%02u%02u-%02u%02u%02u-%03u-p%lu-%u",
        time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond,
        time.wMilliseconds, GetCurrentProcessId(), suffix));
    return name;
}

} // namespace

SessionRecorder::SessionRecorder(SessionRecordingLimits limits) : limits_(limits) {
    limits_.maximum_bytes = std::max<std::uint64_t>(1U, limits_.maximum_bytes);
    limits_.maximum_duration_milliseconds = std::max<std::uint64_t>(1U, limits_.maximum_duration_milliseconds);
    for (auto& slot : slots_) slot = std::make_unique<PendingSnapshot>();
    thread_ = std::jthread([this](const std::stop_token stop) { Run(stop); });
}

SessionRecorder::~SessionRecorder() {
    Stop();
    thread_.request_stop();
    wake_.notify_all();
}

std::filesystem::path SessionRecorder::DefaultDirectory() noexcept {
    PWSTR documents{};
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Documents, KF_FLAG_DEFAULT, nullptr, &documents))) return {};
    std::filesystem::path result{documents};
    CoTaskMemFree(documents);
    result /= L"HardwareScope Sessions";
    return result;
}

bool SessionRecorder::Start(
    const std::filesystem::path& directory,
    const SessionRecordingOptions& options) noexcept {
    if (directory.empty() || Recording() || limits_.maximum_bytes < kMinimumSessionBytes) return false;
    const auto stem = UniqueStem();
    const std::scoped_lock lock(mutex_);
    start_request_ = {};
    start_request_.sensor_path = directory / (stem + L".csv");
    start_request_.frame_path = directory / (stem + L".frames.csv");
    start_request_.metadata_path = directory / (stem + L".meta.txt");
    start_request_.options = options;
    start_request_.options.target_frames_per_second = std::clamp(
        start_request_.options.target_frames_per_second, 15U, 1'000U);
    start_request_.started_tick = GetTickCount64();
    last_path_.clear();
    last_frame_path_.clear();
    last_metadata_path_.clear();
    occupied_.fill(false);
    queue_first_ = 0U;
    queue_count_ = 0U;
    dropped_.store(0U, std::memory_order_release);
    started_tick_ = start_request_.started_tick;
    stop_requested_ = false;
    start_requested_ = true;
    accepting_.store(true, std::memory_order_release);
    recording_.store(true, std::memory_order_release);
    wake_.notify_all();
    return true;
}

void SessionRecorder::Submit(const SensorSnapshot& snapshot, const FrameSampleBatch* const frames) noexcept {
    if (!accepting_.load(std::memory_order_acquire)) return;
    const auto now = GetTickCount64();
    if (now - started_tick_ >= limits_.maximum_duration_milliseconds) {
        Stop();
        return;
    }
    const std::scoped_lock lock(mutex_);
    if (!accepting_.load(std::memory_order_relaxed) || queue_count_ >= kMaximumQueuedSnapshots) {
        ++dropped_;
        return;
    }
    const auto free_slot = std::find(occupied_.begin(), occupied_.end(), false);
    if (free_slot == occupied_.end()) {
        ++dropped_;
        return;
    }
    const auto slot = static_cast<std::size_t>(free_slot - occupied_.begin());
    auto& pending = *slots_[slot];
    CopySnapshot(snapshot, pending.snapshot);
    pending.elapsed_milliseconds = now - started_tick_;
    pending.frames.Reset();
    pending.has_frames = frames != nullptr;
    if (frames != nullptr) {
        pending.frames.count = std::min(frames->count, pending.frames.samples.size());
        std::copy_n(frames->samples.begin(), pending.frames.count, pending.frames.samples.begin());
        pending.frames.lost_samples = frames->lost_samples;
        pending.frames.qpc_frequency = frames->qpc_frequency;
        pending.frames.producer_instance = frames->producer_instance;
        pending.frames.producer_changed = frames->producer_changed;
        pending.frames.statistics = frames->statistics;
    }
    occupied_[slot] = true;
    queue_[(queue_first_ + queue_count_) % queue_.size()] = slot;
    ++queue_count_;
    wake_.notify_all();
}

void SessionRecorder::Stop() noexcept {
    if (!accepting_.exchange(false, std::memory_order_acq_rel)) return;
    const std::scoped_lock lock(mutex_);
    stop_requested_ = true;
    wake_.notify_all();
}

std::filesystem::path SessionRecorder::LastPath() const {
    const std::scoped_lock lock(mutex_);
    return last_path_;
}

std::filesystem::path SessionRecorder::LastFramePath() const {
    const std::scoped_lock lock(mutex_);
    return last_frame_path_;
}

std::filesystem::path SessionRecorder::LastMetadataPath() const {
    const std::scoped_lock lock(mutex_);
    return last_metadata_path_;
}

void SessionRecorder::Run(const std::stop_token stop_token) noexcept {
    static constexpr std::string_view sensor_header{
        "elapsed_ms,sensor_id,name,hardware,unit,current,minimum,maximum\n"};
    static constexpr std::string_view frame_header{
        "record_type,elapsed_ms,qpc_frequency,producer_instance,process_id,segment_generation,"
        "service_sequence,interval_end_qpc,duration_ns,flags,lost_since_previous,evaluation_qpc,"
        "evaluation_last_sample_sequence,fps,one_percent_low,low_evaluation_qpc,"
        "low_last_sample_sequence,low_interval_count,low_coverage_ms,channel_available,"
        "capture_active,recent_presents,low_ready,requested_window_ms,achieved_coverage_ms,"
        "interval_count,tail_count,replay_ready\n"};
    static constexpr std::uint64_t metadata_reserve = 2'048U;

    std::ofstream sensors;
    std::ofstream frames;
    StartRequest active{};
    std::uint64_t bytes{};
    std::uint64_t recorded_frames{};
    std::uint64_t recorded_transport_loss{};
    std::uint64_t first_service_sequence{};
    std::uint64_t last_service_sequence{};
    std::uint64_t last_segment{};
    std::uint64_t last_producer{};
    std::uint32_t last_process_id{};
    bool sequence_continuous{true};
    bool session_active{};
    bool duration_limit_reached{};
    bool byte_limit_reached{};
    bool exit_after_close{};
    std::size_t active_slot{kMaximumQueuedSnapshots};

    const auto write_bounded = [&](std::ofstream& stream, const std::string& line) noexcept {
        if (!stream || bytes + line.size() + metadata_reserve > limits_.maximum_bytes) {
            if (stream) byte_limit_reached = true;
            return false;
        }
        stream << line;
        if (!stream) return false;
        bytes += line.size();
        return true;
    };

    const auto finalize = [&]() noexcept {
        if (!session_active) return;
        sensors.flush();
        if (frames.is_open()) frames.flush();
        if (sensors.fail() || (frames.is_open() && frames.fail())) failure_.store(true, std::memory_order_release);
        sensors.close();
        frames.close();
        try {
            std::ostringstream text;
            text << "format=HardwareScope.Session.v2\n"
                     << "sensor_csv=" << Utf8(active.sensor_path.filename().c_str()) << '\n'
                     << "frame_csv=" << (active.options.include_frame_samples
                            ? Utf8(active.frame_path.filename().c_str()) : std::string{}) << '\n'
                     << "timebase=QueryPerformanceCounter\n"
                     << "application=" << Utf8(active.options.application.data()) << '\n'
                     << "process_id=" << active.options.process_id << '\n'
                     << "target_frames_per_second=" << active.options.target_frames_per_second << '\n'
                     << "pre_recording_context=not_recorded\n"
                     << "replay_warmup=Evaluation rows remain replay_ready=0 until every interval in that metric window is present.\n"
                     << "one_percent_low_method=1000 / mean(slowest ceil(interval_count/100) frame intervals)\n"
                     << "recorded_frames=" << recorded_frames << '\n'
                     << "transport_loss=" << recorded_transport_loss << '\n'
                     << "queue_drops=" << dropped_.load(std::memory_order_acquire) << '\n'
                     << "stop_reason=" << (duration_limit_reached ? "duration_limit"
                            : byte_limit_reached ? "byte_limit" : "requested") << '\n'
                     << "duration_limit_reached=" << (duration_limit_reached ? 1 : 0) << '\n'
                     << "byte_limit_reached=" << (byte_limit_reached ? 1 : 0) << '\n'
                     << "byte_limit=" << limits_.maximum_bytes << '\n'
                 << "duration_limit_ms=" << limits_.maximum_duration_milliseconds << '\n';
            const auto contents = text.str();
            if (contents.size() > metadata_reserve || bytes + contents.size() > limits_.maximum_bytes) {
                failure_.store(true, std::memory_order_release);
            } else {
                std::ofstream metadata(active.metadata_path, std::ios::binary | std::ios::trunc);
                metadata << contents;
                metadata.flush();
                if (!metadata) failure_.store(true, std::memory_order_release);
            }
        } catch (...) {
            failure_.store(true, std::memory_order_release);
        }
        session_active = false;
        {
            const std::scoped_lock lock(mutex_);
            accepting_.store(false, std::memory_order_release);
            stop_requested_ = false;
        }
        // Expose idle only after the old session can no longer alter shared
        // acceptance/queue state, so immediate stop/start cannot lose a start.
        recording_.store(false, std::memory_order_release);
    };

    for (;;) {
        StartRequest opening{};
        bool have_start{};
        bool should_close{};
        {
            std::unique_lock lock(mutex_);
            if (session_active) {
                const auto deadline = std::chrono::steady_clock::now()
                    + std::chrono::milliseconds{std::max<std::uint64_t>(1U,
                        limits_.maximum_duration_milliseconds
                            - std::min(limits_.maximum_duration_milliseconds,
                                GetTickCount64() - active.started_tick))};
                static_cast<void>(wake_.wait_until(lock, stop_token, deadline, [this] {
                    return start_requested_ || stop_requested_ || queue_count_ != 0U;
                }));
            } else {
                wake_.wait(lock, stop_token, [this] {
                    return start_requested_ || stop_requested_ || queue_count_ != 0U;
                });
            }
            if (start_requested_) {
                opening = start_request_;
                start_requested_ = false;
                have_start = true;
            }
            if (queue_count_ != 0U) {
                active_slot = queue_[queue_first_];
                queue_first_ = (queue_first_ + 1U) % queue_.size();
                --queue_count_;
            }
            if (session_active && GetTickCount64() - active.started_tick
                    >= limits_.maximum_duration_milliseconds) {
                accepting_.store(false, std::memory_order_release);
                stop_requested_ = true;
                duration_limit_reached = true;
            }
            exit_after_close = stop_token.stop_requested() && queue_count_ == 0U;
            should_close = (stop_requested_ || exit_after_close) && queue_count_ == 0U
                && active_slot >= slots_.size();
            if (should_close) stop_requested_ = false;
        }

        if (have_start) {
            std::error_code error;
            std::filesystem::create_directories(opening.sensor_path.parent_path(), error);
            const auto ready = !error && std::filesystem::is_directory(opening.sensor_path.parent_path(), error) && !error;
            if (ready) sensors.open(opening.sensor_path, std::ios::binary | std::ios::trunc);
            if (ready && opening.options.include_frame_samples)
                frames.open(opening.frame_path, std::ios::binary | std::ios::trunc);
            if (sensors && (!opening.options.include_frame_samples || frames)) {
                active = opening;
                session_active = true;
                recorded_frames = 0U;
                recorded_transport_loss = 0U;
                first_service_sequence = 0U;
                last_service_sequence = 0U;
                last_segment = 0U;
                last_producer = 0U;
                last_process_id = 0U;
                sequence_continuous = true;
                duration_limit_reached = false;
                byte_limit_reached = false;
                bytes = sensor_header.size() + (opening.options.include_frame_samples ? frame_header.size() : 0U);
                sensors << sensor_header;
                if (opening.options.include_frame_samples) frames << frame_header;
                if (bytes + metadata_reserve > limits_.maximum_bytes || !sensors
                    || (opening.options.include_frame_samples && !frames)) {
                    byte_limit_reached = true;
                    accepting_.store(false, std::memory_order_release);
                    should_close = true;
                }
                {
                    const std::scoped_lock lock(mutex_);
                    last_path_ = opening.sensor_path;
                    last_frame_path_ = opening.options.include_frame_samples ? opening.frame_path : std::filesystem::path{};
                    last_metadata_path_ = opening.metadata_path;
                }
            } else {
                sensors.close();
                frames.close();
                failure_.store(true, std::memory_order_release);
                {
                    const std::scoped_lock lock(mutex_);
                    accepting_.store(false, std::memory_order_release);
                    for (auto& occupied : occupied_) occupied = false;
                    queue_count_ = 0U;
                    active_slot = kMaximumQueuedSnapshots;
                }
                recording_.store(false, std::memory_order_release);
            }
        }

        bool write_failed{};
        if (active_slot < slots_.size() && session_active) {
            const auto& pending = *slots_[active_slot];
            for (std::uint32_t index{}; index < pending.snapshot.count; ++index) {
                const auto& sensor = pending.snapshot.sensors[index];
                if (!sensor.available) continue;
                const auto line = std::to_string(pending.elapsed_milliseconds) + ','
                    + std::to_string(sensor.id) + ',' + Csv(Utf8(sensor.name.data())) + ','
                    + Csv(Utf8(sensor.hardware.data())) + ',' + Unit(sensor.unit) + ','
                    + std::to_string(sensor.current) + ',' + std::to_string(sensor.minimum) + ','
                    + std::to_string(sensor.maximum) + '\n';
                if (!write_bounded(sensors, line)) { write_failed = true; break; }
            }
            if (!write_failed && active.options.include_frame_samples && pending.has_frames) {
                const auto& statistics = pending.frames.statistics;
                recorded_transport_loss += pending.frames.lost_samples;
                if (pending.frames.producer_instance != last_producer || pending.frames.producer_changed) {
                    first_service_sequence = 0U;
                    last_service_sequence = 0U;
                    last_segment = 0U;
                    last_producer = pending.frames.producer_instance;
                    last_process_id = 0U;
                    sequence_continuous = true;
                }
                if (pending.frames.lost_samples != 0U) sequence_continuous = false;
                for (std::size_t index{}; index < pending.frames.count; ++index) {
                    const auto& sample = pending.frames.samples[index];
                    if (first_service_sequence == 0U || sample.segment_generation != last_segment
                        || (last_process_id != 0U && sample.process_id != last_process_id)) {
                        first_service_sequence = sample.sequence;
                        last_service_sequence = 0U;
                        sequence_continuous = true;
                    }
                    if (last_service_sequence != 0U && sample.sequence != last_service_sequence + 1U)
                        sequence_continuous = false;
                    last_service_sequence = sample.sequence;
                    last_segment = sample.segment_generation;
                    last_process_id = sample.process_id;
                    const auto line = std::string{"F,"} + std::to_string(pending.elapsed_milliseconds) + ','
                        + std::to_string(pending.frames.qpc_frequency) + ','
                        + std::to_string(pending.frames.producer_instance) + ','
                        + std::to_string(sample.process_id) + ','
                        + std::to_string(sample.segment_generation) + ','
                        + std::to_string(sample.sequence) + ','
                        + std::to_string(sample.interval_end_qpc) + ','
                        + std::to_string(sample.duration_nanoseconds) + ','
                        + std::to_string(sample.flags) + ",0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0\n";
                    if (!write_bounded(frames, line)) { write_failed = true; break; }
                    ++recorded_frames;
                }
                if (!write_failed) {
                    const auto required_first = statistics.low_interval_count != 0U
                        && statistics.low_last_sample_sequence >= statistics.low_interval_count
                        ? statistics.low_last_sample_sequence - statistics.low_interval_count + 1U : 0U;
                    const bool replay_ready = statistics.low_last_sample_sequence != 0U
                        && first_service_sequence != 0U && first_service_sequence <= required_first
                        && last_service_sequence >= statistics.low_last_sample_sequence
                        && last_producer == pending.frames.producer_instance
                        && last_process_id != 0U && last_process_id == statistics.process_id
                        && sequence_continuous
                        && recorded_transport_loss == 0U
                        && dropped_.load(std::memory_order_acquire) == 0U;
                    const auto line = std::string{"E,"} + std::to_string(pending.elapsed_milliseconds) + ','
                        + std::to_string(pending.frames.qpc_frequency) + ','
                        + std::to_string(pending.frames.producer_instance) + ','
                        + std::to_string(statistics.process_id) + ','
                        + std::to_string(statistics.segment_generation) + ",0,0,0,0,"
                        + std::to_string(pending.frames.lost_samples) + ','
                        + std::to_string(statistics.evaluation_qpc) + ','
                        + std::to_string(statistics.last_sample_sequence) + ','
                        + std::to_string(statistics.frames_per_second) + ','
                        + std::to_string(statistics.one_percent_low_frames_per_second) + ','
                        + std::to_string(statistics.low_evaluation_qpc) + ','
                        + std::to_string(statistics.low_last_sample_sequence) + ','
                        + std::to_string(statistics.low_interval_count) + ','
                        + std::to_string(statistics.low_coverage_milliseconds) + ','
                        + (statistics.channel_available ? "1," : "0,")
                        + (statistics.capture_active ? "1," : "0,")
                        + (statistics.recent_presents ? "1," : "0,")
                        + (statistics.low_ready ? "1," : "0,")
                        + std::to_string(statistics.requested_window_milliseconds) + ','
                        + std::to_string(statistics.achieved_coverage_milliseconds) + ','
                        + std::to_string(statistics.interval_count) + ','
                        + std::to_string(statistics.tail_count) + ','
                        + (replay_ready ? "1\n" : "0\n");
                    if (!write_bounded(frames, line)) write_failed = true;
                }
            }
        }

        if (active_slot < slots_.size()) {
            const std::scoped_lock lock(mutex_);
            occupied_[active_slot] = false;
            active_slot = kMaximumQueuedSnapshots;
            if (stop_requested_ && queue_count_ == 0U) {
                should_close = true;
                stop_requested_ = false;
            }
        }
        if (write_failed) {
            const bool storage_error = sensors.fail() || (frames.is_open() && frames.fail());
            if (storage_error) failure_.store(true, std::memory_order_release);
            else byte_limit_reached = true;
            accepting_.store(false, std::memory_order_release);
            {
                const std::scoped_lock lock(mutex_);
                for (auto& occupied : occupied_) occupied = false;
                queue_count_ = 0U;
                stop_requested_ = false;
            }
            should_close = true;
        }
        if (should_close) finalize();
        if (exit_after_close && !session_active) break;
    }
}

} // namespace hardwarescope
