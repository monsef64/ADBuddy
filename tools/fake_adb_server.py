#!/usr/bin/env python3
"""
Fake ADB server for testing ADBuddy without a phone.

Speaks the real adb host smart-socket protocol on 127.0.0.1:5037 (like the
`adb` server does) and emulates one or more devices whose file systems are
backed by local directories:

  * host:version, host:devices-l, host-serial:<s>:features, host:transport:<s>
  * shell:<cmd>  -> a tiny emulated shell (getprop, mkdir -p, mv, rm -rf, pm install*,
                    echo, the "{ ...; } 2>&1; echo RC" wrapper used by ADBuddy)
  * sync:        -> LIST/LIS2, STAT/STA2, SEND, RECV, QUIT
  * scrcpy        -> "shell:CLASSPATH=... app_process / com.genymobile.scrcpy.Server"
                    plus localabstract:scrcpy_<scid> sockets: plays the H.264
                    fixtures in tests/fixtures as the screen, records control
                    messages (--mirror-log) and answers clipboard requests
  * exec:screencap -p -> a PNG screenshot (mirroring without a video decoder)

Usage:
  python3 tools/fake_adb_server.py --root /tmp/fakephone --init
  python3 tools/fake_adb_server.py --root /tmp/fakephone --unauthorized-device

This is a test tool only; it is not used by the application itself.
"""
import argparse
import fnmatch
import os
import random
import re
import shlex
import shutil
import socket
import socketserver
import stat
import struct
import sys
import threading
import time
import zipfile
import zlib

LOCK = threading.Lock()
LOG_LOCK = threading.Lock()
DEVICES = []      # list of dicts
INSTALLED = {}    # serial -> list of installed package files
SESSIONS = {}     # session id -> {"serial":..., "apks": [...], "bytes":0}
NEXT_SESSION = [1000]
VERBOSE = [False]


def log(*a):
    with LOG_LOCK:
        print("[fake-adb]", *a, flush=True)


# ---------------------------------------------------------------------------
# Device file system helpers
# ---------------------------------------------------------------------------
def host_path(dev, remote):
    """Maps an absolute device path to a host path inside the device root."""
    if not remote.startswith("/"):
        remote = "/" + remote
    parts = []
    for p in remote.split("/"):
        if p in ("", "."):
            continue
        if p == "..":
            if parts:
                parts.pop()
            continue
        parts.append(p)
    return os.path.join(dev["root"], *parts) if parts else dev["root"]


def init_root(root):
    """Creates a realistic looking Android file system tree."""
    if os.path.exists(root):
        shutil.rmtree(root)
    rnd = random.Random(1234)

    def mk(path, size=None, data=None, mtime=None):
        full = os.path.join(root, path.lstrip("/"))
        if size is None and data is None:
            os.makedirs(full, exist_ok=True)
        else:
            os.makedirs(os.path.dirname(full), exist_ok=True)
            with open(full, "wb") as f:
                if data is not None:
                    f.write(data)
                else:
                    f.write(bytes(rnd.getrandbits(8) for _ in range(min(size, 4096))))
                    if size > 4096:
                        f.truncate(size)
        if mtime:
            os.utime(full, (mtime, mtime))

    base = 1764000000
    for d in ["system/app", "system/bin", "vendor", "data/local/tmp", "proc", "dev", "etc",
              "storage/emulated/0/Android/data", "storage/emulated/0/Android/media", "storage/emulated/0/Android/obb",
              "storage/emulated/0/Alarms", "storage/emulated/0/Audiobooks", "storage/emulated/0/Movies",
              "storage/emulated/0/Notifications", "storage/emulated/0/Podcasts", "storage/emulated/0/Ringtones",
              "storage/emulated/0/Recordings", "storage/emulated/0/Documents"]:
        mk(d)
    os.symlink("storage/emulated/0", os.path.join(root, "sdcard"))
    os.symlink("system/etc", os.path.join(root, "etc_link")) if False else None
    sd = "storage/emulated/0"
    for i in range(1, 37):
        mk(f"{sd}/DCIM/Camera/IMG_20261{(i % 9) + 1:02d}{i:02d}_14{i:02d}22.jpg", size=rnd.randint(1_800_000, 6_500_000), mtime=base + i * 86400)
    for i in range(1, 5):
        mk(f"{sd}/DCIM/Camera/VID_202611{i:02d}_182233.mp4", size=rnd.randint(40_000_000, 280_000_000), mtime=base + i * 90000)
    mk(f"{sd}/DCIM/Screenshots/Screenshot_20261202-101522.png", size=812_000, mtime=base + 700000)
    mk(f"{sd}/DCIM/Screenshots/Screenshot_20261203-221840.png", size=1_204_000, mtime=base + 800000)
    mk(f"{sd}/Download/boarding-pass-TNG-MAD.pdf", size=148_221, mtime=base + 300000)
    mk(f"{sd}/Download/invoice_2026_11.pdf", size=88_120, mtime=base + 310000)
    mk(f"{sd}/Download/F-Droid.apk", size=11_822_101, mtime=base + 200000)
    mk(f"{sd}/Download/holiday-photos.zip", size=245_663_002, mtime=base + 100000)
    mk(f"{sd}/Download/notes.txt", data=b"Shopping list\n- coffee\n- msemen\n- mint\n", mtime=base + 50000)
    mk(f"{sd}/Music/Nass El Ghiwane - Mahmouma.mp3", size=7_120_221, mtime=base)
    mk(f"{sd}/Music/Gnawa Diffusion - Ombre-elle.flac", size=31_022_118, mtime=base)
    mk(f"{sd}/Music/Playlists/roadtrip.m3u", data=b"#EXTM3U\n", mtime=base)
    mk(f"{sd}/Pictures/Wallpapers/chefchaouen.jpg", size=3_402_112, mtime=base)
    mk(f"{sd}/Pictures/Wallpapers/hercules-caves.jpg", size=2_910_442, mtime=base)
    mk(f"{sd}/Pictures/WhatsApp/IMG-20261130-WA0003.jpg", size=221_002, mtime=base)
    mk(f"{sd}/Documents/CV_2026.docx", size=54_220, mtime=base)
    mk(f"{sd}/Documents/budget.xlsx", size=22_118, mtime=base)
    mk(f"{sd}/.thumbnails/.nomedia", data=b"", mtime=base)
    mk(f"{sd}/.hidden_config.json", data=b"{}\n", mtime=base)
    mk("data/local/tmp/.keep", data=b"")
    mk("system/build.prop", data=b"ro.build.version.release=15\n")
    log("initialised fake device file system at", root)


