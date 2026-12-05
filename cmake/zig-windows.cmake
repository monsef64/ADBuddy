# Cross-compile ADBuddy for Windows (x86_64) from Linux/macOS using zig's bundled clang + mingw-w64.
#   pip install ziglang        (or install zig from ziglang.org)
#   cmake -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/zig-windows.cmake
#   cmake --build build-win
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

set(_zig_dir ${CMAKE_CURRENT_LIST_DIR}/zig)
set(CMAKE_C_COMPILER   ${_zig_dir}/zig-cc)
set(CMAKE_CXX_COMPILER ${_zig_dir}/zig-c++)
set(CMAKE_AR           ${_zig_dir}/zig-ar CACHE FILEPATH "" FORCE)
set(CMAKE_RANLIB       ${_zig_dir}/zig-ranlib CACHE FILEPATH "" FORCE)
set(CMAKE_RC_COMPILER  ${_zig_dir}/zig-rc CACHE FILEPATH "" FORCE)
set(CMAKE_C_COMPILER_TARGET x86_64-windows-gnu)
set(CMAKE_CXX_COMPILER_TARGET x86_64-windows-gnu)

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
