cmake_minimum_required(VERSION 3.28)

project(HardwareScopeNative VERSION 2.0.21 LANGUAGES CXX RC)

file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/resources/Nvidia.bin" NVIDIA_MODULE_SHA256)
if(NOT NVIDIA_MODULE_SHA256 STREQUAL "2a51262b7215bf3ea82c0f507bc4af50243141f82542dfe611a885c71ce2629a")
    message(FATAL_ERROR "Bundled NVIDIA PawnIO module checksum mismatch")
endif()

file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/resources/IntelMSR.bin" INTEL_MSR_MODULE_SHA256)
if(NOT INTEL_MSR_MODULE_SHA256 STREQUAL "30a5a302283de1e080dfee99e686eca91d7e53e911095cb91a320fb961f1ce12")
    message(FATAL_ERROR "Bundled IntelMSR PawnIO module checksum mismatch")
endif()

# Refuse to package an unexpected prerequisite, even in offline/local builds.
file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/third_party/pawnio/PawnIO_setup.exe" PAWNIO_SHA256)
if(NOT PAWNIO_SHA256 STREQUAL "1f519a22e47187f70a1379a48ca604981c4fcf694f4e65b734aaa74a9fba3032")
    message(FATAL_ERROR "Bundled PawnIO 2.2.0 checksum mismatch")
endif()

file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/third_party/presentmon/PresentMon-2.4.1-x64.exe" PRESENTMON_SHA256)
if(NOT PRESENTMON_SHA256 STREQUAL "d74183e7ae630f72cd3690be0373ecbfdc6cbb86578148aab8fa2a7166068f34")
    message(FATAL_ERROR "Bundled PresentMon 2.4.1 checksum mismatch")
endif()

configure_file(installer/HardwareScope.iss.in HardwareScope.iss @ONLY)
configure_file(resources/HardwareScopeVersion.rc.in HardwareScopeVersion.rc @ONLY)
set(HARDWARESCOPE_VERSION_RESOURCE "${CMAKE_CURRENT_BINARY_DIR}/HardwareScopeVersion.rc")

option(HARDWARESCOPE_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)
option(HARDWARESCOPE_REQUIRE_SIGNED_INSTALLER "Require the pinned Authenticode publisher before elevation" OFF)

if(MSVC)
    # Keep the public installer and portable ZIP self-contained. A clean Windows
    # machine must not need a separately installed Visual C++ redistributable.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

add_library(hardwarescope_core STATIC
    src/amd_gpu_provider.cpp
    src/amd_zen_provider.cpp
    src/app_settings.cpp
    src/ddr5_temperature_provider.cpp
    src/diagnostics_report.cpp
    src/file_verification.cpp
    src/frame_rate_tracker.cpp
    src/frame_sample_bridge.cpp
    src/frame_telemetry.cpp
    src/game_detector.cpp
    src/game_profiles.cpp
    src/graph_model.cpp
    src/intel_cpu_provider.cpp
    src/legacy_settings_migration.cpp
    src/monitoring_control.cpp
    src/osd_model.cpp
    src/nvidia_gpu_provider.cpp
    src/nct6687_provider.cpp
    src/pawn_io.cpp
    src/presentmon_fps_runner.cpp
    src/privileged_sensor_collector.cpp
    src/sensor_bridge.cpp
    src/sensor_explanations.cpp
    src/session_recorder.cpp
    src/sensor_worker.cpp
    src/sensor_view_model.cpp
    src/storage_temperature_provider.cpp
    src/startup_registration.cpp
    src/system_performance_provider.cpp
    src/ui_palette.cpp
    src/update_manifest.cpp
    src/update_client.cpp
    src/update_coordinator.cpp
)

target_include_directories(hardwarescope_core PUBLIC include)
target_include_directories(hardwarescope_core SYSTEM PRIVATE third_party)
target_compile_features(hardwarescope_core PUBLIC cxx_std_23)
target_compile_definitions(hardwarescope_core PUBLIC
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    HARDWARESCOPE_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    HARDWARESCOPE_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    HARDWARESCOPE_VERSION_PATCH=${PROJECT_VERSION_PATCH}
)
target_link_libraries(hardwarescope_core PUBLIC shell32 ole32 powrprof advapi32 bcrypt comctl32 dwmapi uxtheme winhttp)

set(HARDWARESCOPE_APP_SOURCES
    src/main.cpp
    src/graph_window.cpp
    src/native_window.cpp
    src/native_window_actions.cpp
    src/osd_window.cpp
    src/settings_window.cpp
    src/settings_window_render.cpp
    src/tray_panel_window.cpp
    src/update_prompt_window.cpp
    resources/HardwareScope.rc
    ${HARDWARESCOPE_VERSION_RESOURCE}
)

