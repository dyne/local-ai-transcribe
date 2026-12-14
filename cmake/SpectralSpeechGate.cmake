# Build both libraries with the consumer's toolchain and C runtime. Published
# SSG Linux binaries use musl and cannot be substituted into the glibc app.
include(FetchContent)
set(TRANSCRIBE_SSG_REVISION "3980b27756b6eb705663a5919e55f76ac13598f7")
set(TRANSCRIBE_SSG_SHA256 "76cc590f8b784ecedeca64bec287f53a65614a1ccced17b6985f29d3f703e631")
set(TRANSCRIBE_FFTW_VERSION "3.3.10")
set(TRANSCRIBE_FFTW_SHA256 "56c932549852cddcfafdab3820b0200c7742675be92179e59e6215b340e26467")

function(transcribe_add_spectral_gate)
    # Keep upstream generic option names local to this dependency subtree.
    # CMP0077 lets the old FFTW CMake project honor these normal variables.
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
    set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
    if(POLICY CMP0135)
        cmake_policy(SET CMP0135 NEW)
    endif()
    set(BUILD_SHARED_LIBS OFF)
    set(BUILD_TESTS OFF)
    set(ENABLE_FLOAT OFF)
    set(ENABLE_LONG_DOUBLE OFF)
    set(ENABLE_QUAD_PRECISION OFF)
    set(ENABLE_THREADS OFF)
    set(ENABLE_OPENMP OFF)
    set(DISABLE_FORTRAN ON)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    FetchContent_Declare(transcribe_fftw
        URL "https://www.fftw.org/fftw-${TRANSCRIBE_FFTW_VERSION}.tar.gz"
        URL_HASH "SHA256=${TRANSCRIBE_FFTW_SHA256}")
    FetchContent_MakeAvailable(transcribe_fftw)
    target_include_directories(fftw3 INTERFACE
        "$<BUILD_INTERFACE:${transcribe_fftw_SOURCE_DIR}/api>")
    add_library(FFTW3::fftw3 ALIAS fftw3)
    # SSG selects this target after its optional find_package. Do not select a
    # system FFTW of a different revision or precision in the same build.
    set(CMAKE_DISABLE_FIND_PACKAGE_FFTW3 TRUE)
    FetchContent_Declare(transcribe_ssg
        URL "https://codeload.github.com/LuganoPlanB/spectral-speech-gate/tar.gz/${TRANSCRIBE_SSG_REVISION}"
        URL_HASH "SHA256=${TRANSCRIBE_SSG_SHA256}")
    FetchContent_MakeAvailable(transcribe_ssg)
    if(BUILD_TESTING)
        file(STRINGS "${transcribe_ssg_SOURCE_DIR}/tests/fixtures/manifest.txt" cases)
        list(LENGTH cases count)
        if(NOT count EQUAL 16)
            message(FATAL_ERROR "The pinned SSG corpus must contain exactly 16 cases")
        endif()
    endif()
    install(FILES "${transcribe_fftw_SOURCE_DIR}/COPYING"
        DESTINATION share/doc/local-ai-transcribe RENAME LICENSE.fftw)
endfunction()
transcribe_add_spectral_gate()

# The adapter depends only on decoded window values, so no-model tests can run
# without FFmpeg or OpenVINO. L5 supplies MediaReader::next as its source.
add_library(transcribe-preprocess native/preprocess.cpp)
target_include_directories(transcribe-preprocess PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/native")
target_link_libraries(transcribe-preprocess PUBLIC spectral_speech_gate::spectral_speech_gate)
set_target_properties(transcribe-preprocess PROPERTIES CXX_EXTENSIONS OFF)
if(MSVC)
    target_compile_options(transcribe-preprocess PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(transcribe-preprocess PRIVATE -Wall -Wextra -Wpedantic)
endif()
add_executable(native-ssg-consumer native/ssg_consumer.cpp)
target_link_libraries(native-ssg-consumer PRIVATE transcribe-preprocess)
install(TARGETS native-ssg-consumer RUNTIME DESTINATION bin)
if(BUILD_TESTING)
    add_test(NAME ssg_public_consumer COMMAND native-ssg-consumer)
    include(tests/native/Preprocess.cmake)
endif()

file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/preprocessing-versions.txt"
    "SSG v0.1.0 ${TRANSCRIBE_SSG_REVISION}\nSSG archive SHA256 ${TRANSCRIBE_SSG_SHA256}\nFFTW ${TRANSCRIBE_FFTW_VERSION} double precision\nFFTW archive SHA256 ${TRANSCRIBE_FFTW_SHA256}\n")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/preprocessing-versions.txt"
    DESTINATION share/doc/local-ai-transcribe)
