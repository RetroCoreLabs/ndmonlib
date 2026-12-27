# check_commit_stamp.cmake - ctest "commit_stamp": the commit a dump names (mon_dump.c's NDMONLIB_COMMIT) must be the
# commit the library was BUILT at, not the one its build folder was first configured at.
# Run: cmake -DHEADER=<generated ndmonlib_commit.h> -DSRC_DIR=<ndmonlib root> -P check_commit_stamp.cmake
# Why: a build folder configured once kept naming an old commit in every dump (m32's dumps said a33bd92a while the
# library was d490316, core lane 2026-12-27). The build writes the header on every build, so after a build it must
# hold what git describe gives now.
if(NOT EXISTS "${HEADER}")
    message(FATAL_ERROR "commit_stamp: ${HEADER} is not there: the build did not write the commit header")
endif()
execute_process(COMMAND git -C "${SRC_DIR}" describe --always --dirty
    OUTPUT_VARIABLE WANT OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE RC ERROR_QUIET)
if(NOT RC EQUAL 0)
    message(FATAL_ERROR "commit_stamp: git describe failed in ${SRC_DIR}")
endif()
file(READ "${HEADER}" TEXT)
if(NOT TEXT MATCHES "#define NDMONLIB_COMMIT \"${WANT}\"")
    message(FATAL_ERROR "commit_stamp: ${HEADER} does not name ${WANT}:\n${TEXT}")
endif()
