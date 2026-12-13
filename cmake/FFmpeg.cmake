# FFmpeg 5+ supplies the AVChannelLayout API used by the streaming decoder.
# An SDK prefix can be supplied in CMAKE_PREFIX_PATH on Windows or Linux.
find_path(TRANSCRIBE_FFMPEG_INCLUDE_DIR libavformat/avformat.h
    PATH_SUFFIXES include include/x86_64-linux-gnu REQUIRED)
foreach(component avformat avcodec avutil)
    find_library(TRANSCRIBE_${component}_LIBRARY NAMES ${component} REQUIRED)
    add_library(FFmpeg::${component} UNKNOWN IMPORTED)
    set_target_properties(FFmpeg::${component} PROPERTIES
        IMPORTED_LOCATION "${TRANSCRIBE_${component}_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${TRANSCRIBE_FFMPEG_INCLUDE_DIR}")
endforeach()
