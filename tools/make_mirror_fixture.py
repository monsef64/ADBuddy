#!/usr/bin/env python3
"""Generates tests/fixtures/mirror-360x640.h264pk and mirror-640x360.h264pk, the
H.264 streams the fake adb server plays as a phone screen (portrait, and
landscape after a rotation). Needs PyAV: pip install av.

Format: "AH264PK1", u32 width, u32 height, then packets: u8 flags (1 = config,
2 = key frame), u32 length (big endian), data (Annex B). The first packet is the
SPS/PPS config, like MediaCodec's codec-config buffer that scrcpy forwards.

Content: 60 frames; the background is red for frames 0-19, green for 20-39 and
blue for 40-59, with a white bar (y 40..100) and a black square that moves
along the bottom. Key frames every 20 frames so the stream can loop."""
import struct, sys
from fractions import Fraction

import av

N = 60

colors = [(220, 30, 30), (30, 200, 60), (40, 60, 230)]


def make(W, H, out):
    enc = av.CodecContext.create("libx264", "w")
    enc.width, enc.height, enc.pix_fmt = W, H, "yuv420p"
    enc.time_base = Fraction(1, 30)
    enc.framerate = 30
    enc.flags |= av.codec.context.Flags.global_header
    enc.options = {"profile": "baseline", "tune": "zerolatency", "preset": "veryfast",
                   "g": "20", "keyint_min": "20", "sc_threshold": "0", "bf": "0", "crf": "30",
                   "x264-params": "repeat-headers=0:annexb=1"}
    enc.open()

    packets = []
    def take(pkts):
        for p in pkts:
            packets.append((2 if p.is_keyframe else 0, bytes(p)))

    def render(i):
        """Returns the frame as rows of RGB bytes."""
        bg = bytes(colors[i // 20])
        white, black = b"\xff\xff\xff", b"\0\0\0"
        x = 20 + (i * 5) % (W - 100)
        plain = bg * W
        bar = bg * 20 + white * (W - 40) + bg * 20
        box = bg * x + black * 60 + bg * (W - x - 60)
        return [bar if 40 <= y < 100 else box if H - 120 <= y < H - 60 else plain for y in range(H)]

    for i in range(N):
        f = av.VideoFrame(W, H, "rgb24")
        plane = f.planes[0]
        pad = b"\0" * (plane.line_size - W * 3)
        plane.update(b"".join(row + pad for row in render(i)))
        f = f.reformat(format="yuv420p")
        f.pts = i
        take(enc.encode(f))
    take(enc.encode(None))

    config = bytes(enc.extradata)
    assert config.startswith(b"\0\0\0\1") or config.startswith(b"\0\0\1"), "extradata is not Annex B"
    assert len(packets) == N, len(packets)
    with open(out, "wb") as fh:
        fh.write(b"AH264PK1" + struct.pack(">II", W, H))
        for flags, data in [(1, config)] + packets:
            fh.write(struct.pack(">BI", flags, len(data)) + data)
    print(out, "config", len(config), "frames", len(packets), "keys", sum(1 for f, _ in packets if f & 2),
          "bytes", sum(len(d) for _, d in packets))


if __name__ == "__main__":
    d = sys.argv[1] if len(sys.argv) > 1 else "tests/fixtures"
    make(360, 640, f"{d}/mirror-360x640.h264pk")
    make(640, 360, f"{d}/mirror-640x360.h264pk")
