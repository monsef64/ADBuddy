# ADBuddy

A small, native file manager and APK installer for Android phones, written in C.
It talks to the adb server directly over its socket protocol. It does not shell
out to `adb` for every operation and has no runtime dependencies beyond the OS.
The UI is built with [Clay](https://github.com/nicbarker/clay) and drawn with
[raylib](https://github.com/raysan5/raylib).

Runs on **Linux** (X11) and **Windows**.

## Features

**Files**
- Two panes: *This computer* and the phone. Each has breadcrumbs, quick-access
  chips (Downloads, DCIM, Pictures, ...), folders-first listing, a hidden-file
  toggle and a draggable scrollbar.
- **Drag and drop**:
  - drag phone files onto the computer pane (or into Explorer / your Linux file
    manager) to **download** them;
  - drag computer files onto the phone pane, or drop files and folders from the OS
    onto the window, to **upload** them.
  - Folders are copied recursively, and modification times are preserved.
- Multi-select (Ctrl/Shift+click, Ctrl+A), new folder, rename, delete (with
  confirmation), Upload/Download buttons and a context menu.
- Transfer queue with per-file progress, speed and cancel.

**Install APK**
- Drop `.apk` or `.xapk` files on the Install page, or onto the window while it's
  showing.
- `.xapk` bundles are unpacked with miniz. Split APKs are installed through a
  `pm install-create/-write/-commit` session, and OBB files are copied to
  `/sdcard/Android/obb/<package>/`.
- Options: replace existing (`-r`, on by default), allow downgrade (`-d`), grant
  runtime permissions (`-g`), allow test packages (`-t`).
- Shows clear pass/fail results with the `pm` error text (e.g.
  `INSTALL_PARSE_FAILED_NOT_APK`). Temporary files on the phone are always removed.

**Devices**
- The device picker lists every connected device. It refreshes 4× a second and
  shows unauthorized/offline devices with a hint.
- If no adb server is running, ADBuddy starts one with `adb start-server`.

### Keyboard

| Key | Action |
| --- | --- |
| Ctrl+1 / Ctrl+2 | Files / Install page |
| Tab | Switch active pane |
| ↑ ↓ PgUp PgDn Home End | Move selection |
| Enter / Backspace | Open folder / go up |
| Ctrl+A | Select all |
| Ctrl+L | Edit the path |
| F2 | Rename |
| Del | Delete |
| F5 | Refresh |
| Ctrl+H | Show hidden files |
| Ctrl + / Ctrl − / Ctrl 0 | Zoom in / out / reset |

## Building

You need CMake ≥ 3.16 and a C99 compiler. raylib 6.2 is downloaded automatically
with `FetchContent`. Clay and miniz are vendored in `vendor/`, and the Roboto
fonts and app icon are embedded into the executable at build time.

### Linux

```sh
# Debian/Ubuntu: sudo apt install build-essential cmake libx11-dev libxrandr-dev \
#                libxinerama-dev libxcursor-dev libxi-dev libgl1-mesa-dev
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/adbuddy
sudo cmake --install build      # optional: installs binary, .desktop file and icon
```

Only X11 is used, because dragging files *out* of the window needs Xlib/XDND.
It runs fine under XWayland. If Xlib headers aren't found, the build still
succeeds with drag-out disabled.

### Windows

Visual Studio (run from a *Developer Command Prompt*):

```bat
cmake -B build
cmake --build build --config Release
build\Release\ADBuddy.exe
```

MinGW-w64 / MSYS2:

```sh
cmake -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

The result is a single GUI-subsystem `ADBuddy.exe` with an icon and version
info. Put `adb.exe` (with `AdbWinApi.dll`/`AdbWinUsbApi.dll`) next to it, or
install Android platform-tools.

### Cross-compiling Windows from Linux (zig)

```sh
pip install ziglang            # or have `zig` on PATH, or set ZIG=/path/to/zig
cmake -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/zig-windows.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-win -j
# 32-bit Windows: -DCMAKE_TOOLCHAIN_FILE=cmake/zig-windows-x86.cmake
```

### 32-bit Linux (i386)

```sh
sudo dpkg --add-architecture i386 && sudo apt update
sudo apt install gcc-multilib g++-multilib libx11-dev:i386 libxrandr-dev:i386 libxinerama-dev:i386 \
                 libxcursor-dev:i386 libxi-dev:i386 libxext-dev:i386 libgl-dev:i386
cmake -B build32 -DCMAKE_TOOLCHAIN_FILE=cmake/linux-i386.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build32 -j
```

### Build options

| Option | Default | |
| --- | --- | --- |
| `ADBUDDY_HEADLESS` | OFF | raylib memory platform + software renderer. Needs no display; used for screenshot/e2e tests |
| `ADBUDDY_WARNINGS_AS_ERRORS` | OFF | `-Werror` / `/WX` |
| `ADBUDDY_BUILD_TESTS` | ON | unit tests (skipped when cross-compiling) |
| `ADBUDDY_RAYLIB_TAG` | 6.2 | raylib git tag to fetch |
| `ADBUDDY_VERSION_STRING` | project version | version shown by `--version` and embedded in the `.exe` (must start with `X.Y.Z`) |
| `ADBUDDY_BUILD_NUMBER` | 0 | 4th field of the Windows file version |
| `FETCHCONTENT_SOURCE_DIR_RAYLIB` | – | use a local raylib checkout (offline builds) |

## Continuous integration and releases

`.github/workflows/build.yml` runs on every push and pull request:

| Job | Runner | Output |
| --- | --- | --- |
| Linux x86_64 | Ubuntu 22.04, gcc | `ADBuddy-<ver>-linux-x86_64.tar.gz` |
| Linux i386 | Ubuntu 22.04, gcc multilib | `ADBuddy-<ver>-linux-i386.tar.gz` |
| Windows x64 | Ubuntu, zig cross-compiler | `ADBuddy-<ver>-windows-x64.zip` |
| Windows x86 | Ubuntu, zig cross-compiler | `ADBuddy-<ver>-windows-x86.zip` |
| End-to-end tests | Ubuntu, headless build | screenshots artifact |

Each job builds with warnings as errors. The Linux jobs run the unit tests and
check that the binary has the right architecture. The Windows jobs check the PE
machine type, the GUI subsystem and the embedded version.

**Only if every job succeeds** does the *Publish release* job upload the four
packages plus `SHA256SUMS.txt` to **Releases**:

- **Push a tag `vX.Y.Z`** to get a release called *ADBuddy X.Y.Z*, with
  auto-generated notes. Tags with a suffix, such as `v1.1.0-rc.1`, are marked
  as pre-releases.

  ```sh
  git tag v1.0.0 && git push origin v1.0.0
  ```
- **Push to `main`** to update the *continuous* pre-release (version
  `X.Y.Z-dev.<run>`), which is replaced on every push.
- Other branches and pull requests keep the packages as workflow artifacts only.

## Running

```
adbuddy [--adb PATH] [--size WxH] [--version] [--help]
```

| Environment variable | |
| --- | --- |
| `ADB` | path to the adb executable |
| `ADBUDDY_SCALE` | UI scale factor, e.g. `1.25` (the default comes from the monitor DPI) |
| `ANDROID_ADB_SERVER_PORT` | adb server port (default 5037) |

When adb is needed, it is looked up in this order: `--adb`, `$ADB`, next to the
executable, `platform-tools/` next to the executable, `PATH`, then
`ANDROID_HOME`/`ANDROID_SDK_ROOT` (on Windows also
`%LOCALAPPDATA%\Android\Sdk`).

## Testing

```sh
cmake -B build-headless -DADBUDDY_HEADLESS=ON -DADBUDDY_WARNINGS_AS_ERRORS=ON
cmake --build build-headless -j
ctest --test-dir build-headless --output-on-failure
```

- **`unit_util`** (`tests/test_util.c`) tests the path, formatting, quoting and
  URI helpers.
- **`e2e`** (`tests/run_e2e.py`, headless builds only, needs Python 3) runs the
  real UI against a fake phone. Each scenario scripts mouse/keyboard input,
  takes screenshots and then checks the resulting files:
  1. browse, multi-select and drag photos to the computer (byte-identical, mtime kept);
  2. drop a file and a folder from the OS onto the phone;
  3. install an APK, an XAPK with OBB and a broken APK, then check temp cleanup;
  4. new folder, rename (F2), delete;
  5. small window, zoom and hidden files.

  Screenshots and logs go to `--out DIR` (CTest uses `build-headless/e2e/`).

### Fake adb server

`tools/fake_adb_server.py` implements enough of the adb server/device protocol
to develop without a phone: `host:devices-l`, `host:transport`, the sync
service (`LIST/LIS2`, `STAT/STA2`, `SEND`, `RECV`), and `shell:` with the
`ls`/`mkdir`/`mv`/`rm`/`pm`/`getprop` commands ADBuddy uses. Files live in a
local directory.

```sh
python3 tools/fake_adb_server.py --root /tmp/fakephone --init --port 15037 -v &
ANDROID_ADB_SERVER_PORT=15037 ./build/adbuddy
```

Options: `--second-device`, `--unauthorized-device`, `--no-v2` (old sync
protocol only), `--throttle BYTES_PER_SEC`, `--install-delay SEC`.

### Scripted input (`--sim`)

Developer flags: `--sim FILE` replays input, `--screenshot FILE --frames N`
saves a frame and exits. Each script line is `FRAME COMMAND [ARGS]`. `FRAME` is
absolute, or `+N` frames after the previous line.

```
10  moveto Row 1000003      # move the pointer to an element (Clay id name + index)
+2  click                   # also: move X Y, down, up, rclick, wheel DY
+1  key l ctrl              # key NAME [ctrl|shift]; mods shift|none
+1  text /sdcard/Download   # type text
+1  key enter
+1  drop /path/to/file.apk  # simulate an OS file drop
+20 shot out.png
+1  quit
```

## Project layout

```
src/
  main.c             window, frame loop, CLI, --sim engine
  ui.c               all screens (Clay layout + interaction)
  renderer.c         Clay → raylib renderer, fonts, vector icons
  core.c             background workers: device polling, listings, transfers, installs
  adb.c              adb server protocol client (host services, sync v1/v2, shell)
  install.c          APK / XAPK installation
  dragout_*.c        dragging files out of the window (OLE on Windows, XDND on X11)
  platform_*.c       UTF-8 file system, threads, sockets, processes
  util.c             strings, paths, formatting
vendor/              clay.h (v0.14), miniz 3.0.2
assets/              Roboto (Apache-2.0), icon, .rc, .desktop
cmake/               asset embedding, zig toolchain
tools/               fake adb server, icon generator
tests/               unit + end-to-end tests
```

## License

Third-party components: Clay (zlib), raylib (zlib), miniz (MIT), Roboto
(Apache-2.0, see `assets/LICENSE-Roboto.txt`).
