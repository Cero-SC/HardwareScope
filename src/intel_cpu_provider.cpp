// Intel CPU digital thermal sensor formulas and MSR addresses follow the
// Intel 64 and IA-32 Architectures Software Developer's Manual, Volume 4.

#include "hardwarescope/intel_cpu_provider.hpp"

#include <intrin.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string_view>

namespace hardwarescope {
namespace {

constexpr int kIntelMsrResource = 205;
constexpr std::uint32_t kMsrIa32ThermStatus = 0x0000019CU;
constexpr std::uint32_t kMsrIa32TemperatureTarget = 0x000001A2U;
constexpr std::uint32_t kMsrIa32PackageThermStatus = 0x000001B1U;

std::string IntelCpuVendor() noexcept {
    std::array<int, 4> registers{};
    __cpuid(registers.data(), 0);
    std::array<char, 13> vendor{};
    std::memcpy(vendor.data(), &registers[1], 4U);
    std::memcpy(vendor.data() + 4U, &registers[3], 4U);
    std::memcpy(vendor.data() + 8U, &registers[2], 4U);
    return vendor.data();
}

std::wstring IntelCpuName() noexcept {
    std::array<int, 4> registers{};
    __cpuid(registers.data(), static_cast<int>(0x80000000U));
    if (static_cast<std::uint32_t>(registers[0]) < 0x80000004U) return L"Intel CPU";
    std::array<char, 49> name{};
    for (std::uint32_t leaf = 0; leaf < 3U; ++leaf) {
        __cpuid(registers.data(), static_cast<int>(0x80000002U + leaf));
        std::memcpy(name.data() + leaf * 16U, registers.data(), 16U);
    }
    std::string_view text{name.data()};
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1U);
    while (!text.empty() && text.back() == ' ') text.remove_suffix(1U);
    return text.empty() ? L"Intel CPU" : std::wstring{text.begin(), text.end()};
}

std::optional<double> DecodeDeltaCelsius(const std::uint64_t msr_value, const double tj_max_celsius) noexcept {
    if (!std::isfinite(tj_max_celsius) || tj_max_celsius < 50.0 || tj_max_celsius > 125.0) {
        return std::nullopt;
    }
    const auto delta = static_cast<std::uint32_t>((msr_value >> 16U) & 0x7FU);
    const auto temperature = tj_max_celsius - static_cast<double>(delta);
    if (!std::isfinite(temperature) || temperature <= 0.0 || temperature >= 125.0) {
        return std::nullopt;
    }
    return temperature;
}

} // namespace

std::optional<double> DecodeIntelTjMaxCelsius(const std::uint64_t msr_temperature_target) noexcept {
    const auto tj_max = static_cast<std::uint32_t>((msr_temperature_target >> 16U) & 0xFFU);
    if (tj_max < 50U || tj_max > 125U) return std::nullopt;
    return static_cast<double>(tj_max);
}

std::optional<double> DecodeIntelCoreThermalCelsius(
    const std::uint64_t msr_therm_status, const double tj_max_celsius) noexcept {
    if (((msr_therm_status >> 31U) & 1ULL) == 0ULL) return std::nullopt;
    return DecodeDeltaCelsius(msr_therm_status, tj_max_celsius);
}

std::optional<double> DecodeIntelPackageThermalCelsius(
    const std::uint64_t msr_package_therm_status, const double tj_max_celsius) noexcept {
    return DecodeDeltaCelsius(msr_package_therm_status, tj_max_celsius);
}

IntelCpuProvider::~IntelCpuProvider() {
    Close();
}

bool IntelCpuProvider::Initialize(const HINSTANCE resources) noexcept {
    Close();
    if (IntelCpuVendor() != "GenuineIntel") return false;

    std::array<int, 4> registers{};
    __cpuid(registers.data(), 0);
    if (registers[0] < 6) return false;

    __cpuid(registers.data(), 6);
    const auto thermal_leaf = static_cast<std::uint32_t>(registers[0]);
    core_thermal_supported_ = (thermal_leaf & (1U << 0U)) != 0U;
    package_thermal_supported_ = (thermal_leaf & (1U << 6U)) != 0U;
    if (!core_thermal_supported_ && !package_thermal_supported_) return false;

    processor_name_ = IntelCpuName();
    if (!pawn_io_.LoadModuleFromResource(resources, kIntelMsrResource)) {
        Close();
        return false;
    }

    std::uint64_t target_msr{};
    if (!ReadMsr(kMsrIa32TemperatureTarget, target_msr)) {
        Close();
        return false;
    }
    const auto tj_max = DecodeIntelTjMaxCelsius(target_msr);
    if (!tj_max.has_value()) {
        Close();
        return false;
    }
    tj_max_celsius_ = *tj_max;

    if (core_thermal_supported_) {
        DiscoverCoreAffinities();
    }

    available_ = true;
    return true;
}

