#!/usr/bin/env python3
"""Screen mirroring test: runs tests/test_mirror.c against the fake adb server
(tools/fake_adb_server.py) and checks the control messages the fake phone got.

  run_mirror_test.py path/to/test_mirror

Modes: "full" (H.264 decoding; skipped when no decoder is installed),
"fallback" (screenshots, ADBUDDY_MIRROR_DECODER=none) and "fail" (the phone's
encoder fails; the server's error must reach the user)."""
import os
import socket
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SERIAL = "R5CW71XQ2LM"


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def run(exe, mode, tmp, extra_args=(), env_extra=None):
    port = free_port()
    log = os.path.join(tmp, f"mirror-{mode}.log")
    if os.path.exists(log):
        os.remove(log)
    srv = subprocess.Popen([sys.executable, os.path.join(ROOT, "tools", "fake_adb_server.py"), "--root", os.path.join(tmp, "phone"),
                            "--init", "--port", str(port), "--mirror-log", log, *extra_args],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    try:
        for _ in range(100):
            try:
                socket.create_connection(("127.0.0.1", port), 0.2).close()
                break
            except OSError:
                time.sleep(0.05)
        env = dict(os.environ)
        env.setdefault("ADBUDDY_SCRCPY_SERVER", os.path.join(tmp, "scrcpy-server"))
        env.update(env_extra or {})
        p = subprocess.run([exe, str(port), SERIAL, mode], env=env, capture_output=True, text=True, timeout=120)
        out = p.stdout + p.stderr
        time.sleep(0.3)
    finally:
        srv.terminate()
        srv_out = srv.communicate(timeout=10)[0]
    lines = open(log).read().splitlines() if os.path.exists(log) else []
    return p.returncode, out, lines, srv_out


def expect(lines, needle, failures, mode):
    if not any(needle in l for l in lines):
        failures.append(f"{mode}: the phone never got '{needle}'")


def check_session(mode, rc, out, lines, failures):
    if rc != 0:
        failures.append(f"{mode}: test_mirror exited with {rc}")
    for needle in ["start ", "audio=false", "tunnel_forward=true", "max_size=1024", "video_codec=h264", "control=true",
                   "touch action=0 x=180 y=160 size=360x640 pressure=65535",
                   "touch action=2 x=180 y=320 size=360x640",
                   "touch action=1 x=359 y=639 size=360x640 pressure=0",
                   "key action=0 code=3", "key action=1 code=3", "text Hello wörld", "scroll x=180 y=320 size=360x640 h=0 v=-2048",
                   "back action=0", "back action=1", "expand_notifications", "get_clipboard copy_key=1",
                   "set_clipboard paste=1 text=from the computer", "display_power on=0", "display_power on=1", "rotate",
                   "touch action=0 x=0 y=0 size=640x360", "stop"]:
        expect(lines, needle, failures, mode)
    if mode == "fallback":
        expect(lines, "video=false", failures, mode)


def main():
    exe = sys.argv[1]
    failures = []
    skipped = 0
    with tempfile.TemporaryDirectory() as tmp:
        with open(os.path.join(tmp, "scrcpy-server"), "wb") as fh:
            fh.write(b"PK\x03\x04 fake scrcpy server for tests")
        for mode, args, env in [("full", [], {}), ("fallback", [], {"ADBUDDY_MIRROR_DECODER": "none"}),
                                ("fail", ["--mirror-fail"], {})]:
            rc, out, lines, srv_out = run(exe, mode, tmp, args, env)
            print(f"--- {mode} (exit {rc})\n{out.strip()}")
            if mode == "full" and "fallback 1" in out:
                print("full: no H.264 decoder installed, skipped")
                skipped += 1
                continue
            if mode == "fail":
                if rc != 0:
                    failures.append(f"fail: test_mirror exited with {rc}")
            else:
                check_session(mode, rc, out, lines, failures)
            if failures:
                print("fake phone log:\n  " + "\n  ".join(lines))
                print("server output:\n" + srv_out[-3000:])
                break
    if failures:
        print("FAILED:\n  " + "\n  ".join(failures))
        return 1
    print("mirror tests passed" + (f" ({skipped} skipped)" if skipped else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())
