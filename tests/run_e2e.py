#!/usr/bin/env python3
"""
End-to-end UI tests for ADBuddy.

Runs the headless build (cmake -DADBUDDY_HEADLESS=ON) against the fake adb server,
drives the UI with --sim scripts (mouse/keyboard/file-drop events) and checks the
resulting files on the fake phone and the local disk. Screenshots of every
scenario are written to the output directory.

  python3 tests/run_e2e.py build-headless/adbuddy [--out screenshots]
"""
import argparse
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
PORT = 15037

failures = []


def check(cond, msg):
    if cond:
        print("    ok  ", msg)
    else:
        print("    FAIL", msg)
        failures.append(msg)


def make_apk(path, payload=50000):
    with zipfile.ZipFile(path, "w") as z:
        z.writestr("AndroidManifest.xml", b"\x03\x00\x08\x00" + os.urandom(512))
        z.writestr("classes.dex", os.urandom(payload))


def make_xapk(path, tmp):
    base, split = os.path.join(tmp, "base.apk"), os.path.join(tmp, "split_config.arm64_v8a.apk")
    make_apk(base)
    make_apk(split)
    with zipfile.ZipFile(path, "w") as z:
        z.writestr("manifest.json", '{"package_name": "com.example.game", "name": "Game"}')
        z.write(base, "com.example.game.apk")
        z.write(split, "config.arm64_v8a.apk")
        z.writestr("Android/obb/com.example.game/main.3.com.example.game.obb", os.urandom(100000))


def wait_port(port, timeout=10):
    end = time.time() + timeout
    while time.time() < end:
        try:
            socket.create_connection(("127.0.0.1", port), 0.2).close()
            return True
        except OSError:
            time.sleep(0.1)
    return False


