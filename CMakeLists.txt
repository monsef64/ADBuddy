cmake_minimum_required(VERSION 3.16)
project(ADBuddy VERSION 1.0.0 LANGUAGES C CXX)   # C++ only for the bundled HarfBuzz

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
# file|symbol pairs. Noto fonts for scripts Roboto does not cover (OFL, see
# assets/LICENSE-Noto-OFL.txt); Chinese / Japanese / Korean come from the system's
# fonts, plus (on Linux, where a desktop may have none) a small subset with the
# interface strings (NotoSansCJK-UI-Subset.otf). Windows always has YaHei / Meiryo /
# Malgun Gothic, so the download stays smaller there.
if(WIN32)
    set(ADBUDDY_BUNDLE_CJK_DEFAULT OFF)
else()
    set(ADBUDDY_BUNDLE_CJK_DEFAULT ON)
endif()
option(ADBUDDY_BUNDLE_CJK "Embed the CJK subset font (interface strings only)" ${ADBUDDY_BUNDLE_CJK_DEFAULT})
set(ADBUDDY_EMBEDDED
    "assets/Roboto-Regular.ttf|font_roboto_regular"
    "assets/Roboto-Medium.ttf|font_roboto_medium"
    "assets/NotoSansArabicUI-Regular.ttf|font_arabic_regular"
    "assets/NotoSansArabicUI-Medium.ttf|font_arabic_medium"
    "assets/NotoSansHebrew-Regular.ttf|font_hebrew_regular"
    "assets/NotoSansHebrew-Medium.ttf|font_hebrew_medium"
    "assets/NotoSansDevanagariUI-Regular.ttf|font_devanagari_regular"
    "assets/NotoSansBengaliUI-Regular.ttf|font_bengali_regular"
    "assets/NotoSansTamilUI-Regular.ttf|font_tamil_regular"
    "assets/NotoSansTamilUI-Medium.ttf|font_tamil_medium"
    "assets/NotoSansThai-Regular.ttf|font_thai_regular"
    "assets/NotoSansThai-Medium.ttf|font_thai_medium"
    "assets/adbuddy-64.png|icon_png")
if(ADBUDDY_BUNDLE_CJK)
    list(APPEND ADBUDDY_EMBEDDED "assets/NotoSansCJK-UI-Subset.otf|font_cjk_subset")
endif()
set(ADBUDDY_EMBED_INPUTS "")
set(ADBUDDY_EMBED_NAMES "")
set(ADBUDDY_FONTS "")
foreach(pair IN LISTS ADBUDDY_EMBEDDED)
    string(REPLACE "|" ";" parts "${pair}")
    list(GET parts 0 file)
    list(GET parts 1 sym)
    list(APPEND ADBUDDY_FONTS ${CMAKE_CURRENT_SOURCE_DIR}/${file})
    string(APPEND ADBUDDY_EMBED_INPUTS "|${CMAKE_CURRENT_SOURCE_DIR}/${file}")
    string(APPEND ADBUDDY_EMBED_NAMES "|${sym}")
endforeach()
string(SUBSTRING "${ADBUDDY_EMBED_INPUTS}" 1 -1 ADBUDDY_EMBED_INPUTS)
string(SUBSTRING "${ADBUDDY_EMBED_NAMES}" 1 -1 ADBUDDY_EMBED_NAMES)
add_custom_command(
    OUTPUT  ${ADBUDDY_GEN_DIR}/assets_embedded.h
    COMMAND ${CMAKE_COMMAND} -E make_directory ${ADBUDDY_GEN_DIR}
    COMMAND ${CMAKE_COMMAND}
            "-DOUTPUT=${ADBUDDY_GEN_DIR}/assets_embedded.h"
            "-DINPUTS=${ADBUDDY_EMBED_INPUTS}"
            "-DNAMES=${ADBUDDY_EMBED_NAMES}"
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFiles.cmake
    DEPENDS ${ADBUDDY_FONTS} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFiles.cmake
    COMMENT "Embedding fonts and icon"
    VERBATIM)

