if(NOT CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  add_executable(naddle_game_doctor main.cpp)
  set_target_properties(naddle_game_doctor PROPERTIES OUTPUT_NAME "naddle-game-doctor")
  target_compile_features(naddle_game_doctor PRIVATE cxx_std_20)
  target_link_libraries(naddle_game_doctor PRIVATE Naddle::Engine)
  naddle_set_warnings(naddle_game_doctor)
  return()
endif()

cmake_minimum_required(VERSION 3.25)
project(NaddleGameDoctor LANGUAGES CXX)

set(NADDLE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")

add_library(
  naddle_game_detection
  STATIC
    "${NADDLE_ROOT}/engine/src/settings.cpp"
    "${NADDLE_ROOT}/engine/src/config_profiles_windows.cpp"
    "${NADDLE_ROOT}/engine/src/game_foreground_policy.cpp"
    "${NADDLE_ROOT}/engine/src/game_foreground_windows.cpp"
    "${NADDLE_ROOT}/engine/src/game_foreground_watcher_windows.cpp"
)
target_compile_features(naddle_game_detection PUBLIC cxx_std_20)
target_include_directories(naddle_game_detection PUBLIC "${NADDLE_ROOT}/engine/include")
target_compile_definitions(
  naddle_game_detection
  PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE
)
target_compile_options(naddle_game_detection PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8)
target_link_libraries(naddle_game_detection PRIVATE dwmapi user32)

add_executable(naddle_game_doctor main.cpp)
set_target_properties(naddle_game_doctor PROPERTIES OUTPUT_NAME "naddle-game-doctor")
target_compile_features(naddle_game_doctor PRIVATE cxx_std_20)
target_compile_options(naddle_game_doctor PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8)
target_link_libraries(naddle_game_doctor PRIVATE naddle_game_detection)

enable_testing()
add_executable(naddle_game_detection_tests "${NADDLE_ROOT}/tests/game_detection_tests.cpp")
target_compile_features(naddle_game_detection_tests PRIVATE cxx_std_20)
target_compile_options(
  naddle_game_detection_tests
  PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8
)
target_link_libraries(naddle_game_detection_tests PRIVATE naddle_game_detection)
add_test(NAME naddle_game_detection_tests COMMAND naddle_game_detection_tests)
