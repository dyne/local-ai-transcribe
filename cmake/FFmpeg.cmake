# FFmpeg 5+ supplies the AVChannelLayout API used by the streaming decoder.
# An SDK prefix can be supplied in CMAKE_PREFIX_PATH on Windows or Linux.
set(TRANSCRIBE_FFMPEG_ROOT "" CACHE PATH "Prefix produced by BuildFFmpeg.cmake")
set(ffmpeg_search)
if(TRANSCRIBE_FFMPEG_ROOT)
    set(ffmpeg_search PATHS "${TRANSCRIBE_FFMPEG_ROOT}" NO_DEFAULT_PATH)
    if(TRANSCRIBE_MUSL_SDK)
        # This separately built target-ABI prefix is outside the SDK sysroot.
        # Search exactly it, retaining the prefix checks below.
        list(APPEND ffmpeg_search NO_CMAKE_FIND_ROOT_PATH)
    endif()
    file(REAL_PATH "${TRANSCRIBE_FFMPEG_ROOT}" ffmpeg_prefix)
endif()
find_path(TRANSCRIBE_FFMPEG_INCLUDE_DIR libavformat/avformat.h
    ${ffmpeg_search} PATH_SUFFIXES include include/x86_64-linux-gnu REQUIRED)
if(TRANSCRIBE_MUSL_SDK)
    # Imported includes are SYSTEM by default, after the toolchain's generic
    # SDK includes (which contain another FFmpeg ABI). A regular interface
    # target supplies the selected prefix as an ordinary include for every
    # direct and transitive consumer, independent of target creation order.
    add_library(transcribe-ffmpeg-headers INTERFACE)
    target_include_directories(transcribe-ffmpeg-headers INTERFACE "${TRANSCRIBE_FFMPEG_INCLUDE_DIR}")
endif()
set(ffmpeg_components avformat avcodec avutil)
if(TRANSCRIBE_FFMPEG_STATIC)
    list(APPEND ffmpeg_components swresample)
endif()
foreach(component IN LISTS ffmpeg_components)
    # FFmpeg's MSVC shared build installs its unversioned import .lib beside
    # the versioned DLL in bin; Unix shared libraries remain under lib.
    find_library(TRANSCRIBE_${component}_LIBRARY NAMES ${component}
        ${ffmpeg_search} PATH_SUFFIXES lib bin REQUIRED)
    if(TRANSCRIBE_FFMPEG_ROOT)
        foreach(selected "${TRANSCRIBE_FFMPEG_INCLUDE_DIR}" "${TRANSCRIBE_${component}_LIBRARY}")
            file(REAL_PATH "${selected}" actual_path)
            cmake_path(IS_PREFIX ffmpeg_prefix "${actual_path}" NORMALIZE in_prefix)
            if(NOT in_prefix)
                message(FATAL_ERROR "Selected dependency is outside requested FFmpeg prefix: ${selected}")
            endif()
        endforeach()
    endif()
    if(WIN32 AND TRANSCRIBE_FFMPEG_ROOT)
        file(GLOB component_dlls "${TRANSCRIBE_FFMPEG_ROOT}/bin/${component}.dll"
            "${TRANSCRIBE_FFMPEG_ROOT}/bin/${component}-*.dll")
        list(LENGTH component_dlls count)
        if(NOT count EQUAL 1)
            message(FATAL_ERROR "Expected one ${component} runtime DLL in the pinned FFmpeg bin directory: ${component_dlls}")
        endif()
        list(GET component_dlls 0 runtime_dll)
        add_library(FFmpeg::${component} SHARED IMPORTED)
        set_target_properties(FFmpeg::${component} PROPERTIES
            IMPORTED_IMPLIB "${TRANSCRIBE_${component}_LIBRARY}" IMPORTED_LOCATION "${runtime_dll}")
    elseif(TRANSCRIBE_FFMPEG_STATIC)
        add_library(FFmpeg::${component} STATIC IMPORTED)
        set_target_properties(FFmpeg::${component} PROPERTIES IMPORTED_LOCATION "${TRANSCRIBE_${component}_LIBRARY}")
    else()
        add_library(FFmpeg::${component} UNKNOWN IMPORTED)
        set_target_properties(FFmpeg::${component} PROPERTIES IMPORTED_LOCATION "${TRANSCRIBE_${component}_LIBRARY}")
    endif()
    if(TRANSCRIBE_MUSL_SDK)
        target_link_libraries(FFmpeg::${component} INTERFACE transcribe-ffmpeg-headers)
    else()
        set_target_properties(FFmpeg::${component} PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${TRANSCRIBE_FFMPEG_INCLUDE_DIR}")
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT WIN32)
        # DT_RUNPATH does not cover libavcodec's transitive libswresample.
        # Propagate the same transitive SDK search policy already used by the
        # application to every native consumer, including contract executables.
        target_link_options(FFmpeg::${component} INTERFACE "LINKER:--disable-new-dtags")
    endif()
endforeach()
if(TRANSCRIBE_FFMPEG_STATIC)
    find_package(Threads REQUIRED)
    # Model the archive graph, not just a list of libraries. In particular a
    # direct avutil consumer may appear before avformat; STATIC imported types
    # and these edges let CMake repeat/order dependencies after their users.
    # Pinned Opus decoding adds swresample to avcodec's usual avutil dependency.
    target_link_libraries(FFmpeg::avformat INTERFACE FFmpeg::avcodec FFmpeg::avutil)
    target_link_libraries(FFmpeg::avcodec INTERFACE FFmpeg::swresample FFmpeg::avutil Threads::Threads)
    target_link_libraries(FFmpeg::swresample INTERFACE FFmpeg::avutil m)
    target_link_libraries(FFmpeg::avutil INTERFACE Threads::Threads m)
endif()
