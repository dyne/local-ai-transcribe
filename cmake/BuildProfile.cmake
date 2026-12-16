# Profiles select inference; OS checks are reserved for platform services.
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
add_library(transcribe-build-profile INTERFACE)
target_compile_definitions(transcribe-build-profile INTERFACE
    TRANSCRIBE_LOCAL_PREVIEW=$<STREQUAL:${TRANSCRIBE_PROFILE},local-preview>
    TRANSCRIBE_LEGACY_OPENVINO=$<BOOL:${TRANSCRIBE_LEGACY_RUNTIME}>)
message(STATUS "Transcription build profile: ${TRANSCRIBE_PROFILE}")
