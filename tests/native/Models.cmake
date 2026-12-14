add_executable(model-resolution-test tests/native/models_test.cpp)
target_link_libraries(model-resolution-test PRIVATE transcribe-models)
set_target_properties(model-resolution-test PROPERTIES CXX_EXTENSIONS OFF)
set(model_cases required_files bundled_CPU bundled_GPU bundled_NPU local_valid
    local_repo_collision local_incomplete local_file empty_local unicode_paths default_cache npu_cache
    explicit_cache offline_default_miss npu_no_old_fallback offline_repo_miss
    online_default_miss online_npu_miss online_explicit_miss download_invalid download_wrong_identity
    no_downloader cache_roots tokens offline_environment refs_main stale_ref
    partial_ref newest_partial unsafe_ref snapshot_copies missing_local
    invalid_repos normalized_repos)
# Windows CI uses real plain-file snapshots, as Hub does when creating symlinks
# is unavailable. POSIX additionally exercises relative blob and broken links.
if(UNIX)
    list(APPEND model_cases blob_links broken_blob_links)
endif()
foreach(case IN LISTS model_cases)
    add_test(NAME models_${case} COMMAND "${CMAKE_COMMAND}"
        "-DTEST=$<TARGET_FILE:model-resolution-test>" "-DCASE=${case}"
        "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/model-tests/${case}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/native/RunModelCase.cmake")
endforeach()