def entry_tuple(st):
    return (st.st_mode, st.st_size, int(st.st_mtime))


# ---------------------------------------------------------------------------
# Protocol helpers
# ---------------------------------------------------------------------------
def recv_exact(sock, n):
    buf = bytearray()
    while len(buf) < n:
        chunk = sock.recv(n - len(buf))
        if not chunk:
            raise ConnectionError("eof")
        buf += chunk
    return bytes(buf)


def read_request(sock):
    ln = int(recv_exact(sock, 4).decode("ascii"), 16)
    return recv_exact(sock, ln).decode("utf-8", "replace")


def okay(sock, payload=None):
    sock.sendall(b"OKAY")
    if payload is not None:
        data = payload.encode() if isinstance(payload, str) else payload
        sock.sendall(b"%04x" % len(data) + data)


def fail(sock, msg):
    data = msg.encode()
    sock.sendall(b"FAIL" + b"%04x" % len(data) + data)


def find_device(serial):
    for d in DEVICES:
        if d["serial"] == serial:
            return d
    return None


# ---------------------------------------------------------------------------
# Emulated shell
# ---------------------------------------------------------------------------
RC_WRAPPER = re.compile(r'^\{ (.*) ; \} 2>&1; echo "__ADBUDDY_RC=\$\?"$', re.S)


SD_CARD_ID = "3A21-1F0B"


def add_sdcard(root):
    """A removable SD card volume at /storage/3A21-1F0B (like a phone with a memory card)."""
    card = os.path.join(root, "storage", SD_CARD_ID)
    if os.path.isdir(card):
        return
    base = 1764000000
    for rel, data in [("DCIM/Camera/IMG_20261105_101010.jpg", b"\xff\xd8card photo"), ("Music/card-song.mp3", b"ID3card"),
                      ("Movies/trip.mp4", b"\x00\x00\x00\x18ftyp"), ("backup-notes.txt", b"from the SD card\n")]:
        full = os.path.join(card, rel)
        os.makedirs(os.path.dirname(full), exist_ok=True)
        with open(full, "wb") as f:
            f.write(data)
        os.utime(full, (base, base))
    log("added SD card volume", card)


def storage_volumes(dev):
    """Removable volume ids under /storage (everything but emulated / self)."""
    sd = os.path.join(dev["root"], "storage")
    try:
        return sorted(n for n in os.listdir(sd) if n not in ("emulated", "self") and os.path.isdir(os.path.join(sd, n)))
    except OSError:
        return []


def run_df(dev, args):
    paths = []
    for a in args:
        if a.startswith("-") or a.startswith("2>"):
            continue
        if "*" in a:   # the device shell expands globs
            d = os.path.dirname(a)
            try:
                names = sorted(os.listdir(host_path(dev, d)))
            except OSError:
                names = []
            paths += [d.rstrip("/") + "/" + n for n in names if fnmatch.fnmatch(n, os.path.basename(a))]
        else:
            paths.append(a)
    out = ["Filesystem      1K-blocks     Used Available Use% Mounted on"]
    vols = storage_volumes(dev)
    for p in paths:
        norm = "/" + "/".join(x for x in p.split("/") if x)
        if not os.path.exists(host_path(dev, p)):
            continue
        if norm == "/sdcard" or norm.startswith("/sdcard/") or norm.startswith("/storage/emulated"):
            out.append("/dev/fuse       115350608 37613852  77605684  33% /storage/emulated")
        elif norm.startswith("/storage/") and norm.split("/")[2] in vols:
            out.append(f"/dev/fuse        62498784  1123456  61375328   2% /storage/{norm.split('/')[2]}")
        elif norm.startswith("/storage"):
            out.append("tmpfs             1894260        0   1894260   0% /storage")
        else:
            out.append("/dev/block/dm-5 115350608 37613852  77605684  33% /data")
    return "\n".join(out) + "\n", 0


def run_shell(dev, cmdline):
    m = RC_WRAPPER.match(cmdline)
    wrapped = bool(m)
    if m:
        cmdline = m.group(1)
    out = []
    rc = 0
    for part in split_commands(cmdline):
        o, rc = run_simple(dev, part)
        out.append(o)
    text = "".join(out)
    if wrapped:
        text += f"__ADBUDDY_RC={rc}\n"
    return text


def split_commands(cmdline):
    # split on ; outside quotes
    res, cur, q = [], "", None
    for ch in cmdline:
        if q:
            cur += ch
            if ch == q:
                q = None
        elif ch in "'\"":
            q = ch
            cur += ch
        elif ch == ";":
            res.append(cur)
            cur = ""
        else:
            cur += ch
    if cur.strip():
        res.append(cur)
    return [c.strip() for c in res if c.strip()]


