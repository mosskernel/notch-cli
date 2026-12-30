cmake_minimum_required(VERSION 3.29)

# notch.toml is the only place the Version is written: notch version bumps it.
# CMake has no TOML parser, so this looks for the one line version = "<Version>".
set(NOTCH_VERSION_LINE "^version = \"(([0-9]+\\.[0-9]+\\.[0-9]+).*)\"$")
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/notch.toml" NOTCH_VERSION_MATCH REGEX "${NOTCH_VERSION_LINE}" LIMIT_COUNT 1)
if(NOT NOTCH_VERSION_MATCH MATCHES "${NOTCH_VERSION_LINE}")
    message(FATAL_ERROR "notch.toml has no line of the form: version = \"<Version>\"")
endif()
set(NOTCH_VERSION "${CMAKE_MATCH_1}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS notch.toml)

# project() takes only X.Y.Z; version.h gets the whole Version, prerelease included.
project(notch VERSION ${CMAKE_MATCH_2} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# From 3.28 on, CMake scans every C++20 file for module imports before it compiles it. Nothing
# here uses modules, so that only makes the build slower.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(NOTCH_BUILD_TESTS "Build the tests" ${PROJECT_IS_TOP_LEVEL})
option(NOTCH_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(NOTCH_STATIC_RUNTIME "Link the C++ runtime statically, for portable release binaries" OFF)

if(NOTCH_STATIC_RUNTIME AND MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

add_library(notch_warnings INTERFACE)
if(MSVC)
    target_compile_options(notch_warnings INTERFACE /W4 /permissive- $<$<BOOL:${NOTCH_WARNINGS_AS_ERRORS}>:/WX>)
else()
    target_compile_options(notch_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion $<$<BOOL:${NOTCH_WARNINGS_AS_ERRORS}>:-Werror>)
endif()

# Visual Studio compiles the files of one CMake target one at a time without /MP, and almost
# all files are in notch_core and notch_tests. It stands before the first FetchContent, so
# that GoogleTest is compiled with it too.
add_compile_options("$<$<CXX_COMPILER_ID:MSVC>:/MP>")

include(FetchContent)

# toml++ parses the Project file (ADR 0001). It is header-only; SYSTEM keeps
# its headers out of our warnings.
FetchContent_Declare(tomlplusplus
    URL https://github.com/marzer/tomlplusplus/archive/refs/tags/v3.5.1.tar.gz
    URL_HASH SHA256=4821c769370a6489b6a37814f16f3769eee0f2e733a5c129d5d99e2515a95c2b
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SYSTEM
)
FetchContent_MakeAvailable(tomlplusplus)

configure_file(src/notch/version.h.in "${CMAKE_CURRENT_BINARY_DIR}/generated/notch/version.h" @ONLY)

add_library(notch_core STATIC
    src/notch/changelog.cc
    src/notch/chosen_versions.cc
    src/notch/cli.cc
    src/notch/dependency_graph.cc
    src/notch/discovery.cc
    src/notch/entry_path.cc
    src/notch/files.cc
    src/notch/fingerprint.cc
    src/notch/fingerprint_store.cc
    src/notch/git.cc
    src/notch/input_files.cc
    src/notch/outside_entries.cc
    src/notch/parallel_run.cc
    src/notch/prefixed_output.cc
    src/notch/project.cc
    src/notch/project_loader.cc
    src/notch/project_printer.cc
    src/notch/project_rules.cc
    src/notch/project_version.cc
    src/notch/process_support.cc
    src/notch/processor_count.cc
    src/notch/qualified_name.cc
    src/notch/ready_check.cc
    src/notch/run_order.cc
    src/notch/runner.cc
    src/notch/sha256.cc
    src/notch/shared_inputs.cc
    src/notch/star_pattern.cc
    src/notch/step_report.cc
    src/notch/target_arguments.cc
    src/notch/target_selection.cc
    src/notch/toml_reader.cc
    src/notch/up_to_date_check.cc
    src/notch/version_command.cc
    src/notch/version_report.cc
    src/notch/version_steps.cc
    src/notch/versioning.cc
    src/notch/workspace.cc
    src/notch/workspace_loader.cc
    src/notch/workspace_members.cc
    src/notch/workspace_printer.cc
    src/notch/workspace_version.cc
)
if(WIN32)
    target_sources(notch_core PRIVATE
        src/notch/process_group_windows.cc
        src/notch/process_windows.cc
        src/notch/process_windows_support.cc
    )
else()
    target_sources(notch_core PRIVATE
        src/notch/process_group_posix.cc
        src/notch/process_posix.cc
        src/notch/process_posix_support.cc
    )
endif()
target_include_directories(notch_core PUBLIC src "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_features(notch_core PUBLIC cxx_std_20)
target_link_libraries(notch_core PRIVATE notch_warnings tomlplusplus::tomlplusplus)

add_executable(notch src/main.cc)
target_link_libraries(notch PRIVATE notch_core notch_warnings)
if(NOTCH_STATIC_RUNTIME AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_link_options(notch PRIVATE -static-libstdc++ -static-libgcc)
endif()

install(TARGETS notch RUNTIME DESTINATION bin)

if(NOTCH_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
