cmake_minimum_required(VERSION 3.15)

# CMP0092: don't put a default /W3 in CMAKE_CXX_FLAGS, so first-party targets can
# set /W4 cleanly without MSVC D9025 "overriding /W3 with /W4" warnings.
if(POLICY CMP0092)
    cmake_policy(SET CMP0092 NEW)
endif()

project(phyxel VERSION 0.1.0)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Phyxel source root — works when used standalone or as add_subdirectory
set(PHYXEL_ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}" CACHE INTERNAL "Phyxel engine source root")

# Include custom CMake modules
list(APPEND CMAKE_MODULE_PATH "${PHYXEL_ROOT_DIR}/cmake")
include(Sanitizers)

# Address Sanitizer: apply globally before external deps so all libraries match ABI.
# Pass -DENABLE_ASAN=ON for a Debug ASan build. Requires clean rebuild.
option(ENABLE_ASAN "Enable Address Sanitizer (Debug builds)" OFF)
option(PHYXEL_BUILD_EXAMPLES "Build first-party standalone game examples" ON)
if(ENABLE_ASAN)
    if(MSVC)
        add_compile_options($<$<CONFIG:Debug>:/fsanitize=address>)
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        if(CMAKE_BUILD_TYPE STREQUAL "Debug")
            add_compile_options(-fsanitize=address -fno-omit-frame-pointer)
            add_link_options(-fsanitize=address)
        endif()
    endif()
    message(STATUS "Address Sanitizer ENABLED for Debug builds")
endif()

# Silence MSVC "unsafe CRT" deprecations (C4996) for fopen/getenv/strncpy etc. — these are
# used intentionally and the _s variants are non-portable. Removes ~93 warnings so the
# bug-candidate warnings under /W4 stay visible.
if(MSVC)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
    # Release builds carry a PDB (D14 / docs/WorldForgeV2Plan.md §12 R0): the crash handler
    # (CrashHandler.cpp, dbghelp) can only name frames when phyxel.pdb sits beside phyxel.exe, and
    # two Release crashes on 2026-10-15 shipped as bare offsets. /Zi does not change codegen;
    # /DEBUG would switch off the linker's /OPT:REF,/OPT:ICF defaults, so they are restated.
    string(APPEND CMAKE_CXX_FLAGS_RELEASE " /Zi")
    string(APPEND CMAKE_EXE_LINKER_FLAGS_RELEASE " /DEBUG /OPT:REF /OPT:ICF")
    string(APPEND CMAKE_SHARED_LINKER_FLAGS_RELEASE " /DEBUG /OPT:REF /OPT:ICF")
endif()

# Prevent pybind11 from auto-linking python library via pragma
add_compile_definitions(PYBIND11_NOPYTHON_LIB_PRAGMA)
# Force disable GIL disabled mode (free-threading)
add_compile_definitions(Py_GIL_DISABLED=0)

# ==========================================================================
# Platform Detection
# ==========================================================================
if(WIN32)
    message(STATUS "Building for Windows")
    set(PLATFORM_WINDOWS TRUE)
elseif(UNIX AND NOT APPLE)
    message(STATUS "Building for Linux")
    set(PLATFORM_LINUX TRUE)
endif()

# ==========================================================================
# Dependencies
# ==========================================================================

# Vulkan (required on all platforms)
find_package(Vulkan REQUIRED)

if(NOT Vulkan_FOUND)
    message(FATAL_ERROR "Vulkan SDK not found! Please install from https://vulkan.lunarg.com/")
endif()

# SQLite3 (for world storage)
if(PLATFORM_WINDOWS)
    find_path(SQLITE3_INCLUDE_DIR sqlite3.h PATHS external/sqlite3/include)

    if(EXISTS ${PHYXEL_ROOT_DIR}/external/sqlite3/include/sqlite3.c)
        set(SQLITE3_FOUND TRUE)
        set(SQLITE3_INCLUDE_DIRS ${PHYXEL_ROOT_DIR}/external/sqlite3/include)
        set(SQLITE3_SOURCES ${PHYXEL_ROOT_DIR}/external/sqlite3/include/sqlite3.c)
        message(STATUS "Found SQLite3 amalgamation source")
    else()
        find_library(SQLITE3_LIBRARY sqlite3 PATHS external/sqlite3/lib)
        if(SQLITE3_INCLUDE_DIR AND SQLITE3_LIBRARY)
            set(SQLITE3_FOUND TRUE)
            set(SQLITE3_INCLUDE_DIRS ${SQLITE3_INCLUDE_DIR})
            set(SQLITE3_LIBRARIES ${SQLITE3_LIBRARY})
            message(STATUS "Found local SQLite3: ${SQLITE3_LIBRARY}")
        else()
            message(WARNING "SQLite3 not found.")
            set(SQLITE3_FOUND FALSE)
        endif()
    endif()

