cmake_minimum_required(VERSION 3.25)

# The daemon code is built as a library, so that the tests can link it.
# The executable with main() comes with the later steps.
# The source list is kept in a variable because the tests compile the same sources a second time with sanitizer flags (see tests/CMakeLists.txt).
# Absolute paths are required so the list can be used from other directories.
set(SYSMON_DAEMON_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/MetricStore.cpp
)

# Only needs gRPC, so it is not part of the library above. For now only the tests compile it.
set(SYSMON_DAEMON_GRPC_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/MonitoringServiceImpl.cpp
)

add_library(sysmon_daemon_lib STATIC ${SYSMON_DAEMON_SOURCES})

add_library(sysmon::daemon_lib ALIAS sysmon_daemon_lib)

target_include_directories(sysmon_daemon_lib PUBLIC include)

target_compile_features(sysmon_daemon_lib PUBLIC cxx_std_20)
target_link_libraries(sysmon_daemon_lib PUBLIC sysmon::types)
target_set_warnings(sysmon_daemon_lib PRIVATE)

# Tests - excluded from production and cross-compiled builds
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
