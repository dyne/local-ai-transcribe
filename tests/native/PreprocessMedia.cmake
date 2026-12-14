# Exercise the same adapter with the real L2 FFmpeg reader. The dependency-only
# CI also runs decoded L1 waveforms; this target adds current decoder integration.
add_executable(preprocess-media-test tests/native/preprocess_adapter_test.cpp)
target_compile_definitions(preprocess-media-test PRIVATE TRANSCRIBE_WITH_MEDIA)
target_link_libraries(preprocess-media-test PRIVATE transcribe-preprocess transcribe-media)
string(JSON count LENGTH "${preprocess_corpus}" cases)
math(EXPR last "${count} - 1")
foreach(index RANGE ${last})
    string(JSON name GET "${preprocess_corpus}" cases ${index} id)
    string(JSON file GET "${preprocess_corpus}" cases ${index} file)
    string(JSON seconds GET "${preprocess_corpus}" cases ${index} chunk_seconds)
    add_test(NAME preprocess_media_${name} COMMAND preprocess-media-test --media
        "${CMAKE_CURRENT_BINARY_DIR}/preprocess-manifests/${name}.txt"
        "${preprocess_fixtures}" "${preprocess_fixtures}/reference/${file}" "${seconds}")
endforeach()
