cmake_minimum_required(VERSION 3.25)

# Header-only library with the shared domain types.
# An INTERFACE library compiles nothing itself, it only passes its include directory and language standard on to the targets that link against it.
add_library(sysmon-types INTERFACE)

add_library(sysmon::types ALIAS sysmon-types)

target_include_directories(sysmon-types INTERFACE include)

target_compile_features(sysmon-types INTERFACE cxx_std_20)