def run_simple(dev, cmd):
    try:
        argv = shlex.split(cmd)
    except ValueError as e:
        return f"sh: syntax error: {e}\n", 2
    if not argv:
        return "", 0
    argv = [a for a in argv if not re.fullmatch(r"\d?>&\d|2>/dev/null", a)]   # redirections
    prog, args = argv[0], argv[1:]
    serial = dev["serial"]
    if prog == "am":
        return run_am(dev, args)
    if prog == "monkey":
        return run_monkey(dev, args)
    if prog == "getprop":
        props = dev["props"]
        if not args:
            return "".join(f"[{k}]: [{v}]\n" for k, v in props.items()), 0
        return props.get(args[0], "") + "\n", 0
    if prog == "echo":
        return " ".join(args) + "\n", 0
    if prog == "mkdir":
        paths = [a for a in args if not a.startswith("-")]
        for p in paths:
            try:
                os.makedirs(host_path(dev, p), exist_ok="-p" in args)
            except OSError as e:
                return f"mkdir: '{p}': {e.strerror}\n", 1
        return "", 0
    if prog == "mv":
        if len(args) != 2:
            return "mv: bad args\n", 1
        src, dst = host_path(dev, args[0]), host_path(dev, args[1])
        if not os.path.lexists(src):
            return f"mv: bad '{args[0]}': No such file or directory\n", 1
        if os.path.isdir(dst):
            dst = os.path.join(dst, os.path.basename(src))
        os.rename(src, dst)
        return "", 0
    if prog == "rm":
        paths = [a for a in args if not a.startswith("-")]
        rc = 0
        out = ""
        for p in paths:
            hp = host_path(dev, p)
            if hp == dev["root"] or p.rstrip("/") in ("", "/sdcard", "/storage/emulated/0"):
                out += f"rm: refusing to remove '{p}'\n"
                rc = 1
                continue
            if os.path.islink(hp) or os.path.isfile(hp):
                os.remove(hp)
            elif os.path.isdir(hp):
                shutil.rmtree(hp)
            elif "-f" not in "".join(a for a in args if a.startswith("-")):
                out += f"rm: {p}: No such file or directory\n"
                rc = 1
        return out, rc
    if prog == "pm":
        return run_pm(dev, args)
    if prog in ("ls",):
        p = host_path(dev, args[-1] if args else "/")
        try:
            return "\n".join(sorted(os.listdir(p))) + "\n", 0
        except OSError as e:
            return f"ls: {e.strerror}\n", 1
    if prog == "df":
        return run_df(dev, args)
    if prog == "sm":
        if args[:1] == ["list-volumes"]:
            return "".join(f"public:179,65 mounted {v}\n" for v in storage_volumes(dev)), 0
        return "usage: sm ...\n", 1
    if prog == "sleep":
        time.sleep(float(args[0]) if args else 1)
        return "", 0
    return f"/system/bin/sh: {prog}: inaccessible or not found\n", 127


def check_apk(dev, path):
    hp = host_path(dev, path)
    if not os.path.isfile(hp):
        return f"Failure [INSTALL_FAILED_INVALID_URI: {path} does not exist]"
    with open(hp, "rb") as f:
        magic = f.read(2)
    if magic != b"PK":
        return "Failure [INSTALL_PARSE_FAILED_NOT_APK: Failed to parse " + path + ": not a zip archive]"
    return None


# ---------------------------------------------------------------------------
# Installed apps (Apps tab): package manager, activity manager, monkey and the
# scrcpy server's list_apps
# ---------------------------------------------------------------------------
# (package, name or None when it has no launcher screen, system, disabled, split APKs)
SAMPLE_APPS = [
    ("android", None, True, False, []),
    ("com.android.systemui", None, True, False, []),
    ("com.android.providers.media", None, True, False, []),
    ("com.android.bluetooth", None, True, False, []),
    ("com.android.settings", "Settings", True, False, []),
    ("com.android.chrome", "Chrome", True, False, ["split_chrome.apk"]),
    ("com.android.vending", "Google Play Store", True, False, []),
    ("com.sec.android.app.camera", "Camera", True, False, []),
    ("com.sec.android.gallery3d", "Gallery", True, False, []),
    ("com.samsung.android.dialer", "Phone", True, False, []),
    ("com.facebook.katana", "Facebook", True, True, []),
    ("com.whatsapp", "WhatsApp", False, False, []),
    ("com.spotify.music", "Spotify", False, False, ["split_config.arm64_v8a.apk", "split_config.xxhdpi.apk"]),
    ("org.videolan.vlc", "VLC", False, False, []),
    ("com.termux", "Termux", False, False, []),
    ("com.lensdistortions.ld", "Lens Distortions: Photo Effects Editor", False, False, []),
    ("ru.yandex.yandexmaps", "Яндекс Карты", False, False, []),
    ("com.quran.labs.androidquran", "القرآن الكريم", False, False, []),
    ("com.example.service", None, False, False, []),
]


def device_apps(dev):
    """The device's app list (created on first use, with real APK files on the fake phone)."""
    if "apps" not in dev:
        apps = {}
        for i, (pkg, name, system, disabled, splits) in enumerate(SAMPLE_APPS):
            if system:
                base = f"/system/app/{pkg.split('.')[-1].capitalize()}/{pkg.split('.')[-1].capitalize()}.apk" if not splits else \
                    f"/system/priv-app/{pkg.split('.')[-1]}/base.apk"
            else:   # the random part of real paths contains '='
                base = f"/data/app/~~Zk{i}Qx_w==/{pkg}-Ab{i}9Tq==/base.apk"
            paths = [base] + [os.path.dirname(base) + "/" + sp for sp in splits]
            for path in paths:
                hp = host_path(dev, path)
                os.makedirs(os.path.dirname(hp), exist_ok=True)
                if not os.path.exists(hp):
                    with open(hp, "wb") as f:
                        f.write(b"PK\x03\x04" + (pkg + ":" + os.path.basename(path)).encode() * 50)
            apps[pkg] = {"pkg": pkg, "name": name, "system": system, "disabled": disabled, "paths": paths, "removed": False}
        dev["apps"] = apps
    return dev["apps"]


