# Cross-compile ADBuddy for 64-bit Windows from Linux/macOS with zig (bundled clang + mingw-w64).
#   pip install ziglang        (or install zig from ziglang.org, or set ZIG=/path/to/zig)
#   cmake -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/zig-windows.cmake
#   cmake --build build-win
# For 32-bit Windows use cmake/zig-windows-x86.cmake instead.
set(ADBUDDY_ZIG_ARCH x86_64)
include(${CMAKE_CURRENT_LIST_DIR}/zig-windows-common.cmake)
