cmake_minimum_required(VERSION 3.16)
project(ndmonlib VERSION 1.0.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# Build output directories
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

# Collect handler source files
file(GLOB MON_HANDLER_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/handlers/*.c
)

# Create the MON library
add_library(mon STATIC
    src/core/mon_dispatch.c
    src/core/mon_registry.c
    src/core/mon_params.c
    src/core/mon_log.c
    src/core/mon_call_log.c
    src/core/mon_calling.c
    src/core/mon_calling_gen.c
    src/support/mon_file_table.c
    src/support/mon_terminal_state.c
    src/support/mon_terminal_input.c
    src/support/mon_clock.c
    src/support/mon_config.c
    src/support/mon_path.c
    src/support/mon_host_services.c
    src/support/mon_host_files.c
    src/support/mon_command.c
    src/support/mon_command_line.c
    src/support/mon_binary.c
    src/support/mon_s3cp.c
    src/support/mon_s3cp_cmdtable_gen.c
    src/support/mon_line_edit.c
    src/support/mon_call_line.c
    src/support/mon_batch.c
    src/support/mon_mode.c
    src/support/mon_error_text.c
    src/support/mon_illegal_call.c
    src/support/mon_terminal_types.c
    src/support/mon_parity.c
    src/support/mon_xat.c
    src/support/mon_file_rights.c
    src/support/mon_session.c
    src/support/mon_slicer.c
    src/support/mon_rt_table.c
    src/support/mon_rt_table_gen.c
    src/support/mon_timeq.c
    src/support/mon_dump.c
    src/support/mon_auth_hash.c
    src/support/mon_password.c
    src/support/mon_login.c
    src/support/mon_xmsg.c
    src/support/mon_xrout.c
    src/support/mon_tad.c
    src/support/mon_segments.c
    src/support/mon_nd500_state.c
    src/support/mon_device_records.c
    src/support/mon_rt.c
    src/support/mon_standard_domains.c
    src/support/mon_rt_loader.c
    src/support/mon_rt_brf.c
    ${MON_HANDLER_SOURCES}
)

# The XMSG kernel's tables in SINTRAN's layout (libxmsg src/libxmsg/kernel/xmsg_tables.h): the
# kernel (src/support/mon_xmsg.c) keeps its state in them and XFABR gives them out (BUGS.md M131,
# M132). Owner decision 2026-12-10: the kernel folder lives in libxmsg. So every host needs the
# submodule external/libxmsg, also one that does not build the rest of libxmsg (nd100x, nd500x):
# git submodule update --init external/libxmsg inside ndmonlib. Without it the build stops here.
set(NDMONLIB_XMSG_TABLES_C "${CMAKE_CURRENT_SOURCE_DIR}/external/libxmsg/src/libxmsg/kernel/xmsg_tables.c")
if(NOT EXISTS "${NDMONLIB_XMSG_TABLES_C}")
    message(FATAL_ERROR "ndmonlib needs external/libxmsg (the XMSG kernel tables, "
        "src/libxmsg/kernel/xmsg_tables.c): run git submodule update --init external/libxmsg in "
        "${CMAKE_CURRENT_SOURCE_DIR}")
endif()
target_sources(mon PRIVATE "${NDMONLIB_XMSG_TABLES_C}")
target_include_directories(mon PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/external/libxmsg/src")

# The commit a dump names (mon_dump.c): the one the library is BUILT at. cmake/mon_commit_stamp.cmake writes
# generated/ndmonlib_commit.h on every build (a target that always runs); it used to be taken once at configure
# time, so a build folder configured once named an old commit in every dump. ctest commit_stamp checks it.
set(NDMONLIB_COMMIT_H "${CMAKE_CURRENT_BINARY_DIR}/generated/ndmonlib_commit.h")
add_custom_target(ndmonlib_commit_stamp
    COMMAND ${CMAKE_COMMAND} -DOUT=${NDMONLIB_COMMIT_H} -DSRC_DIR=${CMAKE_CURRENT_SOURCE_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/mon_commit_stamp.cmake
    BYPRODUCTS ${NDMONLIB_COMMIT_H}
    COMMENT "ndmonlib: commit name for dumps")
add_dependencies(mon ndmonlib_commit_stamp)
target_include_directories(mon PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")

# Include directories - use same approach as nd500x (add all for both target AND callers)
target_include_directories(mon PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include/ndmon
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

# cJSON reads the user file of the SINTRAN root (USERS.JSON, src/support/mon_config.c).
# It is the git submodule external/cJSON, at the same upstream and commit as nd100x's
# external/cJSON (DaveGamble/cJSON, fb16e5c). The target is named cjson_objects, as in
# nd100x and nd500x: when one of them add_subdirectory()s ndmonlib it has made that
# target already, and ndmonlib uses it, so the program holds one copy of cJSON.
if(NOT TARGET cjson_objects)
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/external/cJSON/cJSON.c")
        message(FATAL_ERROR
            "The submodule external/cJSON of ndmonlib is not there.\n"
            "  Fix: git submodule update --init --recursive")
    endif()
    add_library(cjson_objects OBJECT
        ${CMAKE_CURRENT_SOURCE_DIR}/external/cJSON/cJSON.c
    )
    target_include_directories(cjson_objects PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/external/cJSON
    )
endif()
target_link_libraries(mon PRIVATE cjson_objects)
# mon_wait_time and mon_wait_wake (mon_clock.c) wait on a pthread condition; Windows uses its own
# condition variables.
if(NOT WIN32 AND NOT CMAKE_SYSTEM_NAME STREQUAL "WASI")
    find_package(Threads REQUIRED)
    target_link_libraries(mon PUBLIC Threads::Threads)
endif()
if(WIN32)
    target_link_libraries(mon PUBLIC bcrypt) # BCryptGenRandom (mon_password.c)
endif()

# libxmsg: the XMSG wire layer (HDLC byte framing, LAPB, datagrams, Flags1, XROUT letters), the
# git submodule external/libxmsg (RetroCoreLabs/libxmsg, MIT). ndmonlib docs/plan-xmsg.md step 7:
# datagrams to and from a remote system go through it. Built only when the submodule is there, so
# a host that does not fetch it (nd100x initialises ndmonlib without --recursive) builds as before.
# Nothing in the mon library uses it yet; the wire tests do. So it is on by default only when
# ndmonlib is the top-level project: a host (nd100x, nd500x and its WebAssembly build, sintranx)
# does not build it until the mon library needs it.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/external/libxmsg/src/CMakeLists.txt")
    set(NDMONLIB_WITH_LIBXMSG_DEFAULT ON)
else()
    set(NDMONLIB_WITH_LIBXMSG_DEFAULT OFF)
endif()
option(NDMONLIB_WITH_LIBXMSG "Build the XMSG wire layer from external/libxmsg"
       ${NDMONLIB_WITH_LIBXMSG_DEFAULT})
if(NDMONLIB_WITH_LIBXMSG AND NOT TARGET xmsg::xmsg)
    set(XMSG_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(XMSG_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    # cosmos::server, the COSMOS file server that src/cosmos/mon_fa_service.c hosts (libxmsg
    # extras/docs/cosmos/file-server-design.md section 4.1).
    set(XMSG_WITH_COSMOS_SERVER ON CACHE BOOL "" FORCE)
    # cosmos::client, the COSMOS file client that src/cosmos/mon_fa_client.c drives for LIST-FILES
    # and COPY-FILE with a name on another system (BUGS.md M91).
    set(XMSG_WITH_COSMOS_CLIENT ON CACHE BOOL "" FORCE)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/external/libxmsg/src
                     ${CMAKE_CURRENT_BINARY_DIR}/external/libxmsg)
endif()
# TADADM, SINTRAN III's TAD administrator (src/tadadm/mon_tadadm.h): its messages and the TAD
# records it changes, as measured on lane 2; mon_tadadm_service.h runs it on the XMSG kernel.
add_library(mon_tadadm STATIC src/tadadm/mon_tadadm.c src/tadadm/mon_tadadm_service.c
    src/tadadm/mon_tad_driver.c)
target_include_directories(mon_tadadm PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src/tadadm)
target_link_libraries(mon_tadadm PUBLIC mon)

# The network side of the XMSG kernel (include/ndmon/mon_xmsg_net.h): links to other systems over
# libxmsg. A library of its own, so a host that does not build libxmsg links the mon library as
# before; without it a message to another system stops by name.
if(NDMONLIB_WITH_LIBXMSG)
    add_library(mon_xmsg_net STATIC src/net/mon_xmsg_net.c)
    target_link_libraries(mon_xmsg_net PUBLIC mon xmsg::xmsg hdlc::hdlc)
    target_compile_options(mon_xmsg_net PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

# The COSMOS file server *FA-SERVER (libxmsg cosmos::server) on the XMSG kernel, its storage on the
# file layer (src/cosmos/mon_fa_service.h; BUGS.md M90). Built when libxmsg is, with its server.
if(NDMONLIB_WITH_LIBXMSG AND TARGET cosmos::server)
    add_library(mon_fa_service STATIC src/cosmos/mon_fa_service.c)
    target_include_directories(mon_fa_service PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src/cosmos)
    target_link_libraries(mon_fa_service PUBLIC mon cosmos::server)
    target_compile_options(mon_fa_service PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

# The COSMOS file-access client side of LIST-FILES and COPY-FILE (src/cosmos/mon_fa_client.h;
# BUGS.md M91): libxmsg cosmos::client on the node of a link, the host gives the link.
if(NDMONLIB_WITH_LIBXMSG AND TARGET cosmos::client)
    add_library(mon_fa_client STATIC src/cosmos/mon_fa_client.c)
    target_include_directories(mon_fa_client PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src/cosmos)
    target_link_libraries(mon_fa_client PUBLIC mon cosmos::client)
    target_compile_options(mon_fa_client PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

# Compile options
target_compile_options(mon PRIVATE
    -Wall
    -Wextra
    -Wno-unused-parameter
)

# Count handlers for status message
list(LENGTH MON_HANDLER_SOURCES MON_HANDLER_COUNT)
message(STATUS "ndmonlib: Found ${MON_HANDLER_COUNT} MON handlers")
message(STATUS "ndmonlib: Building as standalone library")

# Tests are built only when ndmonlib is the top-level project. When a host
# project (nd500x, nd100x) add_subdirectory()s ndmonlib, the tests are skipped:
# they use POSIX calls (2-argument mkdir, pipe) that MinGW does not provide.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(NDMONLIB_BUILD_TESTS_DEFAULT ON)
else()
    set(NDMONLIB_BUILD_TESTS_DEFAULT OFF)
endif()
option(NDMONLIB_BUILD_TESTS "Build the ndmonlib test programs"
       ${NDMONLIB_BUILD_TESTS_DEFAULT})

# ndparity: the PC program that adds or strips SINTRAN's even parity in bit 7, checks a file,
# and copies files into and out of a SINTRAN user folder (tools/ndparity/ndparity.c). It is
# built from the same code (src/support/mon_parity.c) as the SHELL-PARITY command of the
# nd100x and nd500x shells. Built when ndmonlib is the top-level project, like the tests.
option(NDMONLIB_BUILD_TOOLS "Build the ndparity program" ${NDMONLIB_BUILD_TESTS_DEFAULT})
if(NDMONLIB_BUILD_TOOLS)
    add_executable(ndparity tools/ndparity/ndparity.c)
    target_link_libraries(ndparity PRIVATE mon)
    target_compile_options(ndparity PRIVATE -Wall -Wextra)
    install(TARGETS ndparity RUNTIME DESTINATION bin)
    # nddump: reads a dump of an ended program (docs/dump-files.md)
    add_executable(nddump tools/nddump/nddump.c)
    target_link_libraries(nddump PRIVATE mon)
    target_compile_options(nddump PRIVATE -Wall -Wextra)
    install(TARGETS nddump RUNTIME DESTINATION bin)
endif()

if(NDMONLIB_BUILD_TESTS)
    enable_testing()
    add_subdirectory(test)
endif()
