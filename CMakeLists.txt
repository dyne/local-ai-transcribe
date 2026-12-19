cmake_minimum_required(VERSION 3.22)
project(local_ai_transcribe_native LANGUAGES C CXX)

include(cmake/BuildProfile.cmake)
include(cmake/MuslSDK.cmake)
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

include(cmake/FFmpeg.cmake)

if(TRANSCRIBE_OPENVINO_RUNTIME)
    include(cmake/NativeSDK.cmake)
    find_package(OpenVINO ${TRANSCRIBE_OPENVINO_VERSION} EXACT REQUIRED COMPONENTS Runtime Threading)
    find_package(OpenVINOGenAI ${TRANSCRIBE_GENAI_VERSION} EXACT REQUIRED)
    add_library(transcribe-openvino-runtime native/openvino_runtime.cpp)
    target_link_libraries(transcribe-openvino-runtime PUBLIC transcribe-runtime-policy
        openvino::genai openvino::runtime openvino::threading PRIVATE transcribe-hub nlohmann_json::nlohmann_json transcribe-build-profile)
    set_target_properties(transcribe-openvino-runtime PROPERTIES CXX_EXTENSIONS OFF)
endif()
if(TRANSCRIBE_LEGACY_RUNTIME)
    add_executable(native-runtime-probe native/runtime_probe.cpp)
    target_link_libraries(native-runtime-probe PRIVATE transcribe-openvino-runtime nlohmann_json::nlohmann_json)
    set_target_properties(native-runtime-probe PROPERTIES CXX_EXTENSIONS OFF)
elseif(TRANSCRIBE_PROFILE STREQUAL "production")
    include(cmake/Whisper.cmake)
else()
    message(STATUS "Building model-free media preview; inference dependencies are excluded.")
endif()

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

add_library(transcribe-native-job STATIC native/native_job.cpp native/whisper_runtime.cpp)
target_link_libraries(transcribe-native-job PUBLIC transcribe-cli PRIVATE transcribe-media)
if(TRANSCRIBE_OPENVINO_RUNTIME)
    target_link_libraries(transcribe-native-job PRIVATE transcribe-openvino-runtime)
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/openvino-paths.txt" CONTENT
        "$<TARGET_FILE_DIR:openvino::runtime>;$<TARGET_FILE_DIR:openvino::genai>;$<TARGET_FILE_DIR:TBB::tbb>")
endif()
if(TRANSCRIBE_PROFILE STREQUAL "production")
    target_sources(transcribe-native-job PRIVATE native/whisper_backend.cpp)
    target_link_libraries(transcribe-native-job PRIVATE whisper transcribe-production-setup)
    if(TRANSCRIBE_METAL)
        target_sources(transcribe-native-job PRIVATE native/metal_device.m)
        target_link_libraries(transcribe-native-job PRIVATE "-framework Metal" "-framework Foundation")
    endif()
    if(TRANSCRIBE_VULKAN AND WIN32)
        # A missing GPU driver must not prevent startup or CPU transcription.
        target_link_options(transcribe-native-job INTERFACE "/DELAYLOAD:vulkan-1.dll")
        target_link_libraries(transcribe-native-job PRIVATE delayimp)
    endif()
endif()
set_target_properties(transcribe-native-job PROPERTIES CXX_EXTENSIONS OFF)
add_executable(local-ai-transcribe native/main.cpp)
target_link_libraries(local-ai-transcribe PRIVATE transcribe-native-job)
option(TRANSCRIBE_BUILD_GUI "Open the SDL3 desktop workspace when launched without arguments" ON)
if(TRANSCRIBE_BUILD_GUI)
    include(cmake/Desktop.cmake)
