configure_file(
  include/naddle/core/version.hpp.in
  ${CMAKE_CURRENT_BINARY_DIR}/generated/naddle/core/version.hpp
  @ONLY
)

add_library(
  naddle_engine
  STATIC
    src/audio_capture_windows.cpp
    src/audio_endpoints_windows.cpp
    src/audio_pcm_capture_windows.cpp
    src/audio_process_capture_windows.cpp
    src/audio_process_routing.cpp
    src/audio_timing.cpp
    src/capabilities_windows.cpp
    src/capture_frame_probe_windows.cpp
    src/capture_frame_queue.cpp
    src/capture_frame_source_windows.cpp
    src/capture_source_rules.cpp
    src/capture_sources_windows.cpp
    src/config_configuration_codec.cpp
    src/config_configuration_store_windows.cpp
    src/config_profiles_windows.cpp
    src/diagnostics.cpp
    src/encoding_mf_windows.cpp
    src/encoding_h264_annexb.cpp
    src/encoding_h264_sample_windows.cpp
    src/encoding_h264_stream_windows.cpp
    src/encoding_selection.cpp
    src/game_foreground_policy.cpp
    src/game_foreground_watcher_windows.cpp
    src/game_foreground_windows.cpp
    src/input_hotkey_manager_windows.cpp
    src/input_hotkey_rules.cpp
    src/library_model.cpp
    src/library_query.cpp
    src/library_reconciliation.cpp
    src/library_store_catalog.cpp
    src/library_store_codec.cpp
    src/library_store_windows.cpp
    src/media_audio_muxing.cpp
    src/media_h264.cpp
    src/media_matroska_muxer_windows.cpp
    src/media_matroska_validator.cpp
    src/media_packet.cpp
    src/media_replay_segments.cpp
    src/replay_buffer.cpp
    src/replay_manifest_store_windows.cpp
    src/recorder_coordinator.cpp
    src/recording_replay_recorder_windows.cpp
    src/runtime_command_dispatcher.cpp
    src/settings.cpp
    src/system_recommendation.cpp
    src/service_named_pipe_windows.cpp
    src/service_protocol.cpp
    src/ui_desktop_model.cpp
    src/ui_recorder_controller.cpp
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
    advapi32
    dxgi
    d3d11
    dwmapi
    mf
    mfplat
    mmdevapi
    mfuuid
    ole32
    propsys
    user32
    windowsapp
)

naddle_set_warnings(naddle_engine)
