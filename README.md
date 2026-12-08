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
- **Name already taken**: when a file or folder with the same name is already
  there, ADBuddy asks what to do and shows both sizes and dates (with a *newer*
  tag):
  - **Replace** overwrites it (**Merge** for a folder onto a folder: the files go
    into the existing folder);
  - **Auto-rename** keeps both: `photo.jpg` is saved as `photo (1).jpg`, then
    `photo (2).jpg`...;
  - **Rename** with a name you type (prefilled with the free name; Enter);
  - **Skip** (Esc) leaves that item, and **Cancel transfer** stops the whole copy.
  - With several clashes, *Do the same for the other N items* answers them all.
  Works both ways (uploads and downloads); a file can't replace a folder or the
  other way round, so those are auto-renamed instead.
- **Back / Forward** buttons (and Alt+← / Alt+→, or the mouse's side buttons
  over a pane) go to the previous / next folder of that pane, like a browser.
- **Storage** menu in the phone pane: **Internal storage** and, when inserted,
  the **SD card** (or a USB drive on OTG), with free space. Click one to open it.
- **Drives** menu in the computer pane: every mounted disk, USB stick, network
  share and CD/DVD (Windows drive letters; on Linux `/`, `/media`, `/run/media`,
  `/mnt` and network mounts), with free space. Click one to open it.
- Path bar with clickable breadcrumbs (Home › Downloads › example): click a
  folder to jump to it, or click the empty part of the bar to type a path.
- Smooth, frame-rate independent wheel scrolling.
- Multi-select (Ctrl/Shift+click, Ctrl+A), new folder, rename, delete (with
  confirmation), Upload/Download buttons and a context menu.
- Delete computer files too: **Del** moves them to the **Recycle Bin** (Windows)
  or the **Trash** (Linux, restorable from your file manager); **Shift+Del**
  deletes permanently. Both ask first. Drives without a Recycle Bin/Trash (USB
  sticks on Windows, network shares) are never emptied silently: ADBuddy
  reports it, and Shift+Del is then the way to delete.
- Transfer queue with per-file progress, speed and cancel.

**Phone screen (mirroring and control)**
- Click **Screen** in the header to see the phone's screen live and use it with
  the mouse and keyboard: click to tap, drag to swipe, wheel to scroll, right
  click for Back, and type straight into the phone. Ctrl+C / Ctrl+V copy and
  paste between the computer and the phone.
- Buttons for Back, Home, Recent apps, volume, power, notifications, rotate and
  turning the phone's display off while you keep using it here.
- The camera button saves a screenshot to `Pictures/ADBuddy`
  (`Screenshot_<phone>_<date>_<time>.png`). It is taken on the phone with
  `screencap`, so it is full resolution and lossless, not a frame of the
  compressed video stream.
- **In this window** (the default) docks the screen to the right of the file
  panes, with a draggable divider. **Separate window** opens it in its own
  window; the dock button there attaches it back to the main window. The choice
  is in Settings → *Phone screen*, and each window has a button to switch.
- Drop files on the phone screen: APK/XAPK files are installed, anything else is
  copied to `/sdcard/Download`.
- Uses the **scrcpy server** (v5.0.1, Apache-2.0) on the phone. It is embedded in
  ADBuddy and needs Android 5.0 or newer; nothing is installed on the phone.
  Video is H.264, decoded by the **FFmpeg** H.264 decoder that ships with ADBuddy
  (`adbuddy-h264.dll` / `libadbuddy-h264.so`, LGPL, see *H.264 decoder* below).
  If that file is missing, ADBuddy uses an installed FFmpeg (Linux) or Media
  Foundation (Windows), and as a last resort screenshots a few times per second.
  `adbuddy --decoder` prints which decoder is in use.
- Quality presets: Low (800 px, 2 Mbit/s), Balanced (1280 px, 8 Mbit/s) and High
  (1920 px, 16 Mbit/s).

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

**Apps**
- The **Apps** tab (Ctrl+3) lists the apps installed on the phone with their
  names, packages and *System* / *Disabled* badges. **Show system apps** (off by
  default, remembered) adds the preinstalled ones. Type to search by name or
  package.
