# End-to-End Tests CMakeLists.txt
# Tests complete application workflows from initialization to shutdown

cmake_minimum_required(VERSION 3.15)

set(E2E_TEST_SOURCES
    ApplicationE2ETests.cpp
    WorldInteractionE2ETests.cpp
)

add_executable(phyxel_e2e_tests ${E2E_TEST_SOURCES})

# Link phyxel_editor (not just phyxel_core) because E2E tests use Application
# phyxel_editor transitively provides phyxel_core's includes and libs
target_link_libraries(phyxel_e2e_tests PRIVATE
    phyxel_editor
    GTest::gtest_main
    GTest::gmock
)

target_include_directories(phyxel_e2e_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
)

enable_sanitizers(phyxel_e2e_tests)

# MSVC runtime
if(PLATFORM_WINDOWS AND MSVC)
    set_property(TARGET phyxel_e2e_tests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
endif()

phyxel_copy_python_runtime(phyxel_e2e_tests)

# Copy shaders to test output directory
add_custom_command(TARGET phyxel_e2e_tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_SOURCE_DIR}/shaders
        $<TARGET_FILE_DIR:phyxel_e2e_tests>/shaders
    COMMENT "Copying shaders to E2E test directory"
)

# Copy resources
add_custom_command(TARGET phyxel_e2e_tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_SOURCE_DIR}/resources
        $<TARGET_FILE_DIR:phyxel_e2e_tests>/resources
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${CMAKE_SOURCE_DIR}/logging.ini
        $<TARGET_FILE_DIR:phyxel_e2e_tests>/logging.ini
    COMMENT "Copying resources to E2E test directory"
)

# gtest_discover_tests runs the freshly linked executable as a POST_BUILD step. On Windows the
# embedded Python DLL is not on a clean build process's PATH, so discovery exited with no output
# even though compilation/linking succeeded. Put the linked runtime beside the test executable;
# this is also the normal standalone/runtime layout and makes discovery independent of a shell's
# user-specific PATH.
if(PLATFORM_WINDOWS AND PYTHON_LIBRARIES)
    list(GET PYTHON_LIBRARIES 0 PHYXEL_PYTHON_IMPORT_LIB)
    get_filename_component(PHYXEL_PYTHON_LIB_DIR "${PHYXEL_PYTHON_IMPORT_LIB}" DIRECTORY)
    get_filename_component(PHYXEL_PYTHON_RUNTIME_DIR "${PHYXEL_PYTHON_LIB_DIR}" DIRECTORY)
    set(PHYXEL_PYTHON_RUNTIME_DLL
        "${PHYXEL_PYTHON_RUNTIME_DIR}/python${PYTHON_VERSION_MAJOR}${PYTHON_VERSION_MINOR}.dll")
    if(EXISTS "${PHYXEL_PYTHON_RUNTIME_DLL}")
        add_custom_command(TARGET phyxel_e2e_tests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${PHYXEL_PYTHON_RUNTIME_DLL}"
                "$<TARGET_FILE_DIR:phyxel_e2e_tests>"
            COMMENT "Copying Python runtime for E2E discovery"
        )
    endif()
endif()

if(EXISTS "${CMAKE_SOURCE_DIR}/worlds")
    add_custom_command(TARGET phyxel_e2e_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_SOURCE_DIR}/worlds
            $<TARGET_FILE_DIR:phyxel_e2e_tests>/worlds
        COMMENT "Copying optional worlds to E2E test directory"
    )
endif()

# Register E2E tests with CTest
include(GoogleTest)
gtest_discover_tests(phyxel_e2e_tests
    DISCOVERY_TIMEOUT 60
    PROPERTIES
        LABELS "e2e"
        TIMEOUT 600
        WORKING_DIRECTORY $<TARGET_FILE_DIR:phyxel_e2e_tests>
)

message(STATUS "Configured E2E tests: phyxel_e2e_tests")
