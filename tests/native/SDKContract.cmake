cmake_minimum_required(VERSION 3.22)
file(MAKE_DIRECTORY "${WORK}")
execute_process(COMMAND "${CMAKE_COMMAND}" -DNATIVE_SDK_PLATFORM=invalid
    "-DNATIVE_SDK_DESTINATION=${WORK}/invalid-platform" -P "${ACQUIRE}"
    RESULT_VARIABLE status OUTPUT_FILE "${WORK}/platform.stdout" ERROR_FILE "${WORK}/platform.stderr")
file(READ "${WORK}/platform.stderr" error)
if(status EQUAL 0 OR NOT error MATCHES "Set NATIVE_SDK_PLATFORM")
    message(FATAL_ERROR "SDK acquisition accepted an unsupported platform")
endif()
file(WRITE "${WORK}/invalid-archive" "invalid")
execute_process(COMMAND "${CMAKE_COMMAND}" -DNATIVE_SDK_PLATFORM=linux_x64
    "-DNATIVE_SDK_DESTINATION=${WORK}/mismatched-hash" "-DNATIVE_SDK_ARCHIVE=${WORK}/invalid-archive"
    -P "${ACQUIRE}" RESULT_VARIABLE status
    OUTPUT_FILE "${WORK}/hash.stdout" ERROR_FILE "${WORK}/hash.stderr")
file(READ "${WORK}/hash.stderr" error)
if(status EQUAL 0 OR NOT error MATCHES "Archive hash mismatch")
    message(FATAL_ERROR "SDK acquisition did not reject a mismatched archive before extraction")
endif()
message(STATUS "Invalid platform and archive digest rejected; no network used")
