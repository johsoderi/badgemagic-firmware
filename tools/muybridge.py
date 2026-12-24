#!/usr/bin/env python3
"""
muybridge.py - Eadweard Muybridge's "The Horse in Motion" (1878, public
domain) as a clip: the horse and jockey, inverted to bright on dark,
galloping across the badge and back in from the left.

  python tools/muybridge.py Muybridge_race_horse_animated.gif [--preview p.gif]

Made for the 300x200, 15-frame GIF from Wikimedia Commons:
https://commons.wikimedia.org/wiki/File:Muybridge_race_horse_animated.gif
"""
import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mkclip  # noqa: E402

from PIL import Image, ImageOps  # noqa: E402

W, H = mkclip.W, mkclip.H


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("gif")
    ap.add_argument("--name", default="HORSE")
    ap.add_argument("--fps", type=float, default=15)
    ap.add_argument("--strides", type=int, default=3, help="gallop cycles per crossing")
    ap.add_argument("--preview")
    a = ap.parse_args()

    src = Image.open(a.gif)
    if src.size != (300, 200):
        print(f"note: expected a 300x200 GIF, got {src.size}; the crop may be off")
    box = (28, 26, 264, 182)        # horse and jockey; no calibration line, no track
    crops = []
    for i in range(src.n_frames):
        src.seek(i)
        crops.append(ImageOps.invert(src.convert("L").crop(box)))
    cw, ch = crops[0].size
    k = ch / H                      # source px per LED
    sprite_w = cw / k               # LEDs
    per = len(crops)
    nframes = a.strides * per
    travel = W + sprite_w

    frames = []
    for f in range(nframes):
        canvas = Image.new("L", (int(round(W * k)), ch), 0)
        x = -sprite_w + travel * f / nframes        # left edge, LEDs
        for dx in (0, -travel):                     # wrap round seamlessly
            xx = x + dx
            if -sprite_w < xx < W:
                canvas.paste(crops[f % per], (int(round(xx * k)), 0))
        small = canvas.resize((W, H), Image.BOX)
        px = [v / 255 for v in small.tobytes()]
        # the pale background turns dark grey when inverted: pull it to black
        lo, hi = 0.18, 0.80
        px = [max(0.0, min(1.0, (v - lo) / (hi - lo))) for v in px]
        frames.append(mkclip.to_levels(px))

    data = mkclip.encode(frames)
    assert mkclip.decode(data, len(frames)) == frames
    ms = int(round(1000 / a.fps))
    path = mkclip.write_clip(a.name.upper(), data, len(frames), ms,
                             "Eadweard Muybridge, The Horse in Motion (1878), public domain")
    print(f"{a.name.upper()}: {len(frames)} frames at {a.fps:g} fps "
          f"({len(frames) / a.fps:.1f} s), {len(data)} bytes -> {path}\n"
          f"upload it: python tools/badgetool.py clip {path}")
    if a.preview:
        mkclip.write_preview(a.preview, frames, ms)


if __name__ == "__main__":
    main()
