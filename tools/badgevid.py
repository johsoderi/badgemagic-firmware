#!/usr/bin/env python3
"""
badgevid.py - play a video file on a Badge Magic LED badge (11x44) over USB.

Needs the badgemagic-toolkit firmware (USB streaming) on the badge,
ffmpeg on PATH, and the Python 'hidapi' package. --grey needs the
greyscale build of the firmware.

  python badgevid.py video.mp4
  python badgevid.py video.mp4 --grey             # 16 grey levels
  python badgevid.py video.mp4 --fit pad --loop
  python badgevid.py --test-gradient              # 16 grey bars, to check the badge
  python badgevid.py video.mp4 --dry-run          # ASCII preview, no badge

Frame format (toolkit "ng" protocol over USB HID):
  b"NG" + uint16le(len) + payload, sent as 64-byte HID OUT reports (report ID 0)
  payload 0x02 0x00          -> enter streaming mode
  payload 0x02 0x01          -> leave streaming mode
  payload 0x03 + 44*uint16le -> 1-bit frame, one word per column, bit 0 = top row
  payload 0x09 + 4*44*uint16le
                             -> 16-level frame as 4 bit planes, plane 0 (weight 1)
                                first; the badge lights plane p for 2^p time units
"""
import argparse
import os
import shutil
import struct
import subprocess
import sys
import time

COLS, ROWS = 44, 11
VID, PID = 0x0416, 0x5020
CMD_STREAM_SET, CMD_STREAM_BM, CMD_STREAM_GREY = 2, 3, 9
GREY_LEVELS = 16
STILL_EXT = {".png", ".jpg", ".jpeg", ".bmp", ".webp", ".tif", ".tiff"}

# 4x4 Bayer matrix as thresholds in (0, 1)
BAYER4 = [[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]]
BAYER_T = [[(v + 0.5) / 16 for v in row] for row in BAYER4]


# ------------------------------------------------------------------ badge I/O

class Badge:
    def __init__(self):
        try:
            import hid
        except ImportError:
            sys.exit("missing Python package: pip install hidapi")
        devs = [d for d in hid.enumerate(VID, PID)
                if d.get("interface_number", 0) in (0, -1)]
        if not devs:
            sys.exit("no badge found on USB (plugged in, switched on?)")
        d = devs[0]
        if (d.get("manufacturer_string") or "") != "FOSSASIA WAS HERE":
            sys.exit("badge found, but it is not running the open firmware "
                     f"(manufacturer: {d.get('manufacturer_string')!r})")
        self.dev = hid.device()
        self.dev.open_path(d["path"])

    def _ng(self, payload):
        data = b"NG" + struct.pack("<H", len(payload)) + payload
        for i in range(0, len(data), 64):
            chunk = data[i:i + 64]
            self.dev.write(b"\x00" + chunk + bytes(64 - len(chunk)))

    def stream_on(self):
        self._ng(bytes([CMD_STREAM_SET, 0]))
        time.sleep(0.05)

    def stream_off(self):
        self._ng(bytes([CMD_STREAM_SET, 1]))

    def frame(self, cols):
        self._ng(bytes([CMD_STREAM_BM]) +
                 b"".join(struct.pack("<H", c & 0x7FF) for c in cols))

    def frame_grey(self, planes):
        self._ng(bytes([CMD_STREAM_GREY]) +
                 b"".join(struct.pack("<H", c & 0x7FF)
                          for plane in planes for c in plane))

    def close(self):
        try:
            self.dev.close()
        except Exception:
            pass


# ------------------------------------------------------------------ video in

def probe_fps(path):
    try:
        out = subprocess.run(
            ["ffprobe", "-v", "error", "-select_streams", "v:0",
             "-show_entries", "stream=avg_frame_rate", "-of", "csv=p=0", path],
            capture_output=True, text=True, check=True).stdout.strip()
        num, _, den = out.partition("/")
        fps = float(num) / float(den or 1)
        return fps if fps > 0 else None
    except Exception:
        return None


