# The ndparity program on real files: ADD, CHECK, STRIP in place, then COPY-IN to a SINTRAN
# user folder and COPY-OUT back, each result compared byte for byte.
# Called by ctest: cmake -DNDPARITY=<program> -DWORK=<folder> -P ndparity_cli.cmake
file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}/root/TEST")

# "CAB" + CR LF: C 0x43, A 0x41, B 0x42, CR 0x0D, LF 0x0A -> with parity C3 41 42 8D 0A
file(WRITE "${WORK}/plain.txt" "CAB\r\n")
file(WRITE "${WORK}/a.txt" "CAB\r\n")

function(run)
    execute_process(COMMAND ${NDPARITY} ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE out)
    message(STATUS "ndparity ${ARGN}: ${rc}: ${out}")
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "ndparity ${ARGN} gave ${rc}")
    endif()
    set(LAST_OUT "${out}" PARENT_SCOPE)
endfunction()

function(expect_hex file want)
    file(READ "${file}" hex HEX)
    if(NOT hex STREQUAL want)
        message(FATAL_ERROR "${file}: ${hex}, want ${want}")
    endif()
endfunction()

run(add "${WORK}/a.txt")
expect_hex("${WORK}/a.txt" "c341428d0a")
run(check "${WORK}/a.txt")
if(NOT LAST_OUT MATCHES "even parity in every byte")
    message(FATAL_ERROR "check did not say even parity")
endif()
run(add "${WORK}/a.txt")
expect_hex("${WORK}/a.txt" "c341428d0a")
run(strip "${WORK}/a.txt")
expect_hex("${WORK}/a.txt" "4341420d0a")

run(--root "${WORK}/root" copy-in "${WORK}/plain.txt" "(TEST)CAB:SYMB")
expect_hex("${WORK}/root/TEST/CAB.SYMB" "c341428d0a")
run(--root "${WORK}/root" --user TEST copy-out "CAB:SYMB" "${WORK}/back.txt")
expect_hex("${WORK}/back.txt" "4341420d0a")

file(REMOVE_RECURSE "${WORK}")
