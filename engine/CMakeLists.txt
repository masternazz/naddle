configure_file(
  include/naddle/core/version.hpp.in
  ${CMAKE_CURRENT_BINARY_DIR}/generated/naddle/core/version.hpp
  @ONLY
)

add_library(
  naddle_engine
  STATIC
    src/capabilities_windows.cpp
)

add_library(Naddle::Engine ALIAS naddle_engine)

target_compile_features(naddle_engine PUBLIC cxx_std_20)

target_include_directories(
  naddle_engine
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/generated>
)

target_compile_definitions(
  naddle_engine
  PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    UNICODE
    _UNICODE
)

target_link_libraries(
  naddle_engine
  PRIVATE
    dxgi
    mf
    mfplat
    mfuuid
    ole32
)

naddle_set_warnings(naddle_engine)
