if(TRANSCRIBE_REFERENCE_MODEL)
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/reference/corpus.json" cli_corpus)
    string(JSON count LENGTH "${cli_corpus}" cases)
    math(EXPR last "${count} - 1")
    foreach(index RANGE ${last})
        string(JSON name GET "${cli_corpus}" cases ${index} id)
        string(JSON file GET "${cli_corpus}" cases ${index} file)
        string(JSON seconds GET "${cli_corpus}" cases ${index} chunk_seconds)
        string(JSON silence GET "${cli_corpus}" cases ${index} silence_detect)
        set(vad_options)
        foreach(key vad_mode min_speech_frames min_speech_ratio min_utterance_ms hangover_ms)
            string(JSON value ERROR_VARIABLE missing GET "${cli_corpus}" cases ${index} vad ${key})
            if(NOT missing)
                if(key STREQUAL vad_mode)
                    set(option --vad-mode)
                else()
                    string(REPLACE "_" "-" option "--vad-${key}")
                endif()
                list(APPEND vad_options "${option}" "${value}")
            endif()
        endforeach()
        add_test(NAME cli_cpu_${name} COMMAND "${CMAKE_COMMAND}"
            "-DCLI=$<TARGET_FILE:local-ai-transcribe>" "-DMODEL=${TRANSCRIBE_REFERENCE_MODEL}"
            "-DINPUT=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/reference/${file}"
            "-DORACLE=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/reference/oracle/${name}"
            "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/cli-cpu/${name}" "-DSECONDS=${seconds}" "-DSILENCE=${silence}" "-DVAD_OPTIONS=${vad_options}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/native/RunNativeCLI.cmake")
        set_tests_properties(cli_cpu_${name} PROPERTIES TIMEOUT 180)
    endforeach()
    add_test(NAME cli_cpu_batch COMMAND "${CMAKE_COMMAND}"
        "-DCLI=$<TARGET_FILE:local-ai-transcribe>" "-DMODEL=${TRANSCRIBE_REFERENCE_MODEL}"
        "-DFIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/reference"
        "-DPROFILING=${TRANSCRIBE_NATIVE_PROFILING}"
        "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/cli-cpu/batch"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/native/RunNativeBatch.cmake")
    set_tests_properties(cli_cpu_batch PROPERTIES TIMEOUT 120)
    add_test(NAME cli_cpu_executable_bundle COMMAND "${CMAKE_COMMAND}"
        "-DCLI=$<TARGET_FILE:local-ai-transcribe>" "-DNAME=$<TARGET_FILE_NAME:local-ai-transcribe>"
        "-DMODEL=${TRANSCRIBE_REFERENCE_MODEL}"
        "-DINPUT=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/reference/speech-48000.wav"
        "-DORACLE=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/reference/oracle/speech-48000.txt"
        "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/cli-cpu/executable-bundle"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/native/RunNativeExecutableBundle.cmake")
    set_tests_properties(cli_cpu_executable_bundle PROPERTIES TIMEOUT 180)
endif()
