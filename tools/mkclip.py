#!/usr/bin/env python3
"""
mkclip.py - add a video clip to the firmware's DEMOS menu (16 grey levels,
44x11). Every clip gets its own menu entry, named by --name.

  python tools/mkclip.py --cradle --name CRADLE              # Newton's cradle
  python tools/mkclip.py clip.mp4 --name WAVES --start 3 --seconds 8 --fps 20
  python tools/mkclip.py --list
  python tools/mkclip.py --remove WAVES

Writes src/clips/<name>.h and src/clips/index.h, which the firmware picks up
at the next build. src/clips/ is ignored by git: clips may be copyrighted.
With --preview FILE.gif it also writes a simulated LED preview.

Clip format, per frame, pixels row-major (y * 44 + x), relative to the
previous frame (the first frame relative to black):
  0x00-0x7F  n = byte + 1 pixels unchanged
  0x80-0xFF  n = (byte & 0x7F) + 1 new levels follow, 2 per byte,
             high nibble first (an odd count leaves the last low nibble unused)
"""
import argparse
import math
import os
import shutil
import subprocess
import sys

W, H = 44, 11
N = W * H


# ------------------------------------------------------------------ levels

def to_levels(px, led_gamma=2.2):
    """px: N perceived-brightness floats 0..1 -> N LED levels 0..15.
    The badge's levels are linear on-time; the eye is not."""
    return [max(0, min(15, int(round(15 * max(0.0, min(1.0, v)) ** led_gamma))))
            for v in px]


# ------------------------------------------------------------------ codec

def encode(frames):
    out = bytearray()
    prev = [0] * N
    for f in frames:
        assert len(f) == N
        i = 0
        while i < N:
            if f[i] == prev[i]:
                n = 1
                while i + n < N and n < 128 and f[i + n] == prev[i + n]:
                    n += 1
                out.append(n - 1)
                i += n
            else:
                # a literal run; absorb short unchanged gaps (cheaper than a skip)
                n = 1
                while i + n < N and n < 128:
                    if f[i + n] != prev[i + n]:
                        n += 1
                        continue
                    gap = 1
                    while i + n + gap < N and f[i + n + gap] == prev[i + n + gap] and gap < 3:
                        gap += 1
                    if gap < 3 and i + n + gap < N and n + gap < 128:
                        n += gap
                    else:
                        break
                out.append(0x80 | (n - 1))
                vals = f[i:i + n]
                for k in range(0, n, 2):
                    hi = vals[k]
                    lo = vals[k + 1] if k + 1 < n else 0
                    out.append((hi << 4) | lo)
                i += n
        prev = list(f)
    return bytes(out)


def decode(data, nframes):
    """Reference decoder, same as the firmware's: used to check encode()."""
    lv = [0] * N
    p = 0
    frames = []
    for _ in range(nframes):
        i = 0
        while i < N:
            tok = data[p]
            p += 1
            n = (tok & 0x7F) + 1
            if not tok & 0x80:
                i += n
            else:
                for k in range(n):
                    b = data[p + (k >> 1)]
                    lv[i] = (b & 15) if (k & 1) else (b >> 4)
                    i += 1
                p += (n + 1) >> 1
        frames.append(list(lv))
    assert p == len(data)
    return frames


# ------------------------------------------------------------------ sources

def ffmpeg_frames(path, fps, fit, start, seconds):
    if fit == "crop":
        vf = (f"scale={W}:{H}:force_original_aspect_ratio=increase:flags=area,"
              f"crop={W}:{H}")
    elif fit == "pad":
        vf = (f"scale={W}:{H}:force_original_aspect_ratio=decrease:flags=area,"
              f"pad={W}:{H}:(ow-iw)/2:(oh-ih)/2")
    else:
        vf = f"scale={W}:{H}:flags=area"
    cmd = ["ffmpeg", "-v", "error"]
    if start:
        cmd += ["-ss", str(start)]
    if seconds:
        cmd += ["-t", str(seconds)]
    cmd += ["-i", path, "-vf", f"fps={fps}," + vf, "-pix_fmt", "gray",
            "-f", "rawvideo", "-"]
    raw = subprocess.run(cmd, capture_output=True, check=True).stdout
    return [[b / 255.0 for b in raw[i:i + N]] for i in range(0, len(raw) - N + 1, N)]