# Translations: every lang/<code>.po -> po_<code> (e.g. po_pt_BR) in lang_embedded.h
file(GLOB ADBUDDY_PO_FILES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/lang/*.po)
list(SORT ADBUDDY_PO_FILES)
set(ADBUDDY_PO_INPUTS "")
set(ADBUDDY_PO_NAMES "")
foreach(po IN LISTS ADBUDDY_PO_FILES)
    get_filename_component(code "${po}" NAME_WE)
    string(REPLACE "-" "_" sym "po_${code}")
    string(APPEND ADBUDDY_PO_INPUTS "|${po}")
    string(APPEND ADBUDDY_PO_NAMES "|${sym}")
endforeach()
string(SUBSTRING "${ADBUDDY_PO_INPUTS}" 1 -1 ADBUDDY_PO_INPUTS)
string(SUBSTRING "${ADBUDDY_PO_NAMES}" 1 -1 ADBUDDY_PO_NAMES)
add_custom_command(
    OUTPUT  ${ADBUDDY_GEN_DIR}/lang_embedded.h
    COMMAND ${CMAKE_COMMAND} -E make_directory ${ADBUDDY_GEN_DIR}
    COMMAND ${CMAKE_COMMAND}
            "-DOUTPUT=${ADBUDDY_GEN_DIR}/lang_embedded.h"
            "-DINPUTS=${ADBUDDY_PO_INPUTS}"
            "-DNAMES=${ADBUDDY_PO_NAMES}"
            -DCOMPRESS=ON
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFiles.cmake
    DEPENDS ${ADBUDDY_PO_FILES} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFiles.cmake
    COMMENT "Embedding translations"
    VERBATIM)
add_custom_target(adbuddy_assets DEPENDS ${ADBUDDY_GEN_DIR}/assets_embedded.h ${ADBUDDY_GEN_DIR}/lang_embedded.h)

# ---------------------------------------------------------------------------
# scrcpy server (device side of screen mirroring, Apache-2.0) -> scrcpy_server_embedded.h
# Given explicitly with -DADBUDDY_SCRCPY_SERVER=FILE, otherwise downloaded at
# configure time and verified against its SHA-256. Without it the app still
# builds; mirroring then looks for "scrcpy-server" next to the executable.
# ---------------------------------------------------------------------------
set(ADBUDDY_SCRCPY_VERSION "5.0.1" CACHE STRING "scrcpy server version (must match the protocol in src/mirror.c)")
set(ADBUDDY_SCRCPY_SHA256 "764eb6f79811d5211fe9df341120882ba9994c7a61b897d7bf3fb662e53bc536" CACHE STRING "SHA-256 of scrcpy-server-v<version>")
set(ADBUDDY_SCRCPY_SERVER "" CACHE FILEPATH "Local scrcpy-server file to embed (skips the download)")
option(ADBUDDY_DOWNLOAD_SCRCPY_SERVER "Download the scrcpy server when ADBUDDY_SCRCPY_SERVER is not set" ON)
option(ADBUDDY_REQUIRE_SCRCPY_SERVER "Fail the configure step if the scrcpy server is unavailable (release builds)" OFF)

set(ADBUDDY_SCRCPY_FILE "")
if(ADBUDDY_SCRCPY_SERVER)
    if(NOT EXISTS "${ADBUDDY_SCRCPY_SERVER}")
        message(FATAL_ERROR "ADBUDDY_SCRCPY_SERVER: ${ADBUDDY_SCRCPY_SERVER} does not exist")
    endif()
    set(ADBUDDY_SCRCPY_FILE "${ADBUDDY_SCRCPY_SERVER}")
elseif(ADBUDDY_DOWNLOAD_SCRCPY_SERVER)
    set(_scrcpy_dl "${CMAKE_CURRENT_BINARY_DIR}/scrcpy-server-v${ADBUDDY_SCRCPY_VERSION}")
    if(EXISTS "${_scrcpy_dl}")
        file(SHA256 "${_scrcpy_dl}" _scrcpy_have)
    endif()
    if(NOT _scrcpy_have STREQUAL ADBUDDY_SCRCPY_SHA256)
        message(STATUS "Downloading scrcpy-server v${ADBUDDY_SCRCPY_VERSION}")
        file(DOWNLOAD
            "https://github.com/Genymobile/scrcpy/releases/download/v${ADBUDDY_SCRCPY_VERSION}/scrcpy-server-v${ADBUDDY_SCRCPY_VERSION}"
            "${_scrcpy_dl}.part" STATUS _scrcpy_status TIMEOUT 120 TLS_VERIFY ON)
        list(GET _scrcpy_status 0 _scrcpy_code)
        set(_scrcpy_have "")
        if(_scrcpy_code EQUAL 0)
            file(SHA256 "${_scrcpy_dl}.part" _scrcpy_have)
        endif()
        if(_scrcpy_have STREQUAL ADBUDDY_SCRCPY_SHA256)
            file(RENAME "${_scrcpy_dl}.part" "${_scrcpy_dl}")
        else()
            file(REMOVE "${_scrcpy_dl}.part")
            message(WARNING "scrcpy-server download failed or did not match its SHA-256 (${_scrcpy_status})")
        endif()
    endif()
    if(_scrcpy_have STREQUAL ADBUDDY_SCRCPY_SHA256)
        set(ADBUDDY_SCRCPY_FILE "${_scrcpy_dl}")
    endif()
endif()
if(ADBUDDY_SCRCPY_FILE)
    message(STATUS "Embedding scrcpy server: ${ADBUDDY_SCRCPY_FILE}")
    add_custom_command(
        OUTPUT  ${ADBUDDY_GEN_DIR}/scrcpy_server_embedded.h
        COMMAND ${CMAKE_COMMAND} -E make_directory ${ADBUDDY_GEN_DIR}
        COMMAND ${CMAKE_COMMAND}
                "-DOUTPUT=${ADBUDDY_GEN_DIR}/scrcpy_server_embedded.h"
                "-DINPUTS=${ADBUDDY_SCRCPY_FILE}"
                "-DNAMES=scrcpy_server"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFiles.cmake
        DEPENDS ${ADBUDDY_SCRCPY_FILE} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFiles.cmake
        COMMENT "Embedding the scrcpy server"
        VERBATIM)
    add_custom_target(adbuddy_scrcpy DEPENDS ${ADBUDDY_GEN_DIR}/scrcpy_server_embedded.h)
elseif(ADBUDDY_REQUIRE_SCRCPY_SERVER)
    message(FATAL_ERROR "The scrcpy server is required (ADBUDDY_REQUIRE_SCRCPY_SERVER) but unavailable")
else()
    message(WARNING "Building without the scrcpy server: screen mirroring needs a 'scrcpy-server' file next to the executable")
endif()

# ---------------------------------------------------------------------------
# miniz (vendored, compiled without our warning flags)
# ---------------------------------------------------------------------------
add_library(adbuddy_miniz STATIC vendor/miniz/miniz.c)
target_include_directories(adbuddy_miniz PUBLIC vendor/miniz)
target_compile_definitions(adbuddy_miniz PRIVATE _LARGEFILE64_SOURCE=1 _FILE_OFFSET_BITS=64)
set_target_properties(adbuddy_miniz PROPERTIES C_EXTENSIONS ON)

# Our own compile flags (vendored code is built without them)
function(adbuddy_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W3 /utf-8)
        target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
        if(ADBUDDY_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wno-missing-field-initializers
            $<$<C_COMPILER_ID:GNU>:-Wno-format-truncation>)
        if(ADBUDDY_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()

# Interface languages: the embedded (gzip-compressed) catalogs and the .po reader.
# A library of its own because the tests that use tr() need it too.
add_library(adbuddy_i18n STATIC src/i18n.c)
target_include_directories(adbuddy_i18n PUBLIC src PRIVATE ${ADBUDDY_GEN_DIR})
target_link_libraries(adbuddy_i18n PUBLIC adbuddy_miniz)
add_dependencies(adbuddy_i18n adbuddy_assets)
adbuddy_warnings(adbuddy_i18n)

# ---------------------------------------------------------------------------
# HarfBuzz (text shaping for Arabic, "Old MIT" licence). Only its single-file
# build src/harfbuzz.cc is compiled, trimmed with HB_TINY and without C++
# exceptions / RTTI, so it needs nothing from the C++ runtime and the app still
# links as plain C. Point FETCHCONTENT_SOURCE_DIR_HARFBUZZ at an unpacked
# release to build offline.
# ---------------------------------------------------------------------------
set(ADBUDDY_HARFBUZZ_VERSION "15.2.0" CACHE STRING "HarfBuzz release to fetch")
set(ADBUDDY_HARFBUZZ_SHA256 "4e0a74d85b38a5ade5e4556e00d07fbfb9fa6b0ef24816949d46518fea89e2df" CACHE STRING "SHA-256 of the HarfBuzz source tarball")
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
FetchContent_Declare(harfbuzz
    URL         https://codeload.github.com/harfbuzz/harfbuzz/tar.gz/refs/tags/${ADBUDDY_HARFBUZZ_VERSION}
    URL_HASH    SHA256=${ADBUDDY_HARFBUZZ_SHA256}
    SOURCE_SUBDIR do-not-add   # HarfBuzz's own CMake project is not used
)
FetchContent_MakeAvailable(harfbuzz)
add_library(adbuddy_harfbuzz STATIC ${harfbuzz_SOURCE_DIR}/src/harfbuzz.cc)
target_include_directories(adbuddy_harfbuzz PUBLIC ${harfbuzz_SOURCE_DIR}/src)
target_compile_definitions(adbuddy_harfbuzz PRIVATE HB_TINY)
set_target_properties(adbuddy_harfbuzz PROPERTIES CXX_STANDARD 11 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
                                                  CXX_VISIBILITY_PRESET hidden)
if(MSVC)
    target_compile_options(adbuddy_harfbuzz PRIVATE /GR- /EHs-c- /utf-8)
else()
    target_compile_options(adbuddy_harfbuzz PRIVATE -fno-exceptions -fno-rtti -fno-threadsafe-statics -w)
endif()

# stb_truetype from raylib (raylib keeps its copy static): Arabic glyphs by index
add_library(adbuddy_stbtt STATIC src/stbtt_impl.c)
target_include_directories(adbuddy_stbtt PRIVATE ${raylib_SOURCE_DIR}/src)
if(NOT MSVC)
    target_compile_options(adbuddy_stbtt PRIVATE -w)
endif()

# ---------------------------------------------------------------------------
# Application
# ---------------------------------------------------------------------------
set(ADBUDDY_SOURCES
    src/main.c
    src/ui.c
    src/renderer.c
    src/textlayout.c
    src/fontfind.c
    src/iconraster.c
    src/core.c
    src/install.c
    src/apps.c
    src/applist.c
    src/adbsetup.c
    src/adb.c
    src/util.c
    src/theme.c
    src/settings.c
    src/mirror.c
    src/yuv.c
    src/h264dec.c
    src/h264dec_av.c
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
    list(APPEND ADBUDDY_SOURCES src/platform_win32.c src/dragout_win32.c src/h264dec_mf.c)
    enable_language(RC)
    set(ADBUDDY_ICON_FILE "${CMAKE_CURRENT_SOURCE_DIR}/assets/adbuddy.ico")
    configure_file(assets/adbuddy.rc.in ${ADBUDDY_GEN_DIR}/adbuddy.rc @ONLY)
    list(APPEND ADBUDDY_SOURCES ${ADBUDDY_GEN_DIR}/adbuddy.rc)
else()
    list(APPEND ADBUDDY_SOURCES src/platform_posix.c src/dragout_x11.c)
endif()

add_executable(adbuddy ${ADBUDDY_SOURCES})
add_dependencies(adbuddy adbuddy_assets)
# HarfBuzz is C++ but uses no C++ runtime: link with the C driver (no libstdc++)
set_target_properties(adbuddy PROPERTIES OUTPUT_NAME "adbuddy" LINKER_LANGUAGE C)

# The H.264 decoder for screen mirroring: an H.264-only libavcodec built by
# tools/build_h264_decoder.sh (adbuddy-h264.dll / libadbuddy-h264.so). It is
# copied next to the executable, where ADBuddy looks for it at runtime. Without
# it, mirroring uses Media Foundation (Windows) or an installed FFmpeg (Linux).
set(ADBUDDY_H264_DECODER_LIB "" CACHE FILEPATH "Prebuilt H.264 decoder library to ship next to the executable")
if(ADBUDDY_H264_DECODER_LIB)
    if(NOT EXISTS "${ADBUDDY_H264_DECODER_LIB}")
        message(FATAL_ERROR "ADBUDDY_H264_DECODER_LIB does not exist: ${ADBUDDY_H264_DECODER_LIB}")
    endif()
    get_filename_component(ADBUDDY_H264_DECODER_NAME "${ADBUDDY_H264_DECODER_LIB}" NAME)
    add_custom_command(TARGET adbuddy POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${ADBUDDY_H264_DECODER_LIB}" "$<TARGET_FILE_DIR:adbuddy>/${ADBUDDY_H264_DECODER_NAME}"
        VERBATIM)
    if(WIN32)
        install(FILES "${ADBUDDY_H264_DECODER_LIB}" DESTINATION bin)
    else()
        install(FILES "${ADBUDDY_H264_DECODER_LIB}" DESTINATION lib/adbuddy)
    endif()
    message(STATUS "H.264 decoder: ${ADBUDDY_H264_DECODER_LIB}")
endif()
target_include_directories(adbuddy PRIVATE src vendor/clay ${ADBUDDY_GEN_DIR} ${raylib_SOURCE_DIR}/src)
target_link_libraries(adbuddy PRIVATE raylib adbuddy_i18n adbuddy_miniz adbuddy_harfbuzz adbuddy_stbtt)
target_compile_definitions(adbuddy PRIVATE ADBUDDY_VERSION="${ADBUDDY_VERSION_STRING}")
target_compile_definitions(adbuddy PRIVATE ADBUDDY_SCRCPY_VERSION="${ADBUDDY_SCRCPY_VERSION}")
if(ADBUDDY_BUNDLE_CJK)
    target_compile_definitions(adbuddy PRIVATE ADBUDDY_BUNDLE_CJK=1)
endif()
if(ADBUDDY_SCRCPY_FILE)
    add_dependencies(adbuddy adbuddy_scrcpy)
    target_compile_definitions(adbuddy PRIVATE ADBUDDY_HAVE_SCRCPY_SERVER=1)
endif()

adbuddy_warnings(adbuddy)

if(WIN32)
    set_target_properties(adbuddy PROPERTIES WIN32_EXECUTABLE TRUE OUTPUT_NAME "ADBuddy")
    target_link_libraries(adbuddy PRIVATE ws2_32 shell32 ole32 uuid advapi32 winmm winhttp)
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
    add_executable(test_util tests/test_util.c src/util.c src/applist.c src/adbsetup.c src/settings.c src/theme.c src/iconraster.c src/yuv.c ${ADBUDDY_TEST_PLATFORM})
    target_link_libraries(test_util PRIVATE adbuddy_i18n)
    target_include_directories(test_util PRIVATE src vendor/clay ${ADBUDDY_GEN_DIR})
    add_dependencies(test_util adbuddy_assets)
    if(WIN32)
        target_link_libraries(test_util PRIVATE shell32 ole32 uuid advapi32 winhttp)
    else()
        target_link_libraries(test_util PRIVATE Threads::Threads m)
    endif()
    add_test(NAME unit_util COMMAND test_util)

    # .po reader, plural rules, locale matching and every embedded catalog
    add_executable(test_i18n tests/test_i18n.c)
    target_link_libraries(test_i18n PRIVATE adbuddy_i18n)
    if(NOT CMAKE_VERSION VERSION_LESS 3.19)   # EmbedFiles.cmake can compress
        target_compile_definitions(test_i18n PRIVATE I18N_EXPECT_COMPRESSED=1)
    endif()
    add_test(NAME i18n COMMAND test_i18n)

    # Bidi ordering and shaping (HarfBuzz) with the bundled fonts

    add_executable(test_textlayout tests/test_textlayout.c src/textlayout.c)
    target_include_directories(test_textlayout PRIVATE src)
    target_link_libraries(test_textlayout PRIVATE adbuddy_harfbuzz)
    set_target_properties(test_textlayout PROPERTIES LINKER_LANGUAGE C)
    if(NOT WIN32)
        target_link_libraries(test_textlayout PRIVATE m)
    endif()
    add_test(NAME textlayout COMMAND test_textlayout ${CMAKE_CURRENT_SOURCE_DIR}/assets/NotoSansArabicUI-Regular.ttf ${CMAKE_CURRENT_SOURCE_DIR}/assets)

    # H.264 decoding through the OS decoder (skipped when none is installed)
    if(WIN32)
        add_executable(test_h264dec tests/test_h264dec.c src/h264dec.c src/h264dec_av.c src/h264dec_mf.c src/yuv.c)
        target_link_libraries(test_h264dec PRIVATE ole32 uuid)
    else()
        add_executable(test_h264dec tests/test_h264dec.c src/h264dec.c src/h264dec_av.c src/yuv.c)
        target_link_libraries(test_h264dec PRIVATE ${CMAKE_DL_LIBS})
    endif()
    target_include_directories(test_h264dec PRIVATE src)
    target_link_libraries(test_h264dec PRIVATE adbuddy_i18n)
    add_test(NAME h264dec COMMAND test_h264dec ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/mirror-360x640.h264pk)
    add_test(NAME h264dec_landscape COMMAND test_h264dec ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/mirror-640x360.h264pk)
    set_tests_properties(h264dec h264dec_landscape PROPERTIES SKIP_RETURN_CODE 77)

    # Screen mirroring sessions against the fake adb server (tools/fake_adb_server.py)
    if(WIN32)
        add_executable(test_mirror tests/test_mirror.c src/mirror.c src/adb.c src/util.c src/yuv.c src/h264dec.c src/h264dec_av.c src/h264dec_mf.c ${ADBUDDY_TEST_PLATFORM})
        target_link_libraries(test_mirror PRIVATE raylib ws2_32 shell32 ole32 uuid advapi32 winhttp)
    else()
        add_executable(test_mirror tests/test_mirror.c src/mirror.c src/adb.c src/util.c src/yuv.c src/h264dec.c src/h264dec_av.c ${ADBUDDY_TEST_PLATFORM})
        target_link_libraries(test_mirror PRIVATE raylib Threads::Threads m ${CMAKE_DL_LIBS})
    endif()
    target_include_directories(test_mirror PRIVATE src)
    target_link_libraries(test_mirror PRIVATE adbuddy_i18n)

    # The end-to-end suite drives the real UI through scripted input against a
    # fake adb server; it needs the headless build and python3.
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(ADBUDDY_HEADLESS AND Python3_FOUND)
        add_test(NAME e2e
                 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_e2e.py
                         $<TARGET_FILE:adbuddy> --out ${CMAKE_CURRENT_BINARY_DIR}/e2e)
        set_tests_properties(e2e PROPERTIES TIMEOUT 600)
    endif()
    if(Python3_FOUND)
        add_test(NAME mirror COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_mirror_test.py $<TARGET_FILE:test_mirror>)
        set_tests_properties(mirror PROPERTIES TIMEOUT 300)
    endif()
endif()
