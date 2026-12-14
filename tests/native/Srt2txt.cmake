add_executable(srt2txt-test tests/native/srt2txt_test.cpp)
set_target_properties(srt2txt-test PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(srt2txt-test PRIVATE transcribe-srt2txt)
if(MSVC)
    target_compile_options(srt2txt-test PRIVATE /W4 /permissive- /utf-8)
endif()
foreach(case numeric_captions styles_entities timing empty invalid stdout output
    invalid_cleanup streaming later_cleanup replace_empty recursive recursive_errors
    placeholder output_override same_input unicode_paths invalid_utf8 file_errors
    arguments symlinks long)
    add_test(NAME srt2txt_${case} COMMAND srt2txt-test "${case}"
        "${CMAKE_CURRENT_BINARY_DIR}/srt2txt-tests/${case}")
endforeach()
set_tests_properties(srt2txt_symlinks PROPERTIES SKIP_REGULAR_EXPRESSION "SKIP: symlink privilege unavailable")
