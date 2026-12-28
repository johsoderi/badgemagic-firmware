# 4-bit greyscale, demos, text styles and a clock (branch `4bit-fw`)

Firmware for the 11x44 CH582M badge, based on upstream `b2137f0` (the last
single-image version, before the dual-slot OTA layout) plus the
[badgemagic-toolkit](https://github.com/Timon-sys/badgemagic-toolkit) 1.7.1
patches. On top of that:

- **USB works on macOS.** Descriptor replies were longer than the host asked
  for, which macOS rejects (babble error, enumeration fails).
- **16 grey levels** per pixel, for streaming and on the badge, at the same
  ~91 Hz refresh, in even steps for the eye, from 1 % of full light and up. A
  grey looks the same however many LEDs are lit (or, with Grayscale on
  Brighter, thin shapes get more light), and every brightness setting
  keeps all 16.
- **Text styles**: the stored messages shown in nine animated styles.
- **Demos**: visuals that run on the badge.
- **Clips**: 192 KB for clips you upload yourself, made from a video, a GIF
  or a sprite sheet.
- **Clocks**: clocks with a character in front of the time, who does what a
  script says: jump on every ten seconds, say, or at the press of a button. Comes
  with Cheezy, a wedge of cheese; add more with your own sprites and script.
- **Live**: a video, your camera, your screen or sound, streamed from the web app
  over USB.
- **Playlist**: clips and clocks taking turns by themselves.
- **Overlay**: your own text or a live clock drawn over the demos and clips.
- **QR codes**: rectangular ones, which fit the badge.
- **Backup**: everything on the badge in one file, and back.
- **Updates from the browser**, without opening the badge.
- **A clock that keeps better time**: crystal-accurate while the badge is on, and
  corrected for the time it was off.
- **The same buttons everywhere**, and the badge boots into the mode it was
  last in.

Tested on two boards: B1144C_240525 (USB-C, 2 buttons) and B1144_221028
(micro-USB, 2 buttons), with a Mac, and the web app's first install on a
micro-USB badge with Linux.

`tools/badgetool.py` is the PC side for everything here (see
[badgetool](#badgetool) below), and the [web app](#web-app) does the same from
a browser.

## Menu

The line in the middle is the one you open. Above and below are half of the lines
before and after it, and it rolls when you move on; from v108. The lists inside
look the same, most without pictures.

The menu uses a 3x5 font, proportional, in title case. It is dimmer than what
you pick from it (`MENU_LEVEL` in `src/main.c`), and follows the brightness.

![The menu rolls from line to line, each with its picture](pictures/menu.gif)

| Entry | What's in it |
|---|---|
| Classic | the stored messages with their own animation (as stock) |
| FancyTxt | the text styles below |
| Clips | the clips you uploaded |
| Clocks | clocks with a character in front: the built-in Cheezy, then yours |
| Demos | Mandel, Fire, Starfield, Lissajous, Life, Matrix, Lava Lamp, see [below](#demos) |
| Games | [Pet Blob](#pet-blob), Snake, Flappy, Pong |
| Playlist | clips and clocks taking turns by themselves, see [below](#playlist) |
| Connect | BT Pairing, USB-Send and Security, see below |
| Off | switches the badge off |

In Connect:

| Entry | What's in it |
|---|---|
| BT Pairing | makes the badge visible over Bluetooth. With Security on it shows the PIN, and holding the top button lets the next device in without it |
| USB-Send | sends a clip or your own clock to another badge over a USB cable; the other one needs this firmware too (experimental: tested on two emulated badges, not yet on two real ones) |
| Security | on: Bluetooth devices have to pair with a 6-digit PIN, see [src/BLEsecurity.md](src/BLEsecurity.md) |

Leaving something takes you back to the list it's in.

How greys are lit is under Settings in the web app, or `badgetool.py grayscale
better|brighter` (until v103 it was in the menu too). Better: a grey looks the same
however many LEDs are lit. Brighter: thin shapes get up to 1.7 times the light, so
greys are less even. It's for everything with greys.

The toolkit's Clock Mode, with its stopwatch, is left out.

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

- Scrolling styles run continuously, with a 24 px gap between messages, at the
  stock animation's speed for the message's speed setting
  (px/s = 40 / (8 - speed)).
- Shine, Glitch and Burn stay still and centred when the message fits on the
  screen, and scroll when it doesn't.
- Decode, Type, Pulse and Fade never scroll: a long message is shown a page at
  a time, broken between words. The speed setting sets their tempo.

### Demos

| | |
|---|---|
| Mandel<br>![Mandel](pictures/demo-mandel.gif) | Fire<br>![Fire](pictures/demo-fire.gif) |
| Starfield<br>![Starfield](pictures/demo-starfield.gif) | Lissajous<br>![Lissajous](pictures/demo-lissajous.gif) |
| Life<br>![Life](pictures/demo-life.gif) | Matrix<br>![Matrix](pictures/demo-matrix.gif) |
| Lava Lamp<br>![Lava Lamp](pictures/demo-lava.gif) |  |

### Pet Blob

A pet to look after, from v78, in Games. It lives in the badge, whatever else the badge shows, and
also while it's switched off.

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

The code is `src/pet.c`.

### Buttons

The same in Classic, every text style, demo, clip and clock, and the playlist
(the games have their own):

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

Presses made during boot are dropped. The badge remembers the mode it was in
(a text style, a demo, a clip, a clock, the playlist, the pet) and boots straight back into it.

## Clock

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
  the off-speed was learned) the clock shows `--:--:--`. `badgetool.py status`
  tells how it went at the last start. The details, and what was measured:
  [src/CLOCK.md](src/CLOCK.md).
- `RTC_InitTime()` could hang the badge when called from the USB interrupt;
  the time is now loaded with interrupts off and bounded retries
  (`src/rtc.c`).

## Overlay

Text or a live clock on top of the demos and clips. Not in Classic and FancyTxt,
where the bottom button goes to the next message, and from v113 not in the clocks:

![A live clock with an outline, over the Lava Lamp](pictures/overlay.gif)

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

## Playlist

Clips, then Clocks, each for 30 seconds, round and round; or a list of your own, 3 seconds to an hour each. **Playlist** in the badge's menu
starts it, and it's remembered over power-off like everything else. A clip
always plays to its end before the change. The bottom button goes to the next
one, the top button to the menu.

Set it up on the Playlist tab in the web app:

![The Playlist tab](pictures/web-playlist.png)

or with badgetool:

    python badgetool.py playlist                             # show it
    python badgetool.py playlist Parrot Cheezy --every 20    # these two, in this order
    python badgetool.py playlist --all --start               # everything, now

A clip that's removed goes off the list; one that's replaced or renamed in the
web app keeps its place.

## Backup

Everything you put on the badge in one file: clips, clocks, playlist, messages,
overlay, settings and, from v80, Pet Blob (from v85 with its money). **Backup** on the web app's Badge tab, or:

    python badgetool.py backup my-badge.json
    python badgetool.py restore my-badge.json     # --only clips messages overlay settings pet

Both write the same file. Restoring makes the badge as in the backup, so clips
that aren't in it are removed (it asks first). The Bluetooth PIN is in the file
when it's made over USB, so keep it to yourself. The highscore and paired
devices aren't.

A restored pet goes on from where it was when the backup was made, however long
ago that is, and takes the place of the one on the badge (badgetool asks first).
A backup without a pet leaves the badge's alone. A pet from a v80 backup has no money
in it, and starts with $10.

## The startup animation

From v73, first of all when the badge boots: sixteen beams of light, one per grey level,
drift about, glide into place as an even gradient, and 4-BIT stands on it after a
flash. It takes 3.7 s, and a button skips it. **Startup animation** on the web
app's Badge tab switches it off and on, or `badgetool.py splash off` / `on`.
It's on by default, and an update from an earlier version switches it on once.

![The startup animation](pictures/startup.gif)

## The charging screen

Shown at boot after the startup animation, for as long as it's set to in the web app or with
`badgetool.py charging-screen` (2 s unless changed, 0 = off). It shows the battery,
its voltage and the firmware's version (`FW:4b113` is v113). The battery pulses
while charging, and shows full from 4.17 V. A button skips it, but not the press
that switched the badge on.

![The charging screen, with the battery pulsing](pictures/charging.gif)

## The plug-in animation

From v103. Plug in power while the badge is on, and light floods in from the left,
washes away what was showing, and settles at the battery's level with the percentage
on it. After 3.5 seconds the badge goes on with what it was doing.

![Light floods over a message and settles at 68%](pictures/plug-in.gif)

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
- Switch it off under Settings in the web app, or with `badgetool.py plug-in off`.

## The first messages

A badge that never had messages (after a clean install, say) starts with two
of its own, in FancyTxt's Wave: "4-bit FW by johsoderi" and
"https://qr.ax/badge". They are stored like any others, so an app reads them
back, changes them or removes them. They are made by `tools/default_msgs.py`.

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
(0x3F000), apart from the messages, so no other app overwrites them.

## QR codes

A normal QR code has at least 21 rows and the badge has 11, but there's a rectangular kind, rMQR,
that fits. Type a text or an address under **QR code** on the web app's Messages tab, put it in a slot
and send. It's an ordinary message that stands still, so it works with any firmware; watch it in
Classic, as the text styles move it.

![A rectangular QR code that says http://qr.ax/badge](pictures/qr.png)

There's room for 18 characters, 26 in capitals or 42 digits. An address needs `http://` or `https://`
in front to open as a link, and `http://` is the shorter, if the site takes that. When it's still too
long, the name after it is written in capitals, which take less room and lead to the same place. `http`
itself is only put in capitals when nothing else helps, as some apps then show a text, not a link.

**The cameras in iPhones and most Android phones can't read rMQR.** It takes an app that can: on iPhone
[QRQR](https://apps.apple.com/us/app/qrqr-qr-code-reader/id911719423) does, and on Android
try an app that lists rMQR. The code is lit on a dark background, and not every app takes it that
way round. The other way round there would have to be lit rows around the code, and there's no room for
them. Try the app on the picture in the web app first.

## Clips

The badge has 192 KB for clips (0x40000-0x6FFFF, in 4 KB blocks; the firmware
is limited to 248 KB by `src/badge.ld`), and they survive a firmware update.
How many fit depends on what's in them: a few seconds usually take 4 to 12 KB.
Each shows up in Clips under its name (up to 11 characters). One with the
same name is replaced; a new name is added. When there's room but in pieces,
the clips are moved together first. A power cut in the middle of that can cost
the clip being moved, never the others.

From a video or GIF:

    python badgetool.py clip video.mp4 --name "Waves" --start 3 --seconds 8 --fps 15
    python badgetool.py clip video.mp4 --name "Face" --zoom 2.5 --center 0.4,0.3
    python badgetool.py clip tall.mp4 --name "Tall" --rotate 90     # badge held on its side
    python badgetool.py clip clips/waves.h        # one made with tools/mkclip.py
    python badgetool.py clip --list               # what's there, sizes, free space
    python badgetool.py clip --remove "Waves"

From sprites (a sheet, single pictures, or the frames of an animated GIF), with a
[script](#scripts) that says what they do:

    python badgetool.py sprite sheet.png --list
    python badgetool.py sprite sheet.png --name "Runner" --script runner.txt --rotate 90 --negative

- `--list` shows the sprites it found, numbered from 1.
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

The web app has the same, with a preview that can jump to any time of the day.

In the web app, drag the frame to what should show; below it is how that looks
on the badge:

![Making a clip in the web app](pictures/web-clip-editor.png)

### The clock behind the sprites

![A sprite clip with the clock behind it, as the web app previews it](pictures/sprite-clock.gif)

*This is just an example, you provide your own sprite sheet.*

With `--clock` there is a live clock behind them, and it goes to
[Clocks](#clocks):

- **Layout:** hours over minutes, and seconds under them with
  `--clock-seconds`, two digits a line, centred across the stage. On a badge
  held on its side (`--rotate 90/270`) that's a column of digits down the long
  side; the clock is turned with the sprites, so it reads upright too.
- **Behind the sprites:** they pass in front of the digits, which are the
  opposite of the background: lit on a dark one, dark on a lit one
  (`--negative`).
- **Until the time is known:** dashes (`--` per line). Any badgetool command
  and connecting the web app set the clock.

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

### Scripts

A script is text: which sprite shows, how it moves, and when. This is the
built-in clock's, `tools/cheezy.txt`, without the explanation at its top:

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

And this is what it does, from 12:59:45: jumps on the ten, and leaves and comes
back for the minute. The badge is held on its side here:

![Cheezy running, jumping on 12:59:50, and landing with a thud at 13:00:00](pictures/cheezy.gif)

The numbers are sprites. Anything after `#` is a note to yourself.

The web app has an editor for them, with a preview that jumps to any event:

![The script editor in the web app](pictures/web-clock-editor.png)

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
| `clock hide` | the digits: `clock` before `hide`, `show` or a movement |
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

## Clocks

Sprites with the clock behind them have their own list in the menu. First comes
the built-in one: Cheezy, a wedge of cheese who runs, skids, ducks and jumps on
every ten seconds, and hops when you press the bottom button
(`tools/mkjumpy.py` draws it). Yours follow, as many as fit in the 192 KB they
share with Clips; one takes 4 to 8 KB, usually:

    python badgetool.py clock                     # what's on the badge
    python badgetool.py clock --show Cheezy       # its settings and script (--sprites: those too)
    python badgetool.py clock sheet.png --name Robot --script robot.txt
    python badgetool.py clock --name Robot --clock-top 2 --no-negative    # change it
    python badgetool.py clock --name Night --from Robot --no-invert       # a new one like it
    python badgetool.py clock --remove Robot
    python badgetool.py clock --restore           # brings Cheezy back

`clock` takes every setting `sprite` has. Only what you give changes: the rest
comes from the clock itself, for a new one from the one named with `--from`, or
else from Cheezy. On/off settings are switched off with `--no-...`. (`sprite`
starts from its own defaults instead.)

Cheezy can be removed like the others (from v109): in the web app, or with
`--remove Cheezy`. It's gone from the menu and the playlist then, also after an
update. It's part of the firmware, so that frees no space, and **Bring it back** in
the web app or `--restore` does just that.

The script and the sprites it uses are kept on the badge. The sheet's other
sprites aren't, and show as `?`: give the sheet again to use one of those.

## Clip and clock files

A clip or a clock can be saved from the badge as a file, and uploaded again to
any badge:

    python badgetool.py clip --export "Waves"     # -> waves.h; without a name, all of them
    python badgetool.py clock --export Robot
    python badgetool.py clip waves.h              # a clock goes to Clocks

In the web app, **Export** saves the file and **Copy** copies its text, to paste
into Pastebin, say. **Import from file** in Clips and Clocks puts such
files on the badge, several at once if you like, and asks before replacing one
with the same name.

`tools/mkclip.py` makes one from a video:

    python tools/mkclip.py clip.mp4 --name "Waves" --start 3 --seconds 8 --fps 20

It writes to `clips/`, which is ignored by git: clips may be copyrighted, so
none are included. `tools/muybridge.py` makes one from Muybridge's
public-domain *The Horse in Motion*.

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

## Fonts

badgetool's `text`, `overlay` and `sprite --clock` take `--font`:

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

## Build

Same toolchain as upstream CI (MounRiver `riscv-none-embed-` GCC). For the
2-button boards:

    BUILD_DIR=build KEY_COUNT=2 LED_T_PB6=1 make    # USB-C, B1144C_240525
    BUILD_DIR=build KEY_COUNT=2 make                # micro-USB, B1144_221028

On a Mac, the GCC 8 build for macOS from the same
[mirror](https://github.com/ch32-riscv-ug/MounRiver_Studio_Community_miror/releases)
(tag `1.92-toolchain`; it needs Rosetta) gives the same bytes as the Linux one.

`LED_T_PB6=1` is the toolkit's option for boards with LED line T on PB6.
Without it, those boards show two dark columns and a flickering row; with it,
boards with line T on PB23 (like the micro-USB one) show the same fault.

The badge reports its version as `4bit-fw v113`, say: the web app shows it on
connecting, `badgetool.py status` too. Count `FW_BUILD` in the `Makefile` up
for each build that goes onto a badge.

## Flash

**Updating a badge that already has this firmware:** open the
[web app](https://johsoderi.github.io/badgemagic-firmware/) in Chrome, Edge or
Brave on a computer, or Chrome on Android, connect over USB, and on the **Badge** tab click
**Update**. Pick the badge in the list that opens and keep it plugged in for
the 10 seconds it takes (longer from a phone). Clips, clocks, messages and settings stay, and the page
sets the badge's clock when it's back. It checks
every byte, and can be tried again if it is interrupted. Should the
badge not restart into its bootloader by itself, hold the button nearest USB for
2-3 s, until a single pixel is lit. **From a file…** flashes a
build of your own.

**Clean install**, a tick box under the button, erases everything else on the
badge too: clips, clocks, messages, overlay, settings, highscore and Bluetooth
pairings. The settings go first and are read back, while the old firmware still
works. With wchisp the same is `wchisp erase` and `wchisp eeprom erase`, then
`wchisp flash`.

Windows needs the WinUSB driver for the bootloader (4348:55e0), which
[Zadig](https://zadig.akeo.ie/) installs. Linux needs udev rules, for the bootloader
and for the badge itself: see **[The badge on Linux](LINUX.md)**.

With wchisp instead: `badgetool.py bootloader` or the button, then
`wchisp flash build/badgemagic-ch582.bin`.

**The first time** (over factory firmware), from the web app: on the **Badge**
tab, open **A badge with its original firmware?** and follow the steps, with
pictures of both boards. It has been done on a factory micro-USB badge. On a
USB-C one it has only been tested against the chip's own bootloader code, in an
emulator. The original firmware can't be saved or restored.
When flashing is done, the page shows a short guide to the buttons and the menu.

**A micro-USB badge that keeps restarting** after its first install (it drops off
USB again and again, and the LEDs only flash now and then) isn't broken. Until 27
December 2026 the page switched on the chip's reset pin, which that board also uses for LEDs, and
`wchisp config reset` (0.3) still does. Follow the same steps once more with the
current page: it corrects the setting and flashes again.

With wchisp, **USB-C badges only** (on a micro-USB one, `config reset` in wchisp 0.3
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

## badgetool

`tools/badgetool.py` comes from
[Timon-sys/badgemagic-toolkit](https://github.com/Timon-sys/badgemagic-toolkit)
(Apache-2.0), extended for this branch: the text fonts, `overlay`, `clip`,
`sprite`, `clock`, `playlist`, `read`, `backup`, `restore`, `grayscale`, `plug-in`,
`bootloader`, setting the time to the millisecond, and the clock sync on every
command (`--no-clock-sync` skips it). `--help` lists every command, and
`COMMAND --help` its options.

    pip install hidapi pillow          # and ffmpeg on PATH for clip
    python tools/badgetool.py text "Hello" --font dandy --speed 6
    python tools/badgetool.py time

## Web app

**<https://johsoderi.github.io/badgemagic-firmware/>** — no install: open it in
Chrome, Edge or Brave and connect over USB (desktop and [Android](#usb-from-android)) or
Bluetooth (desktop and Android; some browsers need a setting for it, see below). It is the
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

Clips:

![The Clips tab, playing one of three clips](pictures/web-clips.png)

Live, playing a GIF on the badge:

![The Live tab](pictures/web-live.png)

`python web/firmware.py usbc.bin microusb.bin` puts a new build in
`docs/firmware`, where that button gets it.

`python web/build.py` builds `web/index.html` (and `docs/index.html`, which
GitHub Pages serves) with the fonts taken from `tools/badgetool.py`, so both
render the same pixels. The **Guide** tab is this file, put in by the same
build (`web/overview.py`): edit it here, then build. Its pictures come from
GitHub when the tab is opened.

### USB HID and USB Serial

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

### USB from Android

In Chrome on Android there is one USB button, **USB**. Connect the badge with a USB-C or OTG cable, tap
**USB**, pick the badge and answer yes when the phone asks. After unplugging it may ask again. It's meant for
everything USB does on a computer, and needs no newer firmware. Updating the badge works too, only
slower: leave it plugged in until it's done.

**Chrome before version 140 needs a setting**, and Android 9 stops at Chrome 138: open
`chrome://flags/#automatic-usb-detach` in a new tab, choose Enabled and restart Chrome.

If it doesn't connect, the web app shows what the browser said, in red. Close other tabs and apps that use the
badge, unplug it and try again. Bluetooth still works, for all but Live and flashing.

Tried on one phone so far, an Android 9 with Chrome 138: connecting, Live, and updating a badge that already
had this firmware. Installing it over the original firmware hasn't been tried from a phone.

Chrome on Android has no WebHID, and USB Serial's list was empty when tried. It has WebUSB, which may not
touch the HID interface but may use the one the serial port is in, so the web app talks straight to that
one's endpoints.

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

## Streaming protocol (USB HID, toolkit "ng" frames)

    b"NG" + uint16le(len) + payload, in 64-byte HID OUT reports (report ID 0)

| payload | meaning |
|---|---|
| `02 00` / `02 01` | enter / leave streaming mode. `02 00 n`: leave by itself after n half seconds without a frame, once there was one. Leaving goes back to what was showing, and any button leaves |
| `03` + 44 x uint16le | 1-bit frame, one word per column, bit 0 = top row |
| `09` + 4 x 44 x uint16le | 16-level frame as 4 bit planes, plane 0 (weight 1) first |

The levels are even steps for the eye: level L gives about (L/15)^2.2 of full
light, so a picture's ordinary (sRGB) grey, 0-255, is just divided by 17.

![The 16 levels, from 0 to 15](pictures/greys.png)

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

## Video player

`tools/badgevid.py` plays a video or shows a picture over USB:

    pip install hidapi pillow          # and ffmpeg on PATH
    python tools/badgevid.py video.mp4 --grey
    python tools/badgevid.py --test-gradient
    python tools/badgevid.py picture.png --grey --fit pad

`--dry-run` previews in the terminal without a badge.
