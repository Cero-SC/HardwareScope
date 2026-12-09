#include "hardwarescope/app_settings.hpp"
#include "hardwarescope/diagnostics_report.hpp"
#include "hardwarescope/intel_cpu_provider.hpp"
#include "hardwarescope/nct6687_provider.hpp"
#include "hardwarescope/osd_model.hpp"
#include "hardwarescope/privileged_sensor_collector.hpp"
#include "hardwarescope/sensor_snapshot.hpp"
#include "hardwarescope/sensor_view_model.hpp"
#include "hardwarescope/update_client.hpp"

#include <cmath>
#include <cstdint>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>

namespace {

int feature_failures = 0;

void ExpectFeature(const bool condition, const char* const message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++feature_failures;
    }
}

hardwarescope::SensorValue MakeTempSensor(
    const std::uint64_t id,
    const wchar_t* const name,
    const wchar_t* const hardware,
    const double celsius,
    const bool available = true) {
    hardwarescope::SensorValue sensor{};
    sensor.id = id;
    sensor.kind = hardwarescope::SensorKind::temperature;
    sensor.unit = hardwarescope::SensorUnit::celsius;
    sensor.available = available;
    static_cast<void>(wcscpy_s(sensor.name.data(), sensor.name.size(), name));
    static_cast<void>(wcscpy_s(sensor.hardware.data(), sensor.hardware.size(), hardware));
    sensor.current = celsius;
    sensor.minimum = celsius - 5.0;
    sensor.maximum = celsius + 3.0;
    return sensor;
}

void TestIntelCpuDecodingAndSnapshot() {
    // TjMax = 100 C in bits 23:16 of MSR_IA32_TEMPERATURE_TARGET
    const auto tj_max = hardwarescope::DecodeIntelTjMaxCelsius(100ULL << 16U);
    ExpectFeature(tj_max.has_value() && std::abs(*tj_max - 100.0) < 0.001,
        "Intel TjMax decodes 100 C from bits 23:16");
    ExpectFeature(!hardwarescope::DecodeIntelTjMaxCelsius(0ULL).has_value(),
        "Intel TjMax rejects zero register value");
    ExpectFeature(!hardwarescope::DecodeIntelTjMaxCelsius(200ULL << 16U).has_value(),
        "Intel TjMax rejects out-of-range value");

    // Core thermal status: bit 31 valid, delta 35 -> 100 - 35 = 65 C
    const std::uint64_t valid_core = (1ULL << 31U) | (35ULL << 16U);
    const auto core_temp = hardwarescope::DecodeIntelCoreThermalCelsius(valid_core, 100.0);
    ExpectFeature(core_temp.has_value() && std::abs(*core_temp - 65.0) < 0.001,
        "Intel core DTS decodes TjMax - delta when reading valid bit is set");

    // Reading valid bit cleared -> must reject
    const std::uint64_t invalid_core = (35ULL << 16U);
    ExpectFeature(!hardwarescope::DecodeIntelCoreThermalCelsius(invalid_core, 100.0).has_value(),
        "Intel core DTS rejects reading when bit 31 valid flag is clear");

    // Package thermal status: delta 28 -> 100 - 28 = 72 C
    const auto pkg_temp = hardwarescope::DecodeIntelPackageThermalCelsius(28ULL << 16U, 100.0);
    ExpectFeature(pkg_temp.has_value() && std::abs(*pkg_temp - 72.0) < 0.001,
        "Intel package DTS decodes TjMax - delta");
    ExpectFeature(!hardwarescope::DecodeIntelPackageThermalCelsius(100ULL << 16U, 100.0).has_value(),
        "Intel package DTS rejects non-positive temperature");

    hardwarescope::IntelCpuTemperatures temps{};
    temps.package_valid = true;
    temps.package_celsius = 74.0;
    temps.core_celsius[0] = 68.0;
    temps.core_celsius[1] = 76.0;
    temps.core_celsius[2] = 71.0;
    temps.core_count = 3U;

    hardwarescope::SensorSnapshot snapshot{};
    hardwarescope::AppendIntelCpuTemperatures(snapshot, temps, L"Intel Core i7-14700K");
    ExpectFeature(snapshot.count == 5U, "Intel snapshot appends package, core max, and 3 cores");
    ExpectFeature(std::wstring{snapshot.sensors[0].name.data()} == L"CPU Package"
            && std::abs(snapshot.sensors[0].current - 74.0) < 0.001,
        "Intel package sensor is appended first with expected value");
    ExpectFeature(std::wstring{snapshot.sensors[1].name.data()} == L"Core Max"
            && std::abs(snapshot.sensors[1].current - 76.0) < 0.001,
        "Intel Core Max computes maximum across valid cores");
    ExpectFeature(std::wstring{snapshot.sensors[2].name.data()} == L"Core #1"
            && std::wstring{snapshot.sensors[4].name.data()} == L"Core #3",
        "Intel per-core sensors are numbered 1..N");
    ExpectFeature(hardwarescope::ClassifySensor(snapshot.sensors[0]) == hardwarescope::SensorSection::cpu_temperatures,
        "Intel package sensor classifies under CPU temperatures");
}

