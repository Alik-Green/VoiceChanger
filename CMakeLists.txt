cmake_minimum_required(VERSION 3.25)

# =============================================================================
# VoiceChanger - Stage 1
#
# Targets
#   vc_juce       Static library that compiles the JUCE modules exactly once.
#                 Core modules only when VC_BUILD_APP=OFF (Linux CI: no X11,
#                 no ALSA), plus GUI/device modules when VC_BUILD_APP=ON.
#   vc_core       Static library: DSP, graph, settings, self-test. Uses only
#                 juce_core / juce_audio_basics headers - NO GUI or device
#                 code. Linux CI builds it with VC_BUILD_APP=OFF, which fails
#                 to compile if GUI/device headers ever leak into it.
#   VoiceChanger  The Windows GUI app (juce_add_gui_app).
#   vc_tests      CTest executable (tests/).
# =============================================================================

# Extracted archive timestamps = extraction time (avoids stale-rebuild issues).
if(POLICY CMP0135)
  cmake_policy(SET CMP0135 NEW)
endif()

project(VoiceChanger VERSION 0.0.1 LANGUAGES C CXX)

# --- Version -----------------------------------------------------------------
# VC_VERSION: full display version from the git tag, e.g. "0.1.0-alpha.1".
# VC_VERSION_NUMERIC: X.Y.Z for JUCE VERSION and the Windows VERSIONINFO
# resource, which only accepts numbers, so it is derived from VC_VERSION.
# release.yml passes -DVC_VERSION=<tag without v>; CI passes 0.0.1-ci.<run>;
# local builds default to the project version with a "-dev" suffix.
set(VC_VERSION "${PROJECT_VERSION}-dev" CACHE STRING "Full display version")
string(REGEX MATCH "^[0-9]+\\.[0-9]+\\.[0-9]+" _vc_numeric "${VC_VERSION}")
if(NOT _vc_numeric)
  message(FATAL_ERROR "VC_VERSION must start with X.Y.Z, got '${VC_VERSION}'")
endif()
set(VC_VERSION_NUMERIC "${_vc_numeric}")
string(REPLACE "." ";" _vc_parts "${VC_VERSION_NUMERIC}")
list(GET _vc_parts 0 VC_VERSION_NUMERIC_MAJOR)
list(GET _vc_parts 1 VC_VERSION_NUMERIC_MINOR)
list(GET _vc_parts 2 VC_VERSION_NUMERIC_PATCH)
message(STATUS "VoiceChanger version: ${VC_VERSION} (numeric ${VC_VERSION_NUMERIC})")

# --- Options -----------------------------------------------------------------
option(VC_BUILD_APP   "Build the JUCE GUI app (OFF = vc_core + tests only)" ON)
option(VC_ENABLE_ASIO "Enable ASIO (JUCE bundled Steinberg headers, GPLv3 or Steinberg licence - read README first)" OFF)
option(VC_BUILD_TESTS "Build tests" ON)

# --- Language / compiler -----------------------------------------------------
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(MSVC)
  # Static CRT (/MT, /MTd in Debug): single self-contained exe, no VC++ redist DLLs.
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  # Embedded debug info (/Z7) so sccache can cache MSVC objects.
  set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
  # Release already uses /O2 /Ob2 /DNDEBUG; stated explicitly as a requirement.
  add_compile_options($<$<CONFIG:Release>:/O2> /utf-8 /permissive-)
endif()

# Use ccache/sccache when present (CI installs it; local builds work without).
if(NOT CMAKE_CXX_COMPILER_LAUNCHER)
  find_program(VC_SCCACHE sccache)
  find_program(VC_CCACHE ccache)
  if(VC_SCCACHE)
    set(CMAKE_C_COMPILER_LAUNCHER "${VC_SCCACHE}")
    set(CMAKE_CXX_COMPILER_LAUNCHER "${VC_SCCACHE}")
  elseif(VC_CCACHE)
    set(CMAKE_C_COMPILER_LAUNCHER "${VC_CCACHE}")
    set(CMAKE_CXX_COMPILER_LAUNCHER "${VC_CCACHE}")
  endif()
