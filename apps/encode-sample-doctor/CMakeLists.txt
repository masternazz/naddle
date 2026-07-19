add_executable(naddle_encode_sample_doctor main.cpp)

set_target_properties(naddle_encode_sample_doctor PROPERTIES
  OUTPUT_NAME "naddle-encode-sample-doctor"
)

target_compile_features(naddle_encode_sample_doctor PRIVATE cxx_std_20)
target_link_libraries(naddle_encode_sample_doctor PRIVATE Naddle::Engine)

naddle_set_warnings(naddle_encode_sample_doctor)
