# Unit Tests CMakeLists.txt
# This builds the test executable with all unit tests

# Collect unit test source files (exclude integration/benchmark/stress/e2e)
# CONFIGURE_DEPENDS re-globs at build time so new test files are picked up (matches engine/).
file(GLOB_RECURSE TEST_SOURCES CONFIGURE_DEPENDS
    "ai/*.cpp"
    "core/*.cpp"
    "graphics/*.cpp"
    "physics/*.cpp"
    "scene/*.cpp"
    "story/*.cpp"
    "ui/*.cpp"
    "utils/*.cpp"
    "mocks/*.cpp"
)

# Create test executable
add_executable(phyxel_tests ${TEST_SOURCES})

# Link against Core Library and Google Test
target_link_libraries(phyxel_tests PRIVATE
    phyxel_core
    GTest::gtest_main
    GTest::gmock
)

# Enable Sanitizers
enable_sanitizers(phyxel_tests)

# Copy shaders to build directory for tests
add_custom_command(TARGET phyxel_tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
    ${CMAKE_SOURCE_DIR}/shaders
    ${CMAKE_BINARY_DIR}/shaders
    COMMENT "Copying shaders to build directory"
)

# Platform-specific settings
if(PLATFORM_WINDOWS AND MSVC)
    set_property(TARGET phyxel_tests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
endif()

phyxel_copy_python_runtime(phyxel_tests)

# Register tests with CTest
include(GoogleTest)
# PRE_TEST: list tests when CTest runs, not as a POST_BUILD step. Build-time discovery runs the
# exe, which needs python312.dll on PATH and fails the build (0xc0000135) when it is not.
# Unit tests are normally run with tools/run_unit_tests.py, not CTest.
gtest_discover_tests(phyxel_tests DISCOVERY_MODE PRE_TEST)
