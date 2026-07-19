add_executable(naddle_recorder_runtime_doctor main.cpp)

set_target_properties(naddle_recorder_runtime_doctor
                      PROPERTIES OUTPUT_NAME "naddle-recorder-runtime-doctor")

target_compile_features(naddle_recorder_runtime_doctor PRIVATE cxx_std_20)
target_link_libraries(naddle_recorder_runtime_doctor PRIVATE Naddle::Engine)

naddle_set_warnings(naddle_recorder_runtime_doctor)