void TestTemperatureThresholdAlerts() {
    hardwarescope::AppSettings settings{};
    settings.temperature_alerts_enabled = true;
    settings.temperature_warning_celsius = 80U;
    settings.temperature_critical_celsius = 95U;
    settings.temperature_warning_color_rgb = 0xFFB347U;
    settings.temperature_critical_color_rgb = 0xFF5A67U;
    settings.text_color_rgb = 0x52E0D4U;

    const auto cool = MakeTempSensor(0x0100'0000'0000'0001ULL, L"CPU Package", L"Intel CPU", 62.0);
    const auto warm = MakeTempSensor(0x0100'0000'0000'0001ULL, L"CPU Package", L"Intel CPU", 82.0);
    const auto hot = MakeTempSensor(0x0100'0000'0000'0001ULL, L"CPU Package", L"Intel CPU", 96.5);
    const auto unavailable = MakeTempSensor(0x0100'0000'0000'0001ULL, L"CPU Package", L"Intel CPU", 99.0, false);
    const auto nan_sensor = MakeTempSensor(
        0x0100'0000'0000'0001ULL, L"CPU Package", L"Intel CPU", std::numeric_limits<double>::quiet_NaN());

    ExpectFeature(hardwarescope::EvaluateSensorAlert(cool, settings) == hardwarescope::SensorAlertLevel::none,
        "temperature below warning threshold produces no alert");
    ExpectFeature(hardwarescope::EvaluateSensorAlert(warm, settings) == hardwarescope::SensorAlertLevel::warning,
        "temperature at/above warning threshold produces warning alert");
    ExpectFeature(hardwarescope::EvaluateSensorAlert(hot, settings) == hardwarescope::SensorAlertLevel::critical,
        "temperature at/above critical threshold produces critical alert");
    ExpectFeature(hardwarescope::EvaluateSensorAlert(unavailable, settings) == hardwarescope::SensorAlertLevel::none,
        "unavailable sensor produces no alert");
    ExpectFeature(hardwarescope::EvaluateSensorAlert(nan_sensor, settings) == hardwarescope::SensorAlertLevel::none,
        "NaN sensor value produces no alert");

    ExpectFeature(hardwarescope::EffectiveSensorColor(cool, settings) == 0x52E0D4U,
        "normal temperature uses section/accent color");
    ExpectFeature(hardwarescope::EffectiveSensorColor(warm, settings) == 0xFFB347U,
        "warning temperature uses warning color");
    ExpectFeature(hardwarescope::EffectiveSensorColor(hot, settings) == 0xFF5A67U,
        "critical temperature uses critical color");

    hardwarescope::SensorSnapshot snapshot{};
    snapshot.count = 1U;
    snapshot.sensors[0] = hot;
    settings.easy_temperature_enabled = true;
    const auto osd = hardwarescope::BuildOsdDisplayItems(snapshot, settings);
    ExpectFeature(osd.size() == 1U && osd[0].color_rgb == 0xFF5A67U,
        "OSD display item reflects critical temperature highlight color");

    settings.temperature_alerts_enabled = false;
    ExpectFeature(hardwarescope::EvaluateSensorAlert(hot, settings) == hardwarescope::SensorAlertLevel::none,
        "disabled temperature alerts suppress highlight");

    // Normalization enforces critical >= warning + 5
    hardwarescope::AppSettings clamped{};
    clamped.temperature_warning_celsius = 90U;
    clamped.temperature_critical_celsius = 85U;
    clamped.Normalize();
    ExpectFeature(clamped.temperature_warning_celsius == 90U && clamped.temperature_critical_celsius == 95U,
        "AppSettings::Normalize keeps critical threshold at least 5 C above warning");

    // Persistence round-trip
    const auto temp_path = std::filesystem::temp_directory_path() / L"hardwarescope-threshold-test.ini";
    std::error_code ignored;
    std::filesystem::remove(temp_path, ignored);
    hardwarescope::AppSettings saved{};
    saved.temperature_alerts_enabled = true;
    saved.temperature_warning_celsius = 75U;
    saved.temperature_critical_celsius = 90U;
    saved.temperature_warning_color_rgb = 0xFFA500U;
    saved.temperature_critical_color_rgb = 0xFF2233U;
    hardwarescope::SettingsStore store(temp_path);
    ExpectFeature(store.Save(saved), "SettingsStore saves temperature alert settings");
    hardwarescope::AppSettings reloaded{};
    ExpectFeature(store.Load(reloaded)
            && reloaded.temperature_alerts_enabled
            && reloaded.temperature_warning_celsius == 75U
            && reloaded.temperature_critical_celsius == 90U
            && reloaded.temperature_warning_color_rgb == 0xFFA500U
            && reloaded.temperature_critical_color_rgb == 0xFF2233U,
        "SettingsStore reloads temperature alert thresholds and colors");
    std::filesystem::remove(temp_path, ignored);
}

void TestDiagnosticsReportExport() {
    hardwarescope::DiagnosticsContext context{};
    context.app_version = L"2.0.18";
    context.privileged_status = L"connected";
    context.fps_status = L"looking for game";
    context.settings.refresh_interval_ms = 750U;
    context.settings.temperature_alerts_enabled = true;
    context.settings.temperature_warning_celsius = 80U;
    context.settings.temperature_critical_celsius = 95U;
    context.snapshot.sequence = 42U;
    context.snapshot.collection_microseconds = 1'234U;
    context.snapshot.count = 2U;
    context.snapshot.sensors[0] = MakeTempSensor(0x0101'0000'0000'0001ULL, L"CPU Package", L"Intel CPU", 84.5);
    context.snapshot.sensors[1] = MakeTempSensor(0x0200'0000'0000'0001ULL, L"GPU Core temperature", L"NVIDIA GPU", 65.0);

    const auto report = hardwarescope::BuildDiagnosticsReport(context);
    ExpectFeature(report.find("# HardwareScope Diagnostics Report") != std::string::npos,
        "diagnostics report includes markdown heading");
    ExpectFeature(report.find("App version: 2.0.18") != std::string::npos,
        "diagnostics report includes app version");
    ExpectFeature(report.find("Sensor service status: connected") != std::string::npos,
        "diagnostics report includes privileged service status");
    ExpectFeature(report.find("CPU Package") != std::string::npos && report.find("| warning |") != std::string::npos,
        "diagnostics report includes sensor row and warning alert level");
    ExpectFeature(report.find("GPU Core temperature") != std::string::npos && report.find("| ok |") != std::string::npos,
        "diagnostics report includes normal sensor row");

    const auto temp_path = std::filesystem::temp_directory_path() / L"hardwarescope-diagnostics-test.md";
    std::error_code ignored;
    std::filesystem::remove(temp_path, ignored);
    ExpectFeature(hardwarescope::WriteDiagnosticsReport(temp_path, context),
        "WriteDiagnosticsReport writes file atomically");
    std::ifstream reader(temp_path, std::ios::binary);
    const std::string written((std::istreambuf_iterator<char>(reader)), std::istreambuf_iterator<char>());
    reader.close();
    ExpectFeature(written == report, "written diagnostics file matches BuildDiagnosticsReport output");
    std::filesystem::remove(temp_path, ignored);
}

void TestManualUpdateCacheBusting() {
    const auto automatic_url = hardwarescope::BuildManifestRequestUrl(false, 12345U);
    ExpectFeature(automatic_url == L"https://raw.githubusercontent.com/Cero-SC/HardwareScope/main/updates/latest.json",
        "automatic update check uses canonical manifest URL without query string");

    const auto manual_url = hardwarescope::BuildManifestRequestUrl(true, 1796780000U);
    ExpectFeature(manual_url == L"https://raw.githubusercontent.com/Cero-SC/HardwareScope/main/updates/latest.json?t=1796780000",
        "manual update check appends cache-busting timestamp query parameter");
}

void TestNuvotonSuperIoIdentification() {
    const auto nct6687 = hardwarescope::IdentifyNuvotonSuperIo(0xD5U, 0x92U);
    ExpectFeature(nct6687.has_value() && nct6687->ec_register_space
            && std::wstring{nct6687->name} == L"Nuvoton NCT6687D",
        "NCT6687D identifies with EC register space");

    const auto nct6799 = hardwarescope::IdentifyNuvotonSuperIo(0xD8U, 0x02U);
    ExpectFeature(nct6799.has_value() && !nct6799->ec_register_space
            && std::wstring{nct6799->name} == L"Nuvoton NCT6799D",
        "NCT6799D identifies with banked register space");

    const auto nct6798 = hardwarescope::IdentifyNuvotonSuperIo(0xD4U, 0x28U);
    ExpectFeature(nct6798.has_value() && !nct6798->ec_register_space
            && std::wstring{nct6798->name} == L"Nuvoton NCT6798D",
        "NCT6798D identifies with banked register space");

    const auto nct6797 = hardwarescope::IdentifyNuvotonSuperIo(0xD4U, 0x51U);
    ExpectFeature(nct6797.has_value() && !nct6797->ec_register_space
            && std::wstring{nct6797->name} == L"Nuvoton NCT6797D",
        "NCT6797D identifies with banked register space");

    const auto nct6796 = hardwarescope::IdentifyNuvotonSuperIo(0xD4U, 0x23U);
    ExpectFeature(nct6796.has_value() && !nct6796->ec_register_space
            && std::wstring{nct6796->name} == L"Nuvoton NCT6796D",
        "NCT6796D identifies with banked register space");

    ExpectFeature(!hardwarescope::IdentifyNuvotonSuperIo(0xFFU, 0xFFU).has_value(),
        "unknown Super I/O chip ID is rejected");
}

} // namespace

int RunFeatureTests() {
    feature_failures = 0;
    TestIntelCpuDecodingAndSnapshot();
    TestTemperatureThresholdAlerts();
    TestDiagnosticsReportExport();
    TestManualUpdateCacheBusting();
    TestNuvotonSuperIoIdentification();
    return feature_failures;
}
