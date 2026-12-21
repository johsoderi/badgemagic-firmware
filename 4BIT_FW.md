# 4-bit greyscale, demos, text styles and a clock (branch `4bit-fw`)

Firmware for the 11x44 CH582M badge, based on upstream `b2137f0` (the last
single-image version, before the dual-slot OTA layout) plus the
[badgemagic-toolkit](https://github.com/Timon-sys/badgemagic-toolkit) 1.7.1
patches. On top of that:

- **USB works on macOS.** Descriptor replies were longer than the host asked
  for, which macOS rejects (babble error, enumeration fails).
- **16 grey levels** per pixel, for streaming and on the badge, at the same
  ~91 Hz refresh. The brightness setting scales grey levels too.
- **Text styles**: the stored messages shown in nine animated styles.
- **Demos**: visuals that run on the badge, video clips built into the
  firmware, and one clip you upload yourself (made from a video, a GIF or a
  sprite sheet).
- **Overlay**: your own text or a live clock drawn over the demos and clips.
- **A clock that keeps time**: crystal-accurate while the badge is on, and
  corrected for the time it was off.
- **The same buttons everywhere**, and the badge boots into the mode it was
  last in.

Tested on two boards with a MacBook Pro: B1144C_240525 (USB-C, 2 buttons) and
B1144_221028 (micro-USB, 2 buttons).

`tools/badgetool.py` is the PC side for everything here (see
[badgetool](#badgetool) below), and the [web app](#web-app) does the same from
a browser.

## Menu

The menu uses a 3x5 font, proportional, in title case.

| Entry | What's in it |
|---|---|
| Animation | the stored messages with their own animation (as stock) |
| Text | the text styles below |
| Demos | Mandel, Fire, Starfield, Lissajous, Life, Matrix, Lava Lamp, then the built-in clips, then the uploaded clip |

### Text styles

| Style | |
|---|---|
| Glide | smooth sub-pixel scrolling |
| Wave | scrolls along a sine wave |
| Shine | a light sweeps across the letters |
| Glitch | scrolls with glitches and flicker |
| Burn | the text burns: flames rise off the letters |
| Decode | random characters settle into the text |
| Type | typed out letter by letter, with a cursor |
| Pulse | the text breathes in brightness |
| Fade | the text fades in and out |

- Scrolling styles run continuously, with a 24 px gap between messages, at the
  stock animation's speed for the message's speed setting
  (px/s = 40 / (8 - speed)).
- Shine, Glitch and Burn stay still and centred when the message fits on the
  screen, and scroll when it doesn't.
- Decode, Type, Pulse and Fade never scroll: a long message is shown a page at
  a time, broken between words. The speed setting sets their tempo.

### Buttons

The same in Animation, every text style, every demo and every clip:

| | short press | hold |
|---|---|---|
| top button (away from USB) | back to the menu | brightness (4 levels) |
| bottom button (next to USB) | next message; in demos and clips: overlay on/off | switch off |

Presses made during boot are dropped. The badge remembers the mode it was in
(a text style, a demo, a clip) and boots straight back into it.

## Clock

The badge's RTC runs on the internal 32 kHz RC oscillator, which measured up
to 15 % off. This branch keeps the time differently:

- **While on**, the time comes from the 32 MHz crystal (SysTick), and the RTC
  is put back on time from it every 10 minutes when it's off by more than a
  quarter second (TMOS runs on the RTC, so it isn't rewritten more often).
- **While off**, only the RTC runs. At switch-off the badge notes the time; at
  the next start it corrects for the time off with the off-speed it has
  learned. It learns that speed from each time it is set after an off period
  of 10 minutes or more.
- **Setting the time**: badgetool sets it, to the millisecond, at the start of
  every command, so plugging in and running anything puts the clock right.
- Until the time can be trusted (never set, or off before the off-speed was
  learned) the clock shows `--:--:--`.
- `RTC_InitTime()` could hang the badge when called from the USB interrupt;
  the time is now loaded with interrupts off and bounded retries
  (`src/rtc.c`).

## Overlay

Text or a live clock on top of the demos and clips:

    python badgetool.py overlay "{time}"
    python badgetool.py overlay "{time}" --x 17 --y 7 --outline
    python badgetool.py overlay "Johannes" "{time}" --x 0 17 --y 0 7 --outline 2 --every 5
    python badgetool.py overlay "Hej!" --font dandy --x -2 --preview
    python badgetool.py overlay --show
    python badgetool.py overlay --off

`{time}` is a live HH:MM:SS clock. With several texts they take turns,
`--every` seconds each. `--x` and `--y` put a text's top-left corner
anywhere, partly off the screen too: give them once for all texts, or once
per text. `--outline` draws a dark ring round the pixels, for every text, or
only the ones numbered (`--outline 2`). `--preview` shows them on the 44x11
screen without sending.

Sending an overlay shows it. The bottom button hides and shows it, and the
badge remembers which across power-off. It's stored in EEPROM, up to 224
bytes, as pixels; badgetool and the web app also keep the texts it was made
from (in their own 4 KB of flash at 0x5E000), so `--show` and the web app
read it back as text. One sent before firmware v40 comes back as pictures.

## Reading the messages back

The badge stores the 8 messages as pixels, so reading them back gives
pictures. To get the words back too, badgetool (and the web app) also keep
the texts they send on the badge, with the font and a checksum of each
message's pixels:

    python badgetool.py read
    python badgetool.py read --toml mine.toml     # and 'upload mine.toml' later

A slot whose pixels still match comes back as its text; one changed since by
another app (the phone app, say) comes back as pixels. `--toml` writes both
kinds as a `config.toml` for `upload`: text with its font, or the exact
pixels (`center = false`). The texts live in their own 4 KB of flash
(0x5F000), apart from the messages, so no other app overwrites them.

## Uploaded clip

One clip of up to 64 KB lives in its own flash area (0x60000-0x6FFFF; the
firmware is limited to 376 KB by `src/badge.ld`) and shows up last in Demos
under its name.

From a video or GIF:

    python badgetool.py clip video.mp4 --name "Waves" --start 3 --seconds 8 --fps 15
    python badgetool.py clip video.mp4 --name "Face" --zoom 2.5 --center 0.4,0.3
    python badgetool.py clip tall.mp4 --name "Tall" --rotate 90     # badge held on its side
    python badgetool.py clip --info
    python badgetool.py clip --remove

From a sprite sheet (or the frames of an animated GIF):

    python badgetool.py sprite sheet.png --list
    python badgetool.py sprite sheet.png --name "Runner" --run 3,4,5,4 --jump 6 \
        --rotate 90 --script "run 1s; jump" --negative --preview test.gif --dry-run

- `--list` shows the sprites it found, numbered.
- `--script` steps: `run [s]`, `jump [s]`, `stand [s]`, `crouch [s]`,
  `halt [s]` (a skid, 0.5 s unless it says), e.g.
  `"run 6s; halt; stand 1s; crouch 1s; jump"`.
- `--stand`, `--crouch` and `--halt` pick their sprites like `--run`; with
  more than one they take turns (an idle animation, an animated duck).
- `--rotate 90/270` turns the stage on its side (11 wide, 44 tall), for
  sprites taller than 11 px.
- `--invert` flips the sprites' shades; `--negative` gives a lit background
  with dark sprites.
- `--shades even` spreads the sheet's shades evenly from dark to bright: for
  sheets with a few close shades (a Game Boy sheet whose two greys are both
  light, say), it gets the contrast back.
- `--preview FILE.gif` and `--dry-run` show it without a badge.

### The clock behind a sprite

![A sprite clip with the clock behind it and the loop locked to the clock, as the web app previews it](pictures/sprite-clock.gif)

*This is just an example, you provide your own sprite sheet.*

A sprite clip can carry a live clock, drawn by the badge itself while the
clip plays (from its own clock, see [Clock](#clock)):

    python badgetool.py sprite sheet.png --name "Runner" --run 9,8,7 --jump 6 \
        --rotate 270 --negative --clock --clock-seconds

- **Layout:** hours over minutes, and seconds under them with
  `--clock-seconds`, two digits a line, centred across the stage. On a badge
  held on its side (`--rotate 90/270`) that's a column of digits down the long
  side; the clock is turned with the sprites, so it reads upright too.
- **Behind the sprite:** digits are only drawn on background pixels, so the
  sprite (and a `--ground` row) passes in front of them. The digits are the
  opposite of the background: lit on a dark one, dark on a lit one
  (`--negative`).
- **Until the time is known:** dashes (`--` per line). Any badgetool command
  and connecting the web app set the clock.
- **Only on the uploaded clip:** the digits and their places are stored with
  the clip (in its last bytes, see `src/demos.c`); the badge only fills in the
  time.

| setting | | default |
|---|---|---|
| `--clock` | a clock behind the sprite | off |
| `--clock-seconds` | a third line, the seconds | off |
| `--clock-font` | `dandy`, `slim`, `thin`, `4x6` or `mini` | `dandy` |
| `--clock-top` | pixels above the clock | 2 |
| `--clock-gap` | pixels between the lines | 1 |
| `--clock-x` | moves it across, + = right (it's centred) | 0 |

The fonts' digits, and the room the clock takes (width x height, two lines /
three lines, with the default gap):

| font | a digit | the clock |
|---|---|---|
| `dandy` | 3 x 7 (4 and 7 redrawn 3 wide) | 7 x 15 / 7 x 23 |
| `slim` | 4 x 8 | 9 x 17 / 9 x 26 |
| `thin` | 5 x 7 | 11 x 15 / 11 x 23 |
| `4x6` | 3 x 5 | 7 x 11 / 7 x 17 |
| `mini` | 3 x 4 | 7 x 9 / 7 x 14 |

On its side the stage is 11 wide, so `thin` exactly fills it; on its back
(`--rotate 0/180`) it's 11 tall, which fits two lines of `4x6` with
`--clock-top 0`, or of `mini`. A clock that doesn't fit says which setting
to change and what fits. Narrower digits sit at the left of the widest one's
room, so a 1 doesn't look shifted.

### Locking the loop to the clock

    --sync 10

makes the loop exactly 10 s and starts it on :00, :10, :20 ... (also 2, 3,
4, 5, 6, 12, 15, 20, 30 or 60 s). The run just before the first jump is
stretched to fill the loop, so the run cycle never breaks, and the clip is
turned so that jump takes off on the clock's ten seconds. The badge then
picks and times each frame from its clock: it stays locked, with no drift.
Until the badge knows the time it plays the clip as usual.

Without `--sync` the script loops at its own length. An example, with
`--stand`, `--crouch` and `--halt` picked:

    --script "run 1s; halt; stand 1s; crouch 1s; jump" --sync 10

| seconds after :x0 | |
|---|---|
| 0.0-0.8 | the jump (`--jump-time`) |
| 0.8-7.5 | running (the 1 s stretched) |
| 7.5-8.0 | the halt, a skid (0.5 s) |
| 8.0-9.0 | standing |
| 9.0-10.0 | crouching, then the jump again on the ten |

The steps after the stretched run have to fit in the loop with the jump; if
they don't, the tool says so. In the web app all of this is in the sprite
card: **clock behind it**, **seconds**, **font**, **clock top**, **clock
gap**, **clock x** and **loop on the clock**, and its preview runs like the
badge (the clock from the computer's time, a synced loop's frame picked by
it).

## Built-in clips

`tools/mkclip.py` turns a video into a clip that's built into the firmware:

    python tools/mkclip.py clip.mp4 --name "Waves" --start 3 --seconds 8 --fps 20
    python tools/mkclip.py --list
    python tools/mkclip.py --remove "Waves"

It writes `src/clips/`, which is ignored by git: clips may be copyrighted, so
none are included. The firmware builds fine without any.
`tools/muybridge.py` makes one from Muybridge's public-domain *The Horse in
Motion*.

## Fonts

badgetool's `text`, `overlay` and `sprite --clock` take `--font`:

| font | |
|---|---|
| thin | badgemagic.exe's font (default) |
| app | the Badge Magic app's 8x11 font |
| blocky | johsoderi's block font |
| slim | condensed, 4 px wide |
| 4x6 | X11 misc-fixed 4x6 (public domain, Janne V. Kujala) |
| dandy | Dandy from Aleksi Eeben's Vortex Font Book (shared for use in other projects); 4 and 7 redrawn 3 px wide |
| mini | 3x5 minifont, also the menu font |
| fit | thin if the message fits on the screen, else 4x6 |

## Build

Same toolchain as upstream CI (MounRiver `riscv-none-embed-` GCC). For the
2-button boards:

    BUILD_DIR=build KEY_COUNT=2 LED_T_PB6=1 make    # USB-C, B1144C_240525
    BUILD_DIR=build KEY_COUNT=2 make                # micro-USB, B1144_221028

`LED_T_PB6=1` is the toolkit's option for boards with LED line T on PB6.
Without it, those boards show two dark columns and a flickering row; with it,
boards with line T on PB23 (like the micro-USB one) show the same fault.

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

## badgetool

`tools/badgetool.py` comes from
[Timon-sys/badgemagic-toolkit](https://github.com/Timon-sys/badgemagic-toolkit)
(Apache-2.0), extended for this branch: the text fonts, `overlay`, `clip`,
`sprite`, `read`, setting the time to the millisecond, and the clock sync on
every command (`--no-clock-sync` skips it).

    pip install hidapi pillow          # and ffmpeg on PATH for clip
    python tools/badgetool.py text "Hello" --font dandy --speed 6
    python tools/badgetool.py time

## Web app

**<https://johsoderi.github.io/badgemagic-firmware/>** — no install: open it in
Chrome, Edge or Brave and connect over USB (desktop) or Bluetooth (desktop and
Android; Brave needs Web Bluetooth switched on in `brave://flags`). It is the
toolkit's web panel (`web/panel.src.html`), extended for this branch:

- every badgetool font, chosen per message
- on connect: the clock set to the millisecond, and the messages and the
  overlay read back (as text where badgetool or the web app sent them)
- an overlay editor: drag each text into place, its own font and outline
- clips from a video or an animated GIF, made in the browser like
  `badgetool.py clip`: drag a frame over the picture and zoom to choose what
  shows, turned a quarter at a time for a badge held on its side (it gives
  the matching `--zoom`, `--center` and `--rotate` for badgetool), fps, start,
  length, invert, with a preview and the upload's progress
- sprites: load a sheet, click the sprites found to build the run, jump,
  stand, crouch and halt, the script and every `badgetool.py sprite` setting, with
  the clock and the loop locked to it; the preview runs like the badge, and
  the card shows the matching badgetool command
- sending keeps the texts on the badge, in the same format badgetool uses

`python web/build.py` builds `web/index.html` (and `docs/index.html`, which
GitHub Pages serves) with the fonts taken from `tools/badgetool.py`, so both
render the same pixels.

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

Misc commands added on this branch:

| misc | meaning |
|---|---|
| time | as before, plus optional milliseconds (uint16le at payload byte 7) |
| 12 | overlay: `every_s n_items`, then per item `x y flags w h n_segs` (x, y int8; flags bit 0 = outline) and its segments (`type x y`; type 0: pixel columns, type 1: the live clock) |
| 13 | uploaded clip: step 0 begin (len, frames, ms, name, optional extra length), 1 data (up to 128 bytes), 2 end (CRC-32), 3 delete, 4 info |
| 14 | read the messages: `off u16, n u8` (up to 56), replies the stored bytes (the legacy `wang` header, then the bitmaps) |
| 15 | the texts: step 0 begin (len), 1 data (up to 128 bytes), 2 end (CRC-32), 3 read (off, n), 4 info, 5 clear; the content is badgetool's format (`texts_blob` in `tools/badgetool.py`) |
| 16 | read the overlay back: `off u8, n u8`, replies `OVL`, status, length, then the blob's bytes from 8 |
| 17 | the overlay's texts: the same steps as 15 (`ovtexts_blob` in `tools/badgetool.py`) |

Clip format, per frame, pixels row-major (y * 44 + x), relative to the
previous frame (the first relative to black): `0x00-0x7F` = byte + 1 pixels
unchanged; `0x80-0xFF` = (byte & 0x7F) + 1 new 4-bit levels follow, two per
byte, high nibble first. An uploaded clip may end with an extra block for the
clock and sync (see `src/demos.c`).

## Video player

`tools/badgevid.py` plays a video or shows a picture over USB:

    pip install hidapi pillow          # and ffmpeg on PATH
    python tools/badgevid.py video.mp4 --grey
    python tools/badgevid.py --test-gradient
    python tools/badgevid.py picture.png --grey --fit pad

`--dry-run` previews in the terminal without a badge.
