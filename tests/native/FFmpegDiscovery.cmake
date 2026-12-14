cmake_minimum_required(VERSION 3.22)
file(REMOVE_RECURSE "${WORK}")
foreach(prefix pinned sibling)
    file(MAKE_DIRECTORY "${WORK}/${prefix}/include/libavformat" "${WORK}/${prefix}/bin")
    file(WRITE "${WORK}/${prefix}/include/libavformat/avformat.h" "/* discovery fixture */\n")
    foreach(component avformat avcodec avutil)
        file(WRITE "${WORK}/${prefix}/bin/${component}.lib" "discovery fixture")
        file(WRITE "${WORK}/${prefix}/bin/${component}-test.dll" "discovery fixture")
    endforeach()
endforeach()
file(MAKE_DIRECTORY "${WORK}/project")
set(generator_options)
if(GENERATOR)
    list(APPEND generator_options -G "${GENERATOR}")
endif()
if(MAKE_PROGRAM)
    list(APPEND generator_options "-DCMAKE_MAKE_PROGRAM=${MAKE_PROGRAM}")
endif()
if(PLATFORM)
    list(APPEND generator_options -A "${PLATFORM}")
endif()
file(WRITE "${WORK}/project/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.22)
project(FFmpegDiscovery LANGUAGES NONE)
# Exercise Windows filename/layout semantics on either test host. This tests
# discovery and imported-target contracts, not the dummy files' binary ABI.
set(WIN32 TRUE)
set(CMAKE_FIND_LIBRARY_PREFIXES "")
set(CMAKE_FIND_LIBRARY_SUFFIXES ".lib")
include("${MODULE}")
foreach(component avformat avcodec avutil)
    get_target_property(implib FFmpeg::${component} IMPORTED_IMPLIB)
    get_target_property(dll FFmpeg::${component} IMPORTED_LOCATION)
    if(NOT implib STREQUAL "${TRANSCRIBE_FFMPEG_ROOT}/bin/${component}.lib" OR
       NOT dll STREQUAL "${TRANSCRIBE_FFMPEG_ROOT}/bin/${component}-test.dll")
        message(FATAL_ERROR "Wrong FFmpeg import/runtime pair: ${implib}; ${dll}")
    endif()
endforeach()
]=])
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${WORK}/project" -B "${WORK}/valid"
    ${generator_options}
    "-DMODULE=${MODULE}" "-DTRANSCRIBE_FFMPEG_ROOT=${WORK}/pinned" "-DCMAKE_PREFIX_PATH=${WORK}/sibling"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "Pinned bin import/DLL discovery failed: ${output}${error}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${WORK}/project" -B "${WORK}/foreign"
    ${generator_options}
    "-DMODULE=${MODULE}" "-DTRANSCRIBE_FFMPEG_ROOT=${WORK}/pinned"
    "-DTRANSCRIBE_avformat_LIBRARY=${WORK}/sibling/bin/avformat.lib"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(status EQUAL 0 OR NOT error MATCHES "outside requested FFmpeg prefix")
    message(FATAL_ERROR "Foreign cached import library accepted: ${output}${error}")
endif()
file(REMOVE "${WORK}/pinned/bin/avcodec-test.dll")
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${WORK}/project" -B "${WORK}/missing-runtime"
    ${generator_options}
    "-DMODULE=${MODULE}" "-DTRANSCRIBE_FFMPEG_ROOT=${WORK}/pinned" "-DCMAKE_PREFIX_PATH=${WORK}/sibling"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(status EQUAL 0 OR NOT error MATCHES "Expected one avcodec runtime DLL")
    message(FATAL_ERROR "Missing pinned DLL fell back to sibling SDK: ${output}${error}")
endif()
message(STATUS "PASS pinned Windows bin import/DLL pairing; foreign-cache rejection; no sibling DLL fallback")
