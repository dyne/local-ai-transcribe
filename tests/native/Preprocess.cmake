add_executable(preprocess-adapter-test tests/native/preprocess_adapter_test.cpp)
target_link_libraries(preprocess-adapter-test PRIVATE transcribe-preprocess)

add_test(NAME preprocess_contracts COMMAND preprocess-adapter-test --contracts)