elseif(PLATFORM_LINUX)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(SQLITE3 sqlite3)
    endif()

    if(NOT SQLITE3_FOUND)
        find_path(SQLITE3_INCLUDE_DIR sqlite3.h)
        find_library(SQLITE3_LIBRARY sqlite3)
        if(SQLITE3_INCLUDE_DIR AND SQLITE3_LIBRARY)
            set(SQLITE3_FOUND TRUE)
            set(SQLITE3_INCLUDE_DIRS ${SQLITE3_INCLUDE_DIR})
            set(SQLITE3_LIBRARIES ${SQLITE3_LIBRARY})
            message(STATUS "Found SQLite3: ${SQLITE3_LIBRARY}")
        else()
            message(WARNING "SQLite3 not found. Install with: sudo apt install libsqlite3-dev")
            set(SQLITE3_FOUND FALSE)
        endif()
    else()
        message(STATUS "Found SQLite3 via pkg-config")
    endif()
endif()

# Bullet Physics has been fully removed (submodule dropped). Physics is the in-house stack:
# GpuParticlePhysics (Vulkan compute) + VoxelDynamicsWorld (CPU). stb_image is vendored at
# external/stb (formerly sourced from the bullet3 submodule). Old Bullet code is in git history.

# ==========================================================================
# FetchContent Dependencies
# ==========================================================================
include(FetchContent)

# Google Test
FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG v1.14.0
)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

# Pybind11 for scripting
FetchContent_Declare(
    pybind11
    GIT_REPOSITORY https://github.com/pybind/pybind11.git
    GIT_TAG v2.12.0
)
FetchContent_MakeAvailable(pybind11)

# nlohmann/json (header-only JSON library)
FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3
)
FetchContent_MakeAvailable(nlohmann_json)

# cpp-httplib (header-only HTTP client/server)
set(HTTPLIB_REQUIRE_OPENSSL OFF CACHE BOOL "Disable OpenSSL" FORCE)
set(HTTPLIB_REQUIRE_BROTLI OFF CACHE BOOL "Disable Brotli" FORCE)
set(HTTPLIB_REQUIRE_ZLIB OFF CACHE BOOL "Disable Zlib" FORCE)
FetchContent_Declare(
    httplib
    GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
    GIT_TAG v0.18.3
)
FetchContent_MakeAvailable(httplib)

# Debug Python detection
get_target_property(PYBIND11_INCLUDE_DIRS pybind11::headers INTERFACE_INCLUDE_DIRECTORIES)
message(STATUS "pybind11 include dirs: ${PYBIND11_INCLUDE_DIRS}")
get_target_property(PYBIND11_EMBED_LIBS pybind11::embed INTERFACE_LINK_LIBRARIES)
message(STATUS "pybind11::embed libs: ${PYBIND11_EMBED_LIBS}")

# ==========================================================================
# Platform-specific link/search paths
# ==========================================================================
if(PLATFORM_WINDOWS)
    set(PHYXEL_GLFW_LIB_DIR ${PHYXEL_ROOT_DIR}/external/glfw/lib-vc2022 CACHE INTERNAL "")
    set(PHYXEL_BUILD_LIB_DIR ${CMAKE_BINARY_DIR}/lib/$<CONFIG> CACHE INTERNAL "")
elseif(PLATFORM_LINUX)
    find_package(glfw3 REQUIRED)
endif()

# ==========================================================================
# Common source definitions (used by engine/CMakeLists.txt)
# ==========================================================================
set(IMGUI_DIR ${PHYXEL_ROOT_DIR}/external/imgui)
set(IMGUI_SOURCES
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_glfw.cpp
    ${IMGUI_DIR}/backends/imgui_impl_vulkan.cpp
)

set(STB_IMAGE_DIR ${PHYXEL_ROOT_DIR}/external/stb)
set(STB_IMAGE_SOURCES ${STB_IMAGE_DIR}/stb_image.cpp)

# bc7enc — public-domain/MIT single-file BC7 (DXGI BC7) block encoder for GPU texture compression
set(BC7ENC_DIR ${PHYXEL_ROOT_DIR}/external/bc7enc)
set(BC7ENC_SOURCES ${BC7ENC_DIR}/bc7enc.c)

