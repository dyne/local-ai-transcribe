cmake_minimum_required(VERSION 3.22)
find_program(readelf readelf REQUIRED)
execute_process(COMMAND "${readelf}" -h -l -d -V "${BINARY}"
    OUTPUT_VARIABLE facts ERROR_VARIABLE error RESULT_VARIABLE status)
if(DEFINED EVIDENCE)
    file(SHA256 "${BINARY}" digest)
    file(WRITE "${EVIDENCE}" "binarySHA256=${digest}\n${facts}\n${error}")
endif()
if(NOT status EQUAL 0 OR NOT facts MATCHES "Advanced Micro Devices X86-64"
    OR facts MATCHES "INTERP|NEEDED|GLIBC_")
    message(FATAL_ERROR "Expected a static x86-64 ELF without a loader or host ABI: ${BINARY}; ${error}")
endif()
