# The production profile includes loaders appropriate for each target.
set(TRANSCRIBE_PROFILE "local-preview" CACHE STRING "local-preview, production, or legacy-windows")
set_property(CACHE TRANSCRIBE_PROFILE PROPERTY STRINGS local-preview production legacy-windows)
if(NOT TRANSCRIBE_PROFILE MATCHES "^(local-preview|production|legacy-windows)$")
    message(FATAL_ERROR "Unknown TRANSCRIBE_PROFILE: ${TRANSCRIBE_PROFILE}")
endif()
if(TRANSCRIBE_PROFILE STREQUAL "legacy-windows" AND NOT WIN32)
    message(FATAL_ERROR "legacy-windows requires the Windows OpenVINO entrypoint")
endif()
set(TRANSCRIBE_LEGACY_RUNTIME OFF)
if(TRANSCRIBE_PROFILE STREQUAL "legacy-windows")
    set(TRANSCRIBE_LEGACY_RUNTIME ON)
endif()
set(TRANSCRIBE_OPENVINO_RUNTIME ${TRANSCRIBE_LEGACY_RUNTIME})
set(TRANSCRIBE_METAL OFF)
set(TRANSCRIBE_VULKAN OFF)
if(TRANSCRIBE_PROFILE STREQUAL "production")
    if(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(ARM64|arm64|aarch64)$")
        set(TRANSCRIBE_OPENVINO_RUNTIME ON)
    elseif(APPLE)
        set(TRANSCRIBE_METAL ON)
    endif()
    if((WIN32 AND MSVC) OR (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT TRANSCRIBE_MUSL_SDK))
        # Native shared-system builds can use the installed vendor driver.
        # The static musl package cannot link a loader or load an ICD.
        find_package(Vulkan QUIET)
        find_package(SPIRV-Headers CONFIG QUIET HINTS "$ENV{VULKAN_SDK}")
        if(Vulkan_FOUND AND Vulkan_GLSLC_EXECUTABLE AND SPIRV-Headers_FOUND)
            set(TRANSCRIBE_VULKAN ON)
        elseif(TRANSCRIBE_REQUIRE_VULKAN)
            message(FATAL_ERROR "Vulkan SDK with glslc and SPIRV-Headers required for this build")
        endif()
    endif()
endif()
add_library(transcribe-build-profile INTERFACE)
target_compile_definitions(transcribe-build-profile INTERFACE
    TRANSCRIBE_LOCAL_PREVIEW=$<STREQUAL:${TRANSCRIBE_PROFILE},local-preview>
    TRANSCRIBE_LEGACY_OPENVINO=$<BOOL:${TRANSCRIBE_LEGACY_RUNTIME}>
    TRANSCRIBE_HAS_OPENVINO=$<BOOL:${TRANSCRIBE_OPENVINO_RUNTIME}>
    TRANSCRIBE_METAL=$<BOOL:${TRANSCRIBE_METAL}>
    TRANSCRIBE_VULKAN=$<BOOL:${TRANSCRIBE_VULKAN}>)
message(STATUS "Transcription build profile: ${TRANSCRIBE_PROFILE}")
