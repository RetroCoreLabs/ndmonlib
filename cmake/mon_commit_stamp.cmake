# mon_commit_stamp.cmake - write the header that names the commit a dump records (mon_dump.c, NDMONLIB_COMMIT).
#
# Run at BUILD time by the ndmonlib_commit_stamp target (CMakeLists.txt), on every build:
#   cmake -DOUT=<header> -DSRC_DIR=<ndmonlib root> -P mon_commit_stamp.cmake
#
# Why at build time: the name used to be taken with execute_process when the build folder was configured, so a
# folder configured once named an old commit in every dump (m32's dumps said a33bd92a while the library was
# d490316, core lane 2026-12-27). nd100x's cmake/git_stamp.cmake does the same for nd100x --version.
# The header is rewritten only when the name changes, so an unchanged tree does not recompile mon_dump.c.

execute_process(COMMAND git -C "${SRC_DIR}" describe --always --dirty
    OUTPUT_VARIABLE COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE RC ERROR_QUIET)
if(NOT RC EQUAL 0 OR COMMIT STREQUAL "")
    # Not a git checkout (a source copy): say so in the dump rather than name some commit.
    set(COMMIT "unknown")
endif()

set(TEXT "/* Written by cmake/mon_commit_stamp.cmake on every build - do not edit. */
#ifndef NDMONLIB_COMMIT_H
#define NDMONLIB_COMMIT_H
#define NDMONLIB_COMMIT \"${COMMIT}\"
#endif
")
set(OLD "")
if(EXISTS "${OUT}")
    file(READ "${OUT}" OLD)
endif()
if(NOT OLD STREQUAL TEXT)
    file(WRITE "${OUT}" "${TEXT}")
endif()
