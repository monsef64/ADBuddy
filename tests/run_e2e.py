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
import hashlib
import http.server
import threading
import re
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import struct
import zipfile
import zlib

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


def write_png(path, w, h, rgba):
    """Writes a solid-colour RGBA PNG (no third-party modules needed)."""
    row = b"\x00" + bytes(rgba) * w
    raw = row * h

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def read_png(path):
    """Minimal 8-bit RGB/RGBA PNG decoder for screenshots: returns (w, h, pixel(x, y))."""
    with open(path, "rb") as f:
        data = f.read()
    pos, idat, w, h, ctype = 8, b"", 0, 0, 6
    while pos < len(data):
        n, kind = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + n]
        if kind == b"IHDR":
            w, h, _, ctype = struct.unpack(">IIBB", body[:10])
        elif kind == b"IDAT":
            idat += body
        pos += 12 + n
    bpp = 4 if ctype == 6 else 3
    raw = zlib.decompress(idat)
    stride = w * bpp
    rows, prev = [], bytearray(stride)
    for y in range(h):
        ft = raw[y * (stride + 1)]
        cur = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a = cur[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if ft == 1:
                cur[i] = (cur[i] + a) & 255
            elif ft == 2:
                cur[i] = (cur[i] + b) & 255
            elif ft == 3:
                cur[i] = (cur[i] + ((a + b) >> 1)) & 255
            elif ft == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                cur[i] = (cur[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append(cur)
        prev = cur
    return w, h, lambda x, y: tuple(rows[y][x * bpp:x * bpp + 3])


def pixel(path, x, y):
    try:
        return read_png(path)[2](x, y)
    except (OSError, IndexError, ValueError, zlib.error, struct.error):
        return (-1, -1, -1)


def near(c, ref, tol=40):
    return all(abs(a - b) <= tol for a, b in zip(c, ref))


def icon_ids():
    """IconId values from src/renderer.h (mirror buttons are "MirrorBtn <icon>")."""
    ids, n, on = {}, 0, False
    for line in open(os.path.join(ROOT, "src", "renderer.h")):
        line = line.strip()
        if line.startswith("ICON_NONE = 0"):
            on = True
        if on and line.startswith("ICON_"):
            name = line.split(",")[0].split("=")[0].strip()
            ids[name] = n
            n += 1
            if name == "ICON_COUNT":
                break
    return ids


COLORS = [(220, 30, 30), (30, 200, 60), (40, 60, 230)]   # backgrounds of the fake phone screen


def phone_picture(path, x0=0):
    """Bounding box (x1, y1, x2, y2) of the fake phone picture in a screenshot (right of x0), or None."""
    try:
        w, h, px = read_png(path)
    except (OSError, ValueError, zlib.error, struct.error):
        return None
    xs, ys = [], []
    for y in range(0, h, 4):
        for x in range(x0, w, 4):
            c = px(x, y)
            if any(near(c, ref, 30) for ref in COLORS):
                xs.append(x)
                ys.append(y)
    if len(xs) < 50:
        return None
    return min(xs), min(ys), max(xs), max(ys)


def run_app(binary, home, script, out, name, size="1280x800", env_extra=None, args=(), expect_rc=0, allow=()):
    path = os.path.join(out, name + ".sim")
    with open(path, "w", encoding="utf-8") as f:
        f.write(script.replace("$OUT", out).replace("$HOME", home))
    # every run gets its own settings file unless the scenario shares one on purpose
    # the first-start setup helper only where a scenario asks for it (ADBUDDY_SETUP="")
    env = dict(os.environ, HOME=home, ANDROID_ADB_SERVER_PORT=str(PORT), ADBUDDY_SCALE="1",
               ADBUDDY_CONFIG=os.path.join(out, name + ".ini"), ADBUDDY_SETUP="0")
    env.pop("ADBUDDY_THEME", None)
    env.update(env_extra or {})
    for k in [k for k, v in env.items() if v is None]:   # None in env_extra: unset it
        del env[k]
    r = subprocess.run([binary, "--sim", path, "--size", size, *args], env=env, cwd=out,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=300)
    text = r.stdout.decode(errors="replace")
    errors = [l for l in text.splitlines() if (l.startswith("sim:") or "[clay]" in l) and not any(a in l for a in allow)]
    for e in errors:
        print("    !!  ", e)
    check(r.returncode == expect_rc, f"{name}: app exited with {expect_rc} (rc={r.returncode})")
    check(not errors, f"{name}: no sim/clay errors")
    return text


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
    mirror_log = os.path.join(out, "mirror.log")
    srv = subprocess.Popen([sys.executable, os.path.join(ROOT, "tools", "fake_adb_server.py"), "--root", phone, "--init",
                            "--port", str(PORT), "--install-delay", "0.3", "--mirror-log", mirror_log],
                           stdout=srv_log, stderr=subprocess.STDOUT)
    # a stand-in for the scrcpy server jar (the fake phone only checks that it was pushed)
    fake_jar = os.path.join(work, "scrcpy-server")
    with open(fake_jar, "wb") as f:
        f.write(b"PK\x03\x04 fake scrcpy server")
    drive_dir = tempfile.mkdtemp(prefix="adbuddy-e2e-drive-", dir=os.path.expanduser("~"))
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

        # 6 -------------------------------------------------------------------
        print("[6] settings page: light by default, switch to dark, persisted")
        cfg = os.path.join(work, "settings.ini")
        run_app(binary, home, """
10 key 4 ctrl
+5 shot $OUT/6-settings-light.png
+1 moveto Seg 12
+1 click
+6 shot $OUT/6-transition.png
+90 shot $OUT/6-settings-dark.png
+40 quit
""", out, "6-settings", env_extra={"ADBUDDY_CONFIG": cfg})
        light_bg = pixel(os.path.join(out, "6-settings-light.png"), 4, 300)
        dark_bg = pixel(os.path.join(out, "6-settings-dark.png"), 4, 300)
        check(sum(light_bg) > 600, f"light theme when the system theme is unknown (bg {light_bg})")
        check(0 <= sum(dark_bg) < 200, f"dark theme after choosing Dark (bg {dark_bg})")
        saved = open(cfg).read() if os.path.exists(cfg) else ""
        check("theme=dark" in saved, "theme choice saved to settings.ini")
        run_app(binary, home, """
10 shot $OUT/6-restart.png
+1 quit
""", out, "6-restart", env_extra={"ADBUDDY_CONFIG": cfg})
        check(0 <= sum(pixel(os.path.join(out, "6-restart.png"), 4, 300)) < 200, "dark theme restored on restart")
        run_app(binary, home, """
10 shot $OUT/6-override.png
+1 quit
""", out, "6-override", env_extra={"ADBUDDY_CONFIG": cfg, "ADBUDDY_THEME": "light"})
        check(sum(pixel(os.path.join(out, "6-override.png"), 4, 300)) > 600, "ADBUDDY_THEME=light overrides the saved theme")
        check("theme=dark" in open(cfg).read(), "session theme override is not written to settings.ini")
        cfg2 = os.path.join(work, "toggle.ini")
        run_app(binary, home, """
10 moveto ThemeToggle 0
+1 click
+80 shot $OUT/6-toggle-dark.png
+1 key 4 ctrl
+3 moveto Seg 21
+1 click
+3 moveto ThemeToggle 0
+1 click
+80 shot $OUT/6-toggle-light.png
+40 quit
""", out, "6-toggle", env_extra={"ADBUDDY_CONFIG": cfg2})
        check(0 <= sum(pixel(os.path.join(out, "6-toggle-dark.png"), 4, 300)) < 200, "header button switches to dark")
        check(sum(pixel(os.path.join(out, "6-toggle-light.png"), 4, 300)) > 600, "header button switches back (fade transition)")
        saved = open(cfg2).read() if os.path.exists(cfg2) else ""
        check("theme=light" in saved and "theme_transition=fade" in saved, "toggle and transition choice saved")
        # named themes: Mocha, then Solarized Light; the header button then goes back to Mocha
        cfg3 = os.path.join(work, "named.ini")
        run_app(binary, home, """
10 key 4 ctrl
+3 moveto Seg 13
+1 click
+80 shot $OUT/6-mocha.png
+1 moveto Seg 15
+1 click
+80 shot $OUT/6-solarized.png
+1 moveto Seg 14
+1 click
+80 shot $OUT/6-dracula.png
+1 moveto Seg 15
+1 click
+80 moveto ThemeToggle 0
+1 click
+80 shot $OUT/6-toggle-back.png
+40 quit
""", out, "6-named", env_extra={"ADBUDDY_CONFIG": cfg3})
        for name, ref in (("mocha", (17, 17, 27)), ("solarized", (238, 232, 213)), ("dracula", (25, 26, 33))):
            px = pixel(os.path.join(out, f"6-{name}.png"), 4, 300)
            check(near(px[:3], ref, 3), f"{name} theme applied (bg {px})")
        px = pixel(os.path.join(out, "6-toggle-back.png"), 4, 300)
        check(near(px[:3], (25, 26, 33), 3), f"header button returns to the last dark theme, Dracula (bg {px})")
        saved = open(cfg3).read() if os.path.exists(cfg3) else ""
        check("theme=dracula" in saved, "named theme saved to settings.ini")

        # 7 -------------------------------------------------------------------
        print("[7] double-click opens files with the default app (computer and phone)")
        pics = os.path.join(home, "Pictures")
        write_png(os.path.join(pics, "red.png"), 300, 200, (220, 30, 30, 255))
        with open(os.path.join(pics, "report.pdf"), "wb") as f:
            f.write(b"%PDF-1.4 test")
        with open(os.path.join(pics, "notes.txt"), "w") as f:
            f.write("notes")
        write_png(os.path.join(sd, "Pictures", "green.png"), 300, 200, (30, 200, 60, 255))
        open_log = os.path.join(out, "open.log")
        # local Pictures: beach.jpg, notes.txt, red.png, report.pdf
        run_app(binary, home, """
10 key l ctrl
+2 text $HOME/Pictures
+1 key enter
+20 moveto Row 2
+1 click
+3 click
+20 moveto Row 3
+1 click
+3 click
+20 moveto Row 1
+1 click
+3 click
+20 shot $OUT/7-opened-local.png
+1 moveto Row 1000000
+1 click
+3 key l ctrl
+2 text /sdcard/Pictures
+1 key enter
+40 moveto Row 1000002
+1 click
+3 click
+120 shot $OUT/7-opened-phone.png
+3 quit
""", out, "7-open", env_extra={"ADBUDDY_OPEN_LOG": open_log})
        opened = open(open_log).read().splitlines() if os.path.exists(open_log) else []
        for n in ("red.png", "report.pdf", "notes.txt"):
            check(os.path.join(pics, n) in opened, f"{n} on the computer opens with the default app")
        phone_open = [l for l in opened if os.path.basename(l) == "green.png"]
        check(bool(phone_open) and not phone_open[0].startswith(sd), f"a phone photo is copied to a temp folder and opened ({phone_open})")
        check(bool(phone_open) and os.path.isfile(phone_open[0]) and
              open(phone_open[0], "rb").read() == open(os.path.join(sd, "Pictures", "green.png"), "rb").read(),
              "the opened copy is still there after ADBuddy exits, byte-identical")
        shot = pixel(os.path.join(out, "7-opened-phone.png"), 640, 427)
        check(not near(shot, (30, 200, 60)), "no built-in viewer is shown")

        # 8 -------------------------------------------------------------------
        print("[8] breadcrumbs, typing a path, smooth wheel scrolling")
        os.makedirs(os.path.join(home, "AAA-crumb-test"))
        with open(os.path.join(home, "AAA-crumb-test", "marker.txt"), "w") as f:
            f.write("crumb")
        # crumb 0 is "/", then one crumb per path component: "home" is the last one of $HOME
        home_crumb = len([c for c in home.split("/") if c])
        run_app(binary, home, """
10 key l ctrl
+2 text $HOME/Downloads
+8 key enter
+20 moveto Crumb %d
+1 click
+20 shot $OUT/8-crumb-home.png
+1 moveto Row 0
+1 down
+3 move 300 400
+3 move 900 700
+3 up
+60 moveto Row 1000000
+1 click
+3 key l ctrl
+2 text /sdcard/DCIM/Camera
+8 key enter
+40 move 950 500
+1 wheel -4
+4 shot $OUT/8-scrolling.png
+40 wheel -6
+40 moveto Row 1000030
+1 click
+3 shot $OUT/8-scrolled.png
+1 moveto Crumb 102
+1 click
+30 shot $OUT/8-crumb-dcim.png
+1 move 600 133
+1 click
+3 text $HOME/Pictures
+8 key enter
+20 moveto Row 0
+1 down
+3 move 300 400
+3 move 900 520
+3 up
+80 shot $OUT/8-done.png
+1 quit
""" % home_crumb, out, "8-breadcrumbs")
        check(os.path.exists(os.path.join(sd, "AAA-crumb-test", "marker.txt")),
              "clicking the 'home' crumb opened the home folder (its first folder was uploaded)")
        check(os.path.exists(os.path.join(sd, "DCIM", "beach.jpg")),
              "phone crumb 'DCIM' + typed path in the empty bar area: Pictures/beach.jpg uploaded to /sdcard/DCIM")

        # 9 -------------------------------------------------------------------
        ic = icon_ids()
        mirror_env = {"ADBUDDY_SCRCPY_SERVER": fake_jar}
        print("[9] phone screen in the main window: see it, tap, type, keys, rotate, drop a file on it")
        open(mirror_log, "w").close()
        run_app(binary, home, """
10 moveto MirrorToggle
+1 click
+150 shot $OUT/9-mirror.png
+1 moveto MirrorScreen
+1 click
+5 text hi phone
+10 key enter
+3 key escape
+3 moveto MirrorBtn %(home)d
+1 click
+3 moveto MirrorBtn %(bell)d
+1 click
+3 moveto MirrorBtn %(camera)d
+1 click
+40 shot $OUT/9-screenshot.png
+3 moveto MirrorScreen
+1 wheel -2
+3 rclick
+3 drop $HOME/Pictures/beach.jpg
+40 shot $OUT/9-drop-clash.png
+1 moveto Conflict 3
+1 click
+20 moveto MirrorBtn %(rotate)d
+1 click
+150 shot $OUT/9-rotated.png
+1 moveto MirrorBtn %(close)d
+1 click
+20 shot $OUT/9-closed.png
+1 quit
""" % {"home": ic["ICON_NAV_HOME"], "bell": ic["ICON_BELL"], "rotate": ic["ICON_ROTATE"], "close": ic["ICON_CLOSE"],
       "camera": ic["ICON_CAMERA"]},
            out, "9-mirror", env_extra=mirror_env)
        time.sleep(0.5)
        log = open(mirror_log).read()
        pic = phone_picture(os.path.join(out, "9-mirror.png"), 820)
        check(pic is not None and (pic[3] - pic[1]) > 1.5 * (pic[2] - pic[0]), f"the portrait phone screen is shown docked at the right ({pic})")
        rot = phone_picture(os.path.join(out, "9-rotated.png"), 820)
        check(rot is not None and (rot[2] - rot[0]) > 1.5 * (rot[3] - rot[1]), f"after rotating, the landscape picture is shown ({rot})")
        check(phone_picture(os.path.join(out, "9-closed.png"), 820) is None, "closing the panel removes the phone screen")
        check("start " in log and "audio=false" in log, "the scrcpy server was started on the phone")
        check("touch action=0" in log and "touch action=1" in log, "clicking the screen sends a tap")
        check("text hi phone" in log, "typing goes to the phone")
        check("key action=0 code=66" in log, "Enter is sent as KEYCODE_ENTER")
        check(log.count("back action=0") >= 2, "Escape and right click press Back")
        check("key action=0 code=3 " in log, "the Home button works")
        check("expand_notifications" in log, "the notifications button works")
        check("scroll " in log, "the mouse wheel scrolls the phone")
        check("rotate" in log, "the rotate button works")
        check("stop" in log, "closing the panel stops the server")
        # beach.jpg is already in Download (an earlier scenario), so the drop asks and is auto-renamed
        check(os.path.exists(os.path.join(sd, "Download", "beach (1).jpg")), "a file dropped on the phone screen is copied to Download")
        shots_dir = os.path.join(home, "Pictures", "ADBuddy")
        shots = sorted(os.listdir(shots_dir)) if os.path.isdir(shots_dir) else []
        check(len(shots) == 1 and shots[0].startswith("Screenshot_SM_S911B_") and shots[0].endswith(".png"),
              f"the camera button saved a screenshot to Pictures/ADBuddy ({shots})")
        if shots:
            data = open(os.path.join(shots_dir, shots[0]), "rb").read()
            check(data[:8] == b"\x89PNG\r\n\x1a\n" and struct.unpack(">II", data[16:24]) == (360, 640),
                  "the screenshot is the phone's full-resolution screencap PNG (360x640)")

        # 10 ------------------------------------------------------------------
        print("[10] separate phone window: open from the setting, attach it back")
        open(mirror_log, "w").close()
        ini = os.path.join(out, "10-separate.ini")
        with open(ini, "w") as f:
            f.write("mirror_window=separate_window\n")
        run_app(binary, home, """
10 moveto MirrorToggle
+1 click
+120 shot $OUT/10-main.png
+1 quit
""", out, "10-separate", env_extra=dict(mirror_env, ADBUDDY_CONFIG=ini))
        time.sleep(0.5)
        log = open(mirror_log).read()
        check("start " in log, "the separate window started mirroring")
        check(phone_picture(os.path.join(out, "10-main.png"), 820) is None, "the main window does not dock the screen in separate-window mode")
        check(open(ini).read().strip() == "mirror_window=separate_window" or "mirror_window=separate_window" in open(ini).read(),
              "the separate-window setting is kept")
        run_app(binary, home, """
10 shot $OUT/10-window-wait.png
+150 shot $OUT/10-window.png
+1 moveto MirrorScreen
+1 click
+5 moveto MirrorBtn %d
+1 click
+30 quit
""" % ic["ICON_DOCK"], out, "10-window", size="440x860", env_extra=mirror_env, args=("--mirror", "R5CW71XQ2LM"), expect_rc=3)
        win = phone_picture(os.path.join(out, "10-window.png"))
        check(win is not None and win[2] - win[0] > 250, f"the phone window shows the screen filling the window ({win})")

        # 11 ------------------------------------------------------------------
        print("[11] drive picker: choose a mounted drive in the computer panel")
        os.makedirs(os.path.join(drive_dir, "AAA-from-drive"))
        with open(os.path.join(drive_dir, "AAA-from-drive", "on-drive.txt"), "w") as f:
            f.write("drive")
        mounts = os.path.join(work, "mounts")
        with open(mounts, "w") as f:
            f.write("/dev/sda2 / ext4 rw,relatime 0 0\nproc /proc proc rw 0 0\ntmpfs /run tmpfs rw 0 0\n"
                    f"/dev/sdz1 {drive_dir} ext4 rw,relatime 0 0\n")
        run_app(binary, home, """
10 moveto DrivesButton
+1 click
+5 shot $OUT/11-drives.png
+1 moveto Drive 1
+1 click
+30 moveto Row 1000000
+1 click
+3 click
+30 moveto Row 0
+1 down
+3 move 300 400
+3 move 900 520
+3 up
+90 shot $OUT/11-done.png
+1 quit
""", out, "11-drives", env_extra={"ADBUDDY_MOUNTS": mounts})
        check(os.path.exists(os.path.join(sd, "AAA-from-drive", "on-drive.txt")) or
              any(os.path.exists(os.path.join(root, "AAA-from-drive", "on-drive.txt")) for root, _, _ in os.walk(sd)),
              "picking the drive opened it (its folder was uploaded)")

        # 12 ------------------------------------------------------------------
        print("[12] delete computer files: Del -> Trash, Shift+Del -> permanent")
        dm = os.path.join(home, "DeleteMe")
        os.makedirs(os.path.join(dm, "Folder"))
        for n in ("keep.txt", "perm-me.txt", "trash-me.txt", os.path.join("Folder", "inside.txt")):
            with open(os.path.join(dm, n), "w") as f:
                f.write(n)
        # rows: folders first, then by name -> Folder, keep.txt, perm-me.txt, trash-me.txt
        run_app(binary, home, """
10 key l ctrl
+2 text $HOME/DeleteMe
+8 key enter
+20 moveto Row 3
+1 click
+3 key delete
+3 shot $OUT/12-confirm-trash.png
+1 key enter
+40 moveto Row 0
+1 click
+3 key delete
+3 key enter
+40 moveto Row 1
+1 click
+3 key delete shift
+3 shot $OUT/12-confirm-permanent.png
+1 key enter
+40 shot $OUT/12-done.png
+1 quit
""", out, "12-delete-local")
        trash = os.path.join(home, ".local", "share", "Trash")
        check(not os.path.exists(os.path.join(dm, "trash-me.txt")) and os.path.isfile(os.path.join(trash, "files", "trash-me.txt")),
              "Del moved the file to the Trash")
        info = os.path.join(trash, "info", "trash-me.txt.trashinfo")
        check(os.path.isfile(info) and ("Path=" + os.path.join(dm, "trash-me.txt").replace(" ", "%20")) in open(info).read(),
              "the Trash remembers where the file came from (restorable)")
        check(os.path.isfile(os.path.join(trash, "files", "Folder", "inside.txt")), "a folder goes to the Trash with its contents")
        check(not os.path.exists(os.path.join(dm, "perm-me.txt")) and not os.path.exists(os.path.join(trash, "files", "perm-me.txt")),
              "Shift+Del deleted permanently (not in the Trash)")
        check(os.path.isfile(os.path.join(dm, "keep.txt")), "unselected files are untouched")

        # 13 ------------------------------------------------------------------
        print("[13] two phones: device tabs, one phone's files at a time, each keeps its folder")
        port2 = PORT + 1
        phone2 = os.path.join(work, "phone2")
        srv2 = subprocess.Popen([sys.executable, os.path.join(ROOT, "tools", "fake_adb_server.py"), "--root", phone2, "--init",
                                 "--second-device", "--port", str(port2)], stdout=srv_log, stderr=subprocess.STDOUT)
        try:
            check(wait_port(port2), "second fake adb server started")
            for root, fname in ((phone2, "a-samsung.txt"), (phone2 + "-emu", "a-emulator.txt")):
                d = os.path.join(root, "storage", "emulated", "0", "TabTest")
                os.makedirs(d, exist_ok=True)
                with open(os.path.join(d, fname), "w") as f:
                    f.write("from " + fname)
            tabs_local = os.path.join(home, "tabtest")
            os.makedirs(tabs_local, exist_ok=True)
            drag_row0 = """+20 moveto Row 1000000
+1 down
+3 move 900 450
+3 move 300 450
+3 up
+60 move 300 460"""
            run_app(binary, home, """
10 key l ctrl
+2 text $HOME/tabtest
+1 key enter
+30 shot $OUT/13-two-phones.png
+1 move 960 500
+1 click
+2 key l ctrl
+2 text /sdcard/TabTest
+1 key enter
+20 moveto DeviceTab 1
+1 click
+30 shot $OUT/13-second-tab.png
+1 move 960 500
+1 click
+2 key l ctrl
+2 text /sdcard/TabTest
+1 key enter
%(drag)s
+5 shot $OUT/13-emulator-files.png
+1 moveto DeviceTab 0
+1 click
+30 shot $OUT/13-back-to-first.png
%(drag)s
+5 key tab ctrl
+30 shot $OUT/13-ctrl-tab.png
+1 quit
""" % {"drag": drag_row0}, out, "13-device-tabs", env_extra={"ANDROID_ADB_SERVER_PORT": str(port2)})
            got = sorted(os.listdir(tabs_local))
            check(got == ["a-emulator.txt", "a-samsung.txt"], f"each tab listed only its own phone's files ({got})")
            for n in got:
                check(open(os.path.join(tabs_local, n)).read() == "from " + n, f"{n} came from the right phone")
        finally:
            srv2.terminate()

        # 14 ------------------------------------------------------------------
        print("[14] name already taken: auto-rename, rename, skip, replace, apply to all, merge, cancel, download")
        clash = os.path.join(home, "Clash")
        os.makedirs(os.path.join(clash, "Pics"))
        for n, data in (("notes.txt", "local notes v2\n"), ("a.txt", "local a"), ("b.txt", "local b"), ("c.txt", "local c"),
                        (os.path.join("Pics", "new.jpg"), "new picture")):
            with open(os.path.join(clash, n), "w") as f:
                f.write(data)
        pclash = os.path.join(sd, "Clash")
        os.makedirs(os.path.join(pclash, "Pics"))
        for n in ("a.txt", "b.txt", "c.txt", os.path.join("Pics", "old.jpg")):
            with open(os.path.join(pclash, n), "w") as f:
                f.write("phone " + n)
        os.makedirs(os.path.join(sd, "PullClash"))
        with open(os.path.join(sd, "PullClash", "notes.txt"), "w") as f:
            f.write("phone version")
        dl = os.path.join(sd, "Download")
        orig_notes = open(os.path.join(dl, "notes.txt"), "rb").read()
        run_app(binary, home, """
10 key l ctrl
+2 text $HOME/Clash
+1 key enter
+5 move 960 500
+1 click
+2 key l ctrl
+2 text /sdcard/Download
+1 key enter
+30 move 960 400
+1 drop $HOME/Clash/notes.txt
+40 shot $OUT/14-dialog.png
+1 moveto Conflict 3
+1 click
+40 move 960 400
+1 drop $HOME/Clash/notes.txt
+40 text renamed.txt
+2 shot $OUT/14-typed-name.png
+1 key enter
+40 move 960 400
+1 drop $HOME/Clash/notes.txt
+40 key escape
+40 move 960 400
+1 drop $HOME/Clash/notes.txt
+40 moveto Conflict 2
+1 click
+40 key l ctrl
+2 text /sdcard/Clash
+1 key enter
+30 move 960 400
+1 drop $HOME/Clash/a.txt
+0 drop $HOME/Clash/b.txt
+0 drop $HOME/Clash/c.txt
+40 shot $OUT/14-apply-to-all.png
+1 moveto ConflictAll
+1 click
+2 moveto Conflict 3
+1 click
+40 move 960 400
+1 drop $HOME/Clash/Pics
+40 shot $OUT/14-merge.png
+1 moveto Conflict 2
+1 click
+40 move 960 400
+1 drop $HOME/Clash/a.txt
+40 moveto Conflict 0
+1 click
+40 key l ctrl
+2 text /sdcard/PullClash
+1 key enter
+30 moveto Row 1000000
+1 down
+3 move 900 450
+3 move 300 450
+3 up
+40 shot $OUT/14-download.png
+1 moveto Conflict 3
+1 click
+60 shot $OUT/14-done.png
+1 quit
""", out, "14-name-clash")
        rd = lambda path: open(path, "rb").read() if os.path.isfile(path) else None
        check(rd(os.path.join(dl, "notes (1).txt")) == b"local notes v2\n", "Auto-rename kept both: notes (1).txt")
        check(rd(os.path.join(dl, "renamed.txt")) == b"local notes v2\n", "typing a new name + Enter uploaded as renamed.txt")
        check(not os.path.exists(os.path.join(dl, "notes (2).txt")), "Escape skipped the file (no notes (2).txt)")
        check(rd(os.path.join(dl, "notes.txt")) == b"local notes v2\n" and orig_notes != b"local notes v2\n",
              "Replace overwrote notes.txt")
        for n in ("a", "b", "c"):
            check(rd(os.path.join(pclash, n + ".txt")) == ("phone %s.txt" % n).encode(), f"{n}.txt on the phone was kept")
            check(rd(os.path.join(pclash, n + " (1).txt")) == ("local " + n).encode(), f"apply to all auto-renamed {n} (1).txt")
        check(not os.path.exists(os.path.join(pclash, "a (2).txt")), "Cancel transfer copied nothing")
        check(rd(os.path.join(pclash, "Pics", "old.jpg")) is not None and rd(os.path.join(pclash, "Pics", "new.jpg")) == b"new picture",
              "Merge put the folder's files next to the existing ones")
        check(rd(os.path.join(clash, "notes.txt")) == b"local notes v2\n" and rd(os.path.join(clash, "notes (1).txt")) == b"phone version",
              "downloading onto an existing computer file asked, then auto-renamed")
        check(os.path.isfile(os.path.join(out, "14-dialog.png")), "dialog screenshot taken")

        # 15 ------------------------------------------------------------------
        print("[15] Back / Forward: toolbar buttons, Alt+Left/Right and the mouse side buttons")
        os.makedirs(os.path.join(sd, "HistTest"))
        with open(os.path.join(sd, "HistTest", "hist.txt"), "w") as f:
            f.write("history")
        drag_hist = """+30 moveto Row 1000000
+1 down
+3 move 900 450
+3 move 300 450
+3 up
+60 move 300 460"""
        run_app(binary, home, """
10 move 960 500
+1 click
+2 key l ctrl
+2 text /sdcard/HistTest
+1 key enter
+20 move 300 500
+1 click
+2 key l ctrl
+2 text $HOME/Downloads
+1 key enter
+10 key l ctrl
+2 text $HOME/Documents
+1 key enter
+10 key l ctrl
+2 text $HOME/Pictures
+1 key enter
+20 moveto Tool 28
+1 click
+20 key left alt
+30 shot $OUT/15-back-twice.png
%(drag)s
+5 xforward
+30 shot $OUT/15-forward.png
%(drag)s
+5 moveto Tool 27
+1 click
+30 xback
+20 xback
+20 xback
+20 key right alt
+30 shot $OUT/15-done.png
+1 quit
""" % {"drag": drag_hist}, out, "15-history")
        check(os.path.isfile(os.path.join(home, "Downloads", "hist.txt")), "Back + Alt+Left went two folders back (Downloads)")
        check(os.path.isfile(os.path.join(home, "Documents", "hist.txt")), "mouse Forward went one folder forward (Documents)")
        check(not os.path.exists(os.path.join(home, "Pictures", "hist.txt")), "nothing landed in the wrong folder")

        # 16 ------------------------------------------------------------------
        print("[16] phone storage picker: internal storage and SD card")
        port3 = PORT + 2
        phone3 = os.path.join(work, "phone3")
        srv3 = subprocess.Popen([sys.executable, os.path.join(ROOT, "tools", "fake_adb_server.py"), "--root", phone3, "--init",
                                 "--sdcard", "--port", str(port3)], stdout=srv_log, stderr=subprocess.STDOUT)
        try:
            check(wait_port(port3), "third fake adb server (with SD card) started")
            sdt = os.path.join(home, "sdtest")
            os.makedirs(sdt)
            run_app(binary, home, """
10 key l ctrl
+2 text $HOME/sdtest
+1 key enter
+30 moveto StorageButton
+1 click
+20 shot $OUT/16-storage-menu.png
+1 moveto Volume 1
+1 click
+40 shot $OUT/16-sd-card.png
+1 moveto Row 1000003
+1 down
+3 move 900 450
+3 move 300 450
+3 up
+60 moveto StorageButton
+1 click
+20 moveto Volume 0
+1 click
+40 shot $OUT/16-internal.png
+1 quit
""", out, "16-storage", env_extra={"ANDROID_ADB_SERVER_PORT": str(port3)})
            check(rd(os.path.join(sdt, "backup-notes.txt")) == b"from the SD card\n", "browsed the SD card and copied a file from it")
        finally:
            srv3.terminate()

        # 17 ------------------------------------------------------------------
        print("[17] Arabic names: shaped and ordered on screen, copied both ways byte-exact")
        ar_phone = os.path.join(sd, "\u0639\u0631\u0628\u064a")                       # عربي
        os.makedirs(ar_phone)
        ar_name = "\u062a\u0642\u0631\u064a\u0631 2024.pdf"                          # تقرير 2024.pdf
        with open(os.path.join(ar_phone, ar_name), "w") as f:
            f.write("arabic report")
        ar_local = os.path.join(home, "\u0645\u0633\u062a\u0646\u062f\u0627\u062a")   # مستندات
        os.makedirs(ar_local)
        up_name = "\u0635\u0648\u0631 (\u0646\u0633\u062e\u0629).txt"               # صور (نسخة).txt
        with open(os.path.join(ar_local, up_name), "w") as f:
            f.write("uploaded")
        run_app(binary, home, """
10 key l ctrl
+2 text $HOME/\u0645\u0633\u062a\u0646\u062f\u0627\u062a
+1 key enter
+5 move 960 500
+1 click
+2 key l ctrl
+2 text /sdcard/\u0639\u0631\u0628\u064a
+1 key enter
+40 shot $OUT/17-arabic.png
+1 moveto Row 1000000
+1 down
+3 move 900 450
+3 move 300 450
+3 up
+60 moveto Row 1
+1 down
+3 move 300 450
+3 move 960 450
+3 up
+60 shot $OUT/17-done.png
+1 quit
""", out, "17-arabic", env_extra={"ADBUDDY_THEME": "light"})
        got = os.path.join(ar_local, ar_name)
        check(os.path.isfile(got) and open(got).read() == "arabic report", "an Arabic-named phone file was downloaded with its exact name")
        check(os.path.isfile(os.path.join(ar_phone, up_name)), "an Arabic-named computer file was uploaded with its exact name")
        # the Arabic name in the first phone row is drawn (dark text pixels, not '?' boxes from a missing font)
        try:
            w, h, px = read_png(os.path.join(out, "17-arabic.png"))
            dark = sum(1 for x in range(690, 900) for y in range(224, 248) if sum(px(x, y)[:3]) < 300)
        except (OSError, ValueError):
            dark = 0
        check(dark > 40, f"the Arabic file name is drawn ({dark} text pixels)")

        # 18 ------------------------------------------------------------------
        print("[18] languages: pick French in Settings; Arabic mirrors the whole window; back to the system language")
        codes = re.findall(r'^\s*\{ \{ "([A-Za-z-]+)",', open(os.path.join(ROOT, "src", "i18n.c"), encoding="utf-8").read(), re.M)
        check(len(codes) >= 41 and codes[0] == "en", f"language table read ({len(codes)} languages)")
        lang_env = {"ADBUDDY_THEME": "light", "LANG": "C", "LC_ALL": "C", "LANGUAGE": "", "ADBUDDY_LANG": ""}
        settings_scroll = """
10 key 4 ctrl
+10 move 640 500
+1 wheel -10
+40 moveto Lang %d
+1 click
+20 shot $OUT/%s.png
+1 quit
"""
        run_app(binary, home, settings_scroll % (codes.index("fr") + 1, "18-french"), out, "18-french", env_extra=lang_env)
        ini = open(os.path.join(out, "18-french.ini"), encoding="utf-8").read()
        check("language=fr\n" in ini, "choosing Français in Settings saves language=fr")

        def logo_side(png):
            # the green Android logo tile: top-left when left to right, top-right when mirrored
            try:
                w, h, px = read_png(png)
            except (OSError, ValueError):
                return None
            def green(x0, x1):
                return sum(1 for x in range(x0, x1) for y in range(14, 42) if (lambda c: c[1] > c[0] + 40 and c[1] > c[2] + 20)(px(x, y)))
            l, r = green(10, 60), green(w - 60, w - 10)
            return "left" if l > 30 and r < 10 else "right" if r > 30 and l < 10 else f"unclear ({l}/{r})"

        ar_ini = os.path.join(out, "18-arabic.ini")
        with open(ar_ini, "w", encoding="utf-8") as f:
            f.write("language=ar\n")
        run_app(binary, home, """
40 shot $OUT/18-arabic.png
+1 key 4 ctrl
+10 move 640 500
+1 wheel -10
+40 moveto Lang 0
+1 click
+30 shot $OUT/18-system.png
+1 quit
""", out, "18-arabic", env_extra=dict(lang_env, ADBUDDY_CONFIG=ar_ini))
        side = logo_side(os.path.join(out, "18-arabic.png"))
        check(side == "right", f"Arabic mirrors the layout (logo on the {side})")
        side = logo_side(os.path.join(out, "18-system.png"))
        check(side == "left", f"back to the system language (English here) is left to right again (logo on the {side})")
        check("language=system\n" in open(ar_ini, encoding="utf-8").read(), "choosing System language saves language=system")

        # 19 ------------------------------------------------------------------
        print("[19] Apps tab: names from the phone, system apps checkbox, open / save APK / enable / uninstall; animations off")
        run_app(binary, home, """
10 key 3 ctrl
+150 shot $OUT/19-apps.png
+1 text whats
+5 key down
+2 key enter
+20 key escape
+2 text spot
+5 key down
+2 moveto Tool 100018
+1 click
+60 key escape
+2 moveto ShowSystemApps
+1 click
+30 shot $OUT/19-system.png
+1 text face
+10 key down
+2 moveto AppRow 0
+1 rclick
+15 shot $OUT/19-menu.png
+1 moveto MenuItem 5
+1 click
+90 key escape
+2 text chrome
+10 key down
+2 key delete
+15 shot $OUT/19-uninstall-system.png
+1 key enter
+90 shot $OUT/19-after.png
+1 quit
""", out, "19-apps", env_extra=dict(mirror_env, ADBUDDY_THEME="light"))
        time.sleep(0.3)
        srv_log.flush()
        flog = open(os.path.join(out, "fake-adb.log"), encoding="utf-8", errors="replace").read()
        check("apps: listed app names" in flog, "the app names are read with the scrcpy server's list_apps")
        check("apps: launched com.whatsapp" in flog, "search + Enter opens WhatsApp on the phone")
        spot = os.path.join(home, "com.spotify.music")
        check(sorted(os.listdir(spot)) == ["base.apk", "split_config.arm64_v8a.apk", "split_config.xxhdpi.apk"] if os.path.isdir(spot) else False,
              "Save APK of a split app copies all its APKs into a com.spotify.music folder")
        check("apps: enabled com.facebook.katana" in flog, "the context menu enables the disabled system app")
        check("apps: uninstalled com.android.chrome for user 0" in flog, "Del + confirm removes a system app for the phone's user only")
        ini = open(os.path.join(out, "19-apps.ini"), encoding="utf-8").read()
        check("apps_show_system=1\n" in ini, "the Show system apps checkbox is saved")

        def count_diff(a, b, box):
            try:
                _, _, pa = read_png(a)
                _, _, pb = read_png(b)
            except (OSError, ValueError):
                return -1
            x0, y0, x1, y1 = box
            return sum(1 for x in range(x0, x1, 2) for y in range(y0, y1, 2) if pa(x, y)[:3] != pb(x, y)[:3])

        def tab_switch_shots(name, env):
            run_app(binary, home, """
90 key 4 ctrl
+3 shot $OUT/%s-early.png
+60 shot $OUT/%s-late.png
+1 quit
""" % (name, name), out, name, env_extra=dict(env, ADBUDDY_THEME="light"))
            return count_diff(os.path.join(out, name + "-early.png"), os.path.join(out, name + "-late.png"), (0, 0, 1280, 760))

        moving = tab_switch_shots("19-anim-on", {})
        check(moving > 200, f"switching tabs animates: 3 frames in the page is still moving ({moving} pixels differ)")
        off_ini = os.path.join(out, "19-anim-off.ini")
        with open(off_ini, "w", encoding="utf-8") as f:
            f.write("animations=0\n")
        still = tab_switch_shots("19-anim-off", {"ADBUDDY_CONFIG": off_ini})
        check(still == 0, f"with animations turned off in Settings the new tab is shown at once ({still} pixels differ)")
        check("animations=0\n" in open(off_ini, encoding="utf-8").read(), "animations=0 stays saved")

        print("[20] setup helper: language, theme, adb download from a fake Google repository, shown once")
        repo = os.path.join(work, "sdkrepo")
        os.makedirs(repo)
        zname = "platform-tools_r99.1.2-linux.zip"
        with zipfile.ZipFile(os.path.join(repo, zname), "w", zipfile.ZIP_DEFLATED) as z:
            for ename, data, mode in [("platform-tools/", b"", 0o40755),
                                      ("platform-tools/adb", b'#!/bin/sh\n[ "$1" = version ] && echo "Android Debug Bridge version 1.0.41" && echo "Version 99.1.2-e2e"\nexit 0\n', 0o100755),
                                      ("platform-tools/NOTICE.txt", b"Fake platform-tools for the e2e test\n" * 200, 0o100644),
                                      ("platform-tools/lib64/libfake.so", os.urandom(200000), 0o100644)]:
                zi = zipfile.ZipInfo(ename)
                zi.external_attr = mode << 16
                zi.create_system = 3
                z.writestr(zi, data)
        zdata = open(os.path.join(repo, zname), "rb").read()

        def write_index(sha):
            with open(os.path.join(repo, "repository2-3.xml"), "w", encoding="utf-8") as f:
                f.write(f"""<?xml version='1.0' encoding='utf-8'?>
<sdk:sdk-repository xmlns:sdk="http://schemas.android.com/sdk/android/repo/repository2/03">
  <channel id="channel-0">stable</channel>
  <remotePackage path="platform-tools">
    <revision><major>99</major><minor>1</minor><micro>2</micro></revision>
    <channelRef ref="channel-0"/>
    <archives>
      <archive><complete><size>{len(zdata)}</size><checksum type="sha1">{sha}</checksum><url>{zname}</url></complete><host-os>linux</host-os></archive>
    </archives>
  </remotePackage>
</sdk:sdk-repository>
""")

        class QuietHandler(http.server.SimpleHTTPRequestHandler):
            def __init__(self, *a, **kw):
                super().__init__(*a, directory=repo, **kw)

            def log_message(self, *a):
                pass

        httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), QuietHandler)
        threading.Thread(target=httpd.serve_forever, daemon=True).start()
        data_home = os.path.join(work, "xdg-data")
        tools = os.path.join(data_home, "adbuddy", "platform-tools")
        # a computer without adb (CI runners have the Android SDK): PATH holds only the downloaders
        nobin = os.path.join(work, "no-adb-bin")
        os.makedirs(nobin)
        for tool in ("curl", "wget"):
            found = shutil.which(tool)
            if found:
                os.symlink(found, os.path.join(nobin, tool))
        setup_env = {"ADBUDDY_SETUP": "", "XDG_DATA_HOME": data_home, "PATH": nobin,
                     "ADB": None, "ANDROID_HOME": None, "ANDROID_SDK_ROOT": None,
                     "ADBUDDY_SDK_REPO": f"http://127.0.0.1:{httpd.server_address[1]}/"}
        try:
            # a download whose checksum doesn't match Google's index is refused, nothing is kept
            write_index("0" * 40)
            check(os.listdir(nobin), "curl or wget is available for the download")
            run_app(binary, home, """
40 shot $OUT/20-language.png
+5 key enter
+40 shot $OUT/20-theme.png
+5 key enter
+40 moveto SetupDownload 0
+2 click
+150 shot $OUT/20-bad.png
+1 quit
""", out, "20-bad", env_extra=setup_env)
            check(not os.path.exists(tools), "a download with the wrong SHA-1 is not installed")
            check(not os.path.exists(os.path.join(data_home, "adbuddy", "platform-tools.download")), "the half-done download is cleaned up")
            bad_ini = os.path.join(out, "20-bad.ini")
            check(not os.path.exists(bad_ini) or "setup_done=1" not in open(bad_ini, encoding="utf-8").read(),
                  "closing without Done shows the helper again next time")

            # the whole way: French, Dracula, download, Done
            write_index(hashlib.sha1(zdata).hexdigest())
            ini = os.path.join(out, "20-setup.ini")
            run_app(binary, home, """
40 moveto SetupLang 14
+2 click
+20 moveto SetupNext 0
+2 click
+40 moveto SetupTheme 4
+2 click
+60 shot $OUT/20-dracula.png
+5 moveto SetupNext 0
+2 click
+40 moveto SetupDownload 0
+2 click
+150 shot $OUT/20-installed.png
+5 moveto SetupDone 0
+2 click
+30 shot $OUT/20-done.png
+1 quit
""", out, "20-setup", env_extra=dict(setup_env, ADBUDDY_CONFIG=ini))
            adb = os.path.join(tools, "adb")
            check(os.path.isfile(adb) and os.access(adb, os.X_OK), "adb is unpacked into ~/.local/share/adbuddy/platform-tools and is executable")
            check(os.path.isfile(os.path.join(tools, "lib64", "libfake.so")), "the rest of platform-tools comes along")
            text = open(ini, encoding="utf-8").read() if os.path.exists(ini) else ""
            check("setup_done=1\n" in text, "Done saves setup_done=1")
            check("language=fr\n" in text, "the language picked in the helper is saved")
            check("theme=dracula\n" in text, "the theme picked in the helper is saved")

            # next start: straight to the files
            log = run_app(binary, home, """
40 moveto SetupDone 0
+2 shot $OUT/20-again.png
+1 quit
""", out, "20-again", env_extra=dict(setup_env, ADBUDDY_CONFIG=ini), allow=("element SetupDone 0 not found",))
            check("element SetupDone 0 not found" in log, "the helper does not open again after Done")
        finally:
            httpd.shutdown()
    finally:
        srv.terminate()
        srv_log.close()
        shutil.rmtree(work, ignore_errors=True)
        shutil.rmtree(drive_dir, ignore_errors=True)

    print()
    print(f"screenshots: {out}")
    if failures:
        print(f"{len(failures)} check(s) FAILED")
        return 1
    print("all end-to-end checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
