cmake_minimum_required(VERSION 3.22)
project(local_ai_transcribe_native LANGUAGES C CXX)

include(CTest)
include(cmake/Srt2txt.cmake)
include(cmake/Models.cmake)
include(cmake/DeviceConfig.cmake)
include(cmake/SpectralSpeechGate.cmake)
include(cmake/Transcript.cmake)
include(cmake/CLI.cmake)
option(TRANSCRIBE_PREPROCESS_ONLY "Build the native preprocessing dependency consumer only" OFF)
if(TRANSCRIBE_PREPROCESS_ONLY)
    return()
endif()

include(cmake/NativeSDK.cmake)
find_package(OpenVINO ${TRANSCRIBE_OPENVINO_VERSION} EXACT REQUIRED COMPONENTS Runtime Threading)
find_package(OpenVINOGenAI ${TRANSCRIBE_GENAI_VERSION} EXACT REQUIRED)
include(cmake/FFmpeg.cmake)

add_library(transcribe-openvino-runtime native/openvino_runtime.cpp)
target_link_libraries(transcribe-openvino-runtime PUBLIC transcribe-runtime-policy
    openvino::genai openvino::runtime openvino::threading)
set_target_properties(transcribe-openvino-runtime PROPERTIES CXX_EXTENSIONS OFF)
add_executable(native-runtime-probe native/runtime_probe.cpp)
target_link_libraries(native-runtime-probe PRIVATE transcribe-openvino-runtime nlohmann_json::nlohmann_json)
set_target_properties(native-runtime-probe PROPERTIES CXX_EXTENSIONS OFF)

add_library(transcribe-media native/media_decode.cpp)
target_compile_features(transcribe-media PUBLIC cxx_std_20)
set_target_properties(transcribe-media PROPERTIES CXX_EXTENSIONS OFF)
target_include_directories(transcribe-media PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/native")
target_link_libraries(transcribe-media PRIVATE FFmpeg::avformat FFmpeg::avcodec FFmpeg::avutil)
if(MSVC)
    target_compile_options(transcribe-media PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(transcribe-media PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_executable(local-ai-transcribe native/main.cpp)
target_link_libraries(local-ai-transcribe PRIVATE transcribe-cli transcribe-openvino-runtime transcribe-media)
include(cmake/Packaging.cmake)
if(MSVC)
    target_compile_options(local-ai-transcribe PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(local-ai-transcribe PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_executable(native-whisper-probe native/whisper_probe.cpp)
target_compile_features(native-whisper-probe PRIVATE cxx_std_20)
set_target_properties(native-whisper-probe PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(native-whisper-probe PRIVATE transcribe-openvino-runtime)
if(MSVC)
    target_compile_options(native-whisper-probe PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(native-whisper-probe PRIVATE -Wall -Wextra -Wpedantic)
endif()
install(TARGETS native-whisper-probe RUNTIME DESTINATION bin)

set(TRANSCRIBE_REFERENCE_MODEL "" CACHE PATH "Local frozen Whisper export for CPU parity tests")
if(BUILD_TESTING)
    include(tests/native/MediaDecode.cmake)
    include(tests/native/PreprocessMedia.cmake)
    include(tests/native/RealCLI.cmake)
    add_test(NAME ffmpeg_pinned_sdk_layout COMMAND "${CMAKE_COMMAND}"
        "-DMODULE=${CMAKE_CURRENT_SOURCE_DIR}/cmake/FFmpeg.cmake"
        "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/ffmpeg-sdk-contract"
        "-DGENERATOR=${CMAKE_GENERATOR}" "-DMAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
        "-DPLATFORM=${CMAKE_GENERATOR_PLATFORM}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/native/FFmpegDiscovery.cmake")
    add_test(NAME whisper_probe_help COMMAND native-whisper-probe --help)
    add_test(NAME whisper_probe_rejects_missing_arguments COMMAND native-whisper-probe)
    set_tests_properties(whisper_probe_rejects_missing_arguments PROPERTIES WILL_FAIL TRUE)
    add_test(NAME native_sdk_rejects_invalid_inputs COMMAND "${CMAKE_COMMAND}"
        "-DACQUIRE=${CMAKE_CURRENT_SOURCE_DIR}/cmake/AcquireNativeSDK.cmake"
        "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/sdk-contract"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/native/SDKContract.cmake")
    if(TRANSCRIBE_REFERENCE_MODEL)
        set(expected "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/native-whisper/expected.json")
        file(READ "${expected}" reference)
        string(JSON count LENGTH "${reference}")
        math(EXPR last "${count} - 1")
        foreach(index RANGE ${last})
            string(JSON name GET "${reference}" ${index} id)
            string(JSON audio GET "${reference}" ${index} audio)
            add_test(NAME whisper_cpu_${name} COMMAND "${CMAKE_COMMAND}"
                "-DPROBE=$<TARGET_FILE:native-whisper-probe>"
                "-DMODEL=${TRANSCRIBE_REFERENCE_MODEL}"
                "-DAUDIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/reference/oracle/${audio}"
                "-DCACHE=${CMAKE_CURRENT_BINARY_DIR}/test-cache/${name}"
                "-DEXPECTED=${expected}" "-DINDEX=${index}"
                "-DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/test-results/${name}.json"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/native/RunWhisperProbe.cmake")
            set_tests_properties(whisper_cpu_${name} PROPERTIES TIMEOUT 120)
        endforeach()
        add_test(NAME whisper_cpu_automatic_language COMMAND "${CMAKE_COMMAND}"
            "-DPROBE=$<TARGET_FILE:native-whisper-probe>" "-DMODEL=${TRANSCRIBE_REFERENCE_MODEL}"
            "-DAUDIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/reference/oracle/speech-0-resampled.f32"
            "-DCACHE=${CMAKE_CURRENT_BINARY_DIR}/test-cache/automatic-language"
            "-DEXPECTED=${expected}" -DINDEX=0 -DAUTOMATIC_LANGUAGE=ON
            "-DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/test-results/automatic-language.json"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/native/RunWhisperProbe.cmake")
        set_tests_properties(whisper_cpu_automatic_language PROPERTIES TIMEOUT 120)
        add_test(NAME whisper_probe_failure_contract COMMAND "${CMAKE_COMMAND}"
            "-DPROBE=$<TARGET_FILE:native-whisper-probe>" "-DMODEL=${TRANSCRIBE_REFERENCE_MODEL}"
            "-DAUDIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/reference/oracle/speech-0-resampled.f32"
            "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/test-results/failures"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/native/ProbeFailureContract.cmake")
    else()
        message(STATUS "CPU inference tests disabled: set TRANSCRIBE_REFERENCE_MODEL to the frozen export")
    endif()
    # Archive shared libraries/plugins expect the SDK runtime and TBB on the loader path.
    if(WIN32)
        set(loader_path PATH)
    else()
        set(loader_path LD_LIBRARY_PATH)
    endif()
    get_property(probe_tests DIRECTORY PROPERTY TESTS)
    set_tests_properties(${probe_tests} PROPERTIES ENVIRONMENT_MODIFICATION
        "${loader_path}=path_list_prepend:$<TARGET_FILE_DIR:openvino::runtime>;${loader_path}=path_list_prepend:$<TARGET_FILE_DIR:TBB::tbb>;${loader_path}=path_list_prepend:$<TARGET_FILE_DIR:FFmpeg::avformat>")
endif()
