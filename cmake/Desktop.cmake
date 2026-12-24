include(FetchContent)
if(APPLE)
    # ImKit's Objective-C++ targets and their consumers share this scope.
    # Enabling only inside a dependency leaves its compile/archive rules local.
    enable_language(OBJC OBJCXX)
endif()
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

# Pin the ImGui docking snapshot required by ImKit 4.1.
FetchContent_Declare(desktop_imgui
    URL https://codeload.github.com/ocornut/imgui/tar.gz/367b2c24f399988ddafc0bb4628da0106bcc09be
    URL_HASH SHA256=cdba129fe413cea6212a17980494cdd0e6a660b86a34fb00efb53567edf494b2)
FetchContent_Declare(desktop_imkit
    URL https://codeload.github.com/AokiMotohide/imgui-modern-kit/tar.gz/986d8d286a74fb7b2f724b9ef5d008af139aa887
    URL_HASH SHA256=ca875b23461d90b9401ce77b1aea923c2530e6f19efe68ec4d9d89c9dc0b0230
    SOURCE_SUBDIR _populated_only)
FetchContent_Declare(desktop_clay
    URL https://codeload.github.com/nicbarker/clay/tar.gz/b25a31c1a152915cd7dd6796e6592273e5a10aac
    URL_HASH SHA256=1cba69296adf4efb57dbabc46076f0d50912319ed703d372c655e6a45c47129d
    SOURCE_SUBDIR _populated_only)
FetchContent_Declare(desktop_sdl
    URL https://codeload.github.com/libsdl-org/SDL/tar.gz/4efb4a0d95e8187a77f2574d197e6843e483c5bf
    URL_HASH SHA256=712c9ca459f1becf42fd141c5544f0ddb88050187430716049ea0c5d2cfb375e)
set(SDL_SHARED OFF)
set(SDL_STATIC ON)
set(SDL_TEST_LIBRARY OFF)
set(SDL_INSTALL OFF)
set(SDL_AUDIO OFF)
set(SDL_CAMERA OFF)
set(SDL_GPU OFF)
set(SDL_HAPTIC OFF)
set(SDL_SENSOR OFF)
set(SDL_X11_XTEST OFF) # The application does not inject desktop input.
if(TRANSCRIBE_MUSL_SDK)
    # Keep the application's pinned SDL with dialogs enabled. The SDK's SDL
    # disables dialogs; reuse its static X11 closure rather than that binary.
    find_package(DyneX11 CONFIG REQUIRED)
    set(SDL_X11 ON)
    set(SDL_X11_SHARED OFF)
    set(SDL_WAYLAND OFF)
    set(SDL_LOADSO OFF)
    set(SDL_DIALOG ON)
    set(SDL_OPENGL OFF)
    set(SDL_OPENGLES OFF)
    set(SDL_VULKAN OFF)
    set(SDL_KMSDRM OFF)
    set(SDL_RENDER_GPU OFF)
    set(SDL_JOYSTICK OFF)
    set(SDL_HIDAPI OFF)
    set(SDL_DBUS OFF)
    set(SDL_IBUS OFF)
    set(SDL_FCITX OFF)
    set(SDL_LIBUDEV OFF)
endif()
FetchContent_MakeAvailable(desktop_sdl)
if(TRANSCRIBE_MUSL_SDK)
    target_link_libraries(SDL3-static PRIVATE DyneX11::X11 DyneX11::Xext DyneX11::Xcursor
        DyneX11::Xi DyneX11::Xfixes DyneX11::Xrandr DyneX11::Xss)
    target_compile_definitions(local-ai-transcribe PRIVATE TRANSCRIBE_MUSL_STATIC_DESKTOP)
endif()
FetchContent_MakeAvailable(desktop_imgui desktop_imkit desktop_clay)

add_library(transcribe-imgui STATIC
    "${desktop_imgui_SOURCE_DIR}/imgui.cpp"
    "${desktop_imgui_SOURCE_DIR}/imgui_draw.cpp"
    "${desktop_imgui_SOURCE_DIR}/imgui_tables.cpp"
    "${desktop_imgui_SOURCE_DIR}/imgui_widgets.cpp"
    "${desktop_imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp"
    "${desktop_imgui_SOURCE_DIR}/backends/imgui_impl_sdlrenderer3.cpp")
target_include_directories(transcribe-imgui SYSTEM PUBLIC "${desktop_imgui_SOURCE_DIR}")
target_link_libraries(transcribe-imgui PUBLIC SDL3::SDL3-static)
set(IMKIT_IMGUI_TARGET transcribe-imgui)
add_subdirectory("${desktop_imkit_SOURCE_DIR}" "${desktop_imkit_BINARY_DIR}" EXCLUDE_FROM_ALL)

