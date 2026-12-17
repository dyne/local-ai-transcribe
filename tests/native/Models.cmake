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

add_executable(model-ggml-test tests/native/ggml_models_test.cpp)
target_link_libraries(model-ggml-test PRIVATE transcribe-ggml-models transcribe-model-digest)
set_target_properties(model-ggml-test PROPERTIES CXX_EXTENSIONS OFF)
foreach(case manifest local_unicode renamed_local multiple_siblings explicit_tiny bundled_priority corrupt_bundled directory_ambiguous
    corrupt_header invalid_checksum wrong_size missing_file legacy_ir legacy_id
    offline_miss unsafe_selector credential_safe broken_link blob_link escaped_link)
    add_test(NAME ggml_models_${case} COMMAND "${CMAKE_COMMAND}"
        "-DTEST=$<TARGET_FILE:model-ggml-test>" "-DCASE=${case}"
        "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/ggml-model-tests/${case}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/native/RunModelCase.cmake")
endforeach()

find_package(Threads REQUIRED)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(deny-network-run tests/native/deny_network.c)
endif()
add_executable(hub-download-test tests/native/hub_download_test.cpp)
target_link_libraries(hub-download-test PRIVATE transcribe-hub transcribe-production-setup nlohmann_json::nlohmann_json Threads::Threads)
set_target_properties(hub-download-test PROPERTIES CXX_EXTENSIONS OFF)
if(WIN32)
    target_link_libraries(hub-download-test PRIVATE ws2_32)
endif()
foreach(case ggml_shared_setup ggml_shared_cancel ggml_cold ggml_offline ggml_retry ggml_network_failure ggml_bad_hash ggml_bad_size
    ggml_cancel ggml_hash_cancel ggml_lock_cancel ggml_auth_failure ggml_redirect ggml_limits ggml_wrong_identity ggml_concurrent ggml_unicode_child ggml_timeout ggml_unsafe_cache
    cold retry_partial retry_status partial_failure bad_digest bad_length
    unsafe_path windows_path reserved_path duplicate mutable_revision missing_required
    no_digests concurrent ref_replacement partial_snapshot corrupt_blob unicode_cache aux_spaces aux_utf8 aux_combined
    case_collision unicode_case_collision invalid_auxiliary strict_repo_ids unauthorized https_required token_injection)
    add_test(NAME hub_${case} COMMAND "${CMAKE_COMMAND}"
        "-DTEST=$<TARGET_FILE:hub-download-test>" "-DCASE=${case}"
        "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/hub-tests/${case}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/native/RunModelCase.cmake")
    set_tests_properties(hub_${case} PROPERTIES TIMEOUT 60)
endforeach()
