cmake_minimum_required(VERSION 3.25)

project(
  Naddle
  VERSION 0.1.0
  DESCRIPTION "GPU-agnostic instant replay and multi-track game clipping"
  LANGUAGES CXX
)

if(NOT WIN32)
  message(FATAL_ERROR "Naddle v1 currently supports Windows only.")
endif()

option(NADDLE_BUILD_TESTS "Build the Naddle test suite" ON)
option(NADDLE_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)

set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(cmake/CompilerWarnings.cmake)

add_subdirectory(engine)
add_subdirectory(apps/audio-doctor)
add_subdirectory(apps/capture-doctor)
add_subdirectory(apps/catalog-doctor)
add_subdirectory(apps/config-doctor)
add_subdirectory(apps/desktop)
add_subdirectory(apps/doctor)
add_subdirectory(apps/encode-doctor)
add_subdirectory(apps/encode-sample-doctor)
add_subdirectory(apps/first-run-doctor)
add_subdirectory(apps/game-doctor)
add_subdirectory(apps/hotkey-doctor)
add_subdirectory(apps/ipc-doctor)
add_subdirectory(apps/library-cli)
add_subdirectory(apps/library-doctor)
add_subdirectory(apps/process-audio-doctor)
add_subdirectory(apps/record-doctor)
add_subdirectory(apps/recorder-host)
add_subdirectory(apps/report-cli)
add_subdirectory(apps/replay-doctor)
add_subdirectory(apps/replay-live-doctor)
add_subdirectory(apps/settings-cli)
add_subdirectory(apps/updater)
add_subdirectory(apps/recorder-runtime-doctor)
add_subdirectory(apps/recorder-doctor)

if(NADDLE_BUILD_TESTS)
  include(CTest)
  enable_testing()
  add_subdirectory(tests)
endif()
