# Cross-compile ADBuddy for 32-bit Windows (x86) from Linux/macOS with zig.
#   cmake -B build-win32 -DCMAKE_TOOLCHAIN_FILE=cmake/zig-windows-x86.cmake
set(ADBUDDY_ZIG_ARCH x86)
include(${CMAKE_CURRENT_LIST_DIR}/zig-windows-common.cmake)
