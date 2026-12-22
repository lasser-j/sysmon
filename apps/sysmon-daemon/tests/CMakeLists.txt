cmake_minimum_required(VERSION 3.25)

include(GoogleTest)

# The tests link against a second build of the library sources with sanitizer flags, so that the code under test is checked as well and not just the test code (same approach as concurrent_sanitized).
add_library(sysmon_daemon_lib_sanitized STATIC ${SYSMON_DAEMON_SOURCES})
target_include_directories(sysmon_daemon_lib_sanitized PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/../include)
target_compile_features(sysmon_daemon_lib_sanitized PUBLIC cxx_std_20)
target_link_libraries(sysmon_daemon_lib_sanitized PUBLIC sysmon::types)
target_set_warnings(sysmon_daemon_lib_sanitized PRIVATE)
target_enable_sanitizers(sysmon_daemon_lib_sanitized PUBLIC)

add_executable(daemon_tests
    MetricStoreTest.cpp
)

target_link_libraries(daemon_tests PRIVATE
    sysmon_daemon_lib_sanitized
    GTest::gtest_main
)

target_set_warnings(daemon_tests PRIVATE)

# The prefix makes `ctest -R daemon` select exactly this module.
# The timeout turns a deadlock into a failure instead of a hang.
gtest_discover_tests(daemon_tests
    TEST_PREFIX "daemon."
    PROPERTIES TIMEOUT 30
)

# The tests of the gRPC server need the modules behind SYSMON_WITH_GRPC and are a separate executable, so that daemon_tests builds without gRPC.
# They share the prefix, so `ctest -R daemon` selects both.
if(SYSMON_WITH_GRPC)
    # Under AddressSanitizer, Protobuf declares its message classes differently (PROTOBUF_MESSAGE_GLOBALS in its port_def.inc), and the vcpkg libraries are built with ASan (see the x64-linux-asan triplet).
    # Generated code that is compiled without ASan does not link against them, so the tests compile the generated sources of sysmon-proto a second time with sanitizer flags.
    get_target_property(_proto_sources sysmon-proto SOURCES)
    list(FILTER _proto_sources INCLUDE REGEX "\\.cc$")
    get_target_property(_proto_include_dirs sysmon-proto INTERFACE_INCLUDE_DIRECTORIES)
    add_library(sysmon_proto_sanitized STATIC ${_proto_sources})
    target_include_directories(sysmon_proto_sanitized SYSTEM PUBLIC ${_proto_include_dirs})
    target_link_libraries(sysmon_proto_sanitized PUBLIC protobuf::libprotobuf gRPC::grpc++)
    target_compile_features(sysmon_proto_sanitized PUBLIC cxx_std_20)
    target_enable_sanitizers(sysmon_proto_sanitized PUBLIC)

    add_library(sysmon_daemon_grpc_sanitized STATIC ${SYSMON_DAEMON_GRPC_SOURCES})
    target_include_directories(sysmon_daemon_grpc_sanitized PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/../include)
    target_link_libraries(sysmon_daemon_grpc_sanitized PUBLIC sysmon_daemon_lib_sanitized sysmon_proto_sanitized)
    target_set_warnings(sysmon_daemon_grpc_sanitized PRIVATE)
    target_enable_sanitizers(sysmon_daemon_grpc_sanitized PUBLIC)

    add_executable(daemon_grpc_tests
        MonitoringServiceImplTest.cpp
    )

    target_link_libraries(daemon_grpc_tests PRIVATE
        sysmon_daemon_grpc_sanitized
        GTest::gtest_main
    )

    target_set_warnings(daemon_grpc_tests PRIVATE)

    gtest_discover_tests(daemon_grpc_tests
        TEST_PREFIX "daemon."
        PROPERTIES TIMEOUT 30
    )
endif()
