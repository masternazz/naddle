if(NOT CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  add_executable(naddle_hotkey_doctor main.cpp)
  set_target_properties(naddle_hotkey_doctor PROPERTIES OUTPUT_NAME "naddle-hotkey-doctor")
  target_compile_features(naddle_hotkey_doctor PRIVATE cxx_std_20)
  target_link_libraries(naddle_hotkey_doctor PRIVATE Naddle::Engine)
  naddle_set_warnings(naddle_hotkey_doctor)
  return()
endif()

cmake_minimum_required(VERSION 3.25)
project(NaddleHotkeyDoctor LANGUAGES CXX)

set(NADDLE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")

add_library(
  naddle_input_hotkeys
  STATIC
    "${NADDLE_ROOT}/engine/src/input_hotkey_rules.cpp"
    "${NADDLE_ROOT}/engine/src/input_hotkey_manager_windows.cpp"
)
target_compile_features(naddle_input_hotkeys PUBLIC cxx_std_20)
target_include_directories(naddle_input_hotkeys PUBLIC "${NADDLE_ROOT}/engine/include")
target_compile_definitions(
  naddle_input_hotkeys
  PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE
)
target_compile_options(naddle_input_hotkeys PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8)
target_link_libraries(naddle_input_hotkeys PRIVATE user32)

add_executable(naddle_hotkey_doctor main.cpp)
set_target_properties(naddle_hotkey_doctor PROPERTIES OUTPUT_NAME "naddle-hotkey-doctor")
target_compile_features(naddle_hotkey_doctor PRIVATE cxx_std_20)
target_compile_options(naddle_hotkey_doctor PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8)
target_link_libraries(naddle_hotkey_doctor PRIVATE naddle_input_hotkeys)

enable_testing()
add_executable(naddle_input_hotkey_tests "${NADDLE_ROOT}/tests/input_hotkey_tests.cpp")
target_compile_features(naddle_input_hotkey_tests PRIVATE cxx_std_20)
target_compile_options(
  naddle_input_hotkey_tests
  PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8
)
target_link_libraries(naddle_input_hotkey_tests PRIVATE naddle_input_hotkeys)
add_test(NAME naddle_input_hotkey_tests COMMAND naddle_input_hotkey_tests)
