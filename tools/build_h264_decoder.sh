#!/usr/bin/env bash
# Builds the H.264 decoder that ships with ADBuddy: FFmpeg's libavcodec with
# only the H.264 decoder enabled, with libavutil folded in, as ONE shared
# library that ADBuddy loads at runtime (LGPL-2.1: it stays a separate,
# replaceable library - see assets/NOTICE-ffmpeg.txt).
#
#   tools/build_h264_decoder.sh TARGET FFMPEG_SRC OUT_DIR
#
#   TARGET      linux-x86_64 | linux-i386 | windows-x86_64 | windows-x86
#   FFMPEG_SRC  FFmpeg source tree (git clone --depth 1 -b n8.1.4 https://github.com/FFmpeg/FFmpeg)
#   OUT_DIR     receives libadbuddy-h264.so (Linux) or adbuddy-h264.dll (Windows)
#
# Environment:
#   CC      Linux compiler (default: cc; linux-i386 adds -m32)
#   ZIG     zig command used for Windows (default: "python3 -m ziglang")
#   ASM=0   build without x86 assembly (no nasm needed; decoding is ~2x slower).
#           Default: with assembly, except linux-i386 (see below)
#   JOBS    parallel jobs (default: nproc)
set -euo pipefail

TARGET=${1:?target}
SRC=$(cd "${2:?ffmpeg source}" && pwd)
OUT=$(mkdir -p "${3:?out dir}" && cd "$3" && pwd)
JOBS=${JOBS:-$(nproc)}
WORK=$(mktemp -d "${TMPDIR:-/tmp}/adbuddy-h264.XXXXXX")
trap 'rm -rf "$WORK"' EXIT

common=(
    --disable-everything --disable-autodetect --disable-programs --disable-doc
    --disable-avdevice --disable-avformat --disable-avfilter --disable-swscale --disable-swresample
    --disable-network --disable-debug --disable-shared --enable-static
    --enable-decoder=h264
)
# 32-bit x86 Linux: FFmpeg's assembly is not position independent there, and a
# library with text relocations is refused by SELinux systems - so no assembly
# by default (the C decoder is fast enough for a phone screen).
asm=${ASM:-}
[ -z "$asm" ] && { [ "$TARGET" = linux-i386 ] && asm=0 || asm=1; }
[ "$asm" = 0 ] && common+=(--disable-x86asm)
# (its inline assembly, e.g. in the CABAC decoder, has text relocations too)
[ "$TARGET" = linux-i386 ] && [ -z "${ASM:-}" ] && common+=(--disable-inline-asm)

case "$TARGET" in
  linux-x86_64|linux-i386)
    cc=${CC:-cc}
    extra=(--enable-pic)
    if [ "$TARGET" = linux-i386 ]; then
        extra+=(--arch=x86_32 --target-os=linux --enable-cross-compile --extra-cflags=-m32 --extra-ldflags=-m32)
        cc="$cc -m32"
    fi
    (cd "$WORK" && "$SRC/configure" "${common[@]}" "${extra[@]}" --cc="${CC:-cc}" --enable-pthreads) >"$WORK/configure.log" 2>&1 \
        || { tail -40 "$WORK/configure.log"; tail -60 "$WORK/ffbuild/config.log" 2>/dev/null; exit 1; }
    make -C "$WORK" -j"$JOBS" libavcodec/libavcodec.a libavutil/libavutil.a >"$WORK/make.log" 2>&1 || { tail -60 "$WORK/make.log"; exit 1; }
    cat >"$WORK/exports.map" <<'EOF'
{ global: av*; local: *; };
EOF
    $cc -shared -o "$OUT/libadbuddy-h264.so" -Wl,-soname,libadbuddy-h264.so -Wl,-Bsymbolic -Wl,--version-script="$WORK/exports.map" \
        -Wl,-z,noexecstack -Wl,--whole-archive "$WORK/libavcodec/libavcodec.a" "$WORK/libavutil/libavutil.a" -Wl,--no-whole-archive \
        -lm -lpthread -s
    lib="$OUT/libadbuddy-h264.so"
    ;;
  windows-x86_64|windows-x86)
    zig=${ZIG:-python3 -m ziglang}
    if [ "$TARGET" = windows-x86_64 ]; then triple=x86_64-windows-gnu; arch=x86_64; else triple=x86-windows-gnu; arch=x86_32; fi
    # FFmpeg's configure wants single-word tools
    # (zig's linker rejects the --pic-executable flag configure adds for mingw
    # executables; it only matters for configure's own test programs)
    {
        echo '#!/usr/bin/env bash'
        echo 'args=()'
        echo 'for a in "$@"; do case "$a" in *--pic-executable*) ;; *) args+=("$a") ;; esac; done'
        echo "exec $zig cc -target $triple \"\${args[@]}\""
    } >"$WORK/zig-cc"
    printf '#!/bin/sh\nexec %s ar "$@"\n' "$zig" >"$WORK/zig-ar"
    printf '#!/bin/sh\nexec %s ranlib "$@"\n' "$zig" >"$WORK/zig-ranlib"
    chmod +x "$WORK/zig-cc" "$WORK/zig-ar" "$WORK/zig-ranlib"
    (cd "$WORK" && "$SRC/configure" "${common[@]}" --enable-cross-compile --target-os=mingw32 --arch=$arch \
        --cc="$WORK/zig-cc" --ar="$WORK/zig-ar" --ranlib="$WORK/zig-ranlib" --nm="nm -g" --enable-w32threads) >"$WORK/configure.log" 2>&1 \
        || { tail -40 "$WORK/configure.log"; tail -60 "$WORK/ffbuild/config.log" 2>/dev/null; exit 1; }
    make -C "$WORK" -j"$JOBS" libavcodec/libavcodec.a libavutil/libavutil.a >"$WORK/make.log" 2>&1 || { tail -60 "$WORK/make.log"; exit 1; }
    # export the public av* functions only
    nm -g --defined-only "$WORK/libavcodec/libavcodec.a" "$WORK/libavutil/libavutil.a" 2>/dev/null |
        awk '$2 ~ /^[TD]$/ { s = $3; sub(/^_/, "", s); if (s ~ /^av/) print s }' | sort -u >"$WORK/syms"   # (x86: drop the C underscore)
    { echo "LIBRARY adbuddy-h264.dll"; echo "EXPORTS"; cat "$WORK/syms"; } >"$WORK/exports.def"
    "$WORK/zig-cc" -shared -o "$OUT/adbuddy-h264.dll" "$WORK/exports.def" \
        -Wl,--whole-archive "$WORK/libavcodec/libavcodec.a" "$WORK/libavutil/libavutil.a" -Wl,--no-whole-archive -lbcrypt -s
    rm -f "$OUT/adbuddy-h264.lib" "$OUT/adbuddy-h264.pdb"
    lib="$OUT/adbuddy-h264.dll"
    ;;
  *) echo "unknown target $TARGET" >&2; exit 2 ;;
esac

echo "FFmpeg $(cat "$SRC/RELEASE" 2>/dev/null || echo '?') for $TARGET:"
grep -hE '^#define (ARCH_X86_(32|64)|HAVE_X86ASM|HAVE_INLINE_ASM|HAVE_W32THREADS|HAVE_PTHREADS|CONFIG_H264_DECODER) ' "$WORK/config.h" | sed 's/^#define /  /'
if [ "${TARGET%%-*}" = linux ] && readelf -d "$lib" | grep -q TEXTREL; then
    echo "error: $lib has text relocations (SELinux systems refuse to load it); build with ASM=0" >&2
    exit 1
fi
ls -l "$lib"