def run_app(binary, home, script, out, name, size="1280x800"):
    path = os.path.join(out, name + ".sim")
    with open(path, "w") as f:
        f.write(script.replace("$OUT", out).replace("$HOME", home))
    env = dict(os.environ, HOME=home, ANDROID_ADB_SERVER_PORT=str(PORT), ADBUDDY_SCALE="1")
    r = subprocess.run([binary, "--sim", path, "--size", size], env=env, cwd=out,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=300)
    errors = [l for l in r.stdout.decode(errors="replace").splitlines() if l.startswith("sim:") or "[clay]" in l]
    for e in errors:
        print("    !!  ", e)
    check(r.returncode == 0, f"{name}: app exited cleanly (rc={r.returncode})")
    check(not errors, f"{name}: no sim/clay errors")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("binary")
    ap.add_argument("--out", default=os.path.join(tempfile.gettempdir(), "adbuddy-e2e"))
    a = ap.parse_args()
    binary = os.path.abspath(a.binary)
    out = os.path.abspath(a.out)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)

    work = tempfile.mkdtemp(prefix="adbuddy-e2e-")
    home = os.path.join(work, "home")
    phone = os.path.join(work, "phone")
    for d in ("Downloads", "Documents", "Pictures"):
        os.makedirs(os.path.join(home, d))
    with open(os.path.join(home, "Pictures", "beach.jpg"), "wb") as f:
        f.write(os.urandom(300000))
    os.makedirs(os.path.join(home, "Music", "Album"))
    with open(os.path.join(home, "Music", "Album", "song.mp3"), "wb") as f:
        f.write(os.urandom(200000))
    make_apk(os.path.join(home, "Downloads", "app.apk"))
    make_xapk(os.path.join(home, "Downloads", "game.xapk"), work)
    with open(os.path.join(home, "Downloads", "broken.apk"), "wb") as f:
        f.write(b"not a zip" * 50)

    srv_log = open(os.path.join(out, "fake-adb.log"), "w")
    srv = subprocess.Popen([sys.executable, os.path.join(ROOT, "tools", "fake_adb_server.py"), "--root", phone, "--init",
                            "--port", str(PORT), "--install-delay", "0.3"], stdout=srv_log, stderr=subprocess.STDOUT)
    try:
        if not wait_port(PORT):
            print("fake adb server did not start")
            return 1
        sd = os.path.join(phone, "storage", "emulated", "0")

        # 1 -------------------------------------------------------------------
        print("[1] browse the phone, multi-select and drag photos to the computer")
        run_app(binary, home, """
10 key l ctrl
+2 text $HOME/Downloads
+1 key enter
+20 moveto Row 1000003
+1 click
+3 click
+30 moveto Row 1000000
+1 click
+3 click
+30 moveto Row 1000001
+1 click
+2 mods shift
+1 moveto Row 1000004
+1 click
+2 mods none
+5 shot $OUT/1-selected.png
+2 moveto Row 1000002
+1 down
+3 move 900 400
+3 move 300 400
+3 shot $OUT/1-dragging.png
+1 up
+150 shot $OUT/1-done.png
+1 quit
""", out, "1-pull")
        cam = os.path.join(sd, "DCIM", "Camera")
        names = sorted(os.listdir(cam))[1:5]
        got = [n for n in names if os.path.exists(os.path.join(home, "Downloads", n))]
        check(len(got) == 4, f"4 photos downloaded (got {len(got)})")
        same = bool(got) and all(open(os.path.join(cam, n), "rb").read() == open(os.path.join(home, "Downloads", n), "rb").read() for n in got)
        check(same, "downloaded files are byte-identical")
        if got:
            check(abs(os.path.getmtime(os.path.join(home, "Downloads", got[0])) - os.path.getmtime(os.path.join(cam, got[0]))) < 2,
                  "modification time preserved")

        # 2 -------------------------------------------------------------------
        print("[2] drop a file and a folder from the OS onto the phone panel")
        run_app(binary, home, """
10 moveto Row 1000005
+1 click
+3 click
+30 move 950 650
+1 drop $HOME/Pictures/beach.jpg
+0 drop $HOME/Music
+120 shot $OUT/2-uploaded.png
+1 quit
""", out, "2-push")
        check(os.path.exists(os.path.join(sd, "Download", "beach.jpg")), "beach.jpg uploaded into /sdcard/Download")
        check(os.path.exists(os.path.join(sd, "Download", "Music", "Album", "song.mp3")), "folder uploaded recursively")
        if os.path.exists(os.path.join(sd, "Download", "beach.jpg")):
            check(open(os.path.join(sd, "Download", "beach.jpg"), "rb").read() == open(os.path.join(home, "Pictures", "beach.jpg"), "rb").read(),
                  "uploaded file is byte-identical")

        # 3 -------------------------------------------------------------------
        print("[3] install APK / XAPK / broken APK from the Install tab")
        run_app(binary, home, """
10 key 2 ctrl
+5 move 400 200
+1 drop $HOME/Downloads/app.apk
+0 drop $HOME/Downloads/game.xapk
+0 drop $HOME/Downloads/broken.apk
+20 shot $OUT/3-installing.png
+260 shot $OUT/3-installed.png
+1 quit
""", out, "3-install")
        srv_log.flush()
        log = open(os.path.join(out, "fake-adb.log")).read()
        check("installed /data/local/tmp/adbuddy-" in log, "single APK installed with pm install")
        check("committed session" in log and "split_01.apk" in log, "XAPK installed as a multi-APK session")
        check(os.path.exists(os.path.join(sd, "Android", "obb", "com.example.game", "main.3.com.example.game.obb")), "OBB copied to Android/obb")
        leftovers = [n for n in os.listdir(os.path.join(phone, "data", "local", "tmp")) if n.startswith("adbuddy")]
        check(not leftovers, f"temporary files removed from /data/local/tmp ({leftovers})")

        # 4 -------------------------------------------------------------------
        print("[4] new folder, rename, delete on the phone")
        # "Tool 126" = phone pane (1) * 100 + ICON_FOLDER_PLUS (26): toolbar buttons have
        # stable element ids, so the test does not depend on pixel positions.
        run_app(binary, home, """
10 moveto Tool 126
+1 click
+3 text Trip photos
+3 shot $OUT/4-newfolder.png
+1 key enter
+40 key f2
+3 text Morocco 2026
+2 key enter
+40 shot $OUT/4-renamed.png
+1 quit
""", out, "4-folders")
        check(os.path.isdir(os.path.join(sd, "Morocco 2026")), "folder created and renamed to 'Morocco 2026'")
        check(not os.path.exists(os.path.join(sd, "Trip photos")), "old name 'Trip photos' is gone")

        # second run: select the folder (same order as the app: folders first, by name) and delete it
        entries = [e for e in os.listdir(sd) if not e.startswith(".")]
        entries.sort(key=lambda e: (not os.path.isdir(os.path.join(sd, e)), e.lower()))
        row = entries.index("Morocco 2026") if "Morocco 2026" in entries else 0
        run_app(binary, home, f"""
10 moveto Row {1000000 + row}
+1 click
+5 key delete
+3 shot $OUT/4-confirm-delete.png
+1 key enter
+40 shot $OUT/4-deleted.png
+1 quit
""", out, "4-delete")
        check(not os.path.exists(os.path.join(sd, "Morocco 2026")), "renamed folder was deleted after confirmation")
        check(os.path.isdir(os.path.join(sd, "DCIM")), "other folders untouched")

        # 5 -------------------------------------------------------------------
        print("[5] small window, zoom and hidden files")
        run_app(binary, home, """
10 key h ctrl
+3 key plus ctrl
+10 shot $OUT/5-small-zoomed.png
+1 quit
""", out, "5-layout", size="900x600")
    finally:
        srv.terminate()
        srv_log.close()
        shutil.rmtree(work, ignore_errors=True)

    print()
    print(f"screenshots: {out}")
    if failures:
        print(f"{len(failures)} check(s) FAILED")
        return 1
    print("all end-to-end checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
