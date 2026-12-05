# Build a 32-bit (i386) Linux binary on an x86_64 host with multilib gcc.
#
#   Debian/Ubuntu:
#     sudo dpkg --add-architecture i386 && sudo apt update
#     sudo apt install gcc-multilib libx11-dev:i386 libxrandr-dev:i386 libxinerama-dev:i386 \
#                      libxcursor-dev:i386 libxi-dev:i386 libxext-dev:i386 libgl-dev:i386
#   cmake -B build32 -DCMAKE_TOOLCHAIN_FILE=cmake/linux-i386.cmake
#   cmake --build build32
#
# CMAKE_SYSTEM_NAME is deliberately not set: an i386 binary runs natively on an
# x86_64 kernel, so this is not treated as cross-compiling and the tests still run.
set(CMAKE_C_FLAGS_INIT   "-m32")
set(CMAKE_CXX_FLAGS_INIT "-m32")
set(CMAKE_EXE_LINKER_FLAGS_INIT    "-m32")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-m32")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "-m32")
set(CMAKE_LIBRARY_ARCHITECTURE i386-linux-gnu)
set_property(GLOBAL PROPERTY FIND_LIBRARY_USE_LIB64_PATHS OFF)
# Make pkg-config (used by some find modules) report the i386 libraries.
set(ENV{PKG_CONFIG_LIBDIR} "/usr/lib/i386-linux-gnu/pkgconfig:/usr/share/pkgconfig")