target_link_libraries(local-ai-transcribe PRIVATE transcribe-srt2txt)
target_sources(local-ai-transcribe PRIVATE native/desktop/app.cpp native/desktop/workspace.cpp native/desktop/job.cpp native/desktop/waveform.cpp)
target_include_directories(local-ai-transcribe SYSTEM PRIVATE "${desktop_clay_SOURCE_DIR}")
target_compile_definitions(local-ai-transcribe PRIVATE TRANSCRIBE_BUILD_GUI)
target_link_libraries(local-ai-transcribe PRIVATE imkit::imkit)
if(WIN32)
    enable_language(RC)
    target_sources(local-ai-transcribe PRIVATE native/desktop/windows_picker.cpp native/desktop/transcribe.rc)
    target_include_directories(local-ai-transcribe PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/native/desktop")
    target_link_libraries(local-ai-transcribe PRIVATE ole32 shell32 uuid)
    set_source_files_properties(native/desktop/transcribe.rc PROPERTIES
        OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/native/desktop/transcribe.ico")
endif()
set(desktop_fonts
    "${desktop_imkit_SOURCE_DIR}/assets/fonts/Inter-Regular.ttf"
    "${desktop_imkit_SOURCE_DIR}/assets/fonts/Inter-SemiBold.ttf"
    "${desktop_imkit_SOURCE_DIR}/assets/fonts/Inter-OFL.txt")
add_custom_command(TARGET local-ai-transcribe POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:local-ai-transcribe>/fonts"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${desktop_fonts} "$<TARGET_FILE_DIR:local-ai-transcribe>/fonts"
    VERBATIM)
install(FILES ${desktop_fonts} DESTINATION fonts COMPONENT native-app)
set(desktop_doc share/doc/local-ai-transcribe)
install(FILES "${desktop_sdl_SOURCE_DIR}/LICENSE.txt" DESTINATION ${desktop_doc} RENAME LICENSE.sdl COMPONENT native-app)
install(FILES "${desktop_clay_SOURCE_DIR}/LICENSE.md" DESTINATION ${desktop_doc} RENAME LICENSE.clay COMPONENT native-app)
install(FILES "${desktop_imgui_SOURCE_DIR}/LICENSE.txt" DESTINATION ${desktop_doc} RENAME LICENSE.imgui COMPONENT native-app)
install(FILES "${desktop_imkit_SOURCE_DIR}/LICENSE" DESTINATION ${desktop_doc} RENAME LICENSE.imkit COMPONENT native-app)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/desktop-sources.txt" [=[
SDL3 3.4.22 https://github.com/libsdl-org/SDL/tree/4efb4a0d95e8187a77f2574d197e6843e483c5bf
Clay 0.14 https://github.com/nicbarker/clay/tree/b25a31c1a152915cd7dd6796e6592273e5a10aac
Dear ImGui https://github.com/ocornut/imgui/tree/367b2c24f399988ddafc0bb4628da0106bcc09be
ImKit 4.1.0 and its Inter font assets https://github.com/AokiMotohide/imgui-modern-kit/tree/986d8d286a74fb7b2f724b9ef5d008af139aa887
]=])
if(TRANSCRIBE_MUSL_SDK)
    file(APPEND "${CMAKE_CURRENT_BINARY_DIR}/desktop-sources.txt"
        "SDL built from the pinned source above with SDL_DIALOG=ON, SDL_LOADSO=OFF, SDL_X11_SHARED=OFF, audio/GPU/GL/Vulkan/Wayland disabled; static X11 closure from Dyne ${TRANSCRIBE_MUSL_VERSION}; SDK SHA256 ${TRANSCRIBE_MUSL_SHA256}.\n")
endif()
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/desktop-sources.txt" DESTINATION ${desktop_doc} COMPONENT native-app)

if(BUILD_TESTING)
    add_executable(desktop-application-test tests/native/desktop_application_test.cpp
        native/desktop/app.cpp native/desktop/workspace.cpp native/desktop/job.cpp native/desktop/waveform.cpp)
    target_compile_definitions(desktop-application-test PRIVATE TRANSCRIBE_DESKTOP_TESTING)
    if(TRANSCRIBE_MUSL_SDK)
        target_compile_definitions(desktop-application-test PRIVATE TRANSCRIBE_MUSL_STATIC_DESKTOP)
    endif()
    target_include_directories(desktop-application-test SYSTEM PRIVATE "${desktop_clay_SOURCE_DIR}")
    target_link_libraries(desktop-application-test PRIVATE transcribe-srt2txt transcribe-native-job transcribe-production-setup imkit::imkit nlohmann_json::nlohmann_json)
    add_dependencies(desktop-application-test local-ai-transcribe)
    if(WIN32)
        target_sources(desktop-application-test PRIVATE native/desktop/windows_picker.cpp)
        target_link_libraries(desktop-application-test PRIVATE ole32 shell32 uuid)
    endif()
    if(MSVC)
        target_compile_options(desktop-application-test PRIVATE /utf-8)
    endif()
    add_custom_target(desktop-journey-quick
        COMMAND "${CMAKE_COMMAND}" -E env SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software
            "XDG_DATA_HOME=${CMAKE_CURRENT_BINARY_DIR}/desktop-path-probe"
            "$<TARGET_FILE:desktop-application-test>"
            "${CMAKE_CURRENT_BINARY_DIR}/desktop-quick-results" 1120 1
        DEPENDS desktop-application-test
        VERBATIM)
    add_test(NAME desktop_application_journeys COMMAND desktop-application-test "${CMAKE_CURRENT_BINARY_DIR}/desktop-application-results")
    set_tests_properties(desktop_application_journeys PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software;XDG_DATA_HOME=${CMAKE_CURRENT_BINARY_DIR}/desktop-path-probe" TIMEOUT 240)
    add_executable(transcribe-desktop-test tests/native/desktop_test.cpp native/desktop/job.cpp native/desktop/waveform.cpp)
    target_link_libraries(transcribe-desktop-test PRIVATE transcribe-native-job)
    add_test(NAME desktop_pcm_waveform COMMAND transcribe-desktop-test)
    add_test(NAME desktop_batch_notifications COMMAND transcribe-desktop-test
        "${CMAKE_CURRENT_BINARY_DIR}/desktop-test-files")
endif()