def run_pm_apps(dev, sub, args):
    apps = device_apps(dev)
    serial = dev["serial"]
    flags = [a for a in args if a.startswith("-")]
    pos = [a for a in args if not a.startswith("-") and a not in ("0",)]
    if sub == "list":
        sel = [a for a in apps.values() if not a["removed"]]
        if "-s" in flags:
            sel = [a for a in sel if a["system"]]
        if "-3" in flags:
            sel = [a for a in sel if not a["system"]]
        if "-d" in flags:
            sel = [a for a in sel if a["disabled"]]
        if "-e" in flags:
            sel = [a for a in sel if not a["disabled"]]
        out = ""
        for a in sel:
            out += f"package:{a['paths'][0]}={a['pkg']}\n" if "-f" in flags else f"package:{a['pkg']}\n"
        return out, 0
    pkg = pos[-1] if pos else ""
    a = apps.get(pkg)
    if sub == "path":
        if not a or a["removed"]:
            return "", 1
        return "".join(f"package:{p}\n" for p in a["paths"]), 0
    if sub == "uninstall":
        if not a or a["removed"]:
            return "Failure [DELETE_FAILED_INTERNAL_ERROR]\n", 1
        if a["system"] and "--user" not in flags:
            return "Failure [DELETE_FAILED_INTERNAL_ERROR]\n", 1
        a["removed"] = True
        log(f"{serial}: apps: uninstalled {pkg}" + (" for user 0" if "--user" in flags else ""))
        return "Success\n", 0
    if sub in ("disable-user", "disable"):
        if not a or a["removed"]:
            return f"Error: Unknown package: {pkg}\n", 1
        a["disabled"] = True
        log(f"{serial}: apps: disabled {pkg}")
        return f"Package {pkg} new state: disabled-user\n", 0
    if sub == "enable":
        if not a or a["removed"]:
            return f"Error: Unknown package: {pkg}\n", 1
        a["disabled"] = False
        log(f"{serial}: apps: enabled {pkg}")
        return f"Package {pkg} new state: enabled\n", 0
    return f"Unknown command: {sub}\n", 1


def run_am(dev, args):
    apps = device_apps(dev)
    serial = dev["serial"]
    if args[:1] == ["force-stop"] and len(args) == 2:
        if args[1] in apps:
            log(f"{serial}: apps: force-stopped {args[1]}")
        return "", 0
    if args[:1] == ["start"] and "-d" in args:
        data = args[args.index("-d") + 1]
        pkg = data.split(":", 1)[1] if data.startswith("package:") else ""
        if pkg in apps and not apps[pkg]["removed"]:
            log(f"{serial}: apps: info page of {pkg}")
            return f"Starting: Intent {{ act=android.settings.APPLICATION_DETAILS_SETTINGS dat=package:{pkg} }}\n", 0
        return "Error: Activity not started, unable to resolve Intent\n", 1
    return "usage: am ...\n", 1


def run_monkey(dev, args):
    apps = device_apps(dev)
    pkg = args[args.index("-p") + 1] if "-p" in args else ""
    a = apps.get(pkg)
    if not a or a["removed"] or a["disabled"] or not a["name"]:
        return "  bash arg: -p\n  bash arg: " + pkg + "\n** No activities found to run, monkey aborted.\n", 252
    log(f"{dev['serial']}: apps: launched {pkg}")
    return f"  bash arg: -p\n  bash arg: {pkg}\nEvents injected: 1\n## Network stats: elapsed time=12ms (0ms mobile, 0ms wifi, 12ms not connected)\n", 0


def app_list_message(dev):
    """scrcpy's LogUtils.buildAppListMessage: enabled apps with a launcher screen."""
    apps = [a for a in device_apps(dev).values() if a["name"] and not a["removed"] and not a["disabled"]]
    apps.sort(key=lambda a: (not a["system"], a["name"], a["pkg"]))
    out = "List of apps:"
    for a in apps:
        name = a["name"]
        out += "\n " + ("* " if a["system"] else "- ") + name
        pad = 30 - len(name)
        out += " " * pad if pad > 0 else "\n   " + " " * 30
        out += " " + a["pkg"]
    return out


def run_pm(dev, args):
    serial = dev["serial"]
    delay = dev.get("install_delay", 1.5)
    if not args:
        return "usage: pm ...\n", 1
    sub = args[0]
    flags = [a for a in args[1:] if a.startswith("-")]
    if sub == "install":
        path = [a for a in args[1:] if not a.startswith("-")][-1]
        time.sleep(delay)
        err = check_apk(dev, path)
        if err:
            return err + "\n", 1
        INSTALLED.setdefault(serial, []).append((os.path.basename(path), flags))
        log(f"{serial}: installed {path} flags={flags}")
        return "Performing Streamed Install\nSuccess\n", 0
    if sub == "install-create":
        with LOCK:
            sid = NEXT_SESSION[0]
            NEXT_SESSION[0] += 1
            SESSIONS[sid] = {"serial": serial, "apks": [], "flags": flags}
        return f"Success: created install session [{sid}]\n", 0
    if sub == "install-write":
        # pm install-write -S SIZE SESSION NAME PATH
        pos = [a for a in args[1:] if not a.startswith("-")]
        size, sid, name, path = pos[0], int(pos[1]), pos[2], pos[3]
        if sid not in SESSIONS:
            return "Failure [INVALID_SESSION]\n", 1
        err = check_apk(dev, path)
        if err:
            return err + "\n", 1
        SESSIONS[sid]["apks"].append(name)
        time.sleep(delay / 4)
        return f"Success: streamed {size} bytes\n", 0
    if sub == "install-commit":
        sid = int(args[1])
        s = SESSIONS.pop(sid, None)
        if not s:
            return "Failure [INVALID_SESSION]\n", 1
        time.sleep(delay)
        INSTALLED.setdefault(serial, []).append((f"session {sid}: {s['apks']}", s["flags"]))
        log(f"{serial}: committed session {sid} with {s['apks']}")
        return "Success\n", 0
    if sub == "install-abandon":
        SESSIONS.pop(int(args[1]), None)
        return "Success\n", 0
    if sub == "list" and len(args) > 1 and args[1] == "packages":
        return run_pm_apps(dev, "list", args[2:])
    if sub in ("path", "uninstall", "disable-user", "disable", "enable"):
        return run_pm_apps(dev, sub, args[1:])
    return f"Unknown command: {sub}\n", 1


