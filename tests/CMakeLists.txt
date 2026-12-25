include(FetchContent)
# Pinned to the exact commit of v1.18.0, so a moved tag cannot change the build.
FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG 063de7e9578f82b369302001269680b4b1553359
    SYSTEM
)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)
include(GoogleTest)

add_executable(unit_tests
    smoke_test.cpp
    random_test.cpp
    election_test.cpp
    replication_test.cpp
    invariants_test.cpp
    simulator_test.cpp
    kv_test.cpp
    linearizability_test.cpp
    wire_test.cpp
    wal_test.cpp
    protocol_test.cpp
)
target_link_libraries(unit_tests PRIVATE sim node_network storage wire project_warnings GTest::gtest_main)
# Set by the asan preset. Keyed on the preset, not on the compiler flags, so
# removing the flags makes these tests fail instead of silently disappearing.
if(EXPECT_SANITIZERS)
    target_sources(unit_tests PRIVATE sanitizer_test.cpp)
endif()

# PRE_TEST: list the tests when ctest runs, not during the build.
gtest_discover_tests(unit_tests DISCOVERY_MODE PRE_TEST)
