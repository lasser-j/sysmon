cmake_minimum_required(VERSION 3.25)

# protoc generates C++ code from proto/sysmon.proto, and this library compiles that code.
add_library(sysmon-proto STATIC proto/sysmon.proto)

add_library(sysmon::proto ALIAS sysmon-proto)

set(_proto_dir ${CMAKE_CURRENT_SOURCE_DIR}/proto)
set(_generated_dir ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${_generated_dir})

# Messages: sysmon.pb.h and sysmon.pb.cc
protobuf_generate(
    TARGET sysmon-proto
    LANGUAGE cpp
    IMPORT_DIRS ${_proto_dir}
    PROTOC_OUT_DIR ${_generated_dir}
)

# Service stubs for server and client: sysmon.grpc.pb.h and sysmon.grpc.pb.cc
protobuf_generate(
    TARGET sysmon-proto
    LANGUAGE grpc
    PLUGIN protoc-gen-grpc=$<TARGET_FILE:gRPC::grpc_cpp_plugin>
    GENERATE_EXTENSIONS .grpc.pb.h .grpc.pb.cc
    IMPORT_DIRS ${_proto_dir}
    PROTOC_OUT_DIR ${_generated_dir}
)

# The generated code does not pass our strict warnings, which are set by target_set_warnings() in cmake/CompilerOptions.cmake. This library therefore does not call it, and SYSTEM silences the warnings in files that include the generated headers.
target_include_directories(sysmon-proto SYSTEM PUBLIC ${_generated_dir})

target_link_libraries(sysmon-proto PUBLIC protobuf::libprotobuf gRPC::grpc++)

target_compile_features(sysmon-proto PUBLIC cxx_std_20)
