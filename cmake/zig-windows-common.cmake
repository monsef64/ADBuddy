# Shared part of the zig Windows cross toolchains (zig-windows.cmake / zig-windows-x86.cmake).
# Expects ADBUDDY_ZIG_ARCH (x86_64 | x86) to be set by the including file.
set(CMAKE_SYSTEM_NAME Windows)
if(ADBUDDY_ZIG_ARCH STREQUAL "x86")
    set(CMAKE_SYSTEM_PROCESSOR x86)
    set(_zig_target x86-windows-gnu)
    set(_zig_rc_machine x86)
else()
    set(CMAKE_SYSTEM_PROCESSOR x86_64)
    set(_zig_target x86_64-windows-gnu)
    set(_zig_rc_machine x64)
endif()

set(_zig_dir ${CMAKE_CURRENT_LIST_DIR}/zig)
set(CMAKE_C_COMPILER   ${_zig_dir}/zig-cc)
set(CMAKE_CXX_COMPILER ${_zig_dir}/zig-c++)
set(CMAKE_AR           ${_zig_dir}/zig-ar CACHE FILEPATH "" FORCE)
set(CMAKE_RANLIB       ${_zig_dir}/zig-ranlib CACHE FILEPATH "" FORCE)
set(CMAKE_RC_COMPILER  ${_zig_dir}/zig-rc CACHE FILEPATH "" FORCE)
# CMake passes --target=<triple> to zig cc for every compile and link.
set(CMAKE_C_COMPILER_TARGET   ${_zig_target})
set(CMAKE_CXX_COMPILER_TARGET ${_zig_target})
set(CMAKE_RC_FLAGS_INIT "/:target ${_zig_rc_machine}")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
