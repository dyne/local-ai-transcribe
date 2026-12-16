cmake_minimum_required(VERSION 3.22)
if(NOT IS_ABSOLUTE "${WORK}" OR EXISTS "${WORK}")
    message(FATAL_ERROR "Pass a fresh absolute fixture WORK")
endif()
if(NOT DEFINED MODULE)
    set(MODULE "${CMAKE_CURRENT_LIST_DIR}/../../cmake/FFmpeg.cmake")
endif()
file(MAKE_DIRECTORY "${WORK}/source" "${WORK}/sdk/include/libavutil"
    "${WORK}/pinned/include/libavutil" "${WORK}/pinned/include/libavformat" "${WORK}/pinned/lib")
file(WRITE "${WORK}/sdk/include/libavutil/frame.h" "#define FIXTURE_AVUTIL_ABI 9\n")
file(WRITE "${WORK}/pinned/include/libavutil/frame.h" "#define FIXTURE_AVUTIL_ABI 7\n")
file(WRITE "${WORK}/pinned/include/libavformat/avformat.h" "/* synthetic pinned layout */\n")
foreach(component avformat avcodec avutil swresample)
    # Object-only consumers never link these placeholders.
    file(WRITE "${WORK}/pinned/lib/lib${component}.a" "not linked\n")
endforeach()
file(WRITE "${WORK}/source/direct.c"
    "#include <libavutil/frame.h>\n_Static_assert(FIXTURE_AVUTIL_ABI == 7, \"wrong FFmpeg header ABI\");\n")
file(WRITE "${WORK}/source/transitive.cpp"
    "#include <libavutil/frame.h>\nstatic_assert(FIXTURE_AVUTIL_ABI == 7, \"wrong FFmpeg header ABI\");\n")
file(WRITE "${WORK}/source/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.22)
project(header_precedence_fixture C CXX)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
include_directories(SYSTEM "${SDK}/include")
# Also create a consumer before importing the dependency. Its requirements
# must remain correct without a directory default set after target creation.
add_library(transitive OBJECT transitive.cpp)
set(TRANSCRIBE_MUSL_SDK "${SDK}")
set(TRANSCRIBE_FFMPEG_STATIC ON)
set(TRANSCRIBE_FFMPEG_ROOT "${PINNED}")
include("${MODULE}")
add_library(sdk-first INTERFACE IMPORTED)
set_target_properties(sdk-first PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${SDK}/include")
add_library(direct OBJECT direct.c)
target_link_libraries(direct PRIVATE sdk-first FFmpeg::avutil)
target_link_libraries(transitive PRIVATE sdk-first FFmpeg::avformat)
]=])
find_program(cache ccache)
set(cache_options)
if(cache)
    list(APPEND cache_options "-DCMAKE_C_COMPILER_LAUNCHER=${cache}" "-DCMAKE_CXX_COMPILER_LAUNCHER=${cache}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${WORK}/source" -B "${WORK}/build" -G Ninja
    "-DSDK=${WORK}/sdk" "-DPINNED=${WORK}/pinned" "-DMODULE=${MODULE}" ${cache_options}
    RESULT_VARIABLE status OUTPUT_FILE "${WORK}/configure.log" ERROR_FILE "${WORK}/configure.stderr")
if(status EQUAL 0)
    execute_process(COMMAND "${CMAKE_COMMAND}" --build "${WORK}/build" --parallel 2 --verbose
        RESULT_VARIABLE status OUTPUT_FILE "${WORK}/build.log" ERROR_FILE "${WORK}/build.stderr")
endif()
if(NOT status EQUAL 0)
    message(FATAL_ERROR "Synthetic FFmpeg header precedence failed: ${status}; inspect ${WORK}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" "-DBUILD=${WORK}/build" "-DFFMPEG_ROOT=${WORK}/pinned"
    "-DEVIDENCE=${WORK}/header-audit.txt" -P "${CMAKE_CURRENT_LIST_DIR}/AuditFFmpegHeaders.cmake"
    RESULT_VARIABLE status OUTPUT_FILE "${WORK}/audit.stdout" ERROR_FILE "${WORK}/audit.stderr")
if(NOT status EQUAL 0)
    message(FATAL_ERROR "Synthetic generated-command audit failed: ${status}; inspect ${WORK}")
endif()
file(WRITE "${WORK}/result.txt" "2 synthetic C/C++ header consumers compiled;0 failed;0 skipped;direct and transitive imports select pinned ABI despite SDK SYSTEM headers first. No application or production library compiled.\n")
