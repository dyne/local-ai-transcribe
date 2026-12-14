cmake_minimum_required(VERSION 3.22)
file(MAKE_DIRECTORY "${WORK}")
file(WRITE "${WORK}/malformed.f32" "bad")
execute_process(COMMAND "${PROBE}" --model "${MODEL}" --audio "${WORK}/malformed.f32"
    --cache "${WORK}/malformed-cache" RESULT_VARIABLE status
    OUTPUT_FILE "${WORK}/malformed.stdout" ERROR_FILE "${WORK}/malformed.stderr")
file(READ "${WORK}/malformed.stderr" error)
if(NOT status EQUAL 1 OR NOT error MATCHES "Audio must contain" OR error MATCHES "attempt=")
    message(FATAL_ERROR "Malformed float32 input must fail before model/cache preparation")
endif()
execute_process(COMMAND "${PROBE}" --model "${MODEL}" --audio "${AUDIO}"
    --cache "${WORK}/invalid-device-cache" --device NO_SUCH_DEVICE RESULT_VARIABLE status
    OUTPUT_FILE "${WORK}/device.stdout" ERROR_FILE "${WORK}/device.stderr")
file(READ "${WORK}/device.stderr" error)
if(NOT status EQUAL 1 OR NOT error MATCHES "attempt=static device=NO_SUCH_DEVICE" OR
   error MATCHES "attempt=fallback")
    message(FATAL_ERROR "An unsupported non-CPU device must fail without same-device CPU fallback")
endif()
execute_process(COMMAND "${PROBE}" --model "${MODEL}" --audio "${AUDIO}"
    --cache "${WORK}/invalid-profile-cache" --diagnostic-profile typo RESULT_VARIABLE status
    OUTPUT_FILE "${WORK}/profile.stdout" ERROR_FILE "${WORK}/profile.stderr")
file(READ "${WORK}/profile.stderr" error)
if(NOT status EQUAL 1 OR NOT error MATCHES "Unknown diagnostic profile" OR error MATCHES "attempt=" OR
   EXISTS "${WORK}/invalid-profile-cache")
    message(FATAL_ERROR "Unknown diagnostic profile must fail before pipeline/cache preparation")
endif()
message(STATUS "Malformed input rejected; non-CPU failure did not retry")