function(add_hardwarescope_app target_name internal_test_hooks)
    add_executable(${target_name} WIN32 ${HARDWARESCOPE_APP_SOURCES})
    # Merge our DPI/UAC/Common-Controls declarations into the linker-generated
    # embedded manifest. An RT_MANIFEST entry in the .rc file is overwritten by
    # MSVC's default manifest step and therefore cannot carry these declarations.
    target_link_options(${target_name} PRIVATE
        "/MANIFESTINPUT:${CMAKE_CURRENT_SOURCE_DIR}/resources/app.manifest"
    )
    target_link_libraries(${target_name} PRIVATE
        hardwarescope_core
        d2d1
        dwrite
        dwmapi
        shcore
        comctl32
        ole32
        gdi32
        comdlg32
        windowscodecs
    )
    target_compile_definitions(${target_name} PRIVATE
        HARDWARESCOPE_VERSION=L"${PROJECT_VERSION}"
        HARDWARESCOPE_INTERNAL_TEST_HOOKS=${internal_test_hooks}
    )
endfunction()

# The packaged app contains no test-only window messages. Automated UI and soak
# probes run against the separate instrumented binary built from the same code.
add_hardwarescope_app(HardwareScopeNative 0)
add_hardwarescope_app(HardwareScopeNativeInstrumented 1)

add_executable(HardwareScopeNativeTests
    tests/core_tests.cpp
    tests/feature_tests.cpp
    tests/frame_telemetry_tests.cpp
)
target_link_libraries(HardwareScopeNativeTests PRIVATE hardwarescope_core)

# Manual live test only: same capture/math/renderer, isolated ETW session. Never
# package this probe or run it in CTest (requires a user-approved running game).
add_executable(HardwareScopeLiveFpsOsdProbe
    tests/live_fps_osd_probe.cpp
    src/presentmon_fps_runner.cpp
    src/osd_window.cpp
)
target_compile_definitions(HardwareScopeLiveFpsOsdProbe PRIVATE HARDWARESCOPE_ISOLATED_FPS_PROBE=1)
target_compile_options(HardwareScopeLiveFpsOsdProbe PRIVATE /W4 /WX /permissive- /utf-8 /EHsc)
target_link_libraries(HardwareScopeLiveFpsOsdProbe PRIVATE hardwarescope_core gdi32 user32 shcore)
add_custom_command(TARGET HardwareScopeLiveFpsOsdProbe POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/presentmon/PresentMon-2.4.1-x64.exe"
        "$<TARGET_FILE_DIR:HardwareScopeLiveFpsOsdProbe>/PresentMon.exe")

add_executable(HardwareScopeNativeUiSmokeTests
    tests/ui_smoke_tests.cpp
)
target_include_directories(HardwareScopeNativeUiSmokeTests PRIVATE include)
target_compile_features(HardwareScopeNativeUiSmokeTests PRIVATE cxx_std_23)
target_link_libraries(HardwareScopeNativeUiSmokeTests PRIVATE user32)

add_executable(HardwareScopeNativeUpdateUiSmokeTests
    tests/update_ui_smoke_tests.cpp
)
target_include_directories(HardwareScopeNativeUpdateUiSmokeTests PRIVATE include)
target_link_libraries(HardwareScopeNativeUpdateUiSmokeTests PRIVATE user32)

add_executable(HardwareScopeNativeHardwareProbe
    tests/hardware_probe.cpp
    resources/HardwareProbe.rc
)
target_link_libraries(HardwareScopeNativeHardwareProbe PRIVATE hardwarescope_core)

add_executable(HardwareScopeNativeSystemProbe
    tests/system_probe.cpp
)
target_link_libraries(HardwareScopeNativeSystemProbe PRIVATE hardwarescope_core)

add_executable(HardwareScopeNativeGpuProbe
    tests/gpu_probe.cpp
)
target_link_libraries(HardwareScopeNativeGpuProbe PRIVATE hardwarescope_core)

# Explicitly invoked hardware qualification; never shipped or run in CTest.
add_executable(HardwareScopeNvidiaHotspotProbe tests/nvidia_hotspot_probe.cpp resources/HardwareProbe.rc)
target_link_libraries(HardwareScopeNvidiaHotspotProbe PRIVATE hardwarescope_core)
target_compile_options(HardwareScopeNvidiaHotspotProbe PRIVATE /W4 /WX /permissive- /utf-8 /EHsc)

add_executable(HardwareScopeNativeSensorService
    src/sensor_service_main.cpp
    resources/SensorService.rc
    ${HARDWARESCOPE_VERSION_RESOURCE}
)
target_link_libraries(HardwareScopeNativeSensorService PRIVATE hardwarescope_core advapi32)
add_custom_command(TARGET HardwareScopeNativeSensorService POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/presentmon/PresentMon-2.4.1-x64.exe"
        "$<TARGET_FILE_DIR:HardwareScopeNativeSensorService>/PresentMon.exe")

