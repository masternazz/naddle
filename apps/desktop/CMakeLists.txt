if(NOT CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  add_executable(naddle_desktop WIN32 main.cpp panels.cpp theme.cpp)
  set_target_properties(naddle_desktop PROPERTIES OUTPUT_NAME "naddle-desktop")
  target_compile_features(naddle_desktop PRIVATE cxx_std_20)
  target_compile_definitions(
    naddle_desktop
    PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE
  )
  target_link_libraries(
    naddle_desktop
    PRIVATE Naddle::Engine advapi32 comdlg32 dwmapi gdi32 ole32 shell32 user32 uxtheme windowscodecs
  )
  naddle_set_warnings(naddle_desktop)
  return()
endif()

cmake_minimum_required(VERSION 3.25)
project(NaddleDesktop LANGUAGES CXX)

set(NADDLE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")

add_library(
  naddle_desktop_support
  STATIC
    "${NADDLE_ROOT}/engine/src/service_protocol.cpp"
    "${NADDLE_ROOT}/engine/src/service_named_pipe_windows.cpp"
    "${NADDLE_ROOT}/engine/src/ui_desktop_model.cpp"
    "${NADDLE_ROOT}/engine/src/ui_recorder_controller.cpp"
)
target_compile_features(naddle_desktop_support PUBLIC cxx_std_20)
target_include_directories(naddle_desktop_support PUBLIC "${NADDLE_ROOT}/engine/include")
target_compile_definitions(
  naddle_desktop_support
  PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE
)
target_compile_options(
  naddle_desktop_support
  PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8
)
target_link_libraries(naddle_desktop_support PRIVATE advapi32 user32)

add_executable(naddle_desktop WIN32 main.cpp)
set_target_properties(naddle_desktop PROPERTIES OUTPUT_NAME "naddle-desktop")
target_compile_features(naddle_desktop PRIVATE cxx_std_20)
target_compile_definitions(naddle_desktop PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
target_compile_options(naddle_desktop PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8)
target_link_libraries(naddle_desktop PRIVATE naddle_desktop_support advapi32 dwmapi gdi32 shell32 user32)

enable_testing()
add_executable(naddle_ui_desktop_model_tests "${NADDLE_ROOT}/tests/ui_desktop_model_tests.cpp")
target_compile_features(naddle_ui_desktop_model_tests PRIVATE cxx_std_20)
target_compile_options(
  naddle_ui_desktop_model_tests
  PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8
)
target_link_libraries(naddle_ui_desktop_model_tests PRIVATE naddle_desktop_support)
add_test(NAME naddle_ui_desktop_model_tests COMMAND naddle_ui_desktop_model_tests)

add_executable(
  naddle_ui_recorder_controller_tests
  "${NADDLE_ROOT}/tests/ui_recorder_controller_tests.cpp"
)
target_compile_features(naddle_ui_recorder_controller_tests PRIVATE cxx_std_20)
target_compile_definitions(
  naddle_ui_recorder_controller_tests
  PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE
)
target_compile_options(
  naddle_ui_recorder_controller_tests
  PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8
)
target_link_libraries(naddle_ui_recorder_controller_tests PRIVATE naddle_desktop_support)
add_test(NAME naddle_ui_recorder_controller_tests COMMAND naddle_ui_recorder_controller_tests)