void IntelCpuProvider::DiscoverCoreAffinities() noexcept {
    core_affinities_.clear();
    DWORD required_bytes{};
    if (GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &required_bytes) != FALSE
        || GetLastError() != ERROR_INSUFFICIENT_BUFFER || required_bytes == 0U) {
        return;
    }
    std::vector<std::byte> buffer(required_bytes);
    auto* info = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buffer.data());
    if (GetLogicalProcessorInformationEx(RelationProcessorCore, info, &required_bytes) == FALSE) {
        return;
    }

    DWORD offset{};
    while (offset + sizeof(DWORD) * 2U <= required_bytes && core_affinities_.size() < 32U) {
        const auto* entry = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data() + offset);
        if (entry->Size == 0U || offset + entry->Size > required_bytes) break;
        if (entry->Relationship == RelationProcessorCore && entry->Processor.GroupCount > 0U) {
            const auto& group_mask = entry->Processor.GroupMask[0];
            if (group_mask.Mask != 0U) {
                GROUP_AFFINITY affinity{};
                affinity.Group = group_mask.Group;
                affinity.Mask = group_mask.Mask & (~group_mask.Mask + 1U);
                core_affinities_.push_back(affinity);
            }
        }
        offset += entry->Size;
    }
}

bool IntelCpuProvider::ReadMsr(const std::uint32_t msr, std::uint64_t& value) noexcept {
    const std::array<std::uint64_t, 1> input{msr};
    std::array<std::uint64_t, 1> output{};
    std::size_t returned{};
    if (!pawn_io_.Execute("ioctl_read_msr", input, output, returned) || returned != 1U) return false;
    value = output[0];
    return true;
}

bool IntelCpuProvider::ReadTemperatures(IntelCpuTemperatures& temperatures) noexcept {
    temperatures = {};
    if (!available_) return false;

    bool any_reading = false;
    if (package_thermal_supported_) {
        std::uint64_t raw{};
        if (ReadMsr(kMsrIa32PackageThermStatus, raw)) {
            if (const auto celsius = DecodeIntelPackageThermalCelsius(raw, tj_max_celsius_); celsius.has_value()) {
                temperatures.package_celsius = *celsius;
                temperatures.package_valid = true;
                any_reading = true;
            }
        }
    }

    if (core_thermal_supported_ && !core_affinities_.empty()) {
        const HANDLE thread = GetCurrentThread();
        GROUP_AFFINITY previous_affinity{};
        bool have_previous = false;
        const auto count = std::min(core_affinities_.size(), temperatures.core_celsius.size());
        for (std::size_t index = 0U; index < count; ++index) {
            GROUP_AFFINITY prior{};
            if (SetThreadGroupAffinity(thread, &core_affinities_[index], &prior) == FALSE) continue;
            if (!have_previous) {
                previous_affinity = prior;
                have_previous = true;
            }
            std::uint64_t raw{};
            if (ReadMsr(kMsrIa32ThermStatus, raw)) {
                if (const auto celsius = DecodeIntelCoreThermalCelsius(raw, tj_max_celsius_); celsius.has_value()) {
                    temperatures.core_celsius[index] = *celsius;
                    temperatures.core_count = index + 1U;
                    any_reading = true;
                }
            }
        }
        if (have_previous) {
            static_cast<void>(SetThreadGroupAffinity(thread, &previous_affinity, nullptr));
        }
    }

    return any_reading;
}

void IntelCpuProvider::Close() noexcept {
    available_ = false;
    core_thermal_supported_ = false;
    package_thermal_supported_ = false;
    tj_max_celsius_ = 0.0;
    core_affinities_.clear();
    pawn_io_.Close();
}

} // namespace hardwarescope