add_executable(HardwareScopeNativeUpdater WIN32
    src/updater_main.cpp
    resources/Updater.rc
    ${HARDWARESCOPE_VERSION_RESOURCE}
)
target_link_libraries(HardwareScopeNativeUpdater PRIVATE hardwarescope_core shell32)

function(configure_installer_signature target enforce)
    if(enforce)
        target_compile_definitions(${target} PRIVATE HARDWARESCOPE_REQUIRE_SIGNED_INSTALLER=1)
        target_sources(${target} PRIVATE src/installer_signature.cpp)
        target_link_libraries(${target} PRIVATE wintrust crypt32)
    endif()
endfunction()
configure_installer_signature(HardwareScopeNativeUpdater "${HARDWARESCOPE_REQUIRE_SIGNED_INSTALLER}")

add_executable(HardwareScopeNativeUpdateRelaunchFixture WIN32
    tests/update_relaunch_fixture.cpp
)
target_compile_features(HardwareScopeNativeUpdateRelaunchFixture PRIVATE cxx_std_23)
target_compile_definitions(HardwareScopeNativeUpdateRelaunchFixture PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)

add_executable(HardwareScopeNativeUpdaterRecoveryTests
    tests/updater_recovery_tests.cpp
)
target_compile_features(HardwareScopeNativeUpdaterRecoveryTests PRIVATE cxx_std_23)
target_compile_definitions(HardwareScopeNativeUpdaterRecoveryTests PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
add_dependencies(HardwareScopeNativeUpdaterRecoveryTests HardwareScopeNativeUpdater HardwareScopeNativeUpdateRelaunchFixture)

add_executable(HardwareScopeNativeUpdateProbe
    tests/update_probe.cpp
)
target_link_libraries(HardwareScopeNativeUpdateProbe PRIVATE hardwarescope_core)

add_executable(HardwareScopeNativeBridgeProbe
    tests/bridge_probe.cpp
)
target_link_libraries(HardwareScopeNativeBridgeProbe PRIVATE hardwarescope_core)

add_executable(HardwareScopeNativeFpsProbe
    tests/fps_probe.cpp
    src/etw_fps_monitor.cpp
)
target_link_libraries(HardwareScopeNativeFpsProbe PRIVATE hardwarescope_core)

# Manual runner probe only. Compile its runner with the isolated session name;
# a definition on the executable alone would not change the core library copy.
add_executable(HardwareScopeNativePresentMonRunnerProbe
    tests/presentmon_runner_probe.cpp
    src/presentmon_fps_runner.cpp
)
target_compile_definitions(HardwareScopeNativePresentMonRunnerProbe PRIVATE HARDWARESCOPE_ISOLATED_FPS_PROBE=1)
target_link_libraries(HardwareScopeNativePresentMonRunnerProbe PRIVATE hardwarescope_core)
add_custom_command(TARGET HardwareScopeNativePresentMonRunnerProbe POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/presentmon/PresentMon-2.4.1-x64.exe"
        "$<TARGET_FILE_DIR:HardwareScopeNativePresentMonRunnerProbe>/PresentMon.exe")

add_executable(HardwareScopeNativeFpsGameFixture-Win64-Shipping WIN32
    tests/fps_game_fixture.cpp
)
target_link_libraries(HardwareScopeNativeFpsGameFixture-Win64-Shipping PRIVATE d3d11 dxgi user32)

add_executable(HardwareScopeNativeWorkerProbe
    tests/native_worker_probe.cpp
)
target_link_libraries(HardwareScopeNativeWorkerProbe PRIVATE hardwarescope_core)

add_executable(HardwareScopeNativeSoakProbe
    tests/soak_probe.cpp
)
target_include_directories(HardwareScopeNativeSoakProbe PRIVATE include)
target_compile_features(HardwareScopeNativeSoakProbe PRIVATE cxx_std_23)
target_compile_definitions(HardwareScopeNativeSoakProbe PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(HardwareScopeNativeSoakProbe PRIVATE user32 psapi)

add_executable(HardwareScopeNativeSoakStressProbe
    tests/soak_probe.cpp
)
target_include_directories(HardwareScopeNativeSoakStressProbe PRIVATE include)
target_compile_features(HardwareScopeNativeSoakStressProbe PRIVATE cxx_std_23)
target_compile_definitions(HardwareScopeNativeSoakStressProbe PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX HARDWARESCOPE_SOAK_DEFAULT_STRESS=1)
target_link_libraries(HardwareScopeNativeSoakStressProbe PRIVATE user32 psapi)

add_executable(HardwareScopeNativeSensorExport
    tests/sensor_export.cpp
    resources/SensorExport.rc
)
target_link_libraries(HardwareScopeNativeSensorExport PRIVATE hardwarescope_core)

foreach(target hardwarescope_core HardwareScopeNative HardwareScopeNativeInstrumented HardwareScopeNativeTests HardwareScopeNativeUiSmokeTests HardwareScopeNativeUpdateUiSmokeTests HardwareScopeNativeHardwareProbe HardwareScopeNativeSystemProbe HardwareScopeNativeGpuProbe HardwareScopeNativeSensorService HardwareScopeNativeUpdater HardwareScopeNativeUpdateRelaunchFixture HardwareScopeNativeUpdaterRecoveryTests HardwareScopeNativeUpdateProbe HardwareScopeNativeBridgeProbe HardwareScopeNativeFpsProbe HardwareScopeNativePresentMonRunnerProbe HardwareScopeNativeFpsGameFixture-Win64-Shipping HardwareScopeNativeWorkerProbe HardwareScopeNativeSoakProbe HardwareScopeNativeSoakStressProbe HardwareScopeNativeSensorExport)
    target_compile_options(${target} PRIVATE
        /W4
        /permissive-
        /Zc:__cplusplus
        /Zc:preprocessor
        /utf-8
        /EHsc
        $<$<BOOL:${HARDWARESCOPE_WARNINGS_AS_ERRORS}>:/WX>
    )
endforeach()

include(CTest)
if(BUILD_TESTING)
    foreach(mode IN ITEMS OFF ON)
        set(signature_test HardwareScopeInstallerSignatureTests${mode})
        add_executable(${signature_test} tests/installer_signature_tests.cpp)
        target_include_directories(${signature_test} PRIVATE include)
        target_compile_features(${signature_test} PRIVATE cxx_std_23)
        target_compile_options(${signature_test} PRIVATE /W4 $<$<BOOL:${HARDWARESCOPE_WARNINGS_AS_ERRORS}>:/WX>)
        configure_installer_signature(${signature_test} "${mode}")
        add_test(NAME HardwareScopeNative.InstallerSignature.${mode} COMMAND ${signature_test} ${mode})
    endforeach()
    add_dependencies(HardwareScopeNativeTests HardwareScopeInstallerSignatureTestsOFF HardwareScopeInstallerSignatureTestsON)
    if(HARDWARESCOPE_REQUIRE_SIGNED_INSTALLER)
        foreach(scenario IN ITEMS CorrectPin WrongPin Tampered Unsigned Missing EmptyPin)
            set(test_name HardwareScopeNative.InstallerSignature.ON.${scenario})
            add_test(NAME ${test_name} COMMAND HardwareScopeInstallerSignatureTestsON ON ${scenario})
            set_tests_properties(${test_name} PROPERTIES SKIP_RETURN_CODE 77)
        endforeach()
    endif()
    add_test(NAME HardwareScopeNative.Core COMMAND HardwareScopeNativeTests)
    add_test(NAME HardwareScopeNative.UpdaterRecovery COMMAND HardwareScopeNativeUpdaterRecoveryTests)
    # Prefer pwsh on hosted runners: launching Windows PowerShell from pwsh can
    # inherit an incompatible PSModulePath and hide built-in hashing commands.
    find_program(HARDWARESCOPE_TEST_POWERSHELL NAMES pwsh powershell REQUIRED)
    add_test(NAME HardwareScopeNative.ReleaseEvidence
        COMMAND "${HARDWARESCOPE_TEST_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/release_evidence_tests.ps1")
endif()

set_property(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT HardwareScopeNative)

install(PROGRAMS $<TARGET_FILE:HardwareScopeNative> DESTINATION . RENAME HardwareScope.exe)
install(FILES third_party/nlohmann/LICENSE.MIT DESTINATION . RENAME nlohmann-json-LICENSE.txt)
install(PROGRAMS $<TARGET_FILE:HardwareScopeNativeUpdater> DESTINATION . RENAME HardwareScopeUpdater.exe)
install(PROGRAMS $<TARGET_FILE:HardwareScopeNativeSensorService> DESTINATION . RENAME HardwareScopeSensorService.exe)
install(PROGRAMS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/presentmon/PresentMon-2.4.1-x64.exe" DESTINATION . RENAME PresentMon.exe)
install(FILES LICENSE.txt THIRD_PARTY_NOTICES.md PRIVACY.md CODE_SIGNING_POLICY.md README.md DESTINATION .)
install(PROGRAMS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/pawnio/PawnIO_setup.exe" DESTINATION prerequisites)
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/third_party/pawnio/README.md" DESTINATION prerequisites)
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/resources/PawnIO-Modules-COPYING.txt" DESTINATION .)

set(CPACK_GENERATOR ZIP)
set(CPACK_PACKAGE_NAME HardwareScope)
set(CPACK_PACKAGE_VENDOR HardwareScope)
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_FILE_NAME "HardwareScope-${PROJECT_VERSION}-x64")
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY OFF)
include(CPack)
