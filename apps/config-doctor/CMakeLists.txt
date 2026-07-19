if(NOT CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  add_executable(naddle_config_doctor main.cpp)
  set_target_properties(naddle_config_doctor PROPERTIES OUTPUT_NAME "naddle-config-doctor")
  target_compile_features(naddle_config_doctor PRIVATE cxx_std_20)
  target_link_libraries(naddle_config_doctor PRIVATE Naddle::Engine)
  naddle_set_warnings(naddle_config_doctor)
  return()
endif()

cmake_minimum_required(VERSION 3.25)
project(NaddleConfigDoctor LANGUAGES CXX)

set(NADDLE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")

add_library(
  naddle_configuration
  STATIC
    "${NADDLE_ROOT}/engine/src/settings.cpp"
    "${NADDLE_ROOT}/engine/src/config_profiles_windows.cpp"
    "${NADDLE_ROOT}/engine/src/config_configuration_codec.cpp"
    "${NADDLE_ROOT}/engine/src/config_configuration_store_windows.cpp"
)
target_compile_features(naddle_configuration PUBLIC cxx_std_20)
target_include_directories(naddle_configuration PUBLIC "${NADDLE_ROOT}/engine/include")
target_compile_definitions(
  naddle_configuration
  PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE
)
target_compile_options(naddle_configuration PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8)

add_executable(naddle_config_doctor main.cpp)
set_target_properties(naddle_config_doctor PROPERTIES OUTPUT_NAME "naddle-config-doctor")
target_compile_features(naddle_config_doctor PRIVATE cxx_std_20)
target_compile_options(naddle_config_doctor PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8)
target_link_libraries(naddle_config_doctor PRIVATE naddle_configuration)

enable_testing()
add_executable(
  naddle_config_configuration_tests
  "${NADDLE_ROOT}/tests/config_configuration_tests.cpp"
)
target_compile_features(naddle_config_configuration_tests PRIVATE cxx_std_20)
target_compile_options(
  naddle_config_configuration_tests
  PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8
)
target_link_libraries(naddle_config_configuration_tests PRIVATE naddle_configuration)
add_test(NAME naddle_config_configuration_tests COMMAND naddle_config_configuration_tests)
