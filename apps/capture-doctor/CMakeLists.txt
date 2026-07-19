if(NOT CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  add_executable(naddle_capture_doctor main.cpp)
  set_target_properties(naddle_capture_doctor PROPERTIES OUTPUT_NAME "naddle-capture-doctor")
  target_compile_features(naddle_capture_doctor PRIVATE cxx_std_20)
  target_link_libraries(naddle_capture_doctor PRIVATE Naddle::Engine)
  naddle_set_warnings(naddle_capture_doctor)
  return()
endif()

cmake_minimum_required(VERSION 3.25)
project(NaddleCaptureDoctor LANGUAGES CXX)

set(NADDLE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")

add_library(
  naddle_capture_sources
  STATIC
    "${NADDLE_ROOT}/engine/src/capture_source_rules.cpp"
    "${NADDLE_ROOT}/engine/src/capture_sources_windows.cpp"
    "${NADDLE_ROOT}/engine/src/capture_frame_probe_windows.cpp"
)
target_compile_features(naddle_capture_sources PUBLIC cxx_std_20)
target_include_directories(naddle_capture_sources PUBLIC "${NADDLE_ROOT}/engine/include")
target_compile_definitions(
  naddle_capture_sources
  PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE
)
target_compile_options(naddle_capture_sources PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8)
target_link_libraries(naddle_capture_sources PRIVATE d3d11 dwmapi dxgi windowsapp)

add_executable(naddle_capture_doctor main.cpp)
set_target_properties(naddle_capture_doctor PROPERTIES OUTPUT_NAME "naddle-capture-doctor")
target_compile_features(naddle_capture_doctor PRIVATE cxx_std_20)
target_compile_options(naddle_capture_doctor PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8)
target_link_libraries(naddle_capture_doctor PRIVATE naddle_capture_sources)

enable_testing()
add_executable(
  naddle_capture_source_tests
  "${NADDLE_ROOT}/tests/capture_source_rules_tests.cpp"
)
target_compile_features(naddle_capture_source_tests PRIVATE cxx_std_20)
target_compile_options(
  naddle_capture_source_tests
  PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8
)
target_link_libraries(naddle_capture_source_tests PRIVATE naddle_capture_sources)
add_test(NAME naddle_capture_source_tests COMMAND naddle_capture_source_tests)