# ==========================================================================
# Python runtime beside executables (Windows)
# ==========================================================================
# Every exe linking phyxel_core imports python3XX.dll. A process whose PATH lacks the Python
# install (the MCP server, CI, a clean shell) died at load with 0xc0000135 and no log. Copy the
# runtime DLL next to the exe - the standalone/package layout - so launching never depends on PATH.
# A relocated DLL no longer finds its standard library (Python looks beside the DLL: "failed to get
# the Python codec of the filesystem encoding"), so a python3XX._pth beside it lists the install's
# Lib/DLLs/site-packages explicitly.
function(phyxel_copy_python_runtime target)
    if(NOT PLATFORM_WINDOWS OR NOT PYTHON_LIBRARIES)
        return()
    endif()
    list(GET PYTHON_LIBRARIES 0 _imp)
    get_filename_component(_libdir "${_imp}" DIRECTORY)
    get_filename_component(_rtdir "${_libdir}" DIRECTORY)
    set(_dll "${_rtdir}/python${PYTHON_VERSION_MAJOR}${PYTHON_VERSION_MINOR}.dll")
    if(NOT EXISTS "${_dll}")
        message(WARNING "Python runtime DLL not found at ${_dll}; ${target} needs it on PATH")
        return()
    endif()
    set(_pth "${CMAKE_BINARY_DIR}/python_runtime/python${PYTHON_VERSION_MAJOR}${PYTHON_VERSION_MINOR}._pth")
    file(WRITE "${_pth}"
        "${_rtdir}/python${PYTHON_VERSION_MAJOR}${PYTHON_VERSION_MINOR}.zip\n"
        "${_rtdir}/DLLs\n${_rtdir}/Lib\n${_rtdir}/Lib/site-packages\nimport site\n")
    foreach(_dest "$<TARGET_FILE_DIR:${target}>" ${ARGN})
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_dll}" "${_pth}" "${_dest}"
            COMMENT "Copying Python runtime beside ${target}")
    endforeach()
endfunction()

# ==========================================================================
# Build Targets
# ==========================================================================
add_subdirectory(engine)    # phyxel_core  — engine static library

# Game, editor, examples: only when building Phyxel standalone
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    add_subdirectory(editor)    # phyxel_editor — editor/dev-tool library + phyxel executable
    if(PHYXEL_BUILD_EXAMPLES)
        add_subdirectory(examples/minimal_game)
    endif()
    # docs/TreeSystemPlan.md §4: the flora generator's CLI (.voxel + JSON stats from the engine's generator)
    add_executable(phyxel_floraforge tools/floraforge/floraforge_main.cpp)
    target_link_libraries(phyxel_floraforge PRIVATE phyxel_core)
endif()

# ==========================================================================
# Install targets — basic header/lib install for external projects
# For now, the recommended approach is add_subdirectory() (see create_project.py).
# Full find_package(Phyxel) support is future work (requires exporting all
# transitive dependencies: Vulkan, Bullet, pybind11, nlohmann_json, etc.).
# ==========================================================================
include(GNUInstallDirs)

install(TARGETS phyxel_core
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
)

install(DIRECTORY engine/include/
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/phyxel
)

# ==========================================================================
# Testing
# ==========================================================================
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    # phyxel_core embeds Python, so every Windows executable that links it has
    # a load-time dependency on pythonXY.dll. The interpreter discovered by
    # pybind11 may be uv-managed and therefore not on PATH. Copy its runtime
    # beside test executables before GoogleTest performs POST_BUILD discovery;
    # otherwise discovery reports a misleading timeout/MSB3073 while Windows
    # actually exited with STATUS_DLL_NOT_FOUND (0xC0000135).
    function(phyxel_copy_python_runtime target)
        if(WIN32 AND PYTHON_INCLUDE_DIRS AND PYTHON_VERSION_MAJOR AND PYTHON_VERSION_MINOR)
            list(GET PYTHON_INCLUDE_DIRS 0 _phyxel_python_include)
            get_filename_component(_phyxel_python_root "${_phyxel_python_include}" DIRECTORY)
            set(_phyxel_python_dll
                "${_phyxel_python_root}/python${PYTHON_VERSION_MAJOR}${PYTHON_VERSION_MINOR}.dll")
            if(EXISTS "${_phyxel_python_dll}")
                add_custom_command(TARGET ${target} POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${_phyxel_python_dll}" "$<TARGET_FILE_DIR:${target}>"
                    COMMENT "Copying embedded Python runtime for ${target}")
            else()
                message(WARNING "Python runtime not found beside headers: ${_phyxel_python_dll}")
            endif()
        endif()
    endfunction()

    enable_testing()
    include(GoogleTest)

    add_subdirectory(tests)
    add_subdirectory(tests/integration)
    add_subdirectory(tests/benchmark)
    add_subdirectory(tests/stress)
    add_subdirectory(tests/e2e)
endif()
