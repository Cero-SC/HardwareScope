#include "hardwarescope/frame_telemetry.hpp"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <limits>

namespace hardwarescope {

void FrameSampleStore::Publish(const FrameSampleBatch& batch) noexcept {
    const std::scoped_lock lock(mutex_);
    const bool producer_identity_changed = producer_instance_ != 0U
        && batch.producer_instance != 0U && batch.producer_instance != producer_instance_;
    const bool genuinely_new_producer = producer_identity_changed
        || (batch.producer_changed && (producer_instance_ == 0U
            || batch.producer_instance == 0U || batch.producer_instance != producer_instance_));
    if (genuinely_new_producer) {
        entries_ = {};
        last_service_sequence_ = 0U;
    }
    if (batch.producer_instance != 0U) producer_instance_ = batch.producer_instance;
    qpc_frequency_ = batch.qpc_frequency != 0U ? batch.qpc_frequency : qpc_frequency_;
    statistics_ = batch.statistics;
    cumulative_loss_ += batch.lost_samples;
    for (std::size_t index{}; index < batch.count; ++index) {
        if (batch.producer_instance != 0U && last_service_sequence_ != 0U
            && batch.samples[index].sequence <= last_service_sequence_) continue;
        ++published_sequence_;
        entries_[(published_sequence_ - 1U) % entries_.size()] = Entry{published_sequence_, batch.samples[index]};
        if (batch.producer_instance != 0U)
            last_service_sequence_ = batch.samples[index].sequence;
    }
}

void FrameSampleStore::MarkUnavailable() noexcept {
    const std::scoped_lock lock(mutex_);
    statistics_ = {};
}

void FrameSampleStore::ReadSince(
    std::uint64_t& sample_cursor,
    std::uint64_t& loss_cursor,
    FrameSampleBatch& destination) const noexcept {
    destination.Reset();
    const std::scoped_lock lock(mutex_);
    destination.qpc_frequency = qpc_frequency_;
    destination.producer_instance = producer_instance_;
    destination.statistics = statistics_;
    destination.lost_samples = cumulative_loss_ - loss_cursor;
    loss_cursor = cumulative_loss_;

    auto first_available = published_sequence_ > entries_.size()
        ? published_sequence_ - entries_.size() + 1U
        : 1U;
    auto next = sample_cursor + 1U;
    if (next < first_available) {
        destination.lost_samples += first_available - next;
        next = first_available;
    }
    const auto last = std::min<std::uint64_t>(
        published_sequence_, next + destination.samples.size() - 1U);
    for (auto sequence = next; sequence <= last && destination.count < destination.samples.size(); ++sequence) {
        const auto& entry = entries_[(sequence - 1U) % entries_.size()];
        if (entry.local_sequence != sequence) {
            ++destination.lost_samples;
            continue;
        }
        destination.samples[destination.count++] = entry.sample;
    }
    sample_cursor = last > sample_cursor ? last : sample_cursor;
}

void FrameGraphHistory::Append(const FrameSampleBatch& batch) noexcept {
    const bool producer_change = batch.producer_changed
        || (producer_instance_ != 0U && batch.producer_instance != 0U
            && batch.producer_instance != producer_instance_);
    if (producer_change) {
        // A service restart is a continuity break, not a new game. Preserve the
        // useful same-game graph and rebase only the service sequence domain.
        last_service_sequence_ = 0U;
        last_segment_generation_ = 0U;
        reported_loss_credit_ = 0U;
        break_pending_ = true;
    }
    if (batch.producer_instance != 0U) producer_instance_ = batch.producer_instance;
    if (batch.qpc_frequency != 0U) qpc_frequency_ = batch.qpc_frequency;
    statistics_ = batch.statistics;
    if (batch.lost_samples != 0U) {
        cumulative_loss_ += batch.lost_samples;
        reported_loss_credit_ += batch.lost_samples;
        last_loss_qpc_ = batch.statistics.evaluation_qpc;
    }
    // Reported loss is count evidence, not yet a known graph edge. Defer its
    // visual break until a service-sequence hole identifies the exact point.
    // With no prior sequence, there is no represented edge to break; any hole
    // inside this or a later batch will still be marked exactly.
    bool gap_pending = break_pending_ || producer_change;
    bool sequence_gap_seen{};
    for (std::size_t index{}; index < batch.count; ++index) {
        const auto& sample = batch.samples[index];
        const bool game_change = process_id_ != 0U && sample.process_id != 0U
            && sample.process_id != process_id_;
        if (game_change) {
            Clear();
            cumulative_loss_ = 0U;
            reported_loss_credit_ = 0U;
            last_loss_qpc_ = 0U;
            gap_pending = false;
        }
        if (sample.process_id != 0U) process_id_ = sample.process_id;
        const bool sequence_gap = last_service_sequence_ != 0U && sample.sequence != last_service_sequence_ + 1U;
        const bool segment_change = last_segment_generation_ != 0U
            && sample.segment_generation != last_segment_generation_;
        const bool should_break = gap_pending || sequence_gap || segment_change || game_change
            || (sample.flags & (kFrameSampleSegmentStart | kFrameSampleTransportGap)) != 0U;
        if (sequence_gap) {
            sequence_gap_seen = true;
            const auto gap = sample.sequence > last_service_sequence_
                ? sample.sequence - last_service_sequence_ - 1U
                : 1U;
            const auto already_reported = std::min(gap, reported_loss_credit_);
            cumulative_loss_ += gap - already_reported;
            reported_loss_credit_ -= already_reported;
            last_loss_qpc_ = sample.interval_end_qpc;
        }
        Point point{sample.interval_end_qpc, sample.duration_nanoseconds, sample.segment_generation, should_break};
        if (count_ < points_.size()) {
            points_[(first_ + count_) % points_.size()] = point;
            ++count_;
        } else {
            points_[first_] = point;
            first_ = (first_ + 1U) % points_.size();
        }
        last_service_sequence_ = sample.sequence;
        last_segment_generation_ = sample.segment_generation;
        latest_milliseconds_ = static_cast<double>(sample.duration_nanoseconds) / 1'000'000.0;
        gap_pending = false;
        break_pending_ = false;
    }
    // A reported loss at a batch tail is not visible as a sequence hole until
    // the next batch. Preserve fresh or partially consumed credit across that
    // boundary. If the next non-empty batch is contiguous and reports no new
    // loss, the old credit cannot describe a later hole and must expire.
    if (batch.count != 0U && batch.lost_samples == 0U && !sequence_gap_seen)
        reported_loss_credit_ = 0U;
}

void FrameGraphHistory::Clear() noexcept {
    first_ = 0U;
    count_ = 0U;
    last_service_sequence_ = 0U;
    last_segment_generation_ = 0U;
    reported_loss_credit_ = 0U;
    break_pending_ = false;
    latest_milliseconds_ = 0.0;
}

std::uint64_t FrameGraphHistory::RetainedCoverageMilliseconds() const noexcept {
    if (count_ < 2U || qpc_frequency_ == 0U) return 0U;
    const auto& oldest = points_[first_];
    const auto& newest = points_[(first_ + count_ - 1U) % points_.size()];
    if (newest.interval_end_qpc <= oldest.interval_end_qpc) return 0U;
    return (newest.interval_end_qpc - oldest.interval_end_qpc) * 1'000U / qpc_frequency_;
}

std::size_t FrameGraphHistory::BuildEnvelope(
    const std::uint32_t view_seconds,
    const std::uint64_t now_qpc,
    const std::span<FrameEnvelopeBucket> buckets,
    const std::uint64_t minimum_qpc) const noexcept {
    for (auto& bucket : buckets) bucket = {};
    if (buckets.empty() || qpc_frequency_ == 0U || now_qpc == 0U) return 0U;
    const auto view_ticks = qpc_frequency_ * std::max<std::uint32_t>(1U, view_seconds);
    std::size_t populated{};
    for (std::size_t index{}; index < count_; ++index) {
        const auto& point = points_[(first_ + index) % points_.size()];
        if (point.interval_end_qpc < minimum_qpc || point.interval_end_qpc > now_qpc) continue;
        const auto age = now_qpc - point.interval_end_qpc;
        if (age > view_ticks) continue;
        auto column = static_cast<std::size_t>(((view_ticks - age) * buckets.size()) / view_ticks);
        if (column >= buckets.size()) column = buckets.size() - 1U;
        const auto milliseconds = static_cast<double>(point.duration_nanoseconds) / 1'000'000.0;
        auto& bucket = buckets[column];
        if (!bucket.has_data) {
            bucket.has_data = true;
            bucket.break_before = point.break_before;
            bucket.minimum_milliseconds = milliseconds;
            bucket.maximum_milliseconds = milliseconds;
            bucket.first_milliseconds = milliseconds;
            bucket.last_milliseconds = milliseconds;
            ++populated;
        } else {
            bucket.minimum_milliseconds = std::min(bucket.minimum_milliseconds, milliseconds);
            bucket.maximum_milliseconds = std::max(bucket.maximum_milliseconds, milliseconds);
            bucket.last_milliseconds = milliseconds;
            bucket.break_before = bucket.break_before || point.break_before;
        }
        ++bucket.sample_count;
    }
    return populated;
}

FrameGraphState FrameGraphHistory::State(const std::uint64_t now_qpc) const noexcept {
    if (!statistics_.channel_available) return FrameGraphState::unavailable;
    if (qpc_frequency_ != 0U && statistics_.evaluation_qpc != 0U
        && now_qpc > statistics_.evaluation_qpc
        && now_qpc - statistics_.evaluation_qpc > qpc_frequency_ * 5U) {
        return FrameGraphState::unavailable;
    }
    if (!statistics_.capture_active) return FrameGraphState::waiting;
    if (statistics_.last_interval_qpc == 0U) return FrameGraphState::waiting;
    if (qpc_frequency_ != 0U && now_qpc > statistics_.last_interval_qpc
        && now_qpc - statistics_.last_interval_qpc > qpc_frequency_) {
        return FrameGraphState::no_recent_presents;
    }
    if (last_loss_qpc_ != 0U && qpc_frequency_ != 0U && now_qpc >= last_loss_qpc_
        && now_qpc - last_loss_qpc_ < qpc_frequency_ * 5U) {
        return FrameGraphState::capture_gap;
    }
    return statistics_.low_ready ? FrameGraphState::live : FrameGraphState::warming;
}

std::wstring FrameGraphHistory::StatusText(const std::uint64_t now_qpc) const {
    wchar_t text[128]{};
    switch (State(now_qpc)) {
    case FrameGraphState::unavailable:
        return L"Per-frame capture unavailable";
    case FrameGraphState::waiting:
        return L"Waiting for game frames";
    case FrameGraphState::no_recent_presents:
        return L"No recent presents";
    case FrameGraphState::capture_gap:
        static_cast<void>(swprintf_s(text, L"Capture gap · %llu frames lost",
            static_cast<unsigned long long>(cumulative_loss_)));
        return text;
    case FrameGraphState::warming:
        static_cast<void>(swprintf_s(text, L"Warming · %u/100 frames · %.1f/5 s",
            statistics_.interval_count,
            static_cast<double>(statistics_.achieved_coverage_milliseconds) / 1'000.0));
        return text;
    case FrameGraphState::live:
        if (statistics_.capacity_limited || RetainedCoverageMilliseconds() + 1'000U
                < statistics_.requested_window_milliseconds) {
            static_cast<void>(swprintf_s(text, L"Live · stats %.1f/%.0f s · graph %.1f s retained",
                static_cast<double>(statistics_.achieved_coverage_milliseconds) / 1'000.0,
                static_cast<double>(statistics_.requested_window_milliseconds) / 1'000.0,
                static_cast<double>(RetainedCoverageMilliseconds()) / 1'000.0));
        } else {
            static_cast<void>(swprintf_s(text, L"Live · %.1f s · %u frames",
                static_cast<double>(statistics_.achieved_coverage_milliseconds) / 1'000.0,
                statistics_.interval_count));
        }
        return text;
    }
    return {};
}

} // namespace hardwarescope
