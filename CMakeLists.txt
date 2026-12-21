cmake_minimum_required(VERSION 3.22)

project(OpenMix VERSION 1.0.13 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# VST2 hosting is opt-in only, and OFF by default.
# Why: JUCE 9 still ships the VST2 host code (juce_VSTPluginFormat, gated by
# JUCE_PLUGINHOST_VST), but it needs aeffect.h / aeffectx.h from the VST2 SDK,
# which JUCE no longer bundles. Steinberg stopped issuing new VST2 licences in
# October 2018, so a new developer cannot legally distribute a VST2 host.
# Only enable this if you already hold a VST2 licence / SDK: pass
#   cmake --preset vs2026 -DOPENMIX_ENABLE_VST2=ON -DVST2_SDK_DIR="C:/SDKs/vstsdk2.4"
# The SDK itself is never committed to this repo and is not fetched by CMake.
# CI keeps this OFF, so the default build needs no SDK.
# Checked here, before JUCE is fetched, so a missing SDK fails fast.
option(OPENMIX_ENABLE_VST2 "Enable VST2 plugin hosting (requires a licensed VST2 SDK supplied via VST2_SDK_DIR)" OFF)
option(OPENMIX_ENABLE_DEEPFILTERNET "Build the DeepFilterNet 3 high-quality denoiser runtime (requires Cargo)" ON)
option(OPENMIX_ENABLE_LTO "Enable whole-program link-time optimization (/GL /LTCG) for Release builds (slower incremental builds)" OFF)
set(VST2_SDK_DIR "" CACHE PATH "Path to a licensed VST2 SDK (folder containing pluginterfaces/vst2.x/aeffect.h)")
if(OPENMIX_ENABLE_VST2)
    if(NOT VST2_SDK_DIR OR NOT EXISTS "${VST2_SDK_DIR}/pluginterfaces/vst2.x/aeffect.h")
        message(FATAL_ERROR "OPENMIX_ENABLE_VST2=ON requires -DVST2_SDK_DIR=<path> pointing at a VST2 SDK containing pluginterfaces/vst2.x/aeffect.h (from vstsdk3610_11_06_2018_build_37 or older). The SDK is not included in this repo and Steinberg no longer issues new VST2 licences.")
    endif()
    set(OPENMIX_VST2_HOST 1)
else()
    set(OPENMIX_VST2_HOST 0)
endif()

# DeepFilterNet's Rust C-API is built as a small runtime DLL. Its model weights are
# intentionally kept out of the app and repository; users install the official model file.
if(OPENMIX_ENABLE_DEEPFILTERNET)
    find_program(OPENMIX_CARGO_EXECUTABLE cargo HINTS "$ENV{USERPROFILE}/.cargo/bin")
    if(NOT OPENMIX_CARGO_EXECUTABLE)
        message(FATAL_ERROR "OPENMIX_ENABLE_DEEPFILTERNET=ON requires Rust Cargo. Install Rust from https://rust-lang.org/install or configure with -DOPENMIX_ENABLE_DEEPFILTERNET=OFF.")
    endif()

    set(OPENMIX_DF_MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/external/DeepFilterNet/libDF/Cargo.toml")
    set(OPENMIX_DF_TARGET_DIR "${CMAKE_CURRENT_BINARY_DIR}/DeepFilterNet")
    set(OPENMIX_DF_LIBRARY "${OPENMIX_DF_TARGET_DIR}/release/df.dll")
    file(GLOB_RECURSE OPENMIX_DF_RUST_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/external/DeepFilterNet/libDF/src/*.rs")
    add_custom_command(OUTPUT "${OPENMIX_DF_LIBRARY}"
        COMMAND "${CMAKE_COMMAND}" -E env "CARGO_TARGET_DIR=${OPENMIX_DF_TARGET_DIR}"
            "${OPENMIX_CARGO_EXECUTABLE}" build --locked --release --no-default-features --features capi
            --manifest-path "${OPENMIX_DF_MANIFEST}"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/external/DeepFilterNet/libDF"
        DEPENDS "${OPENMIX_DF_MANIFEST}"
            "${CMAKE_CURRENT_SOURCE_DIR}/external/DeepFilterNet/libDF/Cargo.lock"
            ${OPENMIX_DF_RUST_SOURCES}
        COMMENT "Building DeepFilterNet 3 runtime"
        VERBATIM)
    add_custom_target(OpenMixDeepFilterNetRuntime ALL DEPENDS "${OPENMIX_DF_LIBRARY}")
endif()

# JUCE lives in external/JUCE (pinned to 9.0.5). If it's missing, fetch it.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/external/JUCE/CMakeLists.txt")
    add_subdirectory(external/JUCE)
    set(OPENMIX_JUCE_MODULES_DIR "${CMAKE_CURRENT_SOURCE_DIR}/external/JUCE/modules")
else()
    include(FetchContent)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 9.0.5
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
    set(OPENMIX_JUCE_MODULES_DIR "${juce_SOURCE_DIR}/modules")
endif()

# JUCE's module translation units define module guards and Win32 headers themselves, so
# skip OpenMix's precompiled header on them when target_precompile_headers is enabled.
file(GLOB OPENMIX_JUCE_MODULE_SOURCES
    "${OPENMIX_JUCE_MODULES_DIR}/*/*.cpp"
    "${OPENMIX_JUCE_MODULES_DIR}/*/*.c")
if(OPENMIX_JUCE_MODULE_SOURCES)
    set_source_files_properties(${OPENMIX_JUCE_MODULE_SOURCES} PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
endif()

# These files explicitly order <windows.h> / WASAPI headers ahead of <JuceHeader.h>.
set_source_files_properties(
    Source/engine/AppCapture.cpp
    Source/engine/AppRouting.cpp
    PROPERTIES SKIP_PRECOMPILE_HEADERS ON)

# Forward JUCE module headers and compile definitions to downstream targets while keeping JUCE .cpp/.c compilation once in OpenMixShared.
function(openmix_add_juce_headers_only target visibility)
    set(_visited "")
    set(_queue ${ARGN})
    while(_queue)
        list(POP_FRONT _queue _mod)
        if(_mod IN_LIST _visited OR NOT TARGET "${_mod}")
            continue()
        endif()
        list(APPEND _visited "${_mod}")
        target_include_directories(${target} ${visibility}
            $<TARGET_PROPERTY:${_mod},INTERFACE_INCLUDE_DIRECTORIES>)
        target_compile_definitions(${target} ${visibility}
            $<TARGET_PROPERTY:${_mod},INTERFACE_COMPILE_DEFINITIONS>)
        get_target_property(_deps ${_mod} INTERFACE_LINK_LIBRARIES)
        if(_deps)
            list(APPEND _queue ${_deps})
        endif()
    endwhile()
endfunction()

# RNNoise v0.1.1 (BSD-3-Clause), the noise-removal network. The submodule is used as-is except
# pitch.c and celt_lpc.c, which come from Source/third_party/rnnoise (VLAs replaced for MSVC).
set(RNNOISE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/external/rnnoise)
add_library(rnnoise STATIC
    ${RNNOISE_DIR}/src/denoise.c
    ${RNNOISE_DIR}/src/rnn.c
    ${RNNOISE_DIR}/src/rnn_data.c
    ${RNNOISE_DIR}/src/kiss_fft.c
    Source/third_party/rnnoise/pitch.c
    Source/third_party/rnnoise/celt_lpc.c)
target_include_directories(rnnoise PUBLIC ${RNNOISE_DIR}/include PRIVATE ${RNNOISE_DIR}/src)
target_compile_definitions(rnnoise PUBLIC RNNOISE_EXPORT= PRIVATE _USE_MATH_DEFINES _CRT_SECURE_NO_WARNINGS)
set_target_properties(rnnoise PROPERTIES C_STANDARD 11)
if(MSVC)
    target_compile_options(rnnoise PRIVATE /W0)   # third-party code: don't flood the build log
endif()

# Shared build options: keep Release builds fast to iterate on (/MP, /Zf, /Zc:inline, /GF, PCH)
# while preserving full /Ox optimizations, IEEE floating-point safety, and baseline x64 compatibility.
# Deliberately no /fp:fast (breaks NaN/Inf safety checks) and no /arch:AVX2 (must run on any x64 CPU).
add_library(openmix_build_options INTERFACE)
target_compile_options(openmix_build_options INTERFACE
    $<$<CXX_COMPILER_ID:MSVC>:/utf-8 /MP /Zf /Zc:inline $<$<NOT:$<CONFIG:Debug>>:/GF>>)

set(OPENMIX_COMMON_COMPILE_DEFS
    OPENMIX_DEEPFILTERNET_ENABLED=$<BOOL:${OPENMIX_ENABLE_DEEPFILTERNET}>
    JUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_ASIO=1                 # uses JUCE's bundled ASIO headers
    JUCE_WASAPI=1
    JUCE_DIRECTSOUND=1
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_VST=${OPENMIX_VST2_HOST}
    OPENMIX_VST2_ENABLED=${OPENMIX_VST2_HOST}
    JUCE_PLUGINHOST_LADSPA=0
    JUCE_PLUGINHOST_LV2=0
    JUCE_USE_MP3AUDIOFORMAT=1   # soundboard pads (Windows Media decoders are not used)
    JUCE_APPLICATION_NAME_STRING="OpenMix"
    JUCE_APPLICATION_VERSION_STRING="${CMAKE_PROJECT_VERSION}")

# Generate a standalone JuceHeader.h for OpenMixShared so it builds independently of the final executables
# and compiles all shared engine/app/creator/DSP sources only once (for both OpenMix and OpenMixAppTests).
math(EXPR OPENMIX_VERSION_NUMBER
    "(${PROJECT_VERSION_MAJOR} << 16) + (${PROJECT_VERSION_MINOR} << 8) + ${PROJECT_VERSION_PATCH}")
set(OPENMIX_SHARED_HEADER_DIR "${CMAKE_CURRENT_BINARY_DIR}/OpenMixShared/JuceLibraryCode")
file(MAKE_DIRECTORY "${OPENMIX_SHARED_HEADER_DIR}")
file(WRITE "${OPENMIX_SHARED_HEADER_DIR}/JuceHeader.h"
"#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_extra/juce_gui_extra.h>
#include <juce_opengl/juce_opengl.h>
#include <juce_dsp/juce_dsp.h>
#include <juce_cryptography/juce_cryptography.h>
#if ! DONT_SET_USING_JUCE_NAMESPACE
 using namespace juce;
#endif
#if ! JUCE_DONT_DECLARE_PROJECTINFO
namespace ProjectInfo
{
    const char* const projectName   = \"OpenMix\";
    const char* const companyName   = \"OpenMix\";
    const char* const versionString = \"${CMAKE_PROJECT_VERSION}\";
    const int         versionNumber = ${OPENMIX_VERSION_NUMBER};
}
#endif
")

juce_add_binary_data(OpenMixFonts
    HEADER_NAME "OpenMixFontData.h"
    NAMESPACE FontBinary
    SOURCES
        resources/fonts/Inter-Regular.ttf
        resources/fonts/Inter-Medium.ttf
        resources/fonts/Inter-SemiBold.ttf
        resources/fonts/Inter-Bold.ttf
        resources/fonts/JetBrainsMono-Regular.ttf
        resources/fonts/JetBrainsMono-Medium.ttf)
if(MSVC)
    target_compile_options(OpenMixFonts PRIVATE /W0)
endif()

juce_add_binary_data(OpenMixRemotePage
    HEADER_NAME "OpenMixRemotePageData.h"
    NAMESPACE RemotePageBinary
    SOURCES
        resources/remote/index.html)
if(MSVC)
    target_compile_options(OpenMixRemotePage PRIVATE /W0)
endif()

add_library(OpenMixShared STATIC
    Source/app/AppSettings.cpp
    Source/app/GlobalHotkeys.cpp
    Source/app/Session.cpp
    Source/app/RemoteCommands.cpp
    Source/app/RemoteServer.cpp
    Source/app/UpdateChecker.cpp
    Source/engine/MixerEngine.cpp
    Source/engine/DeviceRecovery.cpp
    Source/engine/ChannelStrip.cpp
    Source/engine/VoicePad.cpp
    Source/engine/ExternalIO.cpp
    Source/engine/DriverBridge.cpp
    Source/engine/AppCapture.cpp
    Source/engine/AppRouting.cpp
    Source/engine/BuiltInPlugins.cpp
    Source/engine/PluginScanner.cpp
    Source/creator/Recorder.cpp
    Source/creator/Soundboard.cpp
    Source/creator/MediaPlayer.cpp
    Source/creator/MyinstantsClient.cpp
    Source/creator/MediaDecode.cpp
    Source/creator/StreamResolver.cpp
    Source/creator/ObsClient.cpp
    Source/creator/WindowsMediaKeys.cpp
    Source/dsp/Denoiser.cpp
    Source/dsp/PitchCorrection.cpp
    Source/ui/Fonts.cpp
    Source/ui/ProEqVisual.cpp
    Source/ui/ProProcessorsVisual.cpp
    Source/ui/SimpleProcessorsVisual.cpp
    Source/ui/ProcessorReset.cpp
    Source/ui/RoutingPanel.cpp
    Source/ui/AudioHealthPanel.cpp
    Source/ui/FloatingMeters.cpp
    Source/ui/SidebarPanels.cpp
    Source/ui/SoundboardBrowser.cpp
    Source/ui/SoundboardPanel.cpp
    Source/ui/MediaPlayerPanel.cpp
    Source/ui/UpdatePanel.cpp
    Source/ui/Widgets.cpp
    Source/ui/CommandPalette.cpp
    Source/ui/OpenMixLookAndFeel.cpp)
target_include_directories(OpenMixShared PRIVATE Source "${OPENMIX_SHARED_HEADER_DIR}")
target_compile_definitions(OpenMixShared
    PUBLIC
        ${OPENMIX_COMMON_COMPILE_DEFS}
    PRIVATE
        JUCE_STANDALONE_APPLICATION=1
        JUCE_MODAL_LOOPS_PERMITTED=1)
openmix_add_juce_headers_only(OpenMixShared PUBLIC
    juce::juce_audio_utils
    juce::juce_audio_processors
    juce::juce_gui_extra
    juce::juce_opengl
    juce::juce_dsp
    juce::juce_cryptography)
target_precompile_headers(OpenMixShared PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${CMAKE_CURRENT_SOURCE_DIR}/Source/pch/OpenMixPch.h>")
target_link_libraries(OpenMixShared
    PUBLIC
        rnnoise
        OpenMixFonts
        OpenMixRemotePage
    PRIVATE
        psapi
        juce::juce_audio_utils
        juce::juce_audio_processors
        juce::juce_gui_extra
        juce::juce_opengl
        juce::juce_dsp
        juce::juce_cryptography
        openmix_build_options
        juce::juce_recommended_config_flags
        $<$<BOOL:${OPENMIX_ENABLE_LTO}>:juce::juce_recommended_lto_flags>
        juce::juce_recommended_warning_flags)

juce_add_gui_app(OpenMix
    PRODUCT_NAME "OpenMix"
    COMPANY_NAME "OpenMix"
    ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/resources/icon.png"   # drawn by resources/make_icon.py
    NEEDS_WEB_BROWSER FALSE
    NEEDS_CURL FALSE)

if(OPENMIX_ENABLE_DEEPFILTERNET)
    add_dependencies(OpenMix OpenMixDeepFilterNetRuntime)
    add_custom_command(TARGET OpenMix POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${OPENMIX_DF_LIBRARY}" "$<TARGET_FILE_DIR:OpenMix>/df.dll"
        VERBATIM)
endif()

if(WIN32)
    add_library(OpenMixASIO SHARED
        driver/OpenMixASIO/OpenMixAsio.cpp
        driver/OpenMixASIO/OpenMixAsio.def)
    target_include_directories(OpenMixASIO PRIVATE driver/shared)
    target_link_libraries(OpenMixASIO PRIVATE advapi32 avrt openmix_build_options)
    set_target_properties(OpenMixASIO PROPERTIES
        OUTPUT_NAME "OpenMixASIO"
        PREFIX "")
    add_dependencies(OpenMix OpenMixASIO)
    add_custom_command(TARGET OpenMix POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:OpenMixASIO>" "$<TARGET_FILE_DIR:OpenMix>/OpenMixASIO.dll"
        VERBATIM)
endif()

juce_generate_juce_header(OpenMix)

target_sources(OpenMix PRIVATE
    # app shell
    Source/app/Main.cpp
    Source/app/MainComponent.cpp
    Source/app/MainComponentAudioSettings.cpp
    Source/app/MainComponentCreator.cpp
    Source/app/MainComponentMenus.cpp
    Source/app/MainComponentScenes.cpp
    Source/app/ConsoleContent.cpp
    Source/app/WindowWidgets.cpp
    Source/app/DocShots.cpp

    # plugin host (built separately in OpenMixAppTests with sandbox test macros)
    Source/engine/PluginChain.cpp
    Source/engine/PluginSandbox.cpp

    # interface
    Source/ui/StripView.cpp
    Source/ui/WindowsAppsPanel.cpp
    Source/ui/BusView.cpp
    Source/ui/Panels.cpp
    Source/ui/InsertRack.cpp
    Source/ui/SettingsPanel.cpp
    Source/ui/TrayIcon.cpp
    Source/ui/AnalyserPanel.cpp
    Source/ui/HotkeysPanel.cpp
    Source/ui/SetupWizard.cpp)

target_include_directories(OpenMix PRIVATE Source)
if(OPENMIX_ENABLE_VST2)
    # JUCE's VST2 host code includes <pluginterfaces/vst2.x/aeffect.h> from here.
    target_include_directories(OpenMix PRIVATE ${VST2_SDK_DIR})
endif()

target_compile_definitions(OpenMix PRIVATE ${OPENMIX_COMMON_COMPILE_DEFS})
target_precompile_headers(OpenMix PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${CMAKE_CURRENT_SOURCE_DIR}/Source/pch/OpenMixPch.h>")
target_link_options(OpenMix PRIVATE
    $<$<AND:$<CXX_COMPILER_ID:MSVC>,$<NOT:$<CONFIG:Debug>>>:$<IF:$<BOOL:${OPENMIX_ENABLE_LTO}>,/cgthreads:8,/OPT:REF /OPT:ICF>>)

# Core unit tests (plain C++, no JUCE). Run with: ctest --test-dir build -C Release
option(OPENMIX_BUILD_TESTS "Build the unit tests" ON)
if(OPENMIX_BUILD_TESTS)
    enable_testing()
    add_executable(OpenMixCoreTests tests/CoreTests.cpp Source/dsp/Denoiser.cpp)
    target_include_directories(OpenMixCoreTests PRIVATE Source)
    target_compile_definitions(OpenMixCoreTests PRIVATE OPENMIX_DEEPFILTERNET_ENABLED=$<BOOL:${OPENMIX_ENABLE_DEEPFILTERNET}>)
    target_link_libraries(OpenMixCoreTests PRIVATE rnnoise openmix_build_options juce::juce_recommended_config_flags)
    if(OPENMIX_ENABLE_DEEPFILTERNET)   # the DeepFilterNet test runs where the model is installed
        add_dependencies(OpenMixCoreTests OpenMixDeepFilterNetRuntime)
        add_custom_command(TARGET OpenMixCoreTests POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${OPENMIX_DF_LIBRARY}" "$<TARGET_FILE_DIR:OpenMixCoreTests>/df.dll"
            VERBATIM)
    endif()
    add_test(NAME OpenMixCoreTests COMMAND OpenMixCoreTests)

    juce_add_console_app(OpenMixAppTests
        PRODUCT_NAME "OpenMixAppTests"
        COMPANY_NAME "OpenMix"
        NEEDS_WEB_BROWSER FALSE
        NEEDS_CURL FALSE)
    juce_generate_juce_header(OpenMixAppTests)
    target_sources(OpenMixAppTests PRIVATE
        tests/AppTests.cpp
        Source/engine/PluginChain.cpp
        Source/engine/PluginSandbox.cpp)
    target_include_directories(OpenMixAppTests PRIVATE Source)
    target_compile_definitions(OpenMixAppTests PRIVATE
        ${OPENMIX_COMMON_COMPILE_DEFS}
        OPENMIX_ENABLE_SANDBOX_TEST_HOOKS=1
        JUCE_MODAL_LOOPS_PERMITTED=1)   # tests run the message loop to deliver async callbacks
    target_precompile_headers(OpenMixAppTests PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${CMAKE_CURRENT_SOURCE_DIR}/Source/pch/OpenMixPch.h>")
    target_link_options(OpenMixAppTests PRIVATE
        $<$<AND:$<CXX_COMPILER_ID:MSVC>,$<NOT:$<CONFIG:Debug>>>:/OPT:REF /OPT:ICF>)
    target_link_libraries(OpenMixAppTests PRIVATE
        OpenMixShared
        openmix_build_options
        mmdevapi
        avrt
        runtimeobject
        iphlpapi
        ws2_32
        juce::juce_recommended_config_flags
        $<$<BOOL:${OPENMIX_ENABLE_LTO}>:juce::juce_recommended_lto_flags>)
    add_test(NAME OpenMixAppTests COMMAND OpenMixAppTests)

    if(WIN32)
        add_executable(OpenMixAsioTests tests/AsioTests.cpp)
        target_link_libraries(OpenMixAsioTests PRIVATE advapi32 avrt openmix_build_options)
        add_test(NAME OpenMixAsioTests COMMAND OpenMixAsioTests)
    endif()

    # Manual performance probe uses production host flags. Timings are machine-dependent.
    juce_add_console_app(OpenMixPerformance PRODUCT_NAME "OpenMixPerformance"
        COMPANY_NAME "OpenMix" NEEDS_WEB_BROWSER FALSE NEEDS_CURL FALSE)
    set_target_properties(OpenMixPerformance PROPERTIES EXCLUDE_FROM_ALL TRUE)
    juce_generate_juce_header(OpenMixPerformance)
    target_sources(OpenMixPerformance PRIVATE tests/Performance.cpp tests/DeviceStability.cpp
        Source/engine/PluginChain.cpp Source/engine/PluginSandbox.cpp)
    target_include_directories(OpenMixPerformance PRIVATE Source)
    target_compile_definitions(OpenMixPerformance PRIVATE ${OPENMIX_COMMON_COMPILE_DEFS})
    target_link_libraries(OpenMixPerformance PRIVATE OpenMixShared openmix_build_options
        mmdevapi avrt runtimeobject iphlpapi ws2_32 juce::juce_recommended_config_flags)
endif()

target_link_libraries(OpenMix
    PRIVATE
        OpenMixShared
        openmix_build_options
        mmdevapi            # ActivateAudioInterfaceAsync (per-app capture)
        avrt                # MMCSS thread priority for capture threads
        runtimeobject       # RoGetActivationFactory (per-app output device)
        iphlpapi            # LAN IP discovery for phone remote link
        ws2_32
    PUBLIC
        juce::juce_recommended_config_flags
        $<$<BOOL:${OPENMIX_ENABLE_LTO}>:juce::juce_recommended_lto_flags>
        juce::juce_recommended_warning_flags)
