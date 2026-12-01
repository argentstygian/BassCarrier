cmake_minimum_required(VERSION 3.25)

project(BassCarrier VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

# ---------------------------------------------------------------------------
# JUCE 8.x (AGPLv3 or commercial licence). Downloaded at configure time. To build from a JUCE
# checkout you already have, configure with -DFETCHCONTENT_SOURCE_DIR_JUCE=<path to JUCE>.
# ---------------------------------------------------------------------------
include(FetchContent)

FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG        8.0.17-security
    GIT_SHALLOW    TRUE)

FetchContent_MakeAvailable(JUCE)

# ---------------------------------------------------------------------------
# Monocypher (CC0 or BSD-2-Clause): Argon2id and XChaCha20-Poly1305 for password-protected messages.
# Two source files, built as a small static library.
# ---------------------------------------------------------------------------
FetchContent_Declare(monocypher
    GIT_REPOSITORY https://github.com/LoupVaillant/Monocypher.git
    GIT_TAG        4.0.2
    GIT_SHALLOW    TRUE)

FetchContent_MakeAvailable(monocypher)

add_library(monocypher STATIC
    ${monocypher_SOURCE_DIR}/src/monocypher.c
    ${monocypher_SOURCE_DIR}/src/monocypher.h)

target_include_directories(monocypher SYSTEM PUBLIC ${monocypher_SOURCE_DIR}/src)
set_target_properties(monocypher PROPERTIES FOLDER "third_party")

# ---------------------------------------------------------------------------
# Shared encoder/decoder. An INTERFACE library, so each executable compiles the JUCE modules
# (and these sources) exactly once.
# ---------------------------------------------------------------------------
add_library(basscarrier_core INTERFACE)

target_sources(basscarrier_core INTERFACE
    src/core/Analysis.cpp
    src/core/Analysis.h
    src/core/AudioFiles.cpp
    src/core/AudioFiles.h
    src/core/Bench.cpp
    src/core/Bench.h
    src/core/CodeStream.cpp
    src/core/CodeStream.h
    src/core/Crypto.cpp
    src/core/Crypto.h
    src/core/Detect.cpp
    src/core/Detect.h
    src/core/DpskCodec.cpp
    src/core/DpskCodec.h
    src/core/Codec.cpp
    src/core/Codec.h
    src/core/MultibandCodec.cpp
    src/core/MultibandCodec.h
    src/core/Preamble.cpp
    src/core/Preamble.h)

target_include_directories(basscarrier_core INTERFACE src/core)

target_link_libraries(basscarrier_core INTERFACE
    juce::juce_audio_formats
    juce::juce_dsp
    monocypher)

target_compile_definitions(basscarrier_core INTERFACE
    BASSCARRIER_VERSION="${PROJECT_VERSION}"
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0)

if(MSVC)
    target_compile_options(basscarrier_core INTERFACE /utf-8)
endif()

set(BASSCARRIER_JUCE_FLAGS
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)

# ---------------------------------------------------------------------------
# Command-line tool: basscarrier encode | decode | capacity
# ---------------------------------------------------------------------------
juce_add_console_app(basscarrier_cli
    PRODUCT_NAME "basscarrier")

target_sources(basscarrier_cli PRIVATE
    src/cli/Main.cpp
    src/cli/PlatformConsole.cpp
    src/cli/PlatformConsole.h)

target_link_libraries(basscarrier_cli PRIVATE basscarrier_core ${BASSCARRIER_JUCE_FLAGS})
set_target_properties(basscarrier_cli PROPERTIES OUTPUT_NAME "basscarrier")

# ---------------------------------------------------------------------------
# Desktop app
# ---------------------------------------------------------------------------
juce_add_gui_app(basscarrier_gui
    PRODUCT_NAME "BassCarrier"
    COMPANY_NAME "argentstygian"
    BUNDLE_ID "io.github.argentstygian.basscarrier"
    VERSION ${PROJECT_VERSION})

target_sources(basscarrier_gui PRIVATE
    src/gui/Background.h
    src/gui/CodecSettingsControls.cpp
    src/gui/CodecSettingsControls.h
    src/gui/DecodePanel.cpp
    src/gui/DecodePanel.h
    src/gui/EncodePanel.cpp
    src/gui/EncodePanel.h
    src/gui/Main.cpp
    src/gui/MainComponent.cpp
    src/gui/MainComponent.h
    src/gui/PasswordField.h
    src/gui/Player.cpp
    src/gui/Player.h)

target_include_directories(basscarrier_gui PRIVATE src/gui)

target_compile_definitions(basscarrier_gui PRIVATE
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:basscarrier_gui,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:basscarrier_gui,JUCE_VERSION>")

target_link_libraries(basscarrier_gui PRIVATE
    basscarrier_core
    juce::juce_audio_utils
    juce::juce_gui_basics
    ${BASSCARRIER_JUCE_FLAGS})

# Debug builds get the jinspect GUI inspector (https://github.com/argentstygian/juce-inspector, MIT):
# a localhost-only hook that scripts use to read and drive the UI (see docs/GUI-INSPECTOR.md).
# Release builds compile it out entirely.
FetchContent_Declare(jinspect
    GIT_REPOSITORY https://github.com/argentstygian/juce-inspector.git
    GIT_TAG        88d4b451073639a8f37feed4387f247986539315)

FetchContent_MakeAvailable(jinspect)

option(BASSCARRIER_GUI_INSPECTOR "Compile the jinspect GUI inspector into Debug builds of the desktop app" ON)

if(BASSCARRIER_GUI_INSPECTOR)
    jinspect_add(basscarrier_gui CONFIGS Debug)
else()
    jinspect_add(basscarrier_gui CONFIGS NONE)
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
enable_testing()

juce_add_console_app(basscarrier_tests
    PRODUCT_NAME "basscarrier-tests")

target_sources(basscarrier_tests PRIVATE tests/CodecTests.cpp)
target_link_libraries(basscarrier_tests PRIVATE basscarrier_core ${BASSCARRIER_JUCE_FLAGS})

add_test(NAME codec COMMAND basscarrier_tests)
