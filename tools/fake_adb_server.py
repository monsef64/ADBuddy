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

Usage:
  python3 tools/fake_adb_server.py --root /tmp/fakephone --init
  python3 tools/fake_adb_server.py --root /tmp/fakephone --unauthorized-device

This is a test tool only; it is not used by the application itself.
"""
import argparse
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
    prog, args = argv[0], argv[1:]
    serial = dev["serial"]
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
        return "".join(f"package:{n}\n" for n, _ in INSTALLED.get(serial, [])), 0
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
    ap.add_argument("--no-v2", action="store_true", help="advertise no stat_v2/ls_v2 (old devices)")
    ap.add_argument("--throttle", type=float, default=0, help="limit transfers to N MB/s (to watch progress bars)")
    ap.add_argument("--install-delay", type=float, default=1.5)
    ap.add_argument("-v", "--verbose", action="store_true")
    a = ap.parse_args()
    VERBOSE[0] = a.verbose
    if a.init or not os.path.exists(a.root):
        init_root(a.root)
    feats = "shell_v2,cmd,stat_v2,ls_v2,fixed_push_mkdir,apex,abb,fixed_push_symlink_timestamp,abb_exec,remount_shell,track_app,sendrecv_v2"
    if a.no_v2:
        feats = "shell_v2,cmd"
    DEVICES.append({
        "serial": "R5CW71XQ2LM", "state": "device", "model": "SM_S911B", "product": "dm1qxeea", "device": "dm1q", "tid": 1,
        "root": os.path.abspath(a.root), "features": feats, "throttle": a.throttle * 1024 * 1024, "install_delay": a.install_delay,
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