- Double-click (or Enter) **opens** an app on the phone. The row buttons and the
  right-click menu also **force stop**, open the phone's **app info** page,
  **save the APK** to the computer panel's folder (split apps go into a
  `<package>` folder with every APK), copy the package name, **disable / enable**,
  and **uninstall** (Del). Uninstall and disable ask first. System apps are removed
  for the phone's user only (`pm uninstall -k --user 0`), so they come back after
  a factory reset.
- The package list comes from `pm list packages`. App names are read on the
  phone by the embedded scrcpy server (`list_apps`), so nothing is installed and
  the list shows packages first, then fills in the names a moment later.

**Opening files**
- Double-click a file to open it with the system's **default app**: photos in
  your photo viewer, videos and music in your player, PDFs in your PDF reader,
  text in your editor, and so on (`ShellExecute` on Windows, `xdg-open` on
  Linux). Phone files are copied first, then opened the same way. The copies go
  to `%TEMP%\ADBuddy-opened` (Windows) or `~/.cache/adbuddy/opened` (Linux), stay
  available after ADBuddy closes, and are cleared after a week. APK/XAPK files
  on the computer are installed on the phone instead.

**First start**
- A short **setup helper** opens the first time ADBuddy runs, in three steps
  (Back / Next, Enter and Esc work too):
  1. **Language**: the system language or any of the 41 others, applied at once;
  2. **Theme**: system, light, dark, Mocha, Dracula or Solarized, previewed live;
  3. **adb**: if no adb is found, **Download** fetches the official Android SDK
     Platform-Tools from Google (`dl.google.com/android/repository`). ADBuddy reads
     Google's repository index, picks the newest stable release for your system,
     checks the download's size and SHA-1, unpacks it, tests `adb version` and
     starts using it right away. Nothing is installed system-wide: it goes to
     `~/.local/share/adbuddy/platform-tools` on Linux, and on Windows next to
     `ADBuddy.exe` (or `%LOCALAPPDATA%\ADBuddy\platform-tools` when that folder
     is read-only). The download shows its progress and can be cancelled. On Linux,
     the step also lists the package-manager command for Ubuntu / Debian / Mint,
     Fedora, Arch / Manjaro, openSUSE, Gentoo and Alpine in console-style,
     read-only, colour-highlighted boxes, with your own distribution first. Click
     a box to copy its command, then press **Check again**.
- **Done** saves `setup_done=1` and the helper never opens again on its own.
  Settings → adb → **Setup helper** opens it again. When adb is missing, the
  phone pane and Settings also offer **Get adb...**.

**Appearance and settings**
- Five themes: **Light**, **Dark**, **Catppuccin Mocha**, **Dracula** and
  **Solarized Light**, picked from preview cards in Settings. The header's
  sun / moon button flips between the light and dark theme you used last.
- By default (**System**) ADBuddy **follows the system theme** and
  switches live when it changes. Detection uses the Windows *apps use light theme*
  setting, or on Linux the XDG desktop portal, KDE, GNOME/gsettings, GTK settings
  and `GTK_THEME`. If the theme can't be detected, ADBuddy uses **light**.
- Theme changes animate: a circular **reveal** from the button you clicked, a
  **fade**, or off. The Windows title bar follows the theme.
- Icons are rasterized for the exact pixel size on screen, with strokes snapped
  to the pixel grid, so they stay sharp at every interface size.
- **Animations**: switching tabs slides the new page in, and the tab marker
  glides to it. Selection, hover, buttons and check boxes fade between states;
  scrolling is smooth. Settings → **Animations** turns all of it off, including
  the theme transition and the loading spinners (`ADBUDDY_ANIMATIONS=0|1`
  overrides it for one session).
- The **Settings** page (header tab or Ctrl+4) has theme, animations, transition,
  interface size, hidden files, phone screen, default install options and the
  adb path, plus version and settings-file information.