# ---------------------------------------------------------------------------
# SYNC service
# ---------------------------------------------------------------------------
def pack_st2(st, err=0):
    if st is None:
        return struct.pack("<IQQIIIIQqqq", err, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)
    return struct.pack("<IQQIIIIQqqq", 0, st.st_dev & 0xFFFFFFFFFFFFFFFF, st.st_ino, st.st_mode & 0xFFFFFFFF,
                       st.st_nlink, 1000, 1000, st.st_size, int(st.st_atime), int(st.st_mtime), int(st.st_ctime))


def sync_service(sock, dev):
    throttle = dev.get("throttle", 0)  # bytes per second, 0 = unlimited
    while True:
        hdr = recv_exact(sock, 8)
        cid, ln = hdr[:4], struct.unpack("<I", hdr[4:])[0]
        arg = recv_exact(sock, ln) if cid != b"DATA" else b""
        sarg = arg.decode("utf-8", "replace")
        if VERBOSE[0]:
            log(dev["serial"], "sync", cid.decode(), sarg)
        if cid in (b"LIST", b"LIS2"):
            v2 = cid == b"LIS2"
            hp = host_path(dev, sarg)
            names = []
            try:
                names = os.listdir(hp)
            except OSError:
                names = []
            for n in [".", ".."] + sorted(names):
                try:
                    st = os.lstat(os.path.join(hp, n))
                except OSError:
                    continue
                nb = n.encode()
                if v2:
                    sock.sendall(b"DNT2" + pack_st2(st) + struct.pack("<I", len(nb)) + nb)
                else:
                    sock.sendall(b"DENT" + struct.pack("<IIII", st.st_mode, st.st_size & 0xFFFFFFFF, int(st.st_mtime), len(nb)) + nb)
            sock.sendall(b"DONE" + (b"\0" * (72 if v2 else 16)))
        elif cid in (b"STAT", b"STA2", b"LST2"):
            hp = host_path(dev, sarg)
            try:
                st = os.lstat(hp) if cid == b"LST2" else os.stat(hp)
            except OSError as e:
                st = None
                err = e.errno or 2
            if cid == b"STAT":
                if st is None:
                    sock.sendall(b"STAT" + struct.pack("<III", 0, 0, 0))
                else:
                    sock.sendall(b"STAT" + struct.pack("<III", st.st_mode, st.st_size & 0xFFFFFFFF, int(st.st_mtime)))
            else:
                sock.sendall(cid + (pack_st2(st) if st else pack_st2(None, err)))
        elif cid == b"SEND":
            path, _, mode = sarg.rpartition(",")
            hp = host_path(dev, path)
            tmp = hp + ".adbuddy-part"
            failed = None
            try:
                os.makedirs(os.path.dirname(hp), exist_ok=True)
                f = open(tmp, "wb")
            except OSError as e:
                failed = f"couldn't create file: {e.strerror}"
                f = None
            start = time.time()
            total = 0
            while True:
                h = recv_exact(sock, 8)
                k, n = h[:4], struct.unpack("<I", h[4:])[0]
                if k == b"DATA":
                    data = recv_exact(sock, n)
                    total += n
                    if f:
                        f.write(data)
                    if throttle:
                        want = total / throttle
                        el = time.time() - start
                        if want > el:
                            time.sleep(want - el)
                elif k == b"DONE":
                    mtime = n
                    break
                else:
                    raise ConnectionError("bad SEND chunk")
            if f:
                f.close()
                os.replace(tmp, hp)
                try:
                    os.utime(hp, (mtime, mtime))
                except OSError:
                    pass
            if failed:
                m = failed.encode()
                sock.sendall(b"FAIL" + struct.pack("<I", len(m)) + m)
            else:
                sock.sendall(b"OKAY" + struct.pack("<I", 0))
        elif cid == b"RECV":
            hp = host_path(dev, sarg)
            try:
                f = open(hp, "rb")
            except OSError as e:
                m = f"open failed: {e.strerror}".encode()
                sock.sendall(b"FAIL" + struct.pack("<I", len(m)) + m)
                continue
            start = time.time()
            total = 0
            with f:
                while True:
                    chunk = f.read(65536)
                    if not chunk:
                        break
                    sock.sendall(b"DATA" + struct.pack("<I", len(chunk)) + chunk)
                    total += len(chunk)
                    if throttle:
                        want = total / throttle
                        el = time.time() - start
                        if want > el:
                            time.sleep(want - el)
            sock.sendall(b"DONE" + struct.pack("<I", 0))
        elif cid == b"QUIT":
            return
        else:
            m = b"unknown sync command"
            sock.sendall(b"FAIL" + struct.pack("<I", len(m)) + m)
            return



