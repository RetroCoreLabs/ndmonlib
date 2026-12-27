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

# A file for one user alone (host mode 0600; on Windows the access list)
add_executable(test_private_file
    unit/test_private_file.c
)
target_link_libraries(test_private_file PRIVATE mon)
add_test(NAME private_file COMMAND test_private_file)

# The generated per-CPU entries (mon_calling_gen.h): a fake ND-100 and the ND-500 path
add_executable(test_calling
    unit/test_calling.c
)
target_link_libraries(test_calling PRIVATE mon test_utils)
# vectors/xfabr_lane2.h: the XFABR blocks measured on lane 2, kept with libxmsg's table tests
target_include_directories(test_calling PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../external/libxmsg/extras/tests)
add_test(NAME calling COMMAND test_calling)

# The monitor-call log (mon_call_log.h): what it writes for ND-100 and ND-500 calls
add_executable(test_call_log
    unit/test_call_log.c
)
target_link_libraries(test_call_log PRIVATE mon test_utils)
add_test(NAME call_log COMMAND test_call_log)

# The SINTRAN III command lists (metadata/sintran_commands.txt) and the 70B name matching
add_executable(test_command
    unit/test_command.c
)
target_link_libraries(test_command PRIVATE mon)
target_compile_definitions(test_command PRIVATE NDMON_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
add_test(NAME command COMMAND test_command)

# LIST-FILES, COPY-FILE, a program typed by name: what SINTRAN III printed at the @ prompt
add_executable(test_command_files
    unit/test_command_files.c
)
target_link_libraries(test_command_files PRIVATE mon)
add_test(NAME command_files COMMAND test_command_files)

# A command line at the @ prompt: the list of commands, the cut, the questions (mon_command_line.h)
add_executable(test_command_line
    unit/test_command_line.c
)
target_link_libraries(test_command_line PRIVATE mon)
target_compile_definitions(test_command_line PRIVATE NDMON_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
add_test(NAME command_line COMMAND test_command_line)

# Every SINTRAN III command from one data file, test/commands/commands.json (README.md there): the enabled
# field against the list, the name, and the sourced cases of each command ndmonlib carries out
add_executable(test_sintran_commands
    unit/test_sintran_commands.c
)
target_link_libraries(test_sintran_commands PRIVATE mon)
target_include_directories(test_sintran_commands PRIVATE ${PROJECT_SOURCE_DIR}/external/cJSON)
target_compile_definitions(test_sintran_commands PRIVATE NDMON_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
add_test(NAME sintran_commands COMMAND test_sintran_commands)

# The typed lines of the S3CP parser test vectors (NDInsight S3CP-PARSER/TEST-VECTORS.md) at the @ prompt
add_executable(test_s3cp_vectors
    unit/test_s3cp_vectors.c
)
target_link_libraries(test_s3cp_vectors PRIVATE mon)
add_test(NAME s3cp_vectors COMMAND test_s3cp_vectors)

# The S3CP parsing port routine by routine (src/support/mon_s3cp.c)
add_executable(test_s3cp
    unit/test_s3cp.c
)
target_link_libraries(test_s3cp PRIVATE mon)
add_test(NAME s3cp COMMAND test_s3cp)
# The generated 3COMT against the carve (NDINSIGHT_DIR): exit 2, no carve to read, is reported as skipped
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
    add_test(NAME s3cp_cmdtable_check COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/gen_s3cp_cmdtable.py --check)
    set_tests_properties(s3cp_cmdtable_check PROPERTIES SKIP_RETURN_CODE 2)
endif()

# SINTRAN III's line editor EDIT / MONED (src/support/mon_line_edit.c), moved from sintranx
add_executable(test_line_edit
    unit/test_line_edit.c
)
target_link_libraries(test_line_edit PRIVATE mon test_utils)
add_test(NAME line_edit COMMAND test_line_edit)

# The date rule: host to SINTRAN III and back
add_executable(test_dates
    unit/test_dates.c
)
target_link_libraries(test_dates PRIVATE mon)
add_test(NAME dates COMMAND test_dates)

# mon_file_info and the dates and open count the file layer keeps
add_executable(test_file_info
    unit/test_file_info.c
)
target_link_libraries(test_file_info PRIVATE mon)
add_test(NAME file_info COMMAND test_file_info)

# The VTM reader and SET-/GET-TERMINAL-TYPE (src/support/mon_terminal_types.c) and 16B giving
# the type set. The real VTM file is read from NDMON_TEST_VTM; without it the test is Skipped.
add_executable(test_terminal_types
    unit/test_terminal_types.c
)
target_link_libraries(test_terminal_types PRIVATE mon)
add_test(NAME terminal_types COMMAND test_terminal_types)
set_tests_properties(terminal_types PROPERTIES SKIP_RETURN_CODE 77)

# Stop on a full page (TERMO bit 2): the terminal driver's SCREEN counter, against lane 2's bytes
add_executable(test_page_stop
    unit/test_page_stop.c
)
target_link_libraries(test_page_stop PRIVATE mon)
add_test(NAME page_stop COMMAND test_page_stop)
set_tests_properties(page_stop PROPERTIES TIMEOUT 60)

# The user file of the SINTRAN root, USERS.JSON (src/support/mon_config.c)
add_executable(test_user_file
    unit/test_user_file.c
)
target_link_libraries(test_user_file PRIVATE mon)
add_test(NAME user_file COMMAND test_user_file)

# Passwords of USERS.JSON and the user of a session (src/support/mon_password.c), the copied
# SHA-256 / PBKDF2 (mon_auth_hash.c)
add_executable(test_password
    unit/test_password.c
)
target_link_libraries(test_password PRIVATE mon)
add_test(NAME password COMMAND test_password)

# The session list, the log-in, WHO-IS-ON, LOGOUT, ENTER and the password commands
add_executable(test_sessions
    unit/test_sessions.c
)
target_link_libraries(test_sessions PRIVATE mon)
add_test(NAME sessions COMMAND test_sessions)

# SINTRAN III's RT description table from the L07 carve (mon_rt_table.h)
add_executable(test_rt_table
    unit/test_rt_table.c
)
target_link_libraries(test_rt_table PRIVATE mon)
add_test(NAME rt_table COMMAND test_rt_table)
if(Python3_FOUND)
    add_test(NAME rt_table_check COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/gen_rt_table.py --check)
    set_tests_properties(rt_table_check PROPERTIES SKIP_RETURN_CODE 2)
endif()

# RTSLI, the ND-100 time slicer (mon_slicer.h)
add_executable(test_slicer
    unit/test_slicer.c
)
target_link_libraries(test_slicer PRIVATE mon)
add_test(NAME slicer COMMAND test_slicer)
# The host-services table (docs/plan-host-services.md, sintranx PLAN I1).
add_executable(test_host_services
    unit/test_host_services.c
)
target_link_libraries(test_host_services PRIVATE mon)
add_test(NAME host_services COMMAND test_host_services)
# The file layer through the host's directories entry, against a fake host (mon_host_files.h).
add_executable(test_host_files
    unit/test_host_files.c
)
target_link_libraries(test_host_files PRIVATE mon)
add_test(NAME host_files COMMAND test_host_files)
# The list of directories through the host entry: GDIRI whole and short names, 026B, 027B.
add_executable(test_directories
    unit/test_directories.c
)
target_link_libraries(test_directories PRIVATE mon)
add_test(NAME directories COMMAND test_directories)

# ENTER-DIRECTORY and RELEASE-DIRECTORY with a host that has discs (nd-lang entered-directories-2026-12-18.md).
add_executable(test_enter_directory
    unit/test_enter_directory.c
)
target_link_libraries(test_enter_directory PRIVATE mon)
add_test(NAME enter_directory COMMAND test_enter_directory)

# The terminal of the standard console closed, Ctrl-C (a real pseudo-terminal)
if(UNIX)
    add_executable(test_console_end
        unit/test_console_end.c
    )
    target_link_libraries(test_console_end PRIVATE mon)
    add_test(NAME console_end COMMAND test_console_end)
    set_tests_properties(console_end PROPERTIES TIMEOUT 60)
endif()

# Even parity in bit 7 (src/support/mon_parity.c): bytes, files, copy-in and copy-out
add_executable(test_parity
    unit/test_parity.c
)
target_link_libraries(test_parity PRIVATE mon)
add_test(NAME parity COMMAND test_parity)

# The parity flag of a host file in its side file NAME.TYPE.xat (src/support/mon_xat.c): reads
# add the parity, writes strip it, a new file is flagged at close, the side files are hidden
add_executable(test_xat_parity
    unit/test_xat_parity.c
)
target_link_libraries(test_xat_parity PRIVATE mon)
add_test(NAME xat_parity COMMAND test_xat_parity)

# SINTRAN III file access (src/support/mon_file_rights.c): the access word in the side file, the
# default of a new file, the check on every open and 237B SetFileAccess, as measured on lane 2
add_executable(test_file_rights
    unit/test_file_rights.c
)
target_link_libraries(test_file_rights PRIVATE mon)
add_test(NAME file_rights COMMAND test_file_rights)

# A temporary file (SET-TEMPORARY-FILE, MON 233B): the mark in the file type word and the close that
# empties a temporary file after a read, as measured on lane 2
add_executable(test_temporary_file
    unit/test_temporary_file.c
)
target_link_libraries(test_temporary_file PRIVATE mon)
add_test(NAME temporary_file COMMAND test_temporary_file)

# No internal words (bug numbers, probe names, this library's file and function names) in the texts
# users see: every string literal of src/ outside log lines (tools/check_user_texts.py)
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME user_texts
             COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/check_user_texts.py ${PROJECT_SOURCE_DIR}/src)
else()
    # No Python: the test fails rather than being left out unseen.
    add_test(NAME user_texts COMMAND ${CMAKE_COMMAND} -E false)
endif()

# The dump of an ended program (src/support/mon_dump.c), and nddump on the golden file
add_executable(test_dump unit/test_dump.c)
target_link_libraries(test_dump PRIVATE mon)
add_test(NAME dump COMMAND test_dump ${CMAKE_CURRENT_SOURCE_DIR}/golden/ND500.DUMP)
if(TARGET nddump)
    set(_golden ${CMAKE_CURRENT_SOURCE_DIR}/golden/ND500.DUMP)
    add_test(NAME nddump_report COMMAND nddump ${_golden})
    set_tests_properties(nddump_report PROPERTIES PASS_REGULAR_EXPRESSION "protect violation")
    add_test(NAME nddump_list COMMAND nddump -l ${_golden})
    set_tests_properties(nddump_list PROPERTIES FAIL_REGULAR_EXPRESSION "DAMAGED")
    add_test(NAME nddump_block COMMAND nddump -b REGS ${_golden})
    set_tests_properties(nddump_block PROPERTIES PASS_REGULAR_EXPRESSION "\"B\":\"1000353230B\"")
    add_test(NAME nddump_memory COMMAND nddump -m D 10000B 20B ${_golden})
    set_tests_properties(nddump_memory PROPERTIES PASS_REGULAR_EXPRESSION "03 04 05 06")
    add_test(NAME nddump_compare COMMAND nddump -d ${_golden} ${_golden})
    add_test(NAME nddump_not_a_dump COMMAND nddump ${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt)
    set_tests_properties(nddump_not_a_dump PROPERTIES WILL_FAIL TRUE)
endif()

# The ndparity program itself: usage error, then add / check / strip / copy-in / copy-out on
# real files (test/ndparity_cli.cmake)
if(TARGET ndparity)
    add_test(NAME ndparity_usage COMMAND ndparity)
    set_tests_properties(ndparity_usage PROPERTIES WILL_FAIL TRUE)
    add_test(NAME ndparity_cli
             COMMAND ${CMAKE_COMMAND} -DNDPARITY=$<TARGET_FILE:ndparity>
                     -DWORK=${CMAKE_CURRENT_BINARY_DIR}/ndparity_cli
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/ndparity_cli.cmake)
endif()

# Integration tests
add_executable(test_mon_handlers
    integration/test_mon_handlers.c
)
target_link_libraries(test_mon_handlers PRIVATE mon test_utils)
target_compile_definitions(test_mon_handlers PRIVATE NDMON_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
add_test(NAME mon_handlers COMMAND test_mon_handlers)

message(STATUS "Test suite configured: ${CMAKE_CTEST_COMMAND} to run")

# The XMSG kernel core (mon_xmsg.h): ports, magic numbers, buffers, send and receive on one system
add_executable(test_xmsg
    unit/test_xmsg.c
)
target_link_libraries(test_xmsg PRIVATE mon)
add_test(NAME xmsg COMMAND test_xmsg)

# The TAD records, UNAFL, the TAD driver steps and TADADM (mon_tad.h, src/tadadm/mon_tadadm.h)
# against nd-lang docs/measurements/tad-login-lane2-2026-12-07.md
add_executable(test_tadadm
    unit/test_tadadm.c
)
target_link_libraries(test_tadadm PRIVATE mon_tadadm test_utils)
add_test(NAME tadadm COMMAND test_tadadm)

# The RT LOADER's segments and the RT descriptions (mon_rt.h)
add_executable(test_rt
    unit/test_rt.c
)
target_link_libraries(test_rt PRIVATE mon)
add_test(NAME rt COMMAND test_rt)

# The RT LOADER dialogue (mon_rt_loader.h), byte for byte against lane 2
add_executable(test_rt_loader
    unit/test_rt_loader.c
)
target_link_libraries(test_rt_loader PRIVATE mon)
add_test(NAME rt_loader COMMAND test_rt_loader)

# The RT LOADER's LOAD of a BRF file (mon_rt_brf.h), on hand-made units
add_executable(test_rt_brf
    unit/test_rt_brf.c
)
target_link_libraries(test_rt_brf PRIVATE mon)
add_test(NAME rt_brf COMMAND test_rt_brf)

# The same against the real load of CHATSER's five files on lane 2 (word for word); the files
# are not in the repository: NDMON_RT_BRF_DIR names them, without it the test is skipped (77)
add_executable(test_rt_brf_real
    unit/test_rt_brf_real.c
)
target_link_libraries(test_rt_brf_real PRIVATE mon)
add_test(NAME rt_brf_real COMMAND test_rt_brf_real)
set_tests_properties(rt_brf_real PROPERTIES SKIP_RETURN_CODE 77)

# The XMSG wire layer against frames real SINTRAN III machines sent (needs external/libxmsg).
if(NDMONLIB_WITH_LIBXMSG)
    add_executable(test_xmsg_wire
        unit/test_xmsg_wire.c
    )
    target_link_libraries(test_xmsg_wire PRIVATE xmsg::xmsg hdlc::hdlc)
    add_test(NAME xmsg_wire COMMAND test_xmsg_wire)
    # Two XMSG kernels joined by an in-memory byte pipe, and one kernel against a bare libxmsg
    # node standing in for the capture node of nd-lang probe MONYQ (BUGS.md M79).
    add_executable(test_xmsg_net
        unit/test_xmsg_net.c
    )
    target_link_libraries(test_xmsg_net PRIVATE mon_xmsg_net)
    add_test(NAME xmsg_net COMMAND test_xmsg_net)
    # TADADM as a service on the XMSG kernel: one system as on lane 2, and two systems over the
    # in-memory link (src/tadadm/mon_tadadm_service.h; BUGS.md M80).
    add_executable(test_tadadm_service
        unit/test_tadadm_service.c
    )
    target_link_libraries(test_tadadm_service PRIVATE mon_tadadm mon_xmsg_net test_utils)
    add_test(NAME tadadm_service COMMAND test_tadadm_service)
    # The COSMOS file server on the XMSG kernel against the five captures of libxmsg
    # extras/tests/vectors (src/cosmos/mon_fa_service.h; BUGS.md M90).
    if(TARGET mon_fa_service)
        add_executable(test_fa_service
            unit/test_fa_service.c
        )
        target_include_directories(test_fa_service PRIVATE
            ${CMAKE_SOURCE_DIR}/external/libxmsg/extras/tests)
        target_link_libraries(test_fa_service PRIVATE mon_fa_service test_utils)
        add_test(NAME fa_service COMMAND test_fa_service)
    endif()
    # The COSMOS file-access client: LIST-FILES D102(SYS). against the captured D102 server of
    # libxmsg extras/tests/vectors/fa_list_d100_d102.h (src/cosmos/mon_fa_client.h; BUGS.md M91).
    if(TARGET mon_fa_client)
        add_executable(test_fa_client
            unit/test_fa_client.c
            ${CMAKE_SOURCE_DIR}/external/libxmsg/extras/tests/pair/test_pair.c
        )
        target_include_directories(test_fa_client PRIVATE
            ${CMAKE_SOURCE_DIR}/external/libxmsg/extras/tests
            ${CMAKE_SOURCE_DIR}/src/support)
        target_link_libraries(test_fa_client PRIVATE mon_fa_client test_utils)
        add_test(NAME fa_client COMMAND test_fa_client)
    endif()
    # The TAD driver's messages to and from the partner, replayed from nd-lang
    # docs/measurements/tad-driver-wire-2026-12-07.md (src/tadadm/mon_tad_driver.h; BUGS.md M80).
    add_executable(test_tad_driver
        unit/test_tad_driver.c
    )
    target_link_libraries(test_tad_driver PRIVATE mon_tadadm test_utils)
    add_test(NAME tad_driver COMMAND test_tad_driver)
endif()

# Batch jobs: APPEND-BATCH, the queue, and a job run in a session of its own (mon_batch.h)
add_executable(test_batch
    unit/test_batch.c
)
target_link_libraries(test_batch PRIVATE mon)
add_test(NAME batch COMMAND test_batch)

# The commit a dump names follows HEAD at build time (cmake/mon_commit_stamp.cmake writes the header on every build).
add_test(NAME commit_stamp COMMAND ${CMAKE_COMMAND}
    -DHEADER=${CMAKE_BINARY_DIR}/generated/ndmonlib_commit.h -DSRC_DIR=${CMAKE_SOURCE_DIR}
    -P ${CMAKE_CURRENT_SOURCE_DIR}/check_commit_stamp.cmake)