endif()

# --- Dependencies (pinned, never a branch) -----------------------------------
include(FetchContent)
set(FETCHCONTENT_QUIET OFF)

# Each dependency is an immutable archive of an exact commit, verified by
# SHA-256. FETCHCONTENT_BASE_DIR / the download dir is cached in CI.

# JUCE 8.0.17-security: latest 8.x release (2026-11-02), security fixes on top
# of 8.0.15 (WAV/AIFF/Zip/XML/JSON parser hardening - relevant because the
# soundboard decodes user files).
FetchContent_Declare(JUCE
  URL      https://github.com/juce-framework/JUCE/archive/dabd5ad13cd869cba41046947fffc8e5ce5cd662.tar.gz
  URL_HASH SHA256=302949ee39f8fce798ee2bbd30445f8f31a4ecf4643463c68c54882020e16c13
)

# Signalsmith Stretch 1.4.0 (MIT, header-only) + its dependency Signalsmith
# Linear 0.6.4 (MIT, header-only). Pinned now, used from Phase 4. Their own
# CMakeLists are not used (Stretch's would fetch Linear by tag, unpinned to a
# hash); SOURCE_SUBDIR points at a non-existent dir so they are only populated.
FetchContent_Declare(signalsmith_stretch
  URL      https://github.com/Signalsmith-Audio/signalsmith-stretch/archive/a670068d9aeb64913331d5cc29337b19a457a7df.tar.gz
  URL_HASH SHA256=948b8382bb13f316d13536cdfe06111789a538e8fee7f7a531ee2aec94de1747
  SOURCE_SUBDIR vc-populate-only
)
FetchContent_Declare(signalsmith_linear
  URL      https://github.com/Signalsmith-Audio/linear/archive/de55e6a50ffcf6f8f43f649692d94691c7025151.tar.gz
  URL_HASH SHA256=cc39693d5c8bc96451b5503819bb82b2d88c1df450183c55595e5d9d4b517012
  SOURCE_SUBDIR vc-populate-only
)

# Core-only builds (Linux CI) need just the module targets: skip juceaide,
# which links juce_gui_basics and would require X11 headers.
if(NOT VC_BUILD_APP)
  set(JUCE_MODULES_ONLY ON)
endif()

FetchContent_MakeAvailable(JUCE signalsmith_stretch signalsmith_linear)

add_library(vc_signalsmith_stretch INTERFACE)
add_library(signalsmith::stretch ALIAS vc_signalsmith_stretch)
target_include_directories(vc_signalsmith_stretch SYSTEM INTERFACE
  "${signalsmith_stretch_SOURCE_DIR}/include"
  "${signalsmith_linear_SOURCE_DIR}/include")
if(MSVC)
  target_compile_options(vc_signalsmith_stretch INTERFACE /bigobj)
endif()

include(cmake/ThirdPartyVoice.cmake)

# --- vc_juce: JUCE modules compiled once -------------------------------------
add_library(vc_juce STATIC)

set(VC_JUCE_MODULES juce::juce_core juce::juce_audio_basics juce::juce_audio_formats)
if(VC_BUILD_APP)
  list(APPEND VC_JUCE_MODULES
    juce::juce_events
    juce::juce_audio_devices
    juce::juce_graphics
    juce::juce_gui_basics
    juce::juce_gui_extra)
endif()

target_link_libraries(vc_juce
  PRIVATE ${VC_JUCE_MODULES}
  PUBLIC  juce::juce_recommended_config_flags)

target_compile_definitions(vc_juce PUBLIC
  JUCE_STANDALONE_APPLICATION=1
  JUCE_USE_CURL=0
  JUCE_WEB_BROWSER=0
  JUCE_DISPLAY_SPLASH_SCREEN=0
  JUCE_REPORT_APP_USAGE=0
  JUCE_STRICT_REFCOUNTEDPOINTER=1
  JUCE_SILENCE_XCODE_15_LINKER_WARNING=1
  # MP3 decoding for the soundboard (Phase 5). See README "MP3" section.
  JUCE_USE_MP3AUDIOFORMAT=1
  # All three WASAPI modes are device types inside JUCE_WASAPI (default 1).
  JUCE_WASAPI=1
  JUCE_DIRECTSOUND=1
  JUCE_ASIO=$<BOOL:${VC_ENABLE_ASIO}>)

