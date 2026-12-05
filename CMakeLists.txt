cmake_minimum_required(VERSION 3.16)
project(ADBuddy VERSION 1.0.0 LANGUAGES C)

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------
set(ADBUDDY_RAYLIB_TAG "6.2" CACHE STRING "raylib git tag to fetch")
option(ADBUDDY_HEADLESS "Build against raylib's memory platform + software renderer (no window; for screenshot tests)" OFF)
option(ADBUDDY_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# ---------------------------------------------------------------------------
# raylib (fetched; point FETCHCONTENT_SOURCE_DIR_RAYLIB at a local checkout to build offline)
# ---------------------------------------------------------------------------
include(FetchContent)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(USE_AUDIO OFF CACHE BOOL "" FORCE)
set(CUSTOMIZE_BUILD ON CACHE BOOL "" FORCE)
set(SUPPORT_FILEFORMAT_JPG ON CACHE BOOL "" FORCE)  # photo viewer (stb_image, ~30 KB)
set(GLFW_BUILD_WAYLAND OFF CACHE BOOL "" FORCE)   # X11 (also works under XWayland, needed for drag-out)
set(GLFW_BUILD_X11 ON CACHE BOOL "" FORCE)
if(ADBUDDY_HEADLESS)
    set(PLATFORM "Memory" CACHE STRING "" FORCE)
    set(OPENGL_VERSION "Software" CACHE STRING "" FORCE)
else()
    set(PLATFORM "Desktop" CACHE STRING "" FORCE)
endif()

FetchContent_Declare(raylib
    GIT_REPOSITORY https://github.com/raysan5/raylib.git
    GIT_TAG        ${ADBUDDY_RAYLIB_TAG}
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(raylib)

# ---------------------------------------------------------------------------
# Embedded fonts -> assets_embedded.h (generated at build time)
# ---------------------------------------------------------------------------
set(ADBUDDY_GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
set(ADBUDDY_FONTS
    ${CMAKE_CURRENT_SOURCE_DIR}/assets/Roboto-Regular.ttf
    ${CMAKE_CURRENT_SOURCE_DIR}/assets/Roboto-Medium.ttf
    ${CMAKE_CURRENT_SOURCE_DIR}/assets/adbuddy-64.png)
add_custom_command(
    OUTPUT  ${ADBUDDY_GEN_DIR}/assets_embedded.h
    COMMAND ${CMAKE_COMMAND} -E make_directory ${ADBUDDY_GEN_DIR}
    COMMAND ${CMAKE_COMMAND}
            "-DOUTPUT=${ADBUDDY_GEN_DIR}/assets_embedded.h"
            "-DINPUTS=${CMAKE_CURRENT_SOURCE_DIR}/assets/Roboto-Regular.ttf|${CMAKE_CURRENT_SOURCE_DIR}/assets/Roboto-Medium.ttf|${CMAKE_CURRENT_SOURCE_DIR}/assets/adbuddy-64.png"
            "-DNAMES=font_roboto_regular|font_roboto_medium|icon_png"
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFiles.cmake
    DEPENDS ${ADBUDDY_FONTS} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFiles.cmake
    COMMENT "Embedding fonts and icon"
    VERBATIM)
add_custom_target(adbuddy_assets DEPENDS ${ADBUDDY_GEN_DIR}/assets_embedded.h)

# ---------------------------------------------------------------------------
# miniz (vendored, compiled without our warning flags)
# ---------------------------------------------------------------------------
add_library(adbuddy_miniz STATIC vendor/miniz/miniz.c)
target_include_directories(adbuddy_miniz PUBLIC vendor/miniz)
target_compile_definitions(adbuddy_miniz PRIVATE _LARGEFILE64_SOURCE=1 _FILE_OFFSET_BITS=64)
set_target_properties(adbuddy_miniz PROPERTIES C_EXTENSIONS ON)

# ---------------------------------------------------------------------------
# Application
# ---------------------------------------------------------------------------
set(ADBUDDY_SOURCES
    src/main.c
    src/ui.c
    src/renderer.c
    src/core.c
    src/install.c
    src/adb.c
    src/util.c
    src/theme.c
    src/settings.c
    src/media.c
    src/media_parse.c
    src/clay_impl.c)

# Version: CI passes e.g. -DADBUDDY_VERSION_STRING=1.2.0 (from a v1.2.0 tag) or
# 1.2.0-dev.42+abc1234; the numeric X.Y.Z part goes into the Windows VERSIONINFO.
set(ADBUDDY_VERSION_STRING "${PROJECT_VERSION}" CACHE STRING "Version string shown by --version and embedded in the executable")
set(ADBUDDY_BUILD_NUMBER 0 CACHE STRING "Fourth component of the Windows file version")
if(ADBUDDY_VERSION_STRING MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)")
    set(ADBUDDY_VER_MAJOR ${CMAKE_MATCH_1})
    set(ADBUDDY_VER_MINOR ${CMAKE_MATCH_2})
    set(ADBUDDY_VER_PATCH ${CMAKE_MATCH_3})
else()
    message(FATAL_ERROR "ADBUDDY_VERSION_STRING must start with MAJOR.MINOR.PATCH (got '${ADBUDDY_VERSION_STRING}')")
endif()
message(STATUS "ADBuddy version: ${ADBUDDY_VERSION_STRING}")

if(WIN32)
    list(APPEND ADBUDDY_SOURCES src/platform_win32.c src/dragout_win32.c src/video_mf.c)
    enable_language(RC)
    set(ADBUDDY_ICON_FILE "${CMAKE_CURRENT_SOURCE_DIR}/assets/adbuddy.ico")
    configure_file(assets/adbuddy.rc.in ${ADBUDDY_GEN_DIR}/adbuddy.rc @ONLY)
    list(APPEND ADBUDDY_SOURCES ${ADBUDDY_GEN_DIR}/adbuddy.rc)
else()
    list(APPEND ADBUDDY_SOURCES src/platform_posix.c src/dragout_x11.c src/video_gst.c)
endif()

add_executable(adbuddy ${ADBUDDY_SOURCES})
add_dependencies(adbuddy adbuddy_assets)
set_target_properties(adbuddy PROPERTIES OUTPUT_NAME "adbuddy")
target_include_directories(adbuddy PRIVATE src vendor/clay ${ADBUDDY_GEN_DIR})
target_link_libraries(adbuddy PRIVATE raylib adbuddy_miniz)
target_compile_definitions(adbuddy PRIVATE ADBUDDY_VERSION="${ADBUDDY_VERSION_STRING}")

if(MSVC)
    target_compile_options(adbuddy PRIVATE /W3 /utf-8)
    target_compile_definitions(adbuddy PRIVATE _CRT_SECURE_NO_WARNINGS)
    if(ADBUDDY_WARNINGS_AS_ERRORS)
        target_compile_options(adbuddy PRIVATE /WX)
    endif()
else()
    target_compile_options(adbuddy PRIVATE -Wall -Wextra -Wno-missing-field-initializers
        $<$<C_COMPILER_ID:GNU>:-Wno-format-truncation>)
    if(ADBUDDY_WARNINGS_AS_ERRORS)
        target_compile_options(adbuddy PRIVATE -Werror)
    endif()
endif()

if(WIN32)
    set_target_properties(adbuddy PROPERTIES WIN32_EXECUTABLE TRUE OUTPUT_NAME "ADBuddy")
    target_link_libraries(adbuddy PRIVATE ws2_32 shell32 ole32 uuid advapi32 winmm)
    if(MSVC)
        # keep a plain main() entry point for the GUI subsystem
        target_link_options(adbuddy PRIVATE /ENTRY:mainCRTStartup)
    else()
        # zig cc ignores -mwindows; be explicit so no console window appears
        target_link_options(adbuddy PRIVATE -Wl,--subsystem,windows)
    endif()
else()
    find_package(Threads REQUIRED)
    target_link_libraries(adbuddy PRIVATE Threads::Threads m ${CMAKE_DL_LIBS})
    if(ADBUDDY_HEADLESS)
        target_compile_definitions(adbuddy PRIVATE ADBUDDY_NO_X11)
    else()
        find_package(X11)
        if(X11_FOUND)
            target_include_directories(adbuddy PRIVATE ${X11_INCLUDE_DIR})
            target_link_libraries(adbuddy PRIVATE ${X11_LIBRARIES})
        else()
            message(WARNING "Xlib not found: dragging files out of the window will be disabled")
            target_compile_definitions(adbuddy PRIVATE ADBUDDY_NO_X11)
        endif()
    endif()
endif()

install(TARGETS adbuddy RUNTIME DESTINATION bin)
if(UNIX AND NOT APPLE)
    install(FILES assets/adbuddy.desktop DESTINATION share/applications)
    install(FILES assets/adbuddy.png DESTINATION share/icons/hicolor/256x256/apps)
endif()

# ---------------------------------------------------------------------------
# Tests:  ctest --test-dir build --output-on-failure
# ---------------------------------------------------------------------------
option(ADBUDDY_BUILD_TESTS "Build the unit tests" ON)
if(ADBUDDY_BUILD_TESTS AND NOT CMAKE_CROSSCOMPILING)
    enable_testing()
    if(WIN32)
        set(ADBUDDY_TEST_PLATFORM src/platform_win32.c)
    else()
        set(ADBUDDY_TEST_PLATFORM src/platform_posix.c)
    endif()
    add_executable(test_util tests/test_util.c src/util.c src/media_parse.c src/settings.c ${ADBUDDY_TEST_PLATFORM})
    target_include_directories(test_util PRIVATE src vendor/clay)
    if(WIN32)
        target_link_libraries(test_util PRIVATE shell32 ole32 uuid advapi32)
    else()
        target_link_libraries(test_util PRIVATE Threads::Threads)
    endif()
    add_test(NAME unit_util COMMAND test_util)

    # The end-to-end suite drives the real UI through scripted input against a
    # fake adb server; it needs the headless build and python3.
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(ADBUDDY_HEADLESS AND Python3_FOUND)
        add_test(NAME e2e
                 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_e2e.py
                         $<TARGET_FILE:adbuddy> --out ${CMAKE_CURRENT_BINARY_DIR}/e2e)
        set_tests_properties(e2e PROPERTIES TIMEOUT 600)
    endif()
endif()
