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