# The product is Windows-only. A Linux GUI build exists solely for UI
# development (rendering snapshots with --screenshot); it needs no audio backend.
if(VC_BUILD_APP AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
  target_compile_definitions(vc_juce PUBLIC JUCE_ALSA=0 JUCE_JACK=0)
endif()

# Consumers see the JUCE headers and the exact same module definitions
# (JUCE_MODULE_AVAILABLE_*, config flags) that the modules were compiled with.
target_compile_definitions(vc_juce INTERFACE
  $<TARGET_PROPERTY:vc_juce,COMPILE_DEFINITIONS>)
target_include_directories(vc_juce SYSTEM INTERFACE
  $<TARGET_PROPERTY:vc_juce,INCLUDE_DIRECTORIES>)

if(VC_ENABLE_ASIO)
  message(WARNING
    "VC_ENABLE_ASIO=ON: JUCE compiles its bundled Steinberg ASIO headers, which are licensed "
    "under the Steinberg ASIO licence (signed agreement required) OR GPLv3. Distributing this "
    "exe requires complying with one of them. See README before publishing a release.")
endif()

# --- version.h ---------------------------------------------------------------
configure_file(src/core/version.h.in "${CMAKE_CURRENT_BINARY_DIR}/generated/version.h" @ONLY)

# --- vc_core -----------------------------------------------------------------
add_library(vc_core STATIC
  src/core/PassthroughProcessor.cpp
  src/core/SelfTest.cpp
  src/core/SettingsStore.cpp
  src/core/Hotkeys.cpp
  src/core/GlobalHotkeys.cpp
  src/core/DeviceOpenPlanner.cpp
  src/core/LatencyReport.cpp
  src/core/VersionedJson.cpp
  src/graph/NodeGraph.cpp
  src/graph/CompiledPlan.cpp
  src/graph/GraphEngine.cpp
  src/graph/GraphRuntime.cpp
  src/graph/NodeRegistry.cpp
  src/graph/GraphPersistence.cpp
  src/graph/VoiceChain.cpp
  src/graph/VoiceLibrary.cpp
  src/graph/NodeBenchmark.cpp
  src/graph/GraphRules.cpp
  src/graph/GraphTemplates.cpp
  src/graph/GraphDocument.cpp
  src/graph/PortLayout.cpp
  src/graph/GraphFlatten.cpp
  src/graph/GraphMain.cpp
  src/nodes/BasicNodes.cpp
  src/nodes/MoreEffects.cpp
  src/nodes/VoiceIsolation.cpp
  src/nodes/TriggerNodes.cpp
  src/nodes/ActionNodes.cpp
  src/nodes/SoundMatch.cpp
  src/nodes/KeywordTrigger.cpp
  src/nodes/SubgraphNodes.cpp
  src/nodes/ParametricEqNode.cpp
  src/nodes/EffectNode.cpp
  src/nodes/Effects.cpp
  src/nodes/NoiseReduction.cpp
  src/nodes/PitchShifters.cpp
  src/nodes/PitchShiftNode.cpp
  src/nodes/PitchBufferAdvice.cpp
  src/nodes/ControlNodes.cpp
  src/nodes/SpatialNodes.cpp
  src/nodes/CreativeNodes.cpp
  src/dsp/Hrtf.cpp
  src/dsp/HrtfData.cpp
  src/sound/SoundboardEngine.cpp
  src/monitor/MonitorBridge.cpp
  src/ui/theme/ThemeTokens.cpp   # GUI-free design tokens (unit-tested)
)
add_library(VoiceChanger::vc_core ALIAS vc_core)
target_include_directories(vc_core PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/core"
  "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(vc_core PUBLIC vc_juce PRIVATE signalsmith::stretch vc_rnnoise)
if(VC_ENABLE_SPEECH)
  target_link_libraries(vc_core PRIVATE vc_pocketsphinx)
  target_compile_definitions(vc_core PUBLIC VC_HAVE_POCKETSPHINX=1)
endif()
target_compile_features(vc_core PUBLIC cxx_std_20)
if(MSVC)
  target_compile_options(vc_core PRIVATE /W4)
else()
  target_compile_options(vc_core PRIVATE -Wall -Wextra)
endif()

# --- App ---------------------------------------------------------------------
if(VC_BUILD_APP)
  juce_add_gui_app(VoiceChanger
    PRODUCT_NAME      "VoiceChanger"
    VERSION           "${VC_VERSION_NUMERIC}"
    COMPANY_NAME      "VoiceChanger contributors"
    BUNDLE_ID         "io.github.alik-green.voicechanger"
    COMPANY_WEBSITE   "https://github.com/Alik-Green/VoiceChanger"
    COMPANY_COPYRIGHT "Copyright (c) VoiceChanger contributors"
    NEEDS_CURL        FALSE
    NEEDS_WEB_BROWSER FALSE
  )

  target_sources(VoiceChanger PRIVATE
    src/app/Main.cpp
    src/app/AudioEngine.cpp
    src/app/MonitorOutput.cpp
    src/app/ChannelInput.cpp
    src/app/AppAudioPlatform.cpp
    src/app/VirtualMic.cpp
    src/app/HotkeyBackendPlatform.cpp
    src/app/EngineSelfTest.cpp
    src/app/ConsoleOutput.cpp
    src/app/PlatformTuning.cpp
    src/app/DeviceProbePlatform.cpp
    src/app/SpeechModel.cpp
    src/ui/MainComponent.cpp
    src/ui/theme/Theme.cpp
    src/ui/theme/VcLookAndFeel.cpp
    src/ui/components/Icons.cpp
    src/ui/components/Meter.cpp
    src/ui/components/Controls.cpp
    src/ui/components/Overlays.cpp
    src/ui/components/Catalogue.cpp
    src/ui/components/Tracks.cpp
    src/ui/components/Chrome.cpp
    src/ui/components/PadIcons.cpp
    src/ui/panels/DevicePanel.cpp
    src/ui/panels/MonitorPanel.cpp
    src/ui/panels/HotkeysPanel.cpp
    src/ui/panels/EqPanel.cpp
    src/ui/panels/GraphEditor.cpp
    src/ui/panels/SettingsPanel.cpp
    src/ui/panels/SettingsDialog.cpp
    src/ui/panels/MixerPanel.cpp
    src/ui/panels/SoundboardPanel.cpp
    src/ui/panels/EffectInspector.cpp
  )
  target_link_libraries(VoiceChanger PRIVATE VoiceChanger::vc_core)
  if(VC_ENABLE_SPEECH)
    # The speech model is embedded and unpacked to the app-data folder on
    # first use of a Keyword trigger (SpeechModel.cpp).
    juce_add_binary_data(VoiceChangerSpeechData NAMESPACE VcSpeechData SOURCES "${VC_SPEECH_ZIP}")
    target_link_libraries(VoiceChanger PRIVATE VoiceChangerSpeechData)
    target_compile_definitions(VoiceChanger PRIVATE VC_EMBEDDED_SPEECH_MODEL=1)
  endif()
  if(WIN32)
    # DwmSetWindowAttribute (themed title bar) + the app manifest (per-monitor
    # DPI awareness v2). MSVC merges .manifest sources into the embedded manifest.
    target_link_libraries(VoiceChanger PRIVATE dwmapi)
    target_sources(VoiceChanger PRIVATE src/app/VoiceChanger.manifest)
  endif()

  if(MSVC)
    target_compile_options(VoiceChanger PRIVATE /W4)
  endif()
endif()

# --- Tests -------------------------------------------------------------------
if(VC_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