def ffmpeg_frames(path, fps, fit, start=None):
    """Yield 44x11 grayscale frames (bytes, row-major) decoded by ffmpeg."""
    if fit == "crop":
        vf = (f"scale={COLS}:{ROWS}:force_original_aspect_ratio=increase:flags=area,"
              f"crop={COLS}:{ROWS}")
    elif fit == "pad":
        vf = (f"scale={COLS}:{ROWS}:force_original_aspect_ratio=decrease:flags=area,"
              f"pad={COLS}:{ROWS}:(ow-iw)/2:(oh-ih)/2")
    else:  # stretch
        vf = f"scale={COLS}:{ROWS}:flags=area"
    if fps:                     # stills: no fps filter, it drops the only frame
        vf = f"fps={fps}," + vf
    cmd = ["ffmpeg", "-v", "error"]
    if start:
        cmd += ["-ss", str(start)]
    cmd += ["-i", path, "-vf", vf, "-pix_fmt", "gray", "-f", "rawvideo", "-"]
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE)
    size = COLS * ROWS
    try:
        while True:
            buf = proc.stdout.read(size)
            if len(buf) < size:
                break
            yield buf
    finally:
        proc.kill()
        proc.wait()


# ------------------------------------------------------------------ image -> levels

def adjust(px, auto, gamma, invert):
    """px: list of 0..255 ints. Returns list of floats 0..1."""
    if auto:
        lo, hi = min(px), max(px)
        span = hi - lo
        if span < 24:          # nearly flat frame: don't blow up noise
            lo, span = 0, 255
        px = [(p - lo) / span for p in px]
    else:
        px = [p / 255.0 for p in px]
    px = [min(max(p, 0.0), 1.0) for p in px]
    if gamma != 1.0:
        px = [p ** gamma for p in px]
    if invert:
        px = [1.0 - p for p in px]
    return px


def quantize(px, levels, method):
    """px: ROWS*COLS floats 0..1, row-major. Returns ROWS lists of COLS ints
    in 0..levels-1."""
    top = levels - 1
    img = [[px[r * COLS + c] * top for c in range(COLS)] for r in range(ROWS)]
    out = [[0] * COLS for _ in range(ROWS)]
    if method == "threshold":
        for r in range(ROWS):
            for c in range(COLS):
                out[r][c] = min(top, max(0, int(img[r][c] + 0.5)))
    elif method == "bayer":
        for r in range(ROWS):
            for c in range(COLS):
                v = img[r][c]
                q = int(v)
                if v - q > BAYER_T[r & 3][c & 3]:
                    q += 1
                out[r][c] = min(top, max(0, q))
    else:  # floyd-steinberg
        for r in range(ROWS):
            for c in range(COLS):
                old = img[r][c]
                q = min(top, max(0, int(old + 0.5)))
                out[r][c] = q
                err = old - q
                if c + 1 < COLS:
                    img[r][c + 1] += err * 7 / 16
                if r + 1 < ROWS:
                    if c > 0:
                        img[r + 1][c - 1] += err * 3 / 16
                    img[r + 1][c] += err * 5 / 16
                    if c + 1 < COLS:
                        img[r + 1][c + 1] += err * 1 / 16
    return out


def to_cols(lv, bit=0):
    """Column words for bit 'bit' of each pixel's level."""
    cols = [0] * COLS
    for c in range(COLS):
        w = 0
        for r in range(ROWS):
            if (lv[r][c] >> bit) & 1:
                w |= 1 << r
        cols[c] = w
    return cols


def to_planes(lv):
    return [to_cols(lv, p) for p in range(4)]


SHADES = " .'`,:;-~=+*o#%@"   # 16 entries for the ASCII preview


def ascii_frame(lv, levels):
    if levels == 2:
        return "\n".join("".join("#" if p else "." for p in row) for row in lv)
    return "\n".join("".join(SHADES[p] for p in row) for row in lv)


