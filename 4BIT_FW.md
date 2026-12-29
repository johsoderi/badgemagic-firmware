# 4-bit firmware for the 11x44 LED badge

![4-BIT, on a gradient of all the greys](pictures/4bit.png)

New firmware for the Badge Magic kind of badge with a CH582M chip: greys, clips,
clocks, games, and updates from the browser.

**Disclaimer: Most of the code and documentation in this fork was written by Claude.**

**New here?** [Flash](#flash) puts it on the badge, and [Buttons](#buttons) is all you
need after that. Set it up from the [web app](https://johsoderi.github.io/badgemagic-firmware/),
nothing to install, or with [badgetool](#badgetool) from a command line.

- **Text** in nine animated [styles](#text-styles), and rectangular [QR codes](#qr-codes)
- **[Clips](#clips)** from a video, a GIF or sprites
- **[Clocks](#clocks)** with a character that runs, jumps and does what you tell it to
- **[Demos](#demos)**, games, and [Pet Blob](#pet-blob), who needs looking after
- **Live**: a video, your camera, screen or sound on the badge, from the [web app](#web-app)
- **[Overlay](#overlay)**: a text or the time on top of clips and demos
- **[Playlist](#playlist)**: clips and clocks taking turns
- **[Backup](#backup)**: everything on the badge in one file
- **A clock that [keeps time](#keeping-time)**, also while the badge is off

<details><summary>More about it: what it's based on, and where it's tested</summary>

- The branch is `4bit-fw`, based on upstream `b2137f0` (the last single-image version,
  before the dual-slot OTA layout) plus the
  [badgemagic-toolkit](https://github.com/Timon-sys/badgemagic-toolkit) 1.7.1 patches.
  The toolkit's Clock Mode, with its stopwatch, is left out.
- **16 grey levels** per pixel at the same ~91 Hz refresh, in even steps for the eye,
  from 1 % of full light and up. Every brightness setting keeps all 16.
- **USB works on macOS.** Descriptor replies were longer than the host asked for, which
  macOS rejects (babble error, enumeration fails).
- **Tested on two boards:** B1144C_240525 (USB-C, 2 buttons) and B1144_221028
  (micro-USB, 2 buttons), with a Mac, and the web app's first install on a micro-USB
  badge with Linux.

</details>

## Menu

![The menu rolls from line to line, each with its picture](pictures/menu.gif)

The line in the middle is the one you open. Leaving something takes you back to the
list it's in.

| Entry | What's in it |
|---|---|
| Classic | your messages with their own animation, as in the original firmware |
| FancyTxt | your messages in the [text styles](#text-styles) |
| Clips | the clips you uploaded: [Clips](#clips) |
| Clocks | the built-in Cheezy, then yours: [Clocks](#clocks) |
| Demos | seven [demos](#demos) |
| Games | [Pet Blob](#pet-blob), Snake, Flappy, Pong |
| Playlist | clips and clocks [taking turns](#playlist) |
| Connect | BT Pairing, USB-Send and Security |
| Off | switches the badge off |

<details><summary>What's in Connect</summary>

| Entry | What's in it |
|---|---|
| BT Pairing | makes the badge visible over Bluetooth. With Security on it shows the PIN, and holding the top button lets the next device in without it |
| USB-Send | sends a clip or your own clock to another badge over a USB cable; the other one needs this firmware too (experimental: tested on two emulated badges, not yet on two real ones) |
| Security | on: Bluetooth devices have to pair with a 6-digit PIN, see [src/BLEsecurity.md](src/BLEsecurity.md) |

</details>

<details><summary>How the menu looks</summary>

Above and below the middle are half of the lines before and after it, and it rolls when you
move on (from v108). The lists inside look the same, most without pictures. The font is 3x5,
proportional. The menu is dimmer than what you pick from it (`MENU_LEVEL` in `src/main.c`), and
follows the brightness.

</details>

### Buttons

The same everywhere but in the games:

| | short press | hold |
|---|---|---|
| top button (away from USB) | back to the list it's in, or the main menu | brightness (4 levels) |
| bottom button (next to USB) | next message; in the playlist: the next one; in demos and clips: overlay on/off; in a clock: its `on press`, if it has one | switch off |

In the menu:

| | short press | hold |
|---|---|---|
| top button | up | open the line in the middle |
| bottom button | down | back to the main menu |

Holding both for a second switches the badge off from anywhere, games too. The
top button switches it on again.

The badge remembers what it was showing, and starts with that next time. Presses while it
starts don't count.

### Text styles

| Style | | |
|---|---|---|
| Glide | smooth sub-pixel scrolling | ![Glide](pictures/style-glide.gif) |
| Wave | scrolls along a sine wave | ![Wave](pictures/style-wave.gif) |
| Shine | a light sweeps across the letters | ![Shine](pictures/style-shine.gif) |
| Glitch | scrolls with glitches and flicker | ![Glitch](pictures/style-glitch.gif) |
| Burn | the text burns: flames rise off the letters | ![Burn](pictures/style-burn.gif) |
| Decode | random characters settle into the text | ![Decode](pictures/style-decode.gif) |
| Type | typed out letter by letter, with a cursor | ![Type](pictures/style-type.gif) |
| Pulse | the text breathes in brightness | ![Pulse](pictures/style-pulse.gif) |
| Fade | each page melts into the next | ![Fade](pictures/style-fade.gif) |

<details><summary>When they scroll, and how fast</summary>

- Scrolling styles run continuously, with a 24 px gap between messages, at the
  stock animation's speed for the message's speed setting
  (px/s = 40 / (8 - speed)).
- Shine, Glitch and Burn stay still and centred when the message fits on the
  screen, and scroll when it doesn't.
- Decode, Type, Pulse and Fade never scroll: a long message is shown a page at
  a time, broken between words. The speed setting sets their tempo.

</details>

### Demos

| | |
|---|---|
| Mandel<br>![Mandel](pictures/demo-mandel.gif) | Fire<br>![Fire](pictures/demo-fire.gif) |
| Starfield<br>![Starfield](pictures/demo-starfield.gif) | Lissajous<br>![Lissajous](pictures/demo-lissajous.gif) |
| Life<br>![Life](pictures/demo-life.gif) | Matrix<br>![Matrix](pictures/demo-matrix.gif) |
| Lava Lamp<br>![Lava Lamp](pictures/demo-lava.gif) |  |

### Pet Blob

A pet to look after, in Games. It lives on whatever else the badge shows, also while it's
switched off.

| | |
|---|---|
| It hatches after three minutes, or at once when you help<br>![An egg cracks and a baby hops out](pictures/pet-egg.gif) | The menu<br>![Feed, Cards, Slots, Tickle, Clean, Sleep and Shop next to the pet](pictures/pet-menu.gif) |
| Blackjack, and the pet deals<br>![The pet goes bust with 25: $5 won](pictures/pet-blackjack.gif) | Slots, and a treasure<br>![Three crowns](pictures/pet-slots.gif) |
| The shop<br>![A steak for $3, and a ring sold for $40](pictures/pet-shop.gif) | Out of money: somebody wants to help<br>![A shark with a hat comes up and offers $20](pictures/pet-shark.gif) |
| Neglected<br>![Pale, sweating, next to its droppings](pictures/pet-neglect.gif) | Tickled<br>![A finger comes in and tickles the pet, which laughs: Ha Ha](pictures/pet-tickle.gif) |

| | short press | hold |
|---|---|---|
| top button | the menu, and the next line in it: what the pet needs most comes first | back to the badge's menu |
| bottom button | does it; without the menu: how the pet is (food, fun, energy, then its age and treasures, then the money) | switch off |

- It gets hungry in about 20 hours, and makes a mess every eight. Feed it, clean up, and
  play with it to cheer it up.
- It starts with $10 and gets $3 a day. Cleaning, cards and treasures bring in more.
- It sleeps from 22 to 7, is grown up after five days, and can die if it's left alone for
  about three.

<details><summary>Everything about food, cards, slots, the shop and the shark</summary>

From v94 the right edge shows what the two buttons do, next to them: the two corners that
follow each other are for the next choice, and the tick does it. At the table it's `H` and `s`
(hit, stay), and the shark gets a tick for yes or an X for no.

The time is in the corner where the pet isn't (from v96), once the clock is set.

- **Feed**: a meal costs $1 and fills a quarter. Without money there's no food: win some
  at blackjack first. It's hungry again after 20 hours or so. It eats
  as much as you give it, also when that's bad for it.
- **Cards**: blackjack, from v85. The top button changes the bet ($1, $5, all of it, or
  **Leave**) and the bottom one deals. Then the top button takes a card and the bottom one stands. The
  pet takes cards up to 16 and stops at 17, a win pays the bet, and blackjack pays 3 to 2.
  There's no splitting or doubling. Playing cheers the pet up, whoever wins.
- **Clean**: it makes a mess every eight hours it's awake. Each one cleaned up earns $5
  ($1 before v99).
- **Slots**: $1 a spin, from v88. Three of a treasure win it: a bone (1 spin in 45 or so), a
  key (75), a star (120), a ring (190), a gem (375) or a crown (750). You can have up to 32 of
  each (from v90); after that they pay what the shop gives for one. Three $ pay $10, three
  cherries $3 and two cherries $1. Something comes up in three spins of ten, and in the long run
  you win, if you sell the treasures (before v99 you lost a little). The bottom button
  spins, the top one is for leaving.
- **Tickle** (from v112): a finger comes in and tickles it until it laughs. It's free, and cheers it up a
  little. If it was asleep, it isn't any more.
- **Shop**: a steak for $3, which also cheers it up, and **Speed** for $7 (from v94), which
  fills up its energy at once. It buys treasures too ($4 for a bone, $150 for a crown;
  half of that before v99), and asks
  before it does. `x3` is how many you have. The only way to get one back is to win it again.
  **Leave** comes last.
- **The money**: it starts with $10 and gets $3 a day. When it's all gone and you want to gamble, a
  shark offers a loan: $20 now, $35 back within three hours, also when the badge is off. The
  bottom button takes it, the top one says no. Whenever you have nothing, a hand won at cards pays $1,
  so there's always a way back. **Pay** is in the menu as soon as there's enough. The time
  runs at night too. While you owe, the bottom button shows the debt and the time left after
  everything else (from v97). When it's up, the shark warns you once more, on the badge, and gives you
  half an hour. Pay it.
- **Sleep**: it sleeps by itself from 22 to 7, if the badge knows the time.
- It's a child after a day and grown up after five. What it becomes depends on how it was
  looked after.
- It can die: left alone, after about three days. A weekend is fine if it was fed before.
  The four ways to go aren't pretty.
- When the clock isn't to be trusted (`--:--:--`), only the time it's on show counts,
  until the clock is set.

Pet Blob came in v78; the code is `src/pet.c`.

</details>

## Clips

A clip is a short animation that plays over and over. Yours are under Clips in the
menu.

### From a video or GIF

In the web app: **New clip** on the Clips tab. Drag the frame to what should show;
below it is how that looks on the badge.

![Making a clip in the web app](pictures/web-clip-editor.png)

<details><summary>With badgetool</summary>

    python badgetool.py clip video.mp4 --name "Waves" --start 3 --seconds 8 --fps 15
    python badgetool.py clip video.mp4 --name "Face" --zoom 2.5 --center 0.4,0.3
    python badgetool.py clip tall.mp4 --name "Tall" --rotate 90     # badge held on its side

`tools/mkclip.py` makes a [file](#clip-and-clock-files) from a video instead, to
upload later:

    python tools/mkclip.py clip.mp4 --name "Waves" --start 3 --seconds 8 --fps 20
    python badgetool.py clip clips/waves.h

It writes to `clips/`, which is ignored by git: clips may be copyrighted, so
none are included. `tools/muybridge.py` makes one from Muybridge's
public-domain *The Horse in Motion*.

</details>

### From sprites

Little pictures that a script moves about: [Sprites and scripts](#sprites-and-scripts).
With the time behind them it's a [clock](#clocks), and goes to Clocks.

<details><summary>With badgetool</summary>

    python badgetool.py sprite sheet.png --name "Runner" --script runner.txt --rotate 90 --negative

</details>

### Room on the badge

Clips and clocks share 192 KB. A few seconds of video usually take 4 to 12 KB, a clock 4
to 8. They stay when the firmware is updated.

<details><summary>Names, what's replaced, and badgetool</summary>

    python badgetool.py clip --list               # what's there, sizes, free space
    python badgetool.py clip --remove "Waves"

- A name has up to 11 characters. One with the same name is replaced; a new name is added.
- When there's room but in pieces, the clips are moved together first. A power cut in the
  middle of that can cost the clip being moved, never the others.
- They're at 0x40000-0x6FFFF, in 4 KB blocks; the firmware is limited to 248 KB by
  `src/badge.ld`.

</details>

## Clocks

The time, with a character in front of it. The built-in one is Cheezy, a wedge of cheese
who jumps on every ten seconds, and when you press the bottom button. The badge is held
on its side:

![Cheezy running, jumping on 12:59:50, and landing with a thud at 13:00:00](pictures/cheezy.gif)

### Your own clock

You need a [sprite sheet](#sprite-sheets) and a [script](#scripts). In the web app, **New
clock** on the Clocks tab opens the editor, with Cheezy to start from.

<details><summary>With badgetool</summary>

    python badgetool.py clock                     # what's on the badge
    python badgetool.py clock --show Cheezy       # its settings and script (--sprites: those too)
    python badgetool.py clock sheet.png --name Robot --script robot.txt
    python badgetool.py clock --name Robot --clock-top 2 --no-negative    # change it
    python badgetool.py clock --name Night --from Robot --no-invert       # a new one like it
    python badgetool.py clock --remove Robot

Only what you give changes. The rest comes from the clock itself, or for a new one
from the one named with `--from`, or else from Cheezy: on its side (`--rotate 270`),
dark on a lit background, with seconds. On/off settings are switched off with
`--no-...`.

`sprite --clock` makes a clock too, but starts from its own defaults instead of
Cheezy's.

The script and the sprites it uses are kept on the badge. The sheet's other
sprites aren't, and show as `?`: give the sheet again to use one of those.

</details>

### How the time looks

![A clock with your own sprites, as the web app previews it](pictures/sprite-clock.gif)

*This is just an example, you provide your own sprite sheet.*

Hours over minutes, and seconds under them if you want, always behind the sprites. It
shows dashes until the badge [knows the time](#keeping-time).

<details><summary>Fonts, sizes and settings</summary>

- **Layout:** hours over minutes, and seconds under them if you want, two digits a
  line, centred across the stage. On a badge held on its side that's a column of
  digits down the long side; the time is turned with the sprites, so it reads
  upright too.
- **Behind the sprites:** they pass in front of the digits, which are the
  opposite of the background: lit on a dark one, dark on a lit one
  (`--negative`).
- **Until the time is known:** dashes (`--` per line).

The defaults here are `sprite`'s; a new clock made with `clock` starts from Cheezy's
settings, as above:

| setting | | default |
|---|---|---|
| `--clock` | a clock behind the sprites | off |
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

</details>

### Removing Cheezy

Remove it like any other clock (from v109). **Bring it back** in the web app does that.

<details><summary>With badgetool, and what happens</summary>

    python badgetool.py clock --remove Cheezy
    python badgetool.py clock --restore

It's gone from the menu and the playlist, also after an update. It's part of the firmware
(`tools/mkjumpy.py` draws it), so removing it frees no space.

</details>

## Sprites and scripts

Clips made from sprites, and all clocks, are a sprite sheet and a script.

### Sprite sheets

A sheet, single pictures, or the frames of an animated GIF. The web app numbers the
sprites it finds, and the script uses those numbers.

<details><summary>Settings, and badgetool</summary>

This shows the sprites it finds, numbered from 1:

    python badgetool.py sprite sheet.png --list

Settings for the sprites, in `sprite`, `clock` and the web app:

- `--split 11x11` cuts the sheet up in tiles of that many pixels, for sprites
  side by side; `--split whole` takes each picture as one sprite. Several
  pictures are numbered on, in the order given.
- `--rotate 90/270` turns the stage on its side (11 wide, 44 tall), for
  sprites taller than 11 px.
- `--invert` flips the sprites' shades; `--negative` gives a lit background
  with dark sprites.
- `--shades even` spreads the sheet's shades evenly from dark to bright: for
  sheets with a few close shades (a Game Boy sheet whose two greys are both
  light, say), it gets the contrast back. A sheet with more than 15 shades is
  brought down to 15.

</details>

### Scripts

A script is text: which sprite shows, how it moves, and when. It works the same in clips and
clocks. The numbers are sprites, and
anything after `#` is a note to yourself. This is a part of Cheezy's:

    run = 1 2 3

    always
      run 100ms

    every 10s
      -2.50  7                 # skids
      -2.00  5                 # stands
      -1.00  6                 # ducks
       0.00  4
       0.00  hop 29px 0.9s     # takes off on the ten
      +0.90  end

The web app has an editor, with a preview that jumps to any event or time of the day:

![The script editor in the web app](pictures/web-clock-editor.png)

<details><summary>Every word a script can use</summary>

**When.** `always` is what goes on the rest of the time. The others take over
until their `end`:

| | |
|---|---|
| `every 10s` | on :00, :10, :20 ... Any time from 0.1 s to 24 h: `60s`, `5m`, `1h` |
| `every 10s after 5s` | on :05, :15, :25 ... |
| `at 13:37` | once a day (`at 13:37:30` too) |
| `on press` | when the bottom button is pressed. A clip that has it doesn't show the overlay |
| `... chance 30%` | after any of them: only that often |
| `... pick` | after any of them: one of several, at random. Each starts with a dash and a name, `- wave`, with its lines under it |
| `... priority 5` | after `every` or `at`: who wins when two fall together, the highest number (0 without) |

Without a priority, `at` wins over `every`, and a longer interval over a
shorter one. The button comes last: a press while something else is on does
nothing.

**The lines under it** start with a time in seconds, from the time above:
`-1.00` is a second before it. Their order doesn't matter. Under `always` the
time can be left out. Then what happens:

| | |
|---|---|
| `3` | shows sprite 3, until another one |
| `5 6 7 6 120ms` | shows them in turn, 120 ms each, over and over; with `once` after it, it stops on the last. `10-15` is 10 to 15 |
| `hop 5px 0.6s` | up in an arc and back down, 0.6 s in all |
| `up 5px 0.3s` | slower and slower, and stays there |
| `down 5px 0.3s` | faster and faster. `up` and `down` with `steady` after them: at an even speed |
| `left 5px 0.3s`, `right ...` | sideways, at an even speed |
| `move 3px 2px 1s` | right and up at the same time; `-3px` is left, or down |
| `flip`, `flip off` | mirrored, and back |
| `hide`, `show` | out of sight, and back |
| `clock hide` | the digits of a clock: `clock` before `hide`, `show` or a movement |
| `end` | back to `always`; under `always`: start it over |

A movement without a time is there at once. Movements add up until the `end`,
which puts everything back. They only move: the sprite is a line of its own.
Without an `end` it's over when the last sprite or movement is.

**Names of your own.** `run = 5 6 7 6`, then `run 120ms` shows them.
`shake = left 1px 0.05s, right 1px 0.05s` is one movement after another, then
`shake` does them.

**More than one character**, up to four: `character cheese` starts one, and
what follows is about that one. The last one is in front. Right under it,
before `always`, `x 3` and `y 2` say where it stands (from the middle, and up
from the ground), and `flip` which way it looks. The same event line in two
characters (`every 60s chance 30%`) happens to both at once, so they can act
together.

A mistake is told with its line. The badge works out every picture from the
time of day, so it is always in step with its clock; `src/script.h` describes
the bytes it plays, `src/script.c` plays them.

</details>

<details><summary>Cheezy's whole script</summary>

It's `tools/cheezy.txt`, without the explanation at its top. [Clocks](#clocks) has a picture
of what it does, from 12:59:45: jumps on the ten, and leaves and comes back for the minute.

    run   = 1 2 3
    shake = left 1px 0.05s, right 2px 0.1s, left 1px 0.05s

    always
      run 100ms

    every 10s
      -2.50  7                 # skids
      -2.00  5                 # stands
      -1.00  6                 # ducks
       0.00  4
       0.00  hop 29px 0.9s     # takes off on the ten
      +0.90  end

    every 60s                  # instead of the one above
      -3.00  run 60ms
      -3.00  left 12px 0.8s    # out on the left
      -2.20  right 24px        # round the back, unseen
      -2.00  left 12px 0.8s    # and in from the right
      -1.20  6
       0.00  4
       0.00  hop 29px 0.9s
      +0.90  6
      +0.90  clock shake       # what a thud
      +1.20  4
      +1.20  hop 9px 0.5s
      +1.70  end

    on press
       0.00  4
       0.00  hop 12px 0.6s
      +0.60  5
      +1.00  end

</details>

## Clip and clock files

A clip or a clock can be saved as a file, and put on any badge. In the web app:

- **Export** saves the file, and **Copy** copies its text, to paste into Pastebin, say.
- **Import from file** in Clips and Clocks puts files on the badge, several at once if you
  like. It asks before replacing one with the same name.

<details><summary>With badgetool, and what's in a file</summary>

    python badgetool.py clip --export "Waves"     # -> waves.h; without a name, all of them
    python badgetool.py clock --export Robot
    python badgetool.py clip waves.h              # a clock goes to Clocks

The file is C source; the comments on top say what it is:

    /* type: clock */
    /* orientation: portrait, turned 270 */
    /* menu name: Cheezy */
    /* 1 frames, 20 ms each, 3028 bytes */
    /* of them 1078 bytes clock, 1946 bytes settings */

- **type**: `clip` or `clock`. More may come; the tools say so when they meet
  one they don't know.
- **orientation**: `landscape` or `portrait`. `turned` is how many degrees
  clockwise it's turned from upright onto the badge; portrait without it means 270.
- The last line is only there when there is a clock or a script. With a script,
  the one frame is a dark one, for firmware that can't play it.
- A file without a type is a clip, and one without an orientation is landscape.

</details>

## Content repos

The web app's **Content repo** tab lists clips and clocks from the web, each
playing the right way up, ready to upload. A repo is a text file with links to
[clip and clock files](#clip-and-clock-files), one per line; lines starting with
`#` are skipped:

    # my clips and clocks
    https://pastebin.com/raw/3mgJrCxC

Files that are neither a clip nor a clock, or are damaged, are left out, with the reason. Raw
links from Pastebin, GitHub and Gist work; many other sites don't let web pages
read their files.

## Overlay

A text or a live clock on top of the demos and clips. The bottom button hides and shows it.

![A live clock with an outline, over the Lava Lamp](pictures/overlay.gif)

Make it on the web app's **Overlay** tab: drag each text into place.

<details><summary>With badgetool, and how it works</summary>

It isn't in Classic and FancyTxt, where the bottom button goes to the next message, and from
v113 not in the clocks.

    python badgetool.py overlay "{time}"
    python badgetool.py overlay "{time}" --x 17 --y 7 --outline
    python badgetool.py overlay "Hello" "{time}" --x 0 17 --y 0 7 --outline 2 --every 5
    python badgetool.py overlay "Hej!" --font dandy --x -2 --preview
    python badgetool.py overlay --show
    python badgetool.py overlay --off

`{time}` is a live HH:MM:SS clock. With several texts they take turns,
`--every` seconds each. `--x` and `--y` put a text's top-left corner
anywhere, partly off the screen too: give them once for all texts, or once
per text. `--outline` draws a dark ring round the pixels, for every text, or
only the ones numbered (`--outline 2`). `--preview` shows them on the 44x11
screen without sending.

A badge that never had an overlay comes with `qr.ax/badge`, hidden until
the bottom button shows it. `--off` removes that one too.

Sending an overlay shows it. The bottom button hides and shows it, and the
badge remembers which across power-off. It's stored in EEPROM, up to 224
bytes, as pixels; badgetool and the web app also keep the texts it was made
from (in their own 4 KB of flash at 0x3E000), so `--show` and the web app
read it back as text.

</details>

## Playlist

Clips, then clocks, 30 seconds each, round and round; or a list of your own, 3 seconds to an
hour each. The bottom button goes to the next one, the top button to the menu.

![The Playlist tab](pictures/web-playlist.png)

<details><summary>With badgetool, and how it works</summary>

    python badgetool.py playlist                             # show it
    python badgetool.py playlist Parrot Cheezy --every 20    # these two, in this order
    python badgetool.py playlist --all --start               # everything, now

A clip that's removed goes off the list; one that's replaced or renamed in the
web app keeps its place.

**Playlist** in the badge's menu starts it. A clip always plays to its end before the change. The badge remembers over power-off that the
playlist was on, like everything else.

</details>

## Keeping time

The web app sets the badge's clock when it connects, and badgetool with every command. While
the badge is on, it's as exact as a crystal. While it's off, it's less so, and it learns to
correct for that.

If the time shows as dashes, the badge doesn't trust it: connect it, and it's set.

<details><summary>How it works</summary>

The badge's RTC runs on the internal 32 kHz RC oscillator, which measured up
to 15 % off. This branch keeps the time differently:

- **While on**, the time comes from the 32 MHz crystal (SysTick), and the RTC
  is put back on time from it every 10 minutes when it's off by more than a
  quarter second (TMOS runs on the RTC, so it isn't rewritten more often).
- **While off**, only the RTC runs, less exact than the crystal: it's calibrated at
  every start. When the clock is set after 10 minutes off or more, the badge learns
  how far out it was, and corrects for that from then on. Until it has, the time is
  shown after up to about 50 minutes off (from v76).
- **Setting the time**: badgetool sets it, to the millisecond, at the start of
  every command, so plugging in and running anything puts the clock right. The
  web app does the same on connecting, and after flashing. (Before v73, a time
  sent in the first seconds after switching on was lost.)
- Until the time can be trusted (never set, or off for longer than that before
  the off-speed was learned) the time shows as dashes: `--:--:--` in the
  overlay, `--` per line in a clock. `badgetool.py status` tells how it went at the last start. The details, and what was measured:
  [src/CLOCK.md](src/CLOCK.md).
- `RTC_InitTime()` could hang the badge when called from the USB interrupt;
  the time is now loaded with interrupts off and bounded retries
  (`src/rtc.c`).

</details>

## Backup

Everything you put on the badge in one file: clips, clocks, playlist, messages, overlay,
settings and Pet Blob. **Backup** is on the web app's Badge tab.

Restoring makes the badge as in the backup, so clips that aren't in it are removed. It asks
first. Keep the file to yourself: the Bluetooth PIN is in it when it's made over USB.

<details><summary>With badgetool, and about the pet</summary>

    python badgetool.py backup my-badge.json
    python badgetool.py restore my-badge.json     # --only clips messages overlay settings pet

Both write the same file. The highscore and paired devices aren't in it. Pet Blob is from v80,
and with its money from v85.

A restored pet goes on from where it was when the backup was made, however long
ago that is, and takes the place of the one on the badge (badgetool asks first).
A backup without a pet leaves the badge's alone. A pet from a v80 backup has no money
in it, and starts with $10.

</details>

## The startup animation

![The startup animation](pictures/startup.gif)

Beams of light drift about and become 4-BIT. A button skips it, and **Startup animation**
on the web app's Badge tab switches it off.

<details><summary>More</summary>

From v73: first of all when the badge boots, sixteen beams of light, one per grey level,
drift about, glide into place as an even gradient, and 4-BIT stands on it after a
flash. It takes 3.7 s, and a button skips it. **Startup animation** on the web
app's Badge tab switches it off and on, or `badgetool.py splash off` / `on`.
It's on by default, and an update from an earlier version switches it on once.

</details>

## The charging screen

![The charging screen, with the battery pulsing](pictures/charging.gif)

The battery, its voltage and the firmware's version (`FW:4b113` is v113), for 2 seconds when
the badge starts. The battery pulses while it charges. A button skips it.

<details><summary>More</summary>

- It comes after the startup animation. How long it's shown is set in the web app or with
  `badgetool.py charging-screen` (0 = off).
- The battery shows full from 4.17 V.
- The press that switched the badge on doesn't skip it.

</details>

## The plug-in animation

![Light floods over a message and settles at 68%](pictures/plug-in.gif)

Plug in power while the badge is on, and light floods in and settles at the battery's level.
After 3.5 seconds the badge goes on with what it was doing. Switch it off under Settings in the
web app.

<details><summary>When it comes, and how sure the percentage is</summary>

From v103.

- Any button ends it early, and does nothing else. Games and Pet Blob wait meanwhile.
- It doesn't come during Live, on the badge that sends with USB-Send, or when a badge
  that's off is plugged in: that one starts as usual.
- The percentage is from before you plugged it in: the charger makes the battery
  read too high. From v111 it's an average, and stays the same when the cable is only
  out or in for a moment: the voltage takes a while to settle.
- It's an estimate, from the voltage alone: 3.3 V is 0 % and 4.17 V is 100 %.
- The badge can't feel the cable itself. It goes by the charging, a computer that talks to
  it, or a charger that joins the two USB data wires, as many do. With a full battery it
  doesn't come on a charger or power bank that leaves them apart. A computer that wakes up
  can set it off when the battery is full.
- With badgetool it's switched off with `badgetool.py plug-in off`.

</details>

## The first messages

A badge that never had messages starts with two of its own: "4-bit FW by johsoderi" and
"https://qr.ax/badge". Change or remove them like any others.

<details><summary>More</summary>

It's so after a clean install, say, and they're in FancyTxt's Wave. They are stored like any
others, so an app reads them back too. `tools/default_msgs.py` makes them.

</details>

## Reading the messages back

The web app shows the messages that are on the badge when it connects. Those sent from the web
app or badgetool come back as text, those from other apps as pictures.

<details><summary>With badgetool, and how it works</summary>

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
(0x3F000), apart from the messages, so no other app overwrites them.

</details>

## QR codes

A normal QR code is too tall for the badge, but there's a rectangular kind, rMQR, that fits.
Type a text or an address under **QR code** on the web app's Messages tab, put it in a slot and
send. Watch it in Classic, as the text styles move it.

![A rectangular QR code that says http://qr.ax/badge](pictures/qr.png)

**The cameras in iPhones and most Android phones can't read rMQR.** It takes an app that can: on iPhone
[QRQR](https://apps.apple.com/us/app/qrqr-qr-code-reader/id911719423) does, and on Android
try an app that lists rMQR. Try it on the picture in the web app first.

<details><summary>How much fits, and why some apps can't read it</summary>

- There's room for 18 characters, 26 in capitals or 42 digits.
- An address needs `http://` or `https://` in front to open as a link, and `http://` is the
  shorter, if the site takes that. When it's still too long, the name after it is written in
  capitals, which take less room and lead to the same place. `http` itself is only put in
  capitals when nothing else helps, as some apps then show a text, not a link.
- The code is lit on a dark background, and not every app takes it that way round. The other
  way round there would have to be lit rows around the code, and there's no room for them:
  a normal QR code has at least 21 rows and the badge has 11.
- It's an ordinary message that stands still, so it works with any firmware.

</details>

## Fonts

The web app has them in a list; badgetool's `text` and `overlay` take `--font`, and clocks
`--clock-font`.

| font | |
|---|---|
| thin | badgemagic.exe's font (default) |
| app | the Badge Magic app's 8x11 font |
| blocky | johsoderi's block font: dark letters on lit blocks |
| slim | condensed, 4 px wide |
| 4x6 | X11 misc-fixed 4x6 (public domain, Janne V. Kujala) |
| dandy | Dandy from Aleksi Eeben's Vortex Font Book (shared for use in other projects); 4 and 7 redrawn 3 px wide |
| mini | 3x5 minifont, also the menu font |
| fit | thin if the message fits on the screen, else 4x6 |

![Each font, in the same order](pictures/fonts.png)

## Flash

### Updating

For a badge that already has this firmware:

1. Open the [web app](https://johsoderi.github.io/badgemagic-firmware/) in Chrome, Edge or
   Brave on a computer, or Chrome on Android, and connect over USB.
2. On the **Badge** tab, click **Update** and pick the badge in the list that opens.
3. Keep it plugged in for the 10 seconds it takes, longer from a phone.

Clips, clocks, messages and settings stay. If it's interrupted, just try again.

### The first time

For a badge with its original firmware: on the **Badge** tab, open **A badge with its original
firmware?** and follow the steps, with pictures of both boards. **The original firmware can't be
saved or restored.**

It has been done on a factory micro-USB badge. On a USB-C one it has only been tested against the
chip's own bootloader code, in an emulator.

### If something goes wrong

- **The badge doesn't restart into its bootloader:** hold the button nearest USB for 2-3 s,
  until a single pixel is lit.
- **Windows** needs the WinUSB driver for the bootloader (4348:55e0), which
  [Zadig](https://zadig.akeo.ie/) installs.
- **Linux** needs udev rules, for the bootloader and for the badge itself: see
  [The badge on Linux](LINUX.md).
- **A micro-USB badge that keeps restarting** after its first install isn't broken: follow the
  same steps once more.

<details><summary>Why a micro-USB badge keeps restarting</summary>

It drops off USB again and again, and the LEDs only flash now and then. Until 27 December 2026 the page switched on the chip's reset pin, which that board also uses for LEDs, and
`wchisp config reset` (0.3) still does. Follow the same steps once more with the
current page: it corrects the setting and flashes again.

</details>

<details><summary>Clean install, and a build of your own</summary>

**From a file…** flashes a build of your own. Every byte is checked, and the page sets the badge's
clock when it's back.

**Clean install**, a tick box under the button, erases everything else on the
badge too: clips, clocks, messages, overlay, settings, highscore and Bluetooth
pairings. The settings go first and are read back, while the old firmware still
works. With wchisp the same is `wchisp erase` and `wchisp eeprom erase`, then
`wchisp flash`.

</details>

<details><summary>With wchisp</summary>

To update: `badgetool.py bootloader` or the button, then
`wchisp flash build/badgemagic-ch582.bin`.

**The first time, USB-C badges only** (on a micro-USB one, `config reset` in wchisp 0.3
causes the restarts above): power the badge up from nothing with
the button nearest USB held, by unplugging the battery or briefly shorting C3,
then within ~10 s:

    wchisp config reset
    wchisp flash build/badgemagic-ch582.bin

`config reset` removes the read protection, which erases the factory firmware.
It can't be restored. From then on, hold the button nearest USB for 2-3 s to
get back into ISP mode (a single lit pixel). If the badge stays dark after
flashing, it is still in the bootloader: short C3 briefly without holding a
button.

</details>

## badgetool

Everything here from a command line. `--help` lists every command, and `COMMAND --help` its
options.

    pip install hidapi pillow          # and ffmpeg on PATH for clip
    python tools/badgetool.py text "Hello" --font dandy --speed 6
    python tools/badgetool.py time

<details><summary>Where it comes from</summary>

`tools/badgetool.py` comes from
[Timon-sys/badgemagic-toolkit](https://github.com/Timon-sys/badgemagic-toolkit)
(Apache-2.0), extended for this branch: the text fonts, `overlay`, `clip`,
`sprite`, `clock`, `playlist`, `read`, `backup`, `restore`, `grayscale`, `plug-in`,
`bootloader`, setting the time to the millisecond, and the clock sync on every
command (`--no-clock-sync` skips it).

</details>

## Web app

**<https://johsoderi.github.io/badgemagic-firmware/>**

Open it in Chrome, Edge or Brave and connect over USB (a computer, or [Android](#usb-from-android)) or
[Bluetooth](#bluetooth-in-the-browser).

![The Clips tab, playing one of three clips](pictures/web-clips.png)

**Live** shows a video or GIF, the camera, a screen or window, or bars that follow the microphone,
as it happens. It needs USB. Any button on the badge ends it, and **Record a clip** keeps what's shown.

![The Live tab](pictures/web-live.png)

<details><summary>Everything it does</summary>

- every badgetool font, chosen per message
- on connect: the clock set to the millisecond, and the messages and the
  overlay read back (as text where badgetool or the web app sent them)
- an overlay editor: drag each text into place, its own font and outline
- clips from a video or an animated GIF, made in the browser like
  `badgetool.py clip`: drag a frame over the picture and zoom to choose what
  shows, turned a quarter at a time for a badge held on its side (it gives
  the matching `--zoom`, `--center` and `--rotate` for badgetool), fps, start,
  length, invert, with a preview and the upload's progress
- sprites: load a sheet or single pictures and write the [script](#scripts): a
  click on a sprite puts its number in, a mistake is told with its line. The
  preview runs like the badge, and jumps to any time or event, slower if you like
- Clips: what's on the badge, playing as it does there (the first one, or
  the one you click), with sizes and free space, **New clip**, **Import from
  file** (one or more [`.h` files](#clip-and-clock-files)), export, remove, change the
  name (the badge needs room for a second copy while it does), and
  edit the script of clips made from sprites
- clips and clocks from a [content repo](#content-repos)
- Clocks: the same for the clocks, **Import from file** too. **New clock**
  opens the script editor with the built-in one to start from
- **Live** (over USB): a video or GIF, the camera, a screen or window, or
  bars that follow the microphone, on the badge as it happens. Framed like a clip,
  and everything can be changed while it's on. It goes on when another tab or window is in front.
  Any button on the badge ends it, and so does closing the page (after 3 s);
  the badge goes back to what it was showing. **Record a clip** keeps what's shown,
  to trim and upload to Clips
- Playlist: which clips and clocks take turns, in what order and how long
- Backup on the Badge tab: everything on the badge in one file, and back
- sending keeps the texts on the badge, in the same format badgetool uses
- **Update** on the Badge tab: [flashes the newest firmware](#flash), or a file

</details>

### Greys

Under Settings, from even to bright: **Better** makes a grey look the same however many LEDs are
lit. **Brighter** gives thin shapes up to 1.7 times the light, so greys are less even. With
badgetool it's `badgetool.py grayscale better|brighter`.

### USB from Android

Connect the badge with a USB-C or OTG cable, tap **USB**, pick the badge and answer yes when the
phone asks. Updating works too, only slower: leave it plugged in until it's done.

**Chrome before version 140 needs a setting**, and Android 9 stops at Chrome 138: open
`chrome://flags/#automatic-usb-detach` in a new tab, choose Enabled and restart Chrome.

If it doesn't connect, the web app shows what the browser said, in red. Close other tabs and apps that use the
badge, unplug it and try again.

<details><summary>What's been tried, and how it works</summary>

It needs no newer firmware, and is meant for everything USB does on a computer. After unplugging,
the phone may ask again. Bluetooth still works, for all but Live and flashing.

Tried on one phone so far, an Android 9 with Chrome 138: connecting, Live, and updating a badge that already
had this firmware. Installing it over the original firmware hasn't been tried from a phone.

Chrome on Android has no WebHID, and USB Serial's list was empty when tried. It has WebUSB, which may not
touch the HID interface but may use the one the serial port is in, so the web app talks straight to that
one's endpoints.

</details>

### Bluetooth in the browser

| Browser | Bluetooth from a web page |
|---|---|
| Chrome, Edge (Windows, Mac), Chrome (Android) | on from the start |
| Brave | off: open `brave://flags/#brave-web-bluetooth-api`, choose Enabled, Relaunch |
| Chrome, Chromium, Edge on Linux | experimental and off: open `chrome://flags/#enable-web-bluetooth` (`edge://…` in Edge), choose Enabled, Relaunch |
| Opera, Vivaldi on a computer | reported not to work, with no known setting: use Chrome or Edge |
| Firefox, Safari | not supported |
| iPhone, iPad | not in ordinary browsers; the app Bluefy has it, but the web app isn't tested in it |

The Bluetooth button says what to do when the browser refuses. Only Brave on a
Mac is tested with this firmware. Flashing, Live and the PIN need USB.

### USB HID and USB Serial

Use **USB HID**. USB Serial is a fallback if that doesn't work, and is hidden on a Mac.

<details><summary>Why there are two</summary>

Two ways to the badge over the same cable. **USB HID** is the one to use: it
works with every firmware, and reconnects by itself when the page is loaded
again. **USB Serial** uses the badge's serial (COM) port instead, as a fallback
if HID doesn't work.

The web app hides USB Serial on a Mac, because the browser would find no port
there. A USB serial port normally has two interfaces, one for control and one
for data. The badge has all of it in the first one
(`src/usb/composite/cdc-serial.c`), and macOS then sees the badge but makes no
`/dev/cu.*` port for it (checked with v110). A second interface would probably
cure it, but changes how the badge shows up on every system, so it would have
to be tested on Windows and Linux too.

</details>

<details><summary>For developers: building the page</summary>

It is the toolkit's web panel (`web/panel.src.html`), extended for this branch.

`python web/firmware.py usbc.bin microusb.bin` puts a new build in
`docs/firmware`, where that button gets it.

`python web/build.py` builds `web/index.html` (and `docs/index.html`, which
GitHub Pages serves) with the fonts taken from `tools/badgetool.py`, so both
render the same pixels. The **Guide** tab is this file, put in by the same
build (`web/overview.py`): edit it here, then build. Its pictures come from
GitHub when the tab is opened.

</details>

## Video player

`tools/badgevid.py` plays a video or shows a picture over USB:

    pip install hidapi pillow          # and ffmpeg on PATH
    python tools/badgevid.py video.mp4 --grey
    python tools/badgevid.py --test-gradient
    python tools/badgevid.py picture.png --grey --fit pad

`--dry-run` previews in the terminal without a badge.

## Build

For developers. Same toolchain as upstream CI (MounRiver `riscv-none-embed-` GCC). For the
2-button boards:

    BUILD_DIR=build KEY_COUNT=2 LED_T_PB6=1 make    # USB-C, B1144C_240525
    BUILD_DIR=build KEY_COUNT=2 make                # micro-USB, B1144_221028

<details><summary>On a Mac, LED_T_PB6, and version numbers</summary>

On a Mac, the GCC 8 build for macOS from the same
[mirror](https://github.com/ch32-riscv-ug/MounRiver_Studio_Community_miror/releases)
(tag `1.92-toolchain`; it needs Rosetta) gives the same bytes as the Linux one.

`LED_T_PB6=1` is the toolkit's option for boards with LED line T on PB6.
Without it, those boards show two dark columns and a flickering row; with it,
boards with line T on PB23 (like the micro-USB one) show the same fault.

The badge reports its version as `4bit-fw v113`, say: the web app shows it on
connecting, `badgetool.py status` too. Count `FW_BUILD` in the `Makefile` up
for each build that goes onto a badge.

</details>

## Streaming protocol (USB HID, toolkit "ng" frames)

For developers: how to draw on the badge from a program of your own.

b"NG" + uint16le(len) + payload, in 64-byte HID OUT reports (report ID 0)

| payload | meaning |
|---|---|
| `02 00` / `02 01` | enter / leave streaming mode. `02 00 n`: leave by itself after n half seconds without a frame, once there was one. Leaving goes back to what was showing, and any button leaves |
| `03` + 44 x uint16le | 1-bit frame, one word per column, bit 0 = top row |
| `09` + 4 x 44 x uint16le | 16-level frame as 4 bit planes, plane 0 (weight 1) first |

The levels are even steps for the eye: level L gives about (L/15)^2.2 of full
light, so a picture's ordinary (sRGB) grey, 0-255, is just divided by 17.

![The 16 levels, from 0 to 15](pictures/greys.png)

<details><summary>Commands, and the clip format</summary>

Misc commands added on this branch:

| misc | meaning |
|---|---|
| 2 | the time: year (uint16le), month, day, hour, minute, second, and optionally milliseconds (uint16le) |
| 12 | overlay: `every_s n_items`, then per item `x y flags w h n_segs` (x, y int8; flags bit 0 = outline) and its segments (`type x y`; type 0: pixel columns, type 1: the live clock) |
| 13 | the clips: step 0 begin (len, frames, ms, name, extra length, settings length, kind), 1 data (offset, up to 128 bytes, a multiple of 4), 2 end (CRC-32), 3 delete (id), 4 info (nth; 0x80 + nth for the clocks), 5 space, 6 tidy up, 7 read (id, offset, n); details in `src/userclip.c` |
| 14 | read the messages: `off u16, n u8` (up to 56), replies the stored bytes (the legacy `wang` header, then the bitmaps) |
| 15 | the texts: step 0 begin (len), 1 data (up to 128 bytes), 2 end (CRC-32), 3 read (off, n), 4 info, 5 clear; the content is badgetool's format (`texts_blob` in `tools/badgetool.py`) |
| 16 | read the overlay back: `off u8, n u8`, replies `OVL`, status, length, then the blob's bytes from 8 |
| 17 | the overlay's texts: the same steps as 15 (`ovtexts_blob` in `tools/badgetool.py`) |
| 18 | `GO`: restart into the chip's bootloader, for an update; USB only, no reply |
| 19 | the greys: 0 better, 1 brighter |
| 20 | the playlist: step 0 read, 1 set (seconds u16, n, n clip ids), 2 play; details in `src/playlist.c` |
| 21 | Pet Blob, for backups: step 0 read, 1 set (32 bytes, and from v85 12 more: its money); details in `src/pet.c` |
| 22 `n` | the animation when power is plugged in: 1 = on, 0 = off (v103). Save to keep |

A command longer than 60 bytes takes several USB packets, and one from another
tab or program in between ruins it. So the web app and badgetool send clips and
texts over USB in pieces of 52 bytes, which fit in one packet with their
command. What the status reply (misc 4) holds is listed in `src/ngctrl.c`.

Clip format, per frame, pixels row-major (y * 44 + x), relative to the
previous frame (the first relative to black): `0x00-0x7F` = byte + 1 pixels
unchanged; `0x80-0xFF` = (byte & 0x7F) + 1 new 4-bit levels follow, two per
byte, high nibble first. After the frames a clip may have a block with a script
and its sprites (see `src/script.h`), and one with the text and settings it was made
from (see `SPRITE_CONF` in `tools/badgetool.py`).

</details>