# ---------------------------------------------------------------------------
# scrcpy (screen mirroring)
# ---------------------------------------------------------------------------
SCRCPY_VERSION = "5.0.1"
SCRCPY = {}          # scid -> session dict
SCRCPY_COND = threading.Condition()
FIXTURES = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tests", "fixtures")
MIRROR_LOG = [None]
CTL_NAMES = {0: "key", 1: "text", 2: "touch", 3: "scroll", 4: "back", 5: "expand_notifications", 6: "expand_settings",
             7: "collapse", 8: "get_clipboard", 9: "set_clipboard", 10: "display_power", 11: "rotate", 17: "reset_video"}


def mirror_log(dev, line):
    log(f"{dev['serial']} mirror: {line}")
    if MIRROR_LOG[0]:
        with LOG_LOCK, open(MIRROR_LOG[0], "a") as fh:
            fh.write(f"{dev['serial']} {line}\n")


def load_fixture(w, h):
    with open(os.path.join(FIXTURES, f"mirror-{w}x{h}.h264pk"), "rb") as fh:
        data = fh.read()
    assert data[:8] == b"AH264PK1"
    pos, pkts = 16, []
    while pos + 5 <= len(data):
        flags, n = struct.unpack(">BI", data[pos:pos + 5])
        pkts.append((flags, data[pos + 5:pos + 5 + n]))
        pos += 5 + n
    return pkts


def png_bytes(w, h, rgb_rows):
    raw = b"".join(b"\0" + row for row in rgb_rows)
    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


def screencap_png(dev):
    # same picture as the H.264 fixture (red background, white bar, black box)
    w, h = (640, 360) if dev.get("landscape") else (360, 640)
    bg, white, black = bytes((220, 30, 30)), b"\xff\xff\xff", b"\0\0\0"
    plain = bg * w
    bar = bg * 20 + white * (w - 40) + bg * 20
    box = bg * 20 + black * 60 + bg * (w - 80)
    return png_bytes(w, h, [bar if 40 <= y < 100 else box if h - 120 <= y < h - 60 else plain for y in range(h)])


def scrcpy_launch(sock, dev, cmd):
    """The shell process running the scrcpy server: stays open for the whole session."""
    m = re.match(r"CLASSPATH=(\S+) app_process / com\.genymobile\.scrcpy\.Server (\S+)(.*)$", cmd)
    if not m:
        sock.sendall(b"Aborted\n")
        return
    jar, version, rest = m.group(1), m.group(2), m.group(3).split()
    path = host_path(dev, jar)
    if not path or not os.path.isfile(path):
        sock.sendall(b"Error: Could not find or load main class com.genymobile.scrcpy.Server\n"
                     b"Caused by: java.lang.ClassNotFoundException: com.genymobile.scrcpy.Server\n")
        return
    if version != SCRCPY_VERSION:
        sock.sendall(f"[server] ERROR: The server version ({SCRCPY_VERSION}) does not match the client ({version})\n".encode())
        return
    opts = {}
    for kv in rest:
        if "=" not in kv:
            sock.sendall(f"[server] ERROR: Invalid key=value pair: \"{kv}\"\n".encode())
            return
        k, v = kv.split("=", 1)
        opts[k] = v
    if opts.get("list_apps") == "true":
        if opts.get("cleanup", "true") == "true":
            os.remove(path)   # list mode deletes the jar unless cleanup=false
        time.sleep(0.4)
        sock.sendall(f"[server] INFO: Device: [{dev['props'].get('ro.product.manufacturer')}] {dev['model']} "
                     f"(Android {dev['props'].get('ro.build.version.release')})\n"
                     "[server] INFO: Processing Android apps... (this may take some time)\n"
                     f"[server] INFO: {app_list_message(dev)}\n".encode())
        log(f"{dev['serial']}: apps: listed app names")
        return
    scid = opts.get("scid", "")
    if not re.fullmatch(r"[0-9a-f]{8}", scid) or int(scid, 16) >= 0x80000000:
        sock.sendall(b"[server] ERROR: Invalid scid\n")
        return
    if dev.get("mirror_fail"):
        sock.sendall(f"[server] INFO: Device: [{dev['props'].get('ro.product.manufacturer')}] {dev['model']}\n".encode())
        time.sleep(0.3)
        sock.sendall(b"[server] ERROR: Could not open video stream\njava.io.IOException: android.media.MediaCodec$CodecException: Error 0xfffffff4\n")
        return
    mirror_log(dev, "start " + " ".join(f"{k}={opts[k]}" for k in sorted(opts) if k != "scid"))
    sess = {"dev": dev, "opts": opts, "conns": [], "closed": False, "video": opts.get("video", "true") == "true"}
    with SCRCPY_COND:
        SCRCPY[scid] = sess
        SCRCPY_COND.notify_all()
    sock.sendall(f"[server] INFO: Device: [{dev['props'].get('ro.product.manufacturer')}] {dev['model']} "
                 f"(Android {dev['props'].get('ro.build.version.release')})\n".encode())
    threading.Thread(target=scrcpy_session, args=(sess, scid), daemon=True).start()
    try:
        sock.settimeout(None)
        while True:   # the client closes this socket to stop the server
            if not sock.recv(4096):
                break
    except OSError:
        pass
    sess["closed"] = True
    mirror_log(dev, "stop")
    with SCRCPY_COND:
        SCRCPY.pop(scid, None)
        SCRCPY_COND.notify_all()
    for c in sess["conns"]:
        try:
            c.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass


def scrcpy_connect(sock, dev, name):
    """localabstract:scrcpy_<scid>: hands the socket to the session (or fails like adb when nobody listens)."""
    scid = name[len("scrcpy_"):]
    with SCRCPY_COND:
        sess = SCRCPY.get(scid)
        if not sess or sess["dev"] is not dev or len(sess["conns"]) >= (2 if sess["video"] else 1):
            fail(sock, "closed")
            return
        okay(sock)
        done = threading.Event()
        sess["conns"].append(sock)
        sess.setdefault("done", []).append(done)
        SCRCPY_COND.notify_all()
    done.wait()   # keep the handler thread (and the socket) alive


def scrcpy_session(sess, scid):
    dev = sess["dev"]
    need = 2 if sess["video"] else 1
    with SCRCPY_COND:
        deadline = time.time() + 15
        while len(sess["conns"]) < 1 and not sess["closed"] and time.time() < deadline:
            SCRCPY_COND.wait(0.2)
        if len(sess["conns"]) < 1:
            return
    first = sess["conns"][0]
    try:
        first.sendall(b"\0")   # dummy byte
        with SCRCPY_COND:
            deadline = time.time() + 5
            while len(sess["conns"]) < need and not sess["closed"] and time.time() < deadline:
                SCRCPY_COND.wait(0.2)
            if len(sess["conns"]) < need:
                return
        name = dev["model"].replace("_", "-").encode()[:63]
        first.sendall(name + b"\0" * (64 - len(name)))
        control = sess["conns"][-1]
        if sess["video"]:
            threading.Thread(target=scrcpy_control, args=(sess, control), daemon=True).start()
            scrcpy_video(sess, first)
        else:
            scrcpy_control(sess, control)
    except OSError:
        pass
    finally:
        for d in sess.get("done", []):
            d.set()


def scrcpy_video(sess, sock):
    dev = sess["dev"]
    opts = sess["opts"]
    fps = max(1, min(60, int(opts.get("max_fps", "30") or 30)))
    fps = min(fps, 30)
    sock.sendall(struct.pack(">I", 0x68323634))   # "h264"
    current = None
    t0 = time.time()
    n = 0
    while not sess["closed"]:
        orient = "landscape" if dev.get("landscape") else "portrait"
        if orient != current:   # new session: size + config + stream from its first (key) frame
            current = orient
            w, h = (640, 360) if orient == "landscape" else (360, 640)
            pkts = load_fixture(w, h)
            sock.sendall(struct.pack(">III", 0x80000000, w, h))
            flags, config = pkts[0]
            sock.sendall(struct.pack(">QI", 1 << 62, len(config)) + config)
            frames = pkts[1:]
            i = 0
        flags, data = frames[i % len(frames)]
        pts = int(n * 1000000 / fps)
        sock.sendall(struct.pack(">QI", pts | ((1 << 61) if flags & 2 else 0), len(data)) + data)
        i += 1
        n += 1
        if dev.get("mirror_static") and i % len(frames) == 0:
            i = len(frames) - 1   # stop on the last frame (static screen)
        delay = t0 + n / fps - time.time()
        if delay > 0:
            time.sleep(delay)


def scrcpy_control(sess, sock):
    try:
        _scrcpy_control(sess, sock)
    except (OSError, ConnectionError, struct.error):
        pass


def _scrcpy_control(sess, sock):
    dev = sess["dev"]
    def rd(n):
        return recv_exact(sock, n)
    while not sess["closed"]:
        t = rd(1)
        if not t:
            break
        t = t[0]
        name = CTL_NAMES.get(t, f"type{t}")
        if t == 0:
            action, code, repeat, meta = struct.unpack(">BIII", rd(13))
            mirror_log(dev, f"key action={action} code={code} repeat={repeat} meta={meta}")
        elif t == 1:
            (n,) = struct.unpack(">I", rd(4))
            mirror_log(dev, "text " + rd(n).decode("utf-8", "replace"))
        elif t == 2:
            action, pid, x, y, w, h, pressure, ab, buttons = struct.unpack(">BQiiHHHII", rd(31))
            mirror_log(dev, f"touch action={action} x={x} y={y} size={w}x{h} pressure={pressure} buttons={buttons}")
        elif t == 3:
            x, y, w, h, hs, vs, buttons = struct.unpack(">iiHHhhI", rd(20))
            mirror_log(dev, f"scroll x={x} y={y} size={w}x{h} h={hs} v={vs}")
        elif t == 4:
            mirror_log(dev, f"back action={rd(1)[0]}")
        elif t == 8:
            copy_key = rd(1)[0]
            mirror_log(dev, f"get_clipboard copy_key={copy_key}")
            text = dev.get("clipboard", "").encode()
            sock.sendall(b"\0" + struct.pack(">I", len(text)) + text)
        elif t == 9:
            seq, paste, n = struct.unpack(">QBI", rd(13))
            text = rd(n).decode("utf-8", "replace")
            dev["clipboard"] = text
            mirror_log(dev, f"set_clipboard paste={paste} text={text}")
            if seq:
                sock.sendall(b"\1" + struct.pack(">Q", seq))
        elif t == 10:
            mirror_log(dev, f"display_power on={rd(1)[0]}")
        elif t == 11:
            dev["landscape"] = not dev.get("landscape")
            mirror_log(dev, "rotate")
        elif t in (5, 6, 7, 17):
            mirror_log(dev, name)
        else:
            mirror_log(dev, f"unknown control message {t}")
            break