- **41 interface languages**: English, العربية, Български, বাংলা, Català, Čeština,
  Dansk, Deutsch, Ελληνικά, Español, فارسی, Suomi, Filipino, Français, עברית, हिन्दी,
  Hrvatski, Magyar, Bahasa Indonesia, Italiano, 日本語, 한국어, Bahasa Melayu, Norsk
  bokmål, Nederlands, Polski, Português (Brasil), Português (Portugal), Română,
  Русский, Slovenčina, Svenska, Kiswahili, தமிழ், ไทย, Türkçe, Українська, اردو,
  Tiếng Việt, 简体中文 and 繁體中文. ADBuddy starts in the **system language**
  (English when it isn't one of these), and **Settings → Language** switches it
  instantly, no restart needed. `--lang CODE` / `ADBUDDY_LANG` pick one for a single
  session.
- **Right-to-left languages** (Arabic, Persian, Urdu, Hebrew) mirror the whole
  window, the way Android and Windows do: the phone pane is on the left, and
  toolbars, menus, dialogs and text start from the right. Back/Forward arrows point
  the right way.
- **Text in any script** (file names, too) is shaped with **HarfBuzz** and put
  in the right order: joined Arabic letters, Indic vowel signs, Thai, and mixed
  right-to-left / left-to-right text with numbers and brackets handled. Small
  Noto fonts for Arabic, Hebrew, Devanagari, Bengali, Tamil and Thai are built in.
  Other scripts (Chinese, Japanese, Korean, Cyrillic extensions, Georgian, ...) use
  the computer's fonts: Microsoft YaHei / JhengHei, Yu Gothic / Meiryo, Malgun
  Gothic, Nirmala UI, Segoe UI on Windows, and fontconfig (Noto, Source Han, ...)
  on Linux. The Linux build also carries the CJK characters of its own interface,
  so Chinese, Japanese and Korean menus work even on a desktop without CJK fonts.
  Typing works in every language, in names and paths.
- **Only what's in use stays in memory.** The translations are stored compressed
  in the program (≈ 420 KB for all 40); only the chosen language is unpacked, and
  one you switch away from is freed two seconds later. System fonts are
  memory-mapped rather than copied (a 16-20 MB CJK font costs only the pages of the
  glyphs on screen) and are closed again after 20 seconds unused, e.g. once you
  leave the language list in Settings, as is the cache of non-Latin glyphs.
- Settings are saved automatically to `%APPDATA%\ADBuddy\settings.ini` on Windows
  and `~/.config/adbuddy/settings.ini` on Linux (or `$XDG_CONFIG_HOME`).

**Devices**
- The device picker lists every connected device. It refreshes 4× a second and
  shows unauthorized/offline devices with a hint.
- With two or more phones connected, the phone pane gets a tab per phone
  (Ctrl+Tab / Ctrl+Shift+Tab switch). Only the selected phone's files are shown,
  each phone keeps the folder you were in, and a docked phone screen follows the
  selected tab.
- If no adb server is running, ADBuddy starts one with `adb start-server`.

### Keyboard

| Key | Action |
| --- | --- |
| Ctrl+1 / Ctrl+2 / Ctrl+3 / Ctrl+4 | Files / Install / Apps / Settings page |
| Tab | Switch active pane |
| Ctrl+Tab / Ctrl+Shift+Tab | Next / previous phone (when several are connected) |
| ↑ ↓ PgUp PgDn Home End | Move selection |
| Enter / Backspace | Open folder / go up |
| Alt+← / Alt+→ | Back / forward (also the mouse's side buttons) |
| Ctrl+A | Select all |
| Ctrl+L | Edit the path |
| F2 | Rename |
| Del / Shift+Del | Delete (computer: to the Trash / Recycle Bin, or permanently) |
| F5 | Refresh |
| Ctrl+H | Show hidden files |
| Ctrl + / Ctrl − / Ctrl 0 | Zoom in / out / reset |

On the Apps tab: typing searches, ↑ ↓ PgUp PgDn pick an app, Enter opens it, Del
uninstalls it, Ctrl+C copies its package name, Esc clears the search, F5 reloads.

On the phone screen (after clicking it), keys go to the phone: letters and
symbols, Enter, Backspace, Delete, Tab, arrows, Home/End, PgUp/PgDn, Esc = Back,
Ctrl+C / Ctrl+X / Ctrl+V = copy / cut / paste through the computer's clipboard.
Click outside the screen to give the keyboard back to ADBuddy.


## Building

You need CMake ≥ 3.16 and a C99 compiler. ADBuddy itself is C; a C++11 compiler
from the same toolchain (`build-essential`, MinGW, MSVC and zig all include one)
builds only the bundled HarfBuzz text shaper. raylib 6.2 and HarfBuzz 15.2.0 are
downloaded automatically with `FetchContent`. Clay and miniz are vendored in
`vendor/`. The fonts in `assets/`, the translations in `lang/` and the app icon
are embedded into the executable at build time (no Python or gettext needed).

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
info. On first start the setup helper downloads adb from Google next to it. You
can also put `adb.exe` (with `AdbWinApi.dll`/`AdbWinUsbApi.dll`) there yourself,
or install Android platform-tools.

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

### H.264 decoder (screen mirroring)

Releases ship an H.264-only build of FFmpeg 8.1.4's libavcodec (with libavutil
folded in) as one library next to the executable: `adbuddy-h264.dll` on
Windows, `libadbuddy-h264.so` on Linux (`/usr/lib/adbuddy/` in the deb/rpm/pacman
packages and the AppImage). It's about 2 MB, LGPL-2.1, and loaded at run time.
Build it with `tools/build_h264_decoder.sh`, then pass it to CMake, which copies
it next to the executable:

```sh
git clone --depth 1 -b n8.1.4 https://github.com/FFmpeg/FFmpeg ffmpeg
tools/build_h264_decoder.sh linux-x86_64 ffmpeg h264dec     # needs nasm, or ASM=0
cmake -B build -DADBUDDY_H264_DECODER_LIB=$PWD/h264dec/libadbuddy-h264.so
# targets: linux-x86_64, linux-i386, windows-x86_64, windows-x86 (zig)
```

The decoder is looked up in this order: `$ADBUDDY_LIBAVCODEC`, the bundled
library (next to the executable, or `../lib/adbuddy/`), the system's
libavcodec (Linux; `h264` or `libopenh264` decoder), then Media Foundation
(Windows). `ADBUDDY_MIRROR_DECODER=ffmpeg|mf|none` restricts the choice.

### Build options

| Option | Default | |
| --- | --- | --- |
| `ADBUDDY_HEADLESS` | OFF | raylib memory platform + software renderer. Needs no display; used for screenshot/e2e tests |
| `ADBUDDY_WARNINGS_AS_ERRORS` | OFF | `-Werror` / `/WX` |
| `ADBUDDY_BUILD_TESTS` | ON | unit tests (skipped when cross-compiling) |
| `ADBUDDY_RAYLIB_TAG` | 6.2 | raylib git tag to fetch |
| `ADBUDDY_SCRCPY_SERVER` | – | local `scrcpy-server` file to embed (otherwise it is downloaded from the scrcpy release and checked against its SHA-256) |
| `ADBUDDY_DOWNLOAD_SCRCPY_SERVER` | ON | allow that download |
| `ADBUDDY_REQUIRE_SCRCPY_SERVER` | OFF | fail when the server is unavailable (release builds). Without it, mirroring looks for `scrcpy-server` next to the executable |
| `ADBUDDY_VERSION_STRING` | project version | version shown by `--version` and embedded in the `.exe` (must start with `X.Y.Z`) |
| `ADBUDDY_BUILD_NUMBER` | 0 | 4th field of the Windows file version |
| `ADBUDDY_H264_DECODER_LIB` | – | prebuilt H.264 decoder library (see above) to copy next to the executable and install |
| `ADBUDDY_HARFBUZZ_VERSION` | 15.2.0 | HarfBuzz release to fetch (checked against `ADBUDDY_HARFBUZZ_SHA256`); only its single-file `harfbuzz.cc` is compiled, as C++ without exceptions/RTTI, so the app still links as C with no C++ runtime |
| `ADBUDDY_BUNDLE_CJK` | ON (Linux), OFF (Windows) | embed `NotoSansCJK-UI-Subset.otf` (≈ 390 KB, only the CJK characters of the translations). Windows always has CJK fonts |
| `FETCHCONTENT_SOURCE_DIR_RAYLIB` | – | use a local raylib checkout (offline builds) |
| `FETCHCONTENT_SOURCE_DIR_HARFBUZZ` | – | use a local HarfBuzz source tree (offline builds) |

## Continuous integration and releases

`.github/workflows/build.yml` runs on every push and pull request:

| Job | Runner | Output |
| --- | --- | --- |
| Linux x86_64 | Ubuntu 22.04, gcc | `ADBuddy-<ver>-linux-x86_64` `.tar.gz` `.deb` `.rpm` `.pkg.tar.zst` `.AppImage` |
| Linux i386 | Ubuntu 22.04, gcc multilib | `ADBuddy-<ver>-linux-i386` (same five formats) |
| Windows x64 | Ubuntu, zig cross-compiler | `ADBuddy-<ver>-windows-x64.zip` |
| Windows x86 | Ubuntu, zig cross-compiler | `ADBuddy-<ver>-windows-x86.zip` |
| End-to-end tests | Ubuntu, headless build | screenshots artifact |

Each job builds with warnings as errors. The Linux jobs run the unit tests and
check that the binary has the right architecture. The Windows jobs check the PE
machine type, the GUI subsystem and the embedded version.

The Linux packages are built by `packaging/package-linux.sh`, using
[nfpm](https://nfpm.goreleaser.com) (`packaging/nfpm.yaml`) for .deb, .rpm and
pacman, and [appimagetool](https://github.com/AppImage/appimagetool) for the
AppImage. CI then tests each package: it installs the .deb on the runner, runs
the AppImage, and on x86_64 installs the .rpm in a Fedora container and the
pacman package in an Arch Linux container. Each install must run and report
the right version. The packages declare their X11/OpenGL libraries as
dependencies, and recommend adb (`adb` / `android-tools`) and xdg-utils. Each
platform job builds the H.264 decoder from the FFmpeg release tag (cached per
target), ships it in every package, and checks that the app loads it.

**Only if every job succeeds** does the *Publish release* job upload all
packages plus `SHA256SUMS.txt` to **Releases**:

- **Push a tag `vX.Y.Z`** to get a release called *ADBuddy X.Y.Z*, with
  auto-generated notes. Tags with a suffix, such as `v1.1.0-rc.1`, are marked
  as pre-releases.

  ```sh
  git tag v1.0.0 && git push origin v1.0.0
  ```
- **Every merge / push to `main`** publishes its own release, *ADBuddy
  X.Y.Z-dev.&lt;run&gt;* (tag `vX.Y.Z-dev.<run>`), marked as the latest release, with
  the merged pull requests in its notes. Older releases are kept.
- Other branches and pull requests keep the packages as workflow artifacts only.

## Installing on Linux

Download a package from **Releases**:

```sh
sudo apt install ./ADBuddy-*-linux-x86_64.deb        # Debian, Ubuntu, Mint
sudo dnf install ./ADBuddy-*-linux-x86_64.rpm        # Fedora (zypper on openSUSE)
sudo pacman -U ADBuddy-*-linux-x86_64.pkg.tar.zst    # Arch, Manjaro, EndeavourOS
chmod +x ADBuddy-*-linux-x86_64.AppImage && ./ADBuddy-*-linux-x86_64.AppImage
```

The packages put `adbuddy` in `/usr/bin` and add a menu entry and icon. The
32-bit (`i386`) packages are built the same way. All builds need glibc 2.35 or
later (Ubuntu 22.04, Debian 12, Fedora 36 or newer).

## Running

```
adbuddy [--adb PATH] [--theme THEME] [--lang CODE] [--size WxH] [--mirror SERIAL] [--version] [--help]
```

`--lang` takes a language code (`en`, `fr`, `ar`, `pt-BR`, `zh-TW`, ...) or
`system`, for that session only. Otherwise the language set in Settings is used,
then the system language (`LANGUAGE` / `LC_ALL` / `LC_MESSAGES` / `LANG` on
Linux, the user's UI languages on Windows), then English.

`--theme` takes `system`, `light`, `dark`, `mocha`, `dracula` or `solarized` and
applies to that session only.

`--mirror SERIAL` opens only the phone screen of that device; this is what the
*Separate window* option runs. When you attach it back, it exits with code 3 and
the main window takes over.

| Environment variable | |
| --- | --- |
| `ADB` | path to the adb executable |
| `ADBUDDY_THEME` | `system`, `light`, `dark`, `mocha`, `dracula` or `solarized` for this session (like `--theme`; not saved) |
| `ADBUDDY_LANG` | interface language for this session (like `--lang`; not saved) |
| `ADBUDDY_CONFIG` | use this settings file instead of the default location |
| `ADBUDDY_SCALE` | UI scale factor, e.g. `1.25` (the default comes from the monitor DPI) |
| `ADBUDDY_ANIMATIONS` | `0` / `1`: animations off / on for this session (not saved) |
| `ANDROID_ADB_SERVER_PORT` | adb server port (default 5037) |
| `ADBUDDY_SCRCPY_SERVER` | use this scrcpy-server file instead of the embedded one |
| `ADBUDDY_LIBAVCODEC` | path of the libavcodec library to use for mirroring (instead of the bundled one) |
| `ADBUDDY_MIRROR_DECODER` | `ffmpeg` or `mf` (Windows) to use only that decoder; `none` for screenshots only |
| `ADBUDDY_MIRROR_DEBUG=1` | print the mirroring protocol log to stderr |
| `ADBUDDY_SETUP` | `1`: show the first-start setup helper now; `0`: never show it |
| `ADBUDDY_SDK_REPO` | download platform-tools from this repository URL instead of `https://dl.google.com/android/repository/` (tests) |

When adb is needed, it is looked up in this order: `--adb`, `$ADB`, the path set
in Settings, next to the
executable, `platform-tools/` next to the executable, the platform-tools
downloaded by the setup helper, `PATH`, then
`ANDROID_HOME`/`ANDROID_SDK_ROOT` (on Windows also
`%LOCALAPPDATA%\Android\Sdk`).

## Testing

```sh
cmake -B build-headless -DADBUDDY_HEADLESS=ON -DADBUDDY_WARNINGS_AS_ERRORS=ON
cmake --build build-headless -j
ctest --test-dir build-headless --output-on-failure
```

- **`unit_util`** (`tests/test_util.c`) tests the path, formatting, quoting and
  URI helpers, the `photo (1).jpg` numbering, the phone storage (`df` / `sm`) parser, the JPEG-orientation and GIF-delay parsers, the app list parsers (`pm list
  packages`, scrcpy's `list_apps`, package-name checks, search), the setup helper
  (SHA-1, Google's repository index, `adb version`, safe zip entries, Linux
  distribution detection) and the settings file (round-trip, session override,
  bad values).
- **`e2e`** (`tests/run_e2e.py`, headless builds only, needs Python 3) runs the
  real UI against a fake phone. Each scenario scripts mouse/keyboard input,
  takes screenshots and then checks the resulting files:
  1. browse, multi-select and drag photos to the computer (byte-identical, mtime kept);
  2. drop a file and a folder from the OS onto the phone;
  3. install an APK, an XAPK with OBB and a broken APK, then check temp cleanup;
  4. new folder, rename (F2), delete;
  5. small window, zoom and hidden files;
  6. theme: light when the system theme is unknown, switch to dark in Settings and
     with the header button, persisted across restarts, `ADBUDDY_THEME` override;
  7. double-click opens a photo, a PDF and a text file with the default app
     (recorded through `ADBUDDY_OPEN_LOG`), and a phone photo is copied to a
     temporary folder and opened;
  8. breadcrumbs (computer and phone), typing a path in the empty bar area, and
     wheel scrolling a long folder;
  9. phone screen docked in the main window: picture shown (portrait, then
     landscape after rotating), taps, typing, Enter, Back, Home, notifications,
     scrolling, dropping a file on it, and stopping;
  10. separate phone window: started from the setting, fills its window, and
     *attach* exits with code 3;
  11. drive picker with a test mount table (`ADBUDDY_MOUNTS`): open a drive and
     upload from it;
  12. deleting computer files: Del moves a file and a folder to the Trash (with
     the `.trashinfo` restore data), Shift+Del deletes permanently;
  13. two phones: device tabs, Ctrl+Tab, each phone keeps its folder;
  14. names already taken: auto-rename, typed rename + Enter, Esc = skip, replace,
     *do the same for the others*, folder merge, cancel, and a download onto an
     existing computer file;
  15. Back / Forward with the toolbar buttons, Alt+← / Alt+→ and the mouse's side
     buttons;
  16. storage menu: open the SD card of a phone that has one and copy from it;
  17. Arabic file names: shaped on screen and copied both ways byte-exact;
  18. languages: choose Français in Settings (saved), Arabic mirrors the window,
     and back to the system language;
  19. Apps tab: names from scrcpy's `list_apps`, search + Enter opens an app, save
     the APKs of a split app, *Show system apps* (saved), enable a disabled app from
     the menu, remove a system app for the user; a tab switch still moving 3 frames
     in, and shown at once with animations off.
  20. setup helper: a download whose SHA-1 doesn't match Google's index is refused
     and cleaned up; French + Dracula picked in the helper, adb downloaded from a
     fake repository into `~/.local/share/adbuddy/platform-tools` (executable),
     **Done** saved, and the helper not shown on the next start.
- **`i18n`** (`tests/test_i18n.c`) tests the `.po` parser (escapes, contexts,
  plurals, fuzzy entries), the plural formulas, locale matching (`pt_BR.UTF-8`,
  `zh_Hant`, `nb`/`no`, ...) and every embedded catalog: each string translated,
  printf conversions kept in order, the right number of plural forms, the catalogs
  stored compressed, and that a language switched away from is freed after its
  grace period (and kept when chosen again in time).
- **`textlayout`** (`tests/test_textlayout.c`) checks the bidirectional ordering
  (paragraph direction, numbers, neutrals, bracket pairs) and the HarfBuzz shaping
  of Arabic with the bundled font: joined letter forms, the lam-alef ligature,
  mirrored brackets and caret positions; plus Hebrew, Devanagari, Thai and CJK
  through the face list and the system-font fallback, the per-face usage clock and
  removing an idle face.
- **`h264dec`, `h264dec_landscape`** (`tests/test_h264dec.c`) decode the H.264
  fixtures in `tests/fixtures/` (made by `tools/make_mirror_fixture.py`) and check
  the colours and the bar position. They are skipped (code 77) when no decoder is
  installed.
- **`mirror`** (`tests/run_mirror_test.py`) runs full mirroring sessions against
  the fake phone: H.264 video, rotation, every control message, clipboard, the
  screenshot fallback and a server that fails to start.

  Screenshots and logs go to `--out DIR` (CTest uses `build-headless/e2e/`).

### Fake adb server

`tools/fake_adb_server.py` implements enough of the adb server/device protocol
to develop without a phone: `host:devices-l`, `host:transport`, the sync
service (`LIST/LIS2`, `STAT/STA2`, `SEND`, `RECV`), and `shell:` with the
`ls`/`mkdir`/`mv`/`rm`/`pm`/`am`/`monkey`/`getprop`/`df`/`sm` commands ADBuddy uses,
with a set of sample apps (user, system, disabled, split APKs). Files live in a
local directory. It also plays the phone side of screen mirroring: it starts a
fake scrcpy server that streams the H.264 test fixtures, logs every control
message, answers `screencap -p` for the screenshot fallback, and prints the app
names for `list_apps`.

```sh
python3 tools/fake_adb_server.py --root /tmp/fakephone --init --port 15037 -v &
ANDROID_ADB_SERVER_PORT=15037 ./build/adbuddy
```

Options: `--second-device`, `--sdcard` (an SD card at `/storage/3A21-1F0B`),
`--unauthorized-device`, `--no-v2` (old sync
protocol only), `--throttle BYTES_PER_SEC`, `--install-delay SEC`,
`--mirror-log FILE`, `--mirror-fail`, `--mirror-static`.

### Scripted input (`--sim`)

Developer flags: `--sim FILE` replays input, `--screenshot FILE --frames N`
saves a frame and exits. Each script line is `FRAME COMMAND [ARGS]`. `FRAME` is
absolute, or `+N` frames after the previous line.

```
10  moveto Row 1000003      # move the pointer to an element (Clay id name + index)
+2  click                   # also: move X Y, down, up, rclick, wheel DY
+1  key l ctrl              # key NAME [ctrl|shift|alt]; mods shift|none
+1  xback                   # mouse back / forward side buttons (also xforward)
+1  text /sdcard/Download   # type text
+1  key enter
+1  drop /path/to/file.apk  # simulate an OS file drop
+20 shot out.png
+1  quit
```

## Translations

The interface strings are English in the source, marked with `_("...")`,
`_n("one", "other", n)` (plurals) and `_c("context", "...")`. The catalogs are
standard gettext files: `lang/adbuddy.pot` and one `lang/<code>.po` per language,
so Poedit, Weblate or any `.po` editor works. ADBuddy reads them itself (no
libintl), with each language's plural rules.

```sh
python3 tools/i18n.py extract        # after changing strings in src/*.c
python3 tools/i18n.py update         # merge new / removed strings into every .po
python3 tools/i18n.py check --strict # untranslated strings, printf mismatches
python3 tools/i18n.py stats
```

To add a language: copy `adbuddy.pot` to `lang/<code>.po`, translate it, add a
line to the table in `src/i18n.c` (code, native name, English name,
right-to-left) and rebuild. If it uses CJK characters, re-run
`tools/make_cjk_subset.py`. Keep printf conversions (`%s`, `%d`) in the same order:
the Windows C runtime has no positional `%1$s`.

## Project layout

```
src/
  main.c             window, frame loop, CLI, --sim engine
  ui.c               all screens (Clay layout + interaction)
  renderer.c         Clay → raylib renderer, fonts, vector icons (cached atlas)
  iconraster.c       anti-aliased icon rasterizer (signed distance shapes)
  core.c             background workers: device polling, listings, transfers, installs
  adb.c              adb server protocol client (host services, sync v1/v2, shell)
  install.c          APK / XAPK installation
  adbsetup.c         first-start helper: platform-tools download from Google, distro commands
  apps.c, applist.c  Apps tab: app list, names, actions (workers) and the parsers
  dragout_*.c        dragging files out of the window (OLE on Windows, XDND on X11)
  platform_*.c       UTF-8 file system, threads, sockets, processes, HTTP downloads
  util.c             strings, paths, formatting
  theme.c            palettes (light, dark, Mocha, Dracula, Solarized), system theme watcher
  settings.c         settings.ini load/save
  i18n.c             languages, .po catalogs, plural rules, system language
  textlayout.c       bidirectional text + HarfBuzz shaping over several fonts
  fontfind.c         system fonts for scripts the bundled ones don't cover
  mirror.c           phone screen mirroring (scrcpy protocol client)
  h264dec*.c         H.264 decoding: bundled/system libavcodec (runtime-loaded), Media Foundation (Windows)
  yuv.c              YUV to RGBA conversion (auto-vectorised)
vendor/              clay.h (v0.14), miniz 3.0.2
lang/                adbuddy.pot + one .po per language
assets/              Roboto (Apache-2.0), Noto Sans subsets (OFL), icon, .rc, .desktop
cmake/               asset embedding, zig toolchain
tools/               fake adb server, icon generator, i18n.py, CJK font subsetter
tests/               unit + end-to-end tests
packaging/           Linux packages: nfpm.yaml (deb/rpm/pacman), package-linux.sh (+ AppImage)
```

## License

ADBuddy is released under the [MIT License](LICENSE), © 2026 monsef64.

Third-party components: Clay (zlib), raylib (zlib), miniz (MIT), Roboto
(Apache-2.0, see `assets/LICENSE-Roboto.txt`), Noto Sans Arabic UI / Hebrew / Devanagari UI / Bengali UI / Tamil UI / Thai and
Noto Sans CJK (SIL OFL 1.1, see
`assets/LICENSE-Noto-OFL.txt`), HarfBuzz ("Old MIT", see
`assets/LICENSE-HarfBuzz.txt`), stb_truetype (public domain / MIT, from raylib), scrcpy server (Apache-2.0, see
`assets/NOTICE-scrcpy.txt`), FFmpeg's H.264 decoder (LGPL-2.1-or-later, a separate
replaceable library, see `assets/NOTICE-ffmpeg.txt` and `assets/LICENSE-LGPL-2.1.txt`).