endif()
include(cmake/Packaging.cmake)
if(MSVC)
    target_compile_options(local-ai-transcribe PRIVATE /W4 /permissive- /utf-8)
    target_compile_options(transcribe-native-job PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(local-ai-transcribe PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(transcribe-native-job PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(BUILD_TESTING)
    add_executable(whisper-adapter-test tests/native/whisper_adapter_test.cpp)
    target_link_libraries(whisper-adapter-test PRIVATE transcribe-native-job transcribe-production-setup)
    if(MSVC)
        target_compile_options(whisper-adapter-test PRIVATE /utf-8)
    endif()
    foreach(case boundaries timestamps validation media batch)
        add_test(NAME whisper_adapter_${case} COMMAND "${CMAKE_COMMAND}"
            "-DTEST=$<TARGET_FILE:whisper-adapter-test>" "-DCASE=${case}"
            "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/whisper-adapter-tests/${case}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/native/RunModelCase.cmake")
    endforeach()
    add_executable(whisper-cancel-test tests/native/whisper_cancel_test.cpp)
    target_link_libraries(whisper-cancel-test PRIVATE transcribe-native-job transcribe-production-setup)
    if(MSVC)
        target_compile_options(whisper-cancel-test PRIVATE /utf-8)
    endif()
    foreach(case preparation decode inference output written failures compatibility transactions silence window_batch)
        add_test(NAME whisper_cancel_${case} COMMAND "${CMAKE_COMMAND}"
            "-DTEST=$<TARGET_FILE:whisper-cancel-test>" "-DCASE=${case}"
            "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/whisper-cancel-tests/${case}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/native/RunModelCase.cmake")
    endforeach()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND TRANSCRIBE_PROFILE STREQUAL "local-preview")
        add_executable(preview-guard-test tests/native/preview_guard_test.cpp)
        target_link_libraries(preview-guard-test PRIVATE transcribe-native-job)
        set_target_properties(preview-guard-test PROPERTIES CXX_EXTENSIONS OFF)
        add_test(NAME preview_cached_models_inert COMMAND deny-network-run
            "$<TARGET_FILE:preview-guard-test>" "$<TARGET_FILE:local-ai-transcribe>"
            "$<TARGET_FILE:deny-network-run>" "${CMAKE_CURRENT_BINARY_DIR}/preview-guard")
        set_tests_properties(preview_cached_models_inert PROPERTIES TIMEOUT 60)
    endif()
    include(tests/native/MediaDecode.cmake)
    add_test(NAME ffmpeg_pinned_sdk_layout COMMAND "${CMAKE_COMMAND}"
        "-DMODULE=${CMAKE_CURRENT_SOURCE_DIR}/cmake/FFmpeg.cmake"
        "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/ffmpeg-sdk-contract"
        "-DGENERATOR=${CMAKE_GENERATOR}" "-DMAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
        "-DPLATFORM=${CMAKE_GENERATOR_PLATFORM}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/native/FFmpegDiscovery.cmake")
    add_test(NAME native_sdk_rejects_invalid_inputs COMMAND "${CMAKE_COMMAND}"
        "-DACQUIRE=${CMAKE_CURRENT_SOURCE_DIR}/cmake/AcquireNativeSDK.cmake"
        "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/sdk-contract"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/native/SDKContract.cmake")
    get_property(probe_tests DIRECTORY PROPERTY TESTS)
    if(WIN32)
        # Windows SDK and FFmpeg DLLs live outside the build tree.
        set(test_runtime "PATH=path_list_prepend:$<TARGET_FILE_DIR:FFmpeg::avformat>")
        if(TRANSCRIBE_OPENVINO_RUNTIME)
            list(PREPEND test_runtime "PATH=path_list_prepend:$<TARGET_FILE_DIR:openvino::runtime>"
                "PATH=path_list_prepend:$<TARGET_FILE_DIR:openvino::genai>"
                "PATH=path_list_prepend:$<TARGET_FILE_DIR:TBB::tbb>")
        endif()
        set_tests_properties(${probe_tests} PROPERTIES ENVIRONMENT_MODIFICATION
            "${test_runtime}")
    elseif(APPLE)
        set_tests_properties(${probe_tests} PROPERTIES ENVIRONMENT_MODIFICATION
            "DYLD_LIBRARY_PATH=path_list_prepend:$<TARGET_FILE_DIR:FFmpeg::avformat>")
    endif()
endif()
