# Cache resolution has no SDK, media, model, or interpreter dependency. Include
# it before the preprocessing-only return so the platform validation runs it.
add_library(transcribe-models native/models.cpp)
target_compile_features(transcribe-models PUBLIC cxx_std_20)
target_include_directories(transcribe-models PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/native")
set_target_properties(transcribe-models PROPERTIES CXX_EXTENSIONS OFF)
if(MSVC)
    target_compile_options(transcribe-models PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(transcribe-models PRIVATE -Wall -Wextra -Wpedantic)
endif()
if(BUILD_TESTING)
    include(tests/native/Models.cmake)
endif()
