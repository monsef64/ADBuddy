#!/usr/bin/env bash
# Builds the Linux release packages from a compiled adbuddy executable:
#
#   ADBuddy-<version>-linux-<arch>.tar.gz        portable archive
#   ADBuddy-<version>-linux-<arch>.deb           Debian, Ubuntu, Mint, ...
#   ADBuddy-<version>-linux-<arch>.rpm           Fedora, openSUSE, RHEL, ...
#   ADBuddy-<version>-linux-<arch>.pkg.tar.zst   Arch Linux, Manjaro, EndeavourOS, ...
#   ADBuddy-<version>-linux-<arch>.AppImage      any distribution, no installation
#
# usage: packaging/package-linux.sh <adbuddy-binary> <version> <x86_64|i386> <out-dir>
#
# Needs `nfpm` (https://nfpm.goreleaser.com) and `appimagetool`
# (https://github.com/AppImage/appimagetool) on PATH, or set NFPM / APPIMAGETOOL.
# For a 32-bit AppImage set APPIMAGE_RUNTIME to the i686 type2 runtime file.
# Set ADBUDDY_H264_LIB to the H.264 decoder (libadbuddy-h264.so from
# tools/build_h264_decoder.sh) to ship it; without it, mirroring needs FFmpeg.
# Run from the repository root.
set -euo pipefail

bin=${1:?binary}; version=${2:?version}; arch=${3:?arch}; out=${4:?out dir}
NFPM=${NFPM:-nfpm}
APPIMAGETOOL=${APPIMAGETOOL:-appimagetool}

case "$arch" in
  x86_64) nfpm_arch=amd64; rpm_arch=x86_64; rpm_lib='()(64bit)'; appimage_arch=x86_64 ;;
  i386)   nfpm_arch=386;   rpm_arch=i686;   rpm_lib='';          appimage_arch=i686 ;;
  *) echo "unknown architecture: $arch" >&2; exit 2 ;;
esac

base="ADBuddy-$version-linux-$arch"
mkdir -p "$out"
out=$(cd "$out" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

h264=${ADBUDDY_H264_LIB:-}
if [ -n "$h264" ]; then
    [ -f "$h264" ] || { echo "ADBUDDY_H264_LIB not found: $h264" >&2; exit 1; }
    h264=$(cd "$(dirname "$h264")" && pwd)/$(basename "$h264")
fi

# stripped copy of the executable
cp "$bin" "$work/adbuddy"
strip "$work/adbuddy" 2>/dev/null || true
chmod 755 "$work/adbuddy"

# --- portable archive -------------------------------------------------------
mkdir -p "$work/$base"
cp "$work/adbuddy" assets/adbuddy.desktop assets/adbuddy.png README.md LICENSE assets/LICENSE-Roboto.txt assets/NOTICE-scrcpy.txt \
   assets/LICENSE-Noto-OFL.txt assets/LICENSE-HarfBuzz.txt "$work/$base/"
if [ -n "$h264" ]; then
    install -m755 "$h264" "$work/$base/libadbuddy-h264.so"   # found next to the executable
    cp assets/NOTICE-ffmpeg.txt assets/LICENSE-LGPL-2.1.txt "$work/$base/"
fi
tar -C "$work" -czf "$out/$base.tar.gz" "$base"

# --- deb / rpm / pacman (nfpm) ------------------------------------------------
export ADBUDDY_BIN="$work/adbuddy" ADBUDDY_VERSION="$version" NFPM_ARCH="$nfpm_arch" RPM_ARCH="$rpm_arch" RPM_LIB="$rpm_lib" ADBUDDY_H264_LIB="$h264"
# substitute ${VAR} ourselves: nfpm does not expand every field (e.g. rpm.arch)
python3 - packaging/nfpm.yaml "$work/nfpm.yaml" <<'EOF'
import os, re, sys
text = open(sys.argv[1]).read()
names = ("ADBUDDY_BIN", "ADBUDDY_VERSION", "NFPM_ARCH", "RPM_ARCH", "RPM_LIB", "ADBUDDY_H264_LIB")
if not os.environ.get("ADBUDDY_H264_LIB"):
    text = re.sub(r"\n *# h264 begin\n.*?\n *# h264 end\n", "\n", text, flags=re.S)
text = re.sub(r"\$\{(%s)\}" % "|".join(names), lambda m: os.environ[m.group(1)], text)
open(sys.argv[2], "w").write(text)
EOF
"$NFPM" package --config "$work/nfpm.yaml" --packager deb       --target "$out/$base.deb"
"$NFPM" package --config "$work/nfpm.yaml" --packager rpm       --target "$out/$base.rpm"
"$NFPM" package --config "$work/nfpm.yaml" --packager archlinux --target "$out/$base.pkg.tar.zst"

# --- AppImage -------------------------------------------------------------------
app="$work/ADBuddy.AppDir"
install -Dm755 "$work/adbuddy"          "$app/usr/bin/adbuddy"
install -Dm644 assets/adbuddy.desktop   "$app/usr/share/applications/adbuddy.desktop"
install -Dm644 assets/adbuddy.png       "$app/usr/share/icons/hicolor/256x256/apps/adbuddy.png"
install -Dm644 assets/adbuddy-64.png    "$app/usr/share/icons/hicolor/64x64/apps/adbuddy.png"
cp assets/adbuddy.desktop "$app/adbuddy.desktop"
cp assets/adbuddy.png "$app/adbuddy.png"
ln -s adbuddy.png "$app/.DirIcon"
ln -s usr/bin/adbuddy "$app/AppRun"
install -Dm644 LICENSE "$app/usr/share/doc/adbuddy/LICENSE"
install -Dm644 assets/LICENSE-Noto-OFL.txt "$app/usr/share/doc/adbuddy/LICENSE-Noto-OFL.txt"
install -Dm644 assets/LICENSE-HarfBuzz.txt "$app/usr/share/doc/adbuddy/LICENSE-HarfBuzz.txt"
if [ -n "$h264" ]; then   # usr/bin/../lib/adbuddy, like the deb/rpm layout
    install -Dm755 "$h264" "$app/usr/lib/adbuddy/libadbuddy-h264.so"
    install -Dm644 assets/NOTICE-ffmpeg.txt "$app/usr/share/doc/adbuddy/NOTICE-ffmpeg.txt"
    install -Dm644 assets/LICENSE-LGPL-2.1.txt "$app/usr/share/doc/adbuddy/LICENSE-LGPL-2.1.txt"
fi
runtime=()
if [ -n "${APPIMAGE_RUNTIME:-}" ]; then runtime=(--runtime-file "$APPIMAGE_RUNTIME"); fi
# APPIMAGE_EXTRACT_AND_RUN: appimagetool is itself an AppImage and CI has no FUSE
ARCH="$appimage_arch" APPIMAGE_EXTRACT_AND_RUN=1 VERSION="$version" \
  "$APPIMAGETOOL" --no-appstream "${runtime[@]}" "$app" "$out/$base.AppImage"
chmod 755 "$out/$base.AppImage"

ls -l "$out"
