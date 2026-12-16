set(TRANSCRIBE_NATIVE_SDK_ROOT "" CACHE PATH "Root of the pinned GenAI archive for packaging")
set(TRANSCRIBE_FFMPEG_ROOT "" CACHE PATH "Prefix produced by BuildFFmpeg.cmake")
set(TRANSCRIBE_SOURCE_REVISION "unknown" CACHE STRING "Exact source candidate SHA for package metadata")
set_target_properties(local-ai-transcribe srt2txt PROPERTIES INSTALL_RPATH "$ORIGIN/lib")
if(UNIX AND NOT APPLE)
    # Keep the FFmpeg prefix available to its transitive dependencies.
    target_link_options(local-ai-transcribe PRIVATE "LINKER:--disable-new-dtags")
    target_link_options(srt2txt PRIVATE "LINKER:--disable-new-dtags")
endif()
install(TARGETS local-ai-transcribe srt2txt RUNTIME DESTINATION . COMPONENT native-app)
if(BUILD_TESTING)
    add_executable(installed-process-probe tests/native/installed_process_probe.cpp)
    target_compile_features(installed-process-probe PRIVATE cxx_std_20)
    target_link_libraries(installed-process-probe PRIVATE nlohmann_json::nlohmann_json)
    if(WIN32)
        target_link_libraries(installed-process-probe PRIVATE psapi)
        target_compile_options(installed-process-probe PRIVATE /utf-8)
    endif()
    add_test(NAME installed_process_observation COMMAND "${CMAKE_COMMAND}"
        "-DPROBE=$<TARGET_FILE:installed-process-probe>"
        "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/process-observation"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/native/ProcessObservation.cmake")
    set_tests_properties(installed_process_observation PROPERTIES TIMEOUT 60)
endif()
if(TRANSCRIBE_MUSL_SDK)
    include(FetchContent)
    foreach(dependency transcribe_fftw transcribe_ssg transcribe_curl transcribe_json)
        FetchContent_GetProperties(${dependency})
    endforeach()
    configure_file(cmake/PackageSources.cmake.in package-sources.cmake @ONLY)
    configure_file(cmake/MuslPackageConfig.cmake.in musl-package-config.cmake @ONLY)
    add_custom_target(native-package
        COMMAND "${CMAKE_COMMAND}" "-DCONFIGURATION=${CMAKE_CURRENT_BINARY_DIR}/musl-package-config.cmake"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/PackageMusl.cmake"
        DEPENDS local-ai-transcribe srt2txt USES_TERMINAL)
endif()
if(NOT TRANSCRIBE_LEGACY_RUNTIME)
    return()
endif()
set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP TRUE)
include(InstallRequiredSystemLibraries)
set(package_configuration "${CMAKE_CURRENT_BINARY_DIR}/package-config-$<CONFIG>.cmake")
file(GENERATE OUTPUT "${package_configuration}" CONTENT
"set(BUILD [==[${CMAKE_CURRENT_BINARY_DIR}]==])
set(SOURCE [==[${CMAKE_CURRENT_SOURCE_DIR}]==])
set(SDK [==[${TRANSCRIBE_NATIVE_SDK_ROOT}]==])
set(FFMPEG [==[${TRANSCRIBE_FFMPEG_ROOT}]==])
set(APP_NAME [==[$<TARGET_FILE_NAME:local-ai-transcribe>]==])
set(CONVERTER_NAME [==[$<TARGET_FILE_NAME:srt2txt>]==])
set(SYSTEM_RUNTIMES [==[${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS}]==])
set(CONFIG [==[$<CONFIG>]==])
set(REVISION [==[${TRANSCRIBE_SOURCE_REVISION}]==])
set(FFTW_SOURCE [==[${transcribe_fftw_SOURCE_DIR}]==])
set(SSG_SOURCE [==[${transcribe_ssg_SOURCE_DIR}]==])
set(CURL_SOURCE [==[${transcribe_curl_SOURCE_DIR}]==])
set(JSON_SOURCE [==[${transcribe_json_SOURCE_DIR}]==])
")
# Functions defining dependency sources have local scope; resolve their actual
# FetchContent identities here instead of guessing paths under _deps.
include(FetchContent)
foreach(dependency transcribe_fftw transcribe_ssg transcribe_curl transcribe_json)
    FetchContent_GetProperties(${dependency})
endforeach()
configure_file(cmake/PackageSources.cmake.in package-sources.cmake @ONLY)
add_custom_target(native-package
    COMMAND "${CMAKE_COMMAND}" "-DCONFIGURATION=${package_configuration}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/PackageNative.cmake"
    DEPENDS local-ai-transcribe srt2txt USES_TERMINAL)
