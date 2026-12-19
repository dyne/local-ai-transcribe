add_executable(cli-test-driver tests/native/cli_driver.cpp)
add_executable(production-setup-test tests/native/production_setup_test.cpp)
target_link_libraries(production-setup-test PRIVATE transcribe-production-setup transcribe-model-digest)
set_target_properties(production-setup-test PROPERTIES CXX_EXTENSIONS OFF)
foreach(case cli desktop legacy missing devices)
    add_test(NAME ggml_setup_${case} COMMAND "${CMAKE_COMMAND}"
        "-DTEST=$<TARGET_FILE:production-setup-test>" "-DCASE=${case}"
        "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/production-setup-tests/${case}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/native/RunModelCase.cmake")
endforeach()
target_link_libraries(cli-test-driver PRIVATE transcribe-cli)
add_executable(cli-test-driver-no-profile tests/native/cli_driver.cpp)
target_compile_definitions(cli-test-driver-no-profile PRIVATE TRANSCRIBE_TEST_NO_PROFILE)
target_link_libraries(cli-test-driver-no-profile PRIVATE transcribe-cli)
add_executable(path-casefold-test tests/native/path_casefold_test.cpp)
target_link_libraries(path-casefold-test PRIVATE transcribe-cli)
add_test(NAME cli_unicode_casefold COMMAND path-casefold-test)
add_executable(executable-path-test tests/native/executable_path_test.cpp)
target_link_libraries(executable-path-test PRIVATE transcribe-executable-path)
add_test(NAME cli_executable_location COMMAND "${CMAKE_COMMAND}"
    "-DPROBE=$<TARGET_FILE:executable-path-test>" "-DNAME=$<TARGET_FILE_NAME:executable-path-test>"
    "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/cli-tests/executable-location"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/native/ExecutablePath.cmake")
if(MSVC)
    target_compile_options(cli-test-driver PRIVATE /utf-8)
    target_compile_options(cli-test-driver-no-profile PRIVATE /utf-8)
endif()
foreach(case help parse option_values batch recursive overwrite lifecycle profile profile_alias)
    add_test(NAME cli_${case} COMMAND "${CMAKE_COMMAND}"
        "-DCLI=$<TARGET_FILE:cli-test-driver>" "-DNO_PROFILE=$<TARGET_FILE:cli-test-driver-no-profile>"
        "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/cli-tests/${case}" "-DCASE=${case}"
        "-DLEGACY=${TRANSCRIBE_LEGACY_RUNTIME}"
        "-DOPENVINO=${TRANSCRIBE_OPENVINO_RUNTIME}" "-DMETAL=${TRANSCRIBE_METAL}" "-DVULKAN=${TRANSCRIBE_VULKAN}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/native/CLIContract.cmake")
endforeach()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    foreach(driver cli-test-driver cli-test-driver-no-profile)
        target_compile_definitions(${driver} PRIVATE TRANSCRIBE_TEST_WRAP_READ)
        target_link_options(${driver} PRIVATE "LINKER:--wrap=read")
    endforeach()
    add_executable(cli-posix-process-test tests/native/cli_posix_process_test.cpp)
    target_compile_features(cli-posix-process-test PRIVATE cxx_std_20)
    target_link_libraries(cli-posix-process-test PRIVATE util)
    add_test(NAME cli_external_signals_and_tty COMMAND cli-posix-process-test
        "$<TARGET_FILE:cli-test-driver>" "${CMAKE_CURRENT_BINARY_DIR}/cli-tests/posix")
    set_tests_properties(cli_external_signals_and_tty PROPERTIES TIMEOUT 20)
endif()
