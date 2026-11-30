cmake_minimum_required(VERSION 3.25)

project(SoundFork VERSION 1.3.2 LANGUAGES CXX)

set(
  SOUNDFORK_VERSION
  "${PROJECT_VERSION}"
  CACHE STRING
  "User-visible SoundFork version"
)
if(NOT SOUNDFORK_VERSION MATCHES
   "^[0-9]+\\.[0-9]+\\.[0-9]+(-(alpha|beta|rc)\\.[0-9]+|-dev)?$")
  message(FATAL_ERROR "Invalid SOUNDFORK_VERSION '${SOUNDFORK_VERSION}'")
endif()

set(SOUNDFORK_VERSION_REVISION 0)
if(SOUNDFORK_VERSION MATCHES "-(alpha|beta|rc)\\.([0-9]+)$")
  set(SOUNDFORK_VERSION_REVISION "${CMAKE_MATCH_2}")
endif()
configure_file(
  src/version.hpp.in
  generated/soundfork_version.hpp
  @ONLY
)
configure_file(
  src/control-app/soundfork_version.rc.in
  generated/soundfork_version.rc
  @ONLY
)

if(NOT WIN32)
  message(FATAL_ERROR "SoundFork currently supports Windows only")
endif()

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR "SoundFork supports Windows x86 and x64")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Release archives are intended to run without a separately installed MSVC
# redistributable. No CRT-owned object crosses the ASIO COM boundary.
if(MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

include(CTest)
option(SOUNDFORK_ENABLE_STATIC_ANALYSIS "Enable MSVC code analysis" OFF)
option(SOUNDFORK_BUILD_OBS_PLUGIN "Build the optional OBS audio source" OFF)
option(SOUNDFORK_BUILD_LATENCY_PROBE "Build the opt-in manual ASIO/loopback latency probe" OFF)
set(SOUNDFORK_OBS_SDK_ROOT "" CACHE PATH "Prepared OBS headers and import library")

add_library(soundfork_warnings INTERFACE)
target_compile_definitions(soundfork_warnings INTERFACE
  WIN32_LEAN_AND_MEAN
  NOMINMAX
  _CRT_SECURE_NO_WARNINGS
)
if(MSVC)
  target_compile_options(soundfork_warnings INTERFACE
    /W4 /permissive- /utf-8 /EHsc /sdl /guard:cf
  )
  target_link_options(soundfork_warnings INTERFACE /guard:cf)
  if(SOUNDFORK_ENABLE_STATIC_ANALYSIS)
    target_compile_options(soundfork_warnings INTERFACE /analyze /WX)
  endif()
endif()

set(SOUNDFORK_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/asiosdk/common")

add_library(soundfork_bridge STATIC
  src/audio-bridge/application_relay.cpp
  src/audio-bridge/backend_factory.cpp
  src/audio-bridge/windows_audio_driver.cpp
  src/audio-bridge/windows_render_device.cpp
  src/audio-bridge/proxy_driver.cpp
  src/capture-backend/shared_ring.cpp
)
target_include_directories(soundfork_bridge
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${SOUNDFORK_SDK_DIR}"
)
target_link_libraries(soundfork_bridge PUBLIC soundfork_warnings ole32 advapi32 uuid avrt)
  if(SOUNDFORK_BUILD_LATENCY_PROBE)
    add_executable(soundfork_latency_probe tests/manual/asio_latency_probe.cpp)
    target_link_libraries(soundfork_latency_probe PRIVATE soundfork_bridge soundfork_warnings)
  endif()
if(BUILD_TESTING)
  add_executable(soundfork_windows_audio_tests tests/windows_audio_tests.cpp)
  target_link_libraries(soundfork_windows_audio_tests PRIVATE soundfork_bridge soundfork_warnings)
  add_test(NAME soundfork_windows_audio_tests COMMAND soundfork_windows_audio_tests)
  set_tests_properties(soundfork_windows_audio_tests PROPERTIES TIMEOUT 30 LABELS "audio;unit")
endif()

add_library(soundfork_driver SHARED
  src/asio-proxy/com_server.cpp
  src/asio-proxy/soundfork.def
)
target_link_libraries(soundfork_driver PRIVATE soundfork_bridge soundfork_warnings)
set_target_properties(soundfork_driver PROPERTIES
  OUTPUT_NAME "soundfork_driver"
  PREFIX ""
)

add_library(soundfork_fake_backend STATIC
  tests/fake-asio-driver/fake_asio_driver.cpp
)
target_include_directories(soundfork_fake_backend PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/tests/fake-asio-driver"
  "${SOUNDFORK_SDK_DIR}"
)
target_link_libraries(soundfork_fake_backend PUBLIC soundfork_warnings ole32)

add_executable(soundfork_tests
  tests/proxy_tests.cpp
)
target_link_libraries(soundfork_tests PRIVATE
  soundfork_bridge
  soundfork_fake_backend
  soundfork_warnings
)

add_executable(soundfork_com_tests
  tests/com_server_tests.cpp
)
target_include_directories(soundfork_com_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${SOUNDFORK_SDK_DIR}"
)
target_link_libraries(soundfork_com_tests PRIVATE soundfork_warnings ole32)
target_compile_definitions(soundfork_com_tests PRIVATE
  "SOUNDFORK_TEST_DRIVER_PATH=L\"$<TARGET_FILE:soundfork_driver>\""
)
add_dependencies(soundfork_com_tests soundfork_driver)

add_executable(soundfork_host
  tests/asio-test-host/main.cpp
)

add_executable(soundfork_capture_monitor
  src/capture-backend/monitor_main.cpp
  src/capture-backend/shared_ring.cpp
)
target_include_directories(soundfork_capture_monitor PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(soundfork_capture_monitor PRIVATE soundfork_warnings)

add_executable(soundfork_capture_tests
  tests/capture_ring_tests.cpp
  src/capture-backend/shared_ring.cpp
)
target_include_directories(soundfork_capture_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(soundfork_capture_tests PRIVATE soundfork_warnings)

add_library(soundfork_diagnostics STATIC src/diagnostics/async_log.cpp)
target_include_directories(soundfork_diagnostics PUBLIC src)
target_link_libraries(soundfork_diagnostics PUBLIC soundfork_warnings shell32 ole32)
target_include_directories(soundfork_diagnostics PUBLIC "${CMAKE_CURRENT_BINARY_DIR}/generated")

if(BUILD_TESTING)
  add_executable(soundfork_cross_bitness_tests tests/cross_bitness_tests.cpp src/capture-backend/hub_client.cpp)
  target_link_libraries(soundfork_cross_bitness_tests PRIVATE soundfork_bridge soundfork_fake_backend soundfork_warnings)
endif()

if(CMAKE_SIZEOF_VOID_P EQUAL 4)
  include(cmake/X86.cmake)
  return()
endif()

set(SOUNDFORK_RELAY_SOURCES
  src/capture-backend/discord_relay.cpp
  src/capture-backend/relay_clock.cpp
  src/capture-backend/shared_ring.cpp
  src/capture-backend/hub_client.cpp
)
add_executable(soundfork_discord_relay ${SOUNDFORK_RELAY_SOURCES})
target_include_directories(soundfork_discord_relay PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(soundfork_discord_relay PRIVATE
  soundfork_warnings
  soundfork_diagnostics
  ole32
  uuid
  avrt
)

add_library(soundfork_app_relay SHARED
  src/capture-backend/app_relay.cpp
  ${SOUNDFORK_RELAY_SOURCES}
)
target_compile_definitions(soundfork_app_relay PRIVATE SOUNDFORK_RELAY_NO_ENTRYPOINT)
target_include_directories(soundfork_app_relay PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(soundfork_app_relay PRIVATE
  soundfork_warnings soundfork_diagnostics ole32 uuid avrt)
set_target_properties(soundfork_app_relay PROPERTIES
  OUTPUT_NAME "soundfork_app_relay"
  PREFIX ""
)

add_executable(soundfork_capture_hub
  src/capture-backend/capture_hub.cpp
  src/capture-backend/hub_client.cpp
  src/capture-backend/shared_ring.cpp
)
target_include_directories(soundfork_capture_hub PRIVATE src)
target_link_libraries(soundfork_capture_hub PRIVATE soundfork_warnings soundfork_diagnostics avrt)
add_dependencies(soundfork_discord_relay soundfork_capture_hub)
add_dependencies(soundfork_app_relay soundfork_capture_hub)

add_executable(soundfork_hub_tests
  tests/capture_hub_tests.cpp
  src/capture-backend/hub_client.cpp
  src/capture-backend/shared_ring.cpp
)
target_include_directories(soundfork_hub_tests PRIVATE src)
target_link_libraries(soundfork_hub_tests PRIVATE soundfork_warnings)
add_dependencies(soundfork_hub_tests soundfork_capture_hub)

if(SOUNDFORK_BUILD_OBS_PLUGIN)
  include(cmake/ObsPlugin.cmake)
endif()

add_executable(soundfork_relay_tests
  tests/relay_clock_tests.cpp
  src/capture-backend/relay_clock.cpp
  src/capture-backend/shared_ring.cpp
)
target_include_directories(soundfork_relay_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(soundfork_relay_tests PRIVATE soundfork_warnings)

add_executable(soundfork_soak_tests
  tests/soak_tests.cpp
)
target_link_libraries(soundfork_soak_tests PRIVATE
  soundfork_bridge
  soundfork_fake_backend
  soundfork_warnings
  psapi
)
target_include_directories(soundfork_host PRIVATE "${SOUNDFORK_SDK_DIR}")
target_include_directories(soundfork_host PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(soundfork_host PRIVATE
  soundfork_bridge
  soundfork_warnings
  ole32
  advapi32
)

add_library(soundfork_obs_manager STATIC src/control-app/obs_plugin_manager.cpp)
target_include_directories(soundfork_obs_manager PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(soundfork_obs_manager PUBLIC soundfork_warnings version shell32 ole32 uuid)

add_library(soundfork_relay_settings STATIC src/control-app/relay_settings.cpp)
target_include_directories(soundfork_relay_settings PUBLIC src)
target_link_libraries(soundfork_relay_settings PUBLIC soundfork_warnings advapi32)

add_executable(soundfork_control WIN32
  src/control-app/control_main.cpp
  src/control-app/ui_strings.cpp
  src/control-app/update_checker.cpp
  src/control-app/update_download.cpp
  src/control-app/update_dialog.cpp
  src/control-app/soundfork_control.rc
  "${CMAKE_CURRENT_BINARY_DIR}/generated/soundfork_version.rc"
  src/capture-backend/shared_ring.cpp
)
target_include_directories(soundfork_control PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_BINARY_DIR}/generated"
)
target_link_libraries(soundfork_control PRIVATE
  soundfork_obs_manager
  soundfork_relay_settings
  soundfork_diagnostics
  soundfork_warnings
  ole32
  uuid
  advapi32
  shell32
  comctl32
  winhttp
  windowsapp
  bcrypt
)

if(SOUNDFORK_BUILD_OBS_PLUGIN)
  target_compile_definitions(soundfork_control PRIVATE SOUNDFORK_EXPECT_OBS_PAYLOAD)
  add_dependencies(soundfork_control soundfork_obs_bundle)
endif()

if(BUILD_TESTING)
  find_program(SOUNDFORK_POWERSHELL NAMES pwsh powershell REQUIRED)
  add_executable(soundfork_update_download_tests tests/update_download_tests.cpp
    src/control-app/update_checker.cpp src/control-app/update_download.cpp)
  target_include_directories(soundfork_update_download_tests PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
  target_link_libraries(soundfork_update_download_tests PRIVATE soundfork_warnings winhttp windowsapp bcrypt shell32 ole32)
  add_test(NAME soundfork_update_download_tests COMMAND soundfork_update_download_tests)
  set_tests_properties(soundfork_update_download_tests PROPERTIES TIMEOUT 20 LABELS "deployment;security;unit")
  add_executable(soundfork_update_dialog_tests tests/update_dialog_tests.cpp
    src/control-app/update_checker.cpp src/control-app/update_download.cpp src/control-app/soundfork_control.rc)
  target_include_directories(soundfork_update_dialog_tests PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
  target_link_libraries(soundfork_update_dialog_tests PRIVATE soundfork_warnings winhttp windowsapp bcrypt shell32 ole32 comctl32)
  add_test(NAME soundfork_update_dialog_tests COMMAND soundfork_update_dialog_tests)
  set_tests_properties(soundfork_update_dialog_tests PROPERTIES TIMEOUT 20 LABELS "deployment;security;ui")
  add_executable(soundfork_update_preferences_tests tests/update_preferences_tests.cpp)
  target_include_directories(soundfork_update_preferences_tests PRIVATE src)
  target_link_libraries(soundfork_update_preferences_tests PRIVATE soundfork_warnings advapi32)
  add_test(NAME soundfork_update_preferences_tests COMMAND soundfork_update_preferences_tests)
  add_test(NAME soundfork_installer_policy_tests COMMAND "${SOUNDFORK_POWERSHELL}"
    -NoLogo -NoProfile -NonInteractive -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/installer_policy_tests.ps1")
  add_test(NAME soundfork_release_process_tests COMMAND "${SOUNDFORK_POWERSHELL}"
    -NoLogo -NoProfile -NonInteractive -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/release_process_tests.ps1")
  set_tests_properties(soundfork_release_process_tests PROPERTIES TIMEOUT 45)
  add_test(NAME soundfork_download_tests COMMAND "${SOUNDFORK_POWERSHELL}"
    -NoLogo -NoProfile -NonInteractive -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/download_tests.ps1")
  set_tests_properties(soundfork_download_tests PROPERTIES TIMEOUT 30 LABELS "deployment;security;unit")
  add_executable(soundfork_control_ui_tests
    tests/control_ui_tests.cpp
    src/control-app/ui_strings.cpp
    src/control-app/update_checker.cpp
    src/control-app/update_download.cpp
    src/control-app/update_dialog.cpp
    src/control-app/soundfork_control.rc
    "${CMAKE_CURRENT_BINARY_DIR}/generated/soundfork_version.rc"
    src/capture-backend/shared_ring.cpp
  )
  target_include_directories(soundfork_control_ui_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_BINARY_DIR}/generated")
  target_link_libraries(soundfork_control_ui_tests PRIVATE soundfork_obs_manager soundfork_relay_settings
    soundfork_diagnostics soundfork_warnings ole32 uuid advapi32 shell32 comctl32 winhttp windowsapp bcrypt)
  add_executable(soundfork_diagnostics_tests tests/diagnostics_tests.cpp)
  target_link_libraries(soundfork_diagnostics_tests PRIVATE soundfork_diagnostics)
  add_test(NAME soundfork_diagnostics_tests COMMAND soundfork_diagnostics_tests)
  set_tests_properties(soundfork_diagnostics_tests PROPERTIES TIMEOUT 30)
  add_test(NAME soundfork_control_ui_tests COMMAND soundfork_control_ui_tests --test)
  set_tests_properties(soundfork_control_ui_tests PROPERTIES TIMEOUT 20)
  add_executable(soundfork_control_status_tests tests/control_status_tests.cpp)
  target_include_directories(soundfork_control_status_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(soundfork_control_status_tests PRIVATE soundfork_warnings)
  add_test(NAME soundfork_control_status_tests COMMAND soundfork_control_status_tests)
  add_executable(soundfork_relay_settings_tests tests/relay_settings_tests.cpp)
  target_link_libraries(soundfork_relay_settings_tests PRIVATE soundfork_relay_settings ole32)
  add_dependencies(soundfork_relay_settings_tests soundfork_control)
  add_test(NAME soundfork_relay_settings_tests COMMAND soundfork_relay_settings_tests --case settings)
  set_tests_properties(soundfork_relay_settings_tests PROPERTIES TIMEOUT 20)
  add_test(NAME soundfork_control_instance_tests COMMAND soundfork_relay_settings_tests --case instances)
  add_test(NAME soundfork_disabled_startup_tests COMMAND soundfork_relay_settings_tests
    --case disabled-startup "$<TARGET_FILE:soundfork_control>")
  set_tests_properties(soundfork_control_instance_tests soundfork_disabled_startup_tests PROPERTIES TIMEOUT 30)
  add_executable(soundfork_obs_manager_tests tests/obs_plugin_manager_tests.cpp)
  target_link_libraries(soundfork_obs_manager_tests PRIVATE soundfork_obs_manager)
  add_dependencies(soundfork_obs_manager_tests soundfork_control)
  add_test(NAME soundfork_obs_manager_tests COMMAND soundfork_obs_manager_tests "$<TARGET_FILE:soundfork_control>")
  add_executable(soundfork_app_relay_tests tests/app_relay_tests.cpp)
  add_executable(soundfork_unique_handle_tests tests/unique_handle_tests.cpp)
  add_executable(soundfork_application_relay_allocation_tests tests/application_relay_allocation_tests.cpp)
  target_include_directories(soundfork_application_relay_allocation_tests PRIVATE src)
  target_link_libraries(soundfork_application_relay_allocation_tests PRIVATE soundfork_warnings)
  add_test(NAME soundfork_application_relay_allocation_tests COMMAND soundfork_application_relay_allocation_tests)
  set_tests_properties(soundfork_application_relay_allocation_tests PROPERTIES TIMEOUT 15)
  target_include_directories(soundfork_unique_handle_tests PRIVATE src)
  target_link_libraries(soundfork_unique_handle_tests PRIVATE soundfork_warnings)
  add_test(NAME soundfork_unique_handle_tests COMMAND soundfork_unique_handle_tests)
  set_tests_properties(soundfork_unique_handle_tests PROPERTIES TIMEOUT 10)
  add_executable(soundfork_app_relay_lifecycle_tests tests/app_relay_lifecycle_tests.cpp)
  target_include_directories(soundfork_app_relay_lifecycle_tests PRIVATE src)
  target_link_libraries(soundfork_app_relay_lifecycle_tests PRIVATE soundfork_diagnostics soundfork_warnings)
  add_test(NAME soundfork_app_relay_lifecycle_tests COMMAND soundfork_app_relay_lifecycle_tests)
  set_tests_properties(soundfork_app_relay_lifecycle_tests PROPERTIES TIMEOUT 15)
  target_link_libraries(soundfork_app_relay_tests PRIVATE soundfork_warnings)
  add_dependencies(soundfork_app_relay_tests soundfork_app_relay)
  add_test(NAME soundfork_app_relay_tests
    COMMAND soundfork_app_relay_tests "$<TARGET_FILE:soundfork_app_relay>")
endif()

if(BUILD_TESTING)
  add_test(NAME soundfork_proxy_tests COMMAND soundfork_tests)
  add_executable(soundfork_sample_format_tests tests/sample_format_tests.cpp)
  target_include_directories(soundfork_sample_format_tests PRIVATE src)
  target_link_libraries(soundfork_sample_format_tests PRIVATE soundfork_warnings)
  add_test(NAME soundfork_sample_format_tests COMMAND soundfork_sample_format_tests)
  # Always included in normal CI/releases. Four formats, 30 simulated seconds
  # each; long accelerated and real-time hardware trials remain manual.
  add_test(NAME soundfork_soak_ci_tests COMMAND soundfork_soak_tests --seconds 30 --format all)
  set_tests_properties(soundfork_soak_ci_tests PROPERTIES TIMEOUT 60 LABELS "audio;accelerated;ci")
  add_test(
    NAME soundfork_com_server_tests
    COMMAND soundfork_com_tests
  )
  add_test(NAME soundfork_host_list COMMAND soundfork_host --list)
  add_test(NAME soundfork_capture_ring_tests COMMAND soundfork_capture_tests)
  add_test(NAME soundfork_capture_hub_tests COMMAND soundfork_hub_tests)
  add_test(NAME soundfork_capture_hub_format_tests COMMAND soundfork_hub_tests --formats)
  set_tests_properties(soundfork_capture_hub_format_tests PROPERTIES TIMEOUT 30)
  set_tests_properties(soundfork_capture_hub_tests PROPERTIES TIMEOUT 30)
  add_test(NAME soundfork_relay_clock_tests COMMAND soundfork_relay_tests)
  add_test(
    NAME soundfork_discord_relay_list
    COMMAND soundfork_discord_relay --list-endpoints
  )
  add_test(NAME soundfork_control_smoke COMMAND soundfork_control --self-test)
  set_tests_properties(soundfork_proxy_tests soundfork_sample_format_tests soundfork_capture_ring_tests
    soundfork_relay_clock_tests PROPERTIES LABELS "audio;unit")
  set_tests_properties(soundfork_capture_hub_tests soundfork_capture_hub_format_tests PROPERTIES LABELS "audio;integration")
  set_tests_properties(soundfork_com_server_tests soundfork_host_list soundfork_discord_relay_list
    PROPERTIES TIMEOUT 30 LABELS "smoke;interop")
  set_tests_properties(soundfork_installer_policy_tests soundfork_release_process_tests
    PROPERTIES LABELS "deployment")
  set_tests_properties(soundfork_control_ui_tests soundfork_control_status_tests soundfork_control_smoke
    soundfork_relay_settings_tests soundfork_control_instance_tests soundfork_disabled_startup_tests
    soundfork_obs_manager_tests PROPERTIES LABELS "control")
  set_tests_properties(soundfork_app_relay_tests PROPERTIES TIMEOUT 20 LABELS "audio;smoke;interop")
  set_tests_properties(soundfork_diagnostics_tests PROPERTIES LABELS "diagnostics")
endif()

install(TARGETS
  soundfork_driver
  soundfork_host
  soundfork_capture_monitor
  soundfork_discord_relay
  soundfork_app_relay
  soundfork_capture_hub
  soundfork_control
  RUNTIME DESTINATION bin
  LIBRARY DESTINATION bin
)
install(FILES
  README.md
  README.en.md
  LICENSE
  THIRD_PARTY_NOTICES.md
  THIRD_PARTY_NOTICES.en.md
  DESTINATION .
)
install(FILES
  docs/DETAILS.md
  docs/DETAILS.en.md
  docs/DEVELOPMENT.md
  docs/DEVELOPMENT.en.md
  DESTINATION docs
)
install(FILES
  assets/soundfork.ico
  DESTINATION assets
)
install(PROGRAMS
  scripts/Get-SoundForkStatus.ps1
  scripts/Install-SoundFork.ps1
  scripts/Register-SoundFork.ps1
  scripts/Remove-SoundFork.ps1
  scripts/Start-SoundForkRelay.ps1
  scripts/Stop-SoundForkRelay.ps1
  scripts/Test-SoundForkSoak.ps1
  scripts/Unregister-SoundFork.ps1
  scripts/Watch-SoundForkHardwareSoak.ps1
  DESTINATION scripts
)
