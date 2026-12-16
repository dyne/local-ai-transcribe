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
    # Upstream enables AVX2/FMA/F16C by default when GGML_NATIVE is OFF.
    # A single static backend cannot dispatch away from those instructions on
    # an older CPU. Keep the portable x86-64 ABI baseline (SSE2) explicit.
    foreach(feature SSE42 AVX AVX_VNNI AVX2 BMI2 FMA F16C AVX512 AVX512_VBMI
            AVX512_VNNI AVX512_BF16 AMX_TILE AMX_INT8 AMX_BF16)
        set(GGML_${feature} OFF)
    endforeach()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
        # Raspberry Pi 3's Cortex-A53 supplies Armv8-A + NEON, without the
        # optional dot-product, FP16 vector, i8mm, SVE or SME extensions.
        set(GGML_CPU_ARM_ARCH armv8-a)
    endif()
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
if(BUILD_TESTING)
    add_executable(whisper-cpu-contract-test tests/native/whisper_cpu_test.cpp)
    target_compile_features(whisper-cpu-contract-test PRIVATE cxx_std_20)
    target_link_libraries(whisper-cpu-contract-test PRIVATE ggml)
    add_test(NAME whisper_cpu_baseline COMMAND whisper-cpu-contract-test)
endif()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/whisper-sources.txt"
    "whisper.cpp v1.9.6\nrevision ${TRANSCRIBE_WHISPER_REVISION}\narchive SHA256 ${TRANSCRIBE_WHISPER_SHA256}\nCPU; GGML_NATIVE=OFF; x86-64 SSE2 baseline; Linux AArch64 Armv8-A baseline; no models, server, examples or downloader\n")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/whisper-sources.txt"
    DESTINATION share/doc/local-ai-transcribe COMPONENT native-app)
