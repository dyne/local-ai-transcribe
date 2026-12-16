include(FetchContent)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
# Source identity is separate from all model/fixture identities. No weights.
set(TRANSCRIBE_WHISPER_REVISION 96ec4d9823e9d0211944172da35f9f29134af990)
set(TRANSCRIBE_WHISPER_SHA256 4d46e659151f31535b3947e322a58b0c604d3cbe93dfb284294e989a19d25ad7)
function(transcribe_add_whisper)
    # Keep upstream directory variables/options out of application scope.
    set(BUILD_SHARED_LIBS OFF)
    set(WHISPER_BUILD_TESTS OFF)
    set(WHISPER_BUILD_EXAMPLES OFF)
    set(WHISPER_BUILD_SERVER OFF)
    set(WHISPER_CURL OFF)
    set(WHISPER_COREML OFF)
    set(WHISPER_OPENVINO OFF)
    set(WHISPER_VITISAI OFF)
    set(WHISPER_USE_SYSTEM_GGML OFF)
    set(WHISPER_USE_SYSTEM_LLAMA OFF)
    set(GGML_NATIVE OFF)
    set(GGML_CPU ON)
    set(GGML_BACKEND_DL OFF)
    set(GGML_CPU_ALL_VARIANTS OFF)
    set(GGML_OPENMP OFF)
    set(GGML_OPENMP_FETCH OFF)
    foreach(backend ACCELERATE BLAS CANN CUDA ET HIP METAL MUSA RPC VIRTGPU
            SYCL VULKAN WEBGPU ZDNN OPENCL HEXAGON ZENDNN OPENVINO)
        set(GGML_${backend} OFF)
    endforeach()
    set(GGML_VIRTGPU_BACKEND OFF)
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
    set(CMAKE_POLICY_VERSION_MINIMUM 3.10)
    FetchContent_Declare(transcribe_whisper
        URL "https://codeload.github.com/ggml-org/whisper.cpp/tar.gz/${TRANSCRIBE_WHISPER_REVISION}"
        URL_HASH "SHA256=${TRANSCRIBE_WHISPER_SHA256}")
    FetchContent_MakeAvailable(transcribe_whisper)
    install(FILES "${transcribe_whisper_SOURCE_DIR}/LICENSE"
        DESTINATION share/doc/local-ai-transcribe RENAME LICENSE.whisper COMPONENT native-app)
endfunction()
transcribe_add_whisper()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/whisper-sources.txt"
    "whisper.cpp v1.9.6\nrevision ${TRANSCRIBE_WHISPER_REVISION}\narchive SHA256 ${TRANSCRIBE_WHISPER_SHA256}\nCPU; GGML_NATIVE=OFF; no models, server, examples or downloader\n")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/whisper-sources.txt"
    DESTINATION share/doc/local-ai-transcribe COMPONENT native-app)
