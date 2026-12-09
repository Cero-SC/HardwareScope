#pragma once

#include "hardwarescope/pawn_io.hpp"

#include <windows.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace hardwarescope {

struct IntelCpuTemperatures {
    double package_celsius{};
    bool package_valid{};
    std::array<double, 32> core_celsius{};
    std::size_t core_count{};
};

[[nodiscard]] std::optional<double> DecodeIntelTjMaxCelsius(std::uint64_t msr_temperature_target) noexcept;
[[nodiscard]] std::optional<double> DecodeIntelCoreThermalCelsius(
    std::uint64_t msr_therm_status, double tj_max_celsius) noexcept;
[[nodiscard]] std::optional<double> DecodeIntelPackageThermalCelsius(
    std::uint64_t msr_package_therm_status, double tj_max_celsius) noexcept;

class IntelCpuProvider final {
public:
    IntelCpuProvider() = default;
    ~IntelCpuProvider();

    IntelCpuProvider(const IntelCpuProvider&) = delete;
    IntelCpuProvider& operator=(const IntelCpuProvider&) = delete;

    [[nodiscard]] bool Initialize(HINSTANCE resources) noexcept;
    void Close() noexcept;

    [[nodiscard]] bool Available() const noexcept { return available_; }
    [[nodiscard]] const std::wstring& ProcessorName() const noexcept { return processor_name_; }
    [[nodiscard]] double TjMaxCelsius() const noexcept { return tj_max_celsius_; }
    [[nodiscard]] bool ReadTemperatures(IntelCpuTemperatures& temperatures) noexcept;

private:
    [[nodiscard]] bool ReadMsr(std::uint32_t msr, std::uint64_t& value) noexcept;
    void DiscoverCoreAffinities() noexcept;

    PawnIoExecutor pawn_io_{};
    bool available_{};
    bool core_thermal_supported_{};
    bool package_thermal_supported_{};
    double tj_max_celsius_{};
    std::wstring processor_name_{};
    std::vector<GROUP_AFFINITY> core_affinities_{};
};

} // namespace hardwarescope
