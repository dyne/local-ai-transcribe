cmake_minimum_required(VERSION 3.22)
if(NOT IS_ABSOLUTE "${WORK}" OR EXISTS "${WORK}")
    message(FATAL_ERROR "Pass a fresh absolute fixture WORK")
endif()
find_program(host_cc cc REQUIRED)
file(MAKE_DIRECTORY "${WORK}")
# These tiny host fixtures test ELF rejection only; no application or SDK code
# is compiled or executed here, and no production build is performed locally.
file(WRITE "${WORK}/static.c" "void _start(void) { for (;;) {} }\n")
file(WRITE "${WORK}/dynamic.c" "int main(void) { return 0; }\n")
foreach(kind static dynamic)
    set(options)
    if(kind STREQUAL "static")
        set(options -nostdlib -static -Wl,-e,_start)
    endif()
    execute_process(COMMAND "${host_cc}" ${options} "${WORK}/${kind}.c" -o "${WORK}/${kind}"
        RESULT_VARIABLE status)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "Cannot create ${kind} ELF fixture")
    endif()
endforeach()
file(WRITE "${WORK}/invalid" "not an ELF\n")
foreach(kind static dynamic invalid)
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DBINARY=${WORK}/${kind}"
        "-DEVIDENCE=${WORK}/${kind}.elf.txt" -P "${CMAKE_CURRENT_LIST_DIR}/StaticElf.cmake"
        RESULT_VARIABLE status OUTPUT_FILE "${WORK}/${kind}.stdout" ERROR_FILE "${WORK}/${kind}.stderr")
    if((kind STREQUAL "static" AND NOT status EQUAL 0) OR
       (NOT kind STREQUAL "static" AND status EQUAL 0))
        message(FATAL_ERROR "ELF gate accepted/rejected the wrong ${kind} fixture")
    endif()
endforeach()
file(WRITE "${WORK}/result.txt" "3 executed;0 failed;0 skipped;static accepted,dynamic and invalid rejected;fixtures never executed\n")