def gradient_levels():
    return [[min(15, c * 16 // COLS) for c in range(COLS)] for _ in range(ROWS)]


def show_still(a, levels):
    """Decode a picture once and hold it on the badge until Ctrl-C."""
    frames = list(ffmpeg_frames(a.video, None, a.fit))
    if not frames:
        sys.exit("ffmpeg could not read the picture: " + a.video)
    gamma = a.gamma * (a.led_gamma if levels > 2 else 1.0)
    px = adjust(list(frames[0]), not a.no_auto, gamma, a.invert)
    lv = quantize(px, levels, a.dither)
    if a.dry_run:
        print(ascii_frame(lv, levels))
        return
    badge = Badge()
    badge.stream_on()
    send = (lambda: badge.frame_grey(to_planes(lv))) if levels > 2 \
        else (lambda: badge.frame(to_cols(lv)))
    send()
    print(f"showing {a.video} ({'16 greys' if levels > 2 else '1-bit'}, fit={a.fit}); "
          "Ctrl-C to stop")
    try:
        while True:
            time.sleep(1)
            send()
    except KeyboardInterrupt:
        pass
    finally:
        badge.stream_off()
        badge.close()


# ------------------------------------------------------------------ main

def main():
    ap = argparse.ArgumentParser(description="Play a video on a Badge Magic LED badge.")
    ap.add_argument("video", nargs="?")
    ap.add_argument("--grey", action="store_true",
                    help="16 grey levels (needs the greyscale firmware)")
    ap.add_argument("--fps", type=float,
                    help="frames per second sent to the badge (default: the video's, max 30)")
    ap.add_argument("--fit", choices=["crop", "pad", "stretch"], default="crop",
                    help="how to fit the picture into 44x11 (default: crop)")
    ap.add_argument("--dither", choices=["bayer", "floyd", "threshold"], default="bayer",
                    help="bayer is steadiest for video, floyd shows more detail but "
                         "shimmers, threshold just rounds (default: bayer)")
    ap.add_argument("--no-auto", action="store_true",
                    help="turn off per-frame contrast stretching")
    ap.add_argument("--gamma", type=float, default=1.0,
                    help=">1 darkens mid-tones, <1 brightens them (default 1.0)")
    ap.add_argument("--led-gamma", type=float, default=2.2,
                    help="grey mode: maps picture brightness to LED on-time so mid-greys "
                         "look right; lower it if shadows vanish (default 2.2)")
    ap.add_argument("--invert", action="store_true")
    ap.add_argument("--start", help="start at this time, e.g. 1:23 or 83")
    ap.add_argument("--loop", action="store_true", help="repeat until Ctrl-C")
    ap.add_argument("--test-gradient", action="store_true",
                    help="show 16 grey bars, dark to bright from left to right")
    ap.add_argument("--dry-run", action="store_true",
                    help="print frames as ASCII instead of sending them")
    a = ap.parse_args()

    levels = GREY_LEVELS if (a.grey or a.test_gradient) else 2

    if a.test_gradient:
        lv = gradient_levels()
        if a.dry_run:
            print(ascii_frame(lv, GREY_LEVELS))
            return
        badge = Badge()
        badge.stream_on()
        badge.frame_grey(to_planes(lv))
        print("16 bars, darkest left. Each bar should be a bit brighter than the one\n"
              "to its left. Ctrl-C to stop.")
        try:
            while True:
                time.sleep(1)
                badge.frame_grey(to_planes(lv))
        except KeyboardInterrupt:
            pass
        finally:
            badge.stream_off()
            badge.close()
        return

    if not a.video:
        ap.error("give a video file (or --test-gradient)")
    if not shutil.which("ffmpeg"):
        sys.exit("ffmpeg not found (macOS: brew install ffmpeg)")
    if not os.path.exists(a.video):
        sys.exit("no such file: " + a.video)

    if os.path.splitext(a.video)[1].lower() in STILL_EXT:
        show_still(a, levels)
        return

    fps = a.fps or min(probe_fps(a.video) or 25.0, 30.0)
    period = 1.0 / fps
    # in grey mode the badge's on-time is linear, the eye is not
    gamma = a.gamma * (a.led_gamma if levels > 2 else 1.0)

    badge = None if a.dry_run else Badge()
    if badge:
        badge.stream_on()
    print(f"playing {a.video} at {fps:g} fps, {'16 greys' if levels > 2 else '1-bit'}, "
          f"fit={a.fit}, dither={a.dither} (Ctrl-C to stop)")

    sent = late = 0
    t_report = time.monotonic()
    try:
        while True:
            next_t = time.monotonic()
            for raw in ffmpeg_frames(a.video, fps, a.fit, a.start):
                px = adjust(list(raw), not a.no_auto, gamma, a.invert)
                lv = quantize(px, levels, a.dither)
                if badge:
                    if levels > 2:
                        badge.frame_grey(to_planes(lv))
                    else:
                        badge.frame(to_cols(lv))
                else:
                    sys.stdout.write("\x1b[H\x1b[2J" + ascii_frame(lv, levels) + "\n")
                    sys.stdout.flush()
                sent += 1
                next_t += period
                delay = next_t - time.monotonic()
                if delay > 0:
                    time.sleep(delay)
                elif delay < -period:      # fell behind: drop the backlog
                    late += 1
                    next_t = time.monotonic()
                now = time.monotonic()
                if badge and now - t_report >= 5:
                    print(f"  {sent} frames sent, {late} catch-ups")
                    t_report = now
            if not a.loop:
                break
    except KeyboardInterrupt:
        pass
    finally:
        if badge:
            try:
                badge.stream_off()
            finally:
                badge.close()
        print(f"\nstopped after {sent} frames")


if __name__ == "__main__":
    main()
