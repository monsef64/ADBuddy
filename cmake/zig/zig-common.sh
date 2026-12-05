# Locates zig: $ZIG, a zig on PATH, or the "ziglang" Python package.
if [ -n "$ZIG" ]; then ZIGCMD="$ZIG"
elif command -v zig >/dev/null 2>&1; then ZIGCMD="zig"
else ZIGCMD="python3 -m ziglang"
fi
