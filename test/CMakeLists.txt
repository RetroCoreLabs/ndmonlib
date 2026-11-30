# Test configuration for ndmonlib

# Test utilities
add_library(test_utils STATIC
    unit/test_utils.c
)
target_include_directories(test_utils PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(test_utils PRIVATE mon)

# Unit tests
add_executable(test_dispatcher
    unit/test_dispatcher.c
)
target_link_libraries(test_dispatcher PRIVATE mon test_utils)
add_test(NAME dispatcher COMMAND test_dispatcher)

add_executable(test_params
    unit/test_params.c
)
target_link_libraries(test_params PRIVATE mon test_utils)
add_test(NAME params COMMAND test_params)

add_executable(test_file_table
    unit/test_file_table.c
)
target_link_libraries(test_file_table PRIVATE mon test_utils)
add_test(NAME file_table COMMAND test_file_table)

# The generated per-CPU entries (mon_calling_gen.h): a fake ND-100 and the ND-500 path
add_executable(test_calling
    unit/test_calling.c
)
target_link_libraries(test_calling PRIVATE mon test_utils)
add_test(NAME calling COMMAND test_calling)

# The SINTRAN III command lists (metadata/sintran_commands.txt) and the 70B name matching
add_executable(test_command
    unit/test_command.c
)
target_link_libraries(test_command PRIVATE mon)
target_compile_definitions(test_command PRIVATE NDMON_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
add_test(NAME command COMMAND test_command)

# The VTM reader and SET-/GET-TERMINAL-TYPE (src/support/mon_terminal_types.c) and 16B giving
# the type set. The real VTM file is read from NDMON_TEST_VTM; without it the test is Skipped.
add_executable(test_terminal_types
    unit/test_terminal_types.c
)
target_link_libraries(test_terminal_types PRIVATE mon)
add_test(NAME terminal_types COMMAND test_terminal_types)
set_tests_properties(terminal_types PROPERTIES SKIP_RETURN_CODE 77)

# The user file of the SINTRAN root, USERS.JSON (src/support/mon_config.c)
add_executable(test_user_file
    unit/test_user_file.c
)
target_link_libraries(test_user_file PRIVATE mon)
add_test(NAME user_file COMMAND test_user_file)

# Integration tests
add_executable(test_mon_handlers
    integration/test_mon_handlers.c
)
target_link_libraries(test_mon_handlers PRIVATE mon test_utils)
add_test(NAME mon_handlers COMMAND test_mon_handlers)

message(STATUS "Test suite configured: ${CMAKE_CTEST_COMMAND} to run")
