# Greyscale, demos and macOS USB (branch `grey-demos`)

Firmware for the 11x44 CH582M badge, based on upstream `b2137f0` (the last
single-image version, before the dual-slot OTA layout) plus the
[badgemagic-toolkit](https://github.com/Timon-sys/badgemagic-toolkit) 1.7.1
patches. On top of that:

- **USB works on macOS.** Descriptor replies were longer than the host asked
  for, which macOS rejects (babble error, enumeration fails).
- **16 grey levels** per pixel, for streaming and on the badge, at the same
  ~91 Hz refresh. The brightness setting scales grey levels too.
- **DEMOS menu** with ten visuals that run on the badge: TEXT (smooth
  sub-pixel scrolling of the stored messages), MANDEL, FIRE, PLASMA, STARFIELD,
  LISSAJOUS, AURORA, LIFE, MATRIX and LAVA LAMP. Any button goes back.

Tested on a B1144C_240525 board (USB-C, 2 buttons) with a MacBook Pro.

## Build

Same toolchain as upstream CI (MounRiver `riscv-none-embed-` GCC). For the
2-button USB-C board this was tested on:

    BUILD_DIR=build KEY_COUNT=2 LED_T_PB6=1 make

`LED_T_PB6=1` is the toolkit's option for REV2 boards with LED line T on PB6.
Without it, those boards show two dark columns and a flickering row.

## Flash

The first time (over factory firmware): power the badge up from nothing with
the button nearest USB held, by unplugging the battery or briefly shorting C3,
then within ~10 s:

    wchisp config reset
    wchisp flash build/badgemagic-ch582.bin

`config reset` removes the read protection, which erases the factory firmware.
It can't be restored. From then on, hold the button nearest USB for 2-3 s to
get back into ISP mode (a single lit pixel). If the badge stays dark after
flashing, it is still in the bootloader: short C3 briefly without holding a
button.

## Streaming protocol (USB HID, toolkit "ng" frames)

    b"NG" + uint16le(len) + payload, in 64-byte HID OUT reports (report ID 0)

| payload | meaning |
|---|---|
| `02 00` / `02 01` | enter / leave streaming mode |
| `03` + 44 x uint16le | 1-bit frame, one word per column, bit 0 = top row |
| `09` + 4 x 44 x uint16le | 16-level frame as 4 bit planes, plane 0 (weight 1) first |

A pixel of level L is lit for L/15 of its time slot. That's linear in light,
not in perceived brightness, so map pictures through a gamma of about 2.2:
the visible steps are mostly at the bottom (0, 1, 2, 4, 8, 15).

## Video player

`tools/badgevid.py` plays a video or shows a picture over USB:

    pip install hidapi pillow          # and ffmpeg on PATH
    python tools/badgevid.py video.mp4 --grey
    python tools/badgevid.py --test-gradient
    python tools/badgevid.py picture.png --grey --fit pad

`--dry-run` previews in the terminal without a badge.
