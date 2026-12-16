add_executable(device-config-test tests/native/device_config_test.cpp)
target_link_libraries(device-config-test PRIVATE transcribe-runtime-policy nlohmann_json::nlohmann_json)
set_target_properties(device-config-test PROPERTIES CXX_EXTENSIONS OFF)
foreach(case default_npu default_gpu default_cpu qualified_npu qualified_gpu qualified_cpu
    order duplicates parse_empty parse_invalid parse_qualified list list_empty no_devices unavailable
    cpu_static cpu_retry cpu_both_fail gpu_no_retry npu_no_retry npu_bounds cache_layouts cache_unicode
    model_failure offline_model_miss cache_failure prepare_order
    ordered_fallback explicit_failure exhausted fallback_model query_failure)
    add_test(NAME device_${case} COMMAND "${CMAKE_COMMAND}"
        "-DTEST=$<TARGET_FILE:device-config-test>" "-DCASE=${case}"
        "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/device-tests/${case}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/native/RunModelCase.cmake")
endforeach()