def cradle_frames(fps):
    """Newton's cradle, drawn antialiased at 44x11 with cairo.
    One ball for 4 swings, a hand lifts a second ball, two balls for 4 swings,
    the second ball is lowered again: a seamless 14.4 s loop."""
    import cairocffi as cairo

    r = 2.0                       # ball radius, px
    d = 2 * r                     # touching balls
    cx0 = W / 2 - 2 * d + 0.5     # leftmost rest position (5 balls); +0.5 puts
                                  # every string on a pixel centre, not between two
    pivot_y = 0.55
    L = 7.75                      # string length, px: ball centre at y 8.3
    th0 = math.radians(40)
    T = 1.6                       # one full cycle (out, back, out, back), s
    q = T / 4
    lift = 0.8                    # hand lifting / lowering the 2nd ball, s

    def cycle_angles(t, k):
        """angles of the 5 balls at time t within one cycle, k balls moving"""
        a = [0.0] * 5
        if t < q:                                   # left group falls
            left, right = -th0 * math.cos(math.pi / 2 * t / q), 0.0
        elif t < 2 * q:                             # right group rises
            left, right = 0.0, th0 * math.sin(math.pi / 2 * (t - q) / q)
        elif t < 3 * q:                             # right group falls
            left, right = 0.0, th0 * math.cos(math.pi / 2 * (t - 2 * q) / q)
        else:                                       # left group rises
            left, right = -th0 * math.sin(math.pi / 2 * (t - 3 * q) / q), 0.0
        for i in range(k):
            a[i] = left
            a[4 - i] = right
        return a

    def ease(x):
        return 0.5 - 0.5 * math.cos(math.pi * max(0.0, min(1.0, x)))

    plan = [("swing", 1, 4 * T), ("lift", +1, lift), ("swing", 2, 4 * T), ("lift", -1, lift)]
    total = sum(p[2] for p in plan)
    nframes = int(round(total * fps))

    surf = cairo.ImageSurface(cairo.FORMAT_ARGB32, W, H)
    frames = []
    for fi in range(nframes):
        t = fi / fps
        for kind, arg, dur in plan:
            if t < dur:
                break
            t -= dur
        if kind == "swing":
            ang = cycle_angles(t % T, arg)
        else:
            # ball 0 held out; ball 1 raised (arg +1) or lowered (arg -1)
            x = ease(t / dur)
            ang = [-th0, -th0 * (x if arg > 0 else 1 - x), 0.0, 0.0, 0.0]

        c = cairo.Context(surf)
        c.set_source_rgb(0, 0, 0)
        c.paint()
        # frame bar
        c.set_source_rgb(0.42, 0.42, 0.42)
        c.set_line_width(0.75)
        c.move_to(cx0 - 3.2, pivot_y)
        c.line_to(cx0 + 4 * d + 3.2, pivot_y)
        c.stroke()
        balls = []
        for i in range(5):
            px = cx0 + i * d
            bx = px + L * math.sin(ang[i])
            by = pivot_y + L * math.cos(ang[i])
            balls.append((bx, by))
            # string
            c.set_source_rgb(0.8, 0.8, 0.8)   # thin, so it averages out dim
            c.set_line_width(0.5)
            c.move_to(px, pivot_y)
            c.line_to(bx, by)
            c.stroke()
        for bx, by in balls:
            # polished steel: bright highlight up-left, dark rim
            g = cairo.RadialGradient(bx - 0.75, by - 0.85, 0.15, bx, by, r)
            g.add_color_stop_rgb(0.0, 1.0, 1.0, 1.0)
            g.add_color_stop_rgb(0.35, 0.78, 0.78, 0.78)
            g.add_color_stop_rgb(1.0, 0.30, 0.30, 0.30)
            c.set_source(g)
            c.arc(bx, by, r, 0, 2 * math.pi)
            c.fill()
        surf.flush()
        buf = bytes(surf.get_data())
        stride = surf.get_stride()
        frames.append([buf[y * stride + x * 4 + 1] / 255.0      # green channel
                       for y in range(H) for x in range(W)])
    return frames


# ------------------------------------------------------------------ output

CLIPS_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src", "clips")


def clip_ident(name):
    return "".join(ch if ch.isalnum() else "_" for ch in name.lower())


def write_clip(name, data, nframes, frame_ms, title):
    os.makedirs(CLIPS_DIR, exist_ok=True)
    ident = clip_ident(name)
    with open(os.path.join(CLIPS_DIR, ident + ".h"), "w") as f:
        f.write(f"/* generated by tools/mkclip.py: {title} */\n")
        f.write(f"/* menu name: {name} */\n")
        f.write(f"/* {nframes} frames, {frame_ms} ms each, {len(data)} bytes */\n")
        f.write(f"static const uint8_t clip_{ident}[] = {{\n")
        for i in range(0, len(data), 16):
            f.write("\t" + ", ".join(f"0x{b:02x}" for b in data[i:i + 16]) + ",\n")
        f.write("};\n")
        f.write(f"#define CLIP_{ident.upper()}_FRAMES {nframes}\n")
        f.write(f"#define CLIP_{ident.upper()}_MS {frame_ms}\n")
    write_index()


def read_clips():
    """[(ident, menu name)] of the clips in src/clips, sorted by name"""
    out = []
    if os.path.isdir(CLIPS_DIR):
        for fn in sorted(os.listdir(CLIPS_DIR)):
            if fn.endswith(".h") and fn != "index.h":
                name = fn[:-2].capitalize()
                with open(os.path.join(CLIPS_DIR, fn)) as f:
                    for line in f:
                        if line.startswith("/* menu name: "):
                            name = line[len("/* menu name: "):-4]
                out.append((fn[:-2], name))
    return out


