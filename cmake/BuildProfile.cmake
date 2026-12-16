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
if(CMAKE_SYSTEM_NAME STREQUAL "FreeBSD" AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    # FreeBSD 14.3's libc++19 gates the standard C++20 cancellation types
    # behind its experimental library switch. Keep one ABI/configuration for
    # the shared job and all consumers of its public stop_token interfaces.
    include(CheckCXXSourceCompiles)
    function(transcribe_check_freebsd_threads)
        set(CMAKE_REQUIRED_FLAGS "-std=c++20 -pthread -fexperimental-library")
        check_cxx_source_compiles("#include <stop_token>
#include <thread>
int main() { std::stop_source source; bool called=false;
std::stop_callback callback(source.get_token(), [&]{called=true;});
source.request_stop(); std::jthread worker([]{}); worker.request_stop(); worker.join();
return called && source.stop_requested() ? 0 : 1; }" TRANSCRIBE_FREEBSD_CXX20_CANCELLATION)
        if(NOT TRANSCRIBE_FREEBSD_CXX20_CANCELLATION)
            message(FATAL_ERROR "FreeBSD libc++ must compile/link C++20 stop_token and jthread with -fexperimental-library")
        endif()
    endfunction()
    transcribe_check_freebsd_threads()
    target_compile_options(transcribe-build-profile INTERFACE "$<$<COMPILE_LANGUAGE:CXX>:-fexperimental-library>")
    target_link_options(transcribe-build-profile INTERFACE "$<$<LINK_LANGUAGE:CXX>:-fexperimental-library>")
endif()
target_compile_definitions(transcribe-build-profile INTERFACE
    TRANSCRIBE_LOCAL_PREVIEW=$<STREQUAL:${TRANSCRIBE_PROFILE},local-preview>
    TRANSCRIBE_LEGACY_OPENVINO=$<BOOL:${TRANSCRIBE_LEGACY_RUNTIME}>)
message(STATUS "Transcription build profile: ${TRANSCRIBE_PROFILE}")
