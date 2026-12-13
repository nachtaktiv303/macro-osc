# SPDX-License-Identifier: MIT
#
# Macro Osc: a lightweight polyphonic macro-oscillator synth (Mutable Instruments Plaits engines) for the SP-16,
# built on the sp16plugins template.
#
#   Desktop:  cmake -S . -B build && cmake --build build
#   The unit: cmake -S . -B build-unit -DCMAKE_TOOLCHAIN_FILE=cmake/sp16plugins-unit.cmake && cmake --build build-unit
cmake_minimum_required(VERSION 3.16)
project(macro_osc VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

include(cmake/sp16plugins.cmake)

# Vendored DSP: Mutable Instruments Plaits + stmlib (Émilie Gillet, MIT). The include root is dsp/eurorack.
file(GLOB_RECURSE MACRO_DSP_SOURCES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/dsp/eurorack/plaits/*.cc"
  "${CMAKE_CURRENT_SOURCE_DIR}/dsp/eurorack/stmlib/*.cc")
# stmlib/system/ is STM32 MCU code (NVIC/RCC, bootloader): not used by the DSP and not buildable off-target.
list(FILTER MACRO_DSP_SOURCES EXCLUDE REGEX "stmlib/system/")

# The one .clap file. Projects may store its name (SPEC 1, Format and binary): keep it in every release.
sp16plugins_add_plugin(macro-osc
  src/entry.cpp
  src/plugin_base.cpp
  src/synth.cpp
  src/synth_screen.cpp
  src/canvas.cpp
  src/presets.cpp
  ${MACRO_DSP_SOURCES})

target_include_directories(macro-osc PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/dsp/eurorack")

# TEST is Mutable Instruments' desktop build flag: portable C instead of 32-bit-ARM inline assembly in stmlib, and
# no on-hardware flash access in Plaits. Required to build the DSP anywhere but the original Cortex-M target.
target_compile_definitions(macro-osc PRIVATE TEST)

# Our own code is warning-clean; the vendored DSP is not our style, so keep its warnings quiet.
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  target_compile_options(macro-osc PRIVATE -Wall -Wextra -Wno-unused-parameter)
  set_source_files_properties(${MACRO_DSP_SOURCES} PROPERTIES COMPILE_OPTIONS "-w")
endif()

# ctest runs the conformance kit's checker on the plug-in when you tell CMake where it is:
#   cmake -S . -B build -DSP16PLUGINS_CHECK=/path/to/sp16plugins-check
set(SP16PLUGINS_CHECK "" CACHE FILEPATH "The conformance kit's sp16plugins-check, to run it with ctest")
if(SP16PLUGINS_CHECK)
  enable_testing()
  if(APPLE)
    set(_clap "$<TARGET_BUNDLE_DIR:macro-osc>")
  else()
    set(_clap "$<TARGET_FILE:macro-osc>")
  endif()
  add_test(NAME sp16plugins-check COMMAND ${SP16PLUGINS_CHECK} -j 3 ${_clap})
endif()