def write_index():
    clips = read_clips()
    with open(os.path.join(CLIPS_DIR, "index.h"), "w") as f:
        f.write("/* generated by tools/mkclip.py: the clips in DEMOS, in menu order */\n")
        f.write(f"#define VIDEO_CLIP_COUNT {len(clips)}\n")
        f.write("#define VIDEO_CLIP_LABELS " + ", ".join(f'"{n}"' for _, n in clips) + "\n")
        f.write("#ifdef VIDEO_CLIPS_DATA\n")
        for ident, _ in clips:
            f.write(f'#include "{ident}.h"\n')
        f.write("static const struct video_clip video_clips[] = {\n")
        for ident, _ in clips:
            u = ident.upper()
            f.write(f"\t{{ clip_{ident}, CLIP_{u}_FRAMES, CLIP_{u}_MS }},\n")
        f.write("};\n#endif\n")


def write_preview(path, frames, frame_ms):
    from PIL import Image, ImageDraw
    S, R = 10, 3.6
    col = (255, 60, 200)
    perc = [0] + [(l / 15) ** (1 / 2.2) for l in range(1, 16)]
    imgs = []
    for f in frames:
        im = Image.new("RGB", (W * S, H * S), (10, 8, 12))
        g = ImageDraw.Draw(im)
        for y in range(H):
            for x in range(W):
                b = perc[f[y * W + x]]
                cx, cy = x * S + S / 2, y * S + S / 2
                g.ellipse((cx - R, cy - R, cx + R, cy + R),
                          fill=tuple(int(v * b) for v in col) if b > 0 else (26, 24, 28))
        imgs.append(im)
    imgs[0].save(path, save_all=True, append_images=imgs[1:], duration=frame_ms, loop=0)


def main():
    ap = argparse.ArgumentParser(description="Make the DEMOS > VIDEO clip.")
    ap.add_argument("video", nargs="?", help="video or GIF (anything ffmpeg reads)")
    ap.add_argument("--cradle", action="store_true", help="generate a Newton's cradle")
    ap.add_argument("--fps", type=float, default=25)
    ap.add_argument("--fit", choices=["crop", "pad", "stretch"], default="crop")
    ap.add_argument("--start", help="start time in the source")
    ap.add_argument("--seconds", type=float, help="length to take from the source")
    ap.add_argument("--invert", action="store_true")
    ap.add_argument("--gamma", type=float, default=1.0, help="applied before LED gamma")
    ap.add_argument("--led-gamma", type=float, default=2.2)
    ap.add_argument("--title", default=None)
    ap.add_argument("--name", help="menu name, up to 10 characters (A-Z, 0-9, space)")
    ap.add_argument("--list", action="store_true", help="list the clips in the firmware")
    ap.add_argument("--remove", metavar="NAME", help="take a clip out of the firmware")
    ap.add_argument("--preview", help="also write a simulated LED preview GIF")
    ap.add_argument("--max-bytes", type=int, default=200 * 1024)
    a = ap.parse_args()

    if a.list:
        for ident, name in read_clips():
            print(f"{name:10s} src/clips/{ident}.h")
        return
    if a.remove:
        ident = clip_ident(a.remove)
        path = os.path.join(CLIPS_DIR, ident + ".h")
        if not os.path.exists(path):
            sys.exit(f"no clip named {a.remove}")
        os.remove(path)
        write_index()
        print(f"removed {a.remove}")
        return
    if not a.name:
        ap.error("give the clip a menu name with --name")
    name = a.name   # as typed: the menu shows it like that ("Nyan Cat")
    if len(name) > 10 or not all(ch.isalnum() or ch in " -" for ch in name):
        ap.error("--name: up to 10 characters, letters, digits, spaces and -")

    if a.cradle:
        px_frames = cradle_frames(a.fps)
        title = a.title or "Newton's cradle"
    elif a.video:
        if not shutil.which("ffmpeg"):
            sys.exit("ffmpeg not found")
        px_frames = ffmpeg_frames(a.video, a.fps, a.fit, a.start, a.seconds)
        title = a.title or os.path.basename(a.video)
    else:
        ap.error("give a video file or --cradle")
    if not px_frames:
        sys.exit("no frames")

    lv_frames = []
    for px in px_frames:
        if a.invert:
            px = [1 - v for v in px]
        if a.gamma != 1.0:
            px = [v ** a.gamma for v in px]
        lv_frames.append(to_levels(px, a.led_gamma))

    data = encode(lv_frames)
    assert decode(data, len(lv_frames)) == lv_frames, "codec round trip failed"
    if len(data) > a.max_bytes:
        sys.exit(f"clip is {len(data)} bytes, over --max-bytes {a.max_bytes}: "
                 "shorten it (--seconds) or lower --fps")
    frame_ms = int(round(1000 / a.fps))
    write_clip(name, data, len(lv_frames), frame_ms, title)
    raw = len(lv_frames) * N // 2
    print(f"{title}: {len(lv_frames)} frames at {a.fps:g} fps ({len(lv_frames) / a.fps:.1f} s), "
          f"{len(data)} bytes (uncompressed {raw}, {raw / max(1, len(data)):.1f}x) -> DEMOS > {name}")
    if a.preview:
        write_preview(a.preview, lv_frames, frame_ms)
        print("preview:", a.preview)


if __name__ == "__main__":
    main()