# ---------------------------------------------------------------------------
# Server
# ---------------------------------------------------------------------------
class Handler(socketserver.BaseRequestHandler):
    def handle(self):
        sock = self.request
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        try:
            self.serve(sock)
        except (ConnectionError, BrokenPipeError, ConnectionResetError):
            pass
        except Exception as e:  # pragma: no cover - debugging aid
            log("error:", repr(e))

    def serve(self, sock):
        req = read_request(sock)
        if VERBOSE[0]:
            log("host request:", req)
        if req == "host:version":
            okay(sock, "0029")
            return
        if req in ("host:devices", "host:devices-l"):
            lines = []
            for d in DEVICES:
                if req == "host:devices":
                    lines.append(f"{d['serial']}\t{d['state']}")
                elif d["state"] == "device":
                    lines.append(f"{d['serial']:<22} device product:{d['product']} model:{d['model']} device:{d['device']} transport_id:{d['tid']}")
                else:
                    lines.append(f"{d['serial']:<22} {d['state']} transport_id:{d['tid']}")
            okay(sock, "".join(l + "\n" for l in lines))
            return
        if req == "host:kill":
            okay(sock)
            os._exit(0)
        m = re.match(r"host-serial:(.+):features$", req)
        if m:
            d = find_device(m.group(1))
            if not d:
                fail(sock, f"device '{m.group(1)}' not found")
                return
            okay(sock, d["features"])
            return
        m = re.match(r"host:transport:(.+)$", req)
        if m:
            d = find_device(m.group(1))
            if not d:
                fail(sock, f"device '{m.group(1)}' not found")
                return
            if d["state"] != "device":
                fail(sock, "device unauthorized.\nThis adb server's $ADB_VENDOR_KEYS is not set" if d["state"] == "unauthorized" else f"device {d['state']}")
                return
            okay(sock)
            svc = read_request(sock)
            if VERBOSE[0]:
                log(d["serial"], "service:", svc[:200])
            if svc.startswith("shell:CLASSPATH="):
                okay(sock)
                scrcpy_launch(sock, d, svc[6:])
                return
            if svc.startswith("localabstract:scrcpy_"):
                scrcpy_connect(sock, d, svc[len("localabstract:"):])
                return
            if svc == "exec:screencap -p":
                okay(sock)
                sock.sendall(screencap_png(d))
                return
            if svc.startswith("shell:"):
                okay(sock)
                out = run_shell(d, svc[6:])
                sock.sendall(out.encode())
                return
            if svc == "sync:":
                okay(sock)
                sync_service(sock, d)
                return
            fail(sock, f"unsupported service {svc}")
            return
        fail(sock, f"unknown host service {req}")


class Server(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--root", default="/tmp/fakephone", help="backing directory of the main device")
    ap.add_argument("--init", action="store_true", help="(re)create a sample file system in --root")
    ap.add_argument("--port", type=int, default=5037)
    ap.add_argument("--unauthorized-device", action="store_true", help="also show a device waiting for authorization")
    ap.add_argument("--second-device", action="store_true", help="add a second (emulator) device")
    ap.add_argument("--sdcard", action="store_true", help="the main device has an SD card (/storage/" + SD_CARD_ID + ")")
    ap.add_argument("--no-v2", action="store_true", help="advertise no stat_v2/ls_v2 (old devices)")
    ap.add_argument("--throttle", type=float, default=0, help="limit transfers to N MB/s (to watch progress bars)")
    ap.add_argument("--install-delay", type=float, default=1.5)
    ap.add_argument("--mirror-log", help="append scrcpy control messages to this file")
    ap.add_argument("--mirror-fail", action="store_true", help="the main device's video encoder fails")
    ap.add_argument("--mirror-static", action="store_true", help="the mirrored screen stops changing after one loop")
    ap.add_argument("-v", "--verbose", action="store_true")
    a = ap.parse_args()
    VERBOSE[0] = a.verbose
    MIRROR_LOG[0] = a.mirror_log
    if a.init or not os.path.exists(a.root):
        init_root(a.root)
    if a.sdcard:
        add_sdcard(a.root)
    feats = "shell_v2,cmd,stat_v2,ls_v2,fixed_push_mkdir,apex,abb,fixed_push_symlink_timestamp,abb_exec,remount_shell,track_app,sendrecv_v2"
    if a.no_v2:
        feats = "shell_v2,cmd"
    DEVICES.append({
        "serial": "R5CW71XQ2LM", "state": "device", "model": "SM_S911B", "product": "dm1qxeea", "device": "dm1q", "tid": 1,
        "root": os.path.abspath(a.root), "features": feats, "throttle": a.throttle * 1024 * 1024, "install_delay": a.install_delay,
        "mirror_fail": a.mirror_fail, "mirror_static": a.mirror_static, "clipboard": "copied on the phone",
        "props": {"ro.product.manufacturer": "samsung", "ro.product.model": "SM-S911B", "ro.build.version.release": "15",
                  "ro.build.version.sdk": "35", "ro.product.cpu.abi": "arm64-v8a"},
    })
    if a.second_device:
        root2 = os.path.abspath(a.root) + "-emu"
        if a.init or not os.path.exists(root2):
            init_root(root2)
        DEVICES.append({
            "serial": "emulator-5554", "state": "device", "model": "sdk_gphone64_x86_64", "product": "sdk_gphone64_x86_64",
            "device": "emu64xa", "tid": 2, "root": root2, "features": feats, "throttle": a.throttle * 1024 * 1024,
            "install_delay": a.install_delay,
            "props": {"ro.product.manufacturer": "Google", "ro.product.model": "sdk_gphone64_x86_64",
                      "ro.build.version.release": "14", "ro.build.version.sdk": "34", "ro.product.cpu.abi": "x86_64"},
        })
    if a.unauthorized_device:
        DEVICES.append({"serial": "9B061FFAZ004RS", "state": "unauthorized", "model": "", "product": "", "device": "", "tid": 3,
                        "root": "/nonexistent", "features": "", "props": {}})
    srv = Server(("127.0.0.1", a.port), Handler)
    log(f"listening on 127.0.0.1:{a.port} with {len(DEVICES)} device(s)")
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
