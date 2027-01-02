include(FetchContent)

FetchContent_Declare(googletest
    URL https://github.com/google/googletest/releases/download/v1.18.0/googletest-1.18.0.tar.gz
    URL_HASH SHA256=6e3191c1455468b3fc35a417fb565c1c5071aee1b7e7f85e30cf48a98d37d8b5
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

add_executable(notch_tests
    changelog_test.cc
    chosen_versions_test.cc
    cli_test.cc
    dependency_graph_test.cc
    discovery_test.cc
    entry_path_test.cc
    files_test.cc
    fingerprint_store_test.cc
    fingerprint_test.cc
    git_test.cc
    input_files_test.cc
    main_project_end_to_end_test.cc
    outside_entries_test.cc
    parallel_end_to_end_test.cc
    parallel_run_services_test.cc
    parallel_run_test.cc
    prefixed_output_test.cc
    private_projects_end_to_end_test.cc
    project_command_test.cc
    project_loader_test.cc
    project_printer_test.cc
    project_rules_test.cc
    project_test.cc
    project_version_test.cc
    process_support_test.cc
    processor_count_test.cc
    qualified_name_test.cc
    ready_check_test.cc
    relationships_end_to_end_test.cc
    release_end_to_end_test.cc
    run_command_test.cc
    run_end_to_end_test.cc
    run_order_test.cc
    runner_test.cc
    service_end_to_end_test.cc
    sha256_test.cc
    shared_inputs_end_to_end_test.cc
    shared_inputs_test.cc
    star_pattern_test.cc
    step_report_test.cc
    target_arguments_test.cc
    target_selection_test.cc
    up_to_date_check_test.cc
    up_to_date_end_to_end_test.cc
    version_command_test.cc
    version_end_to_end_test.cc
    version_json_end_to_end_test.cc
    version_report_test.cc
    versioning_test.cc
    workspace_command_test.cc
    workspace_discovery_test.cc
    workspace_end_to_end_test.cc
    workspace_loader_test.cc
    workspace_members_test.cc
    workspace_printer_test.cc
    workspace_test.cc
    workspace_version_end_to_end_test.cc
    workspace_version_test.cc
)
if(WIN32)
    target_sources(notch_tests PRIVATE process_group_windows_test.cc process_windows_test.cc)
else()
    target_sources(notch_tests PRIVATE process_group_test.cc process_test.cc)
endif()
target_link_libraries(notch_tests PRIVATE notch_core notch_warnings GTest::gtest_main)
# The end-to-end tests run the notch binary itself.
target_compile_definitions(notch_tests PRIVATE NOTCH_BINARY="$<TARGET_FILE:notch>")
add_dependencies(notch_tests notch)

# A Step in the tests runs this program to record the arguments it gets.
add_executable(print_arguments print_arguments.cc)
target_link_libraries(print_arguments PRIVATE notch_warnings)
target_compile_definitions(notch_tests PRIVATE PRINT_ARGUMENTS_BINARY="$<TARGET_FILE:print_arguments>")
add_dependencies(notch_tests print_arguments)

include(GoogleTest)
# After the build, the test program gets this many seconds to list its tests. The default
# of 5 was once too short on a slow CI machine.
gtest_discover_tests(notch_tests DISCOVERY_TIMEOUT 60)

# Not on Windows, where bash may be WSL's; the CI jobs run the script there.
if(NOT WIN32)
    add_test(NAME InstallNotchTest COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/install_notch_test.sh")
endif()
