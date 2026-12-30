# The clock: how it works, and what went wrong

Read this before changing anything about the time. The code is `src/rtc.c`
(`rtc.h` for the rest of the firmware), `persist_load()` in `src/main.c`, and
`fwClock()` in `web/panel.src.html`. State: v76, 2026-12-26.

## In short

- On: the time comes from the crystal, and is as good as that.
- Off: only the RTC runs, on the chip's own RC oscillator. There's no 32 kHz
  crystal on the board. **It keeps the speed it had while on**, so what counts is
  the calibration at the start. (Up to v74 that sometimes failed, and was taken for
  an oscillator that slows down. It doesn't.)
- After a start the badge judges how far to trust the time (the *quality*).
  Below "estimate" every clock shows `--:--:--`. So dashes mean *not trusted*,
  and hardly ever that the time is gone.
- Everything the clock needs must be loaded **before** anything is shown at boot:
  the time can come over USB from the first moment.

## What was measured

| When | Firmware | Off for | Result |
|---|---|---|---|
| 2026-12-20 or before, one badge (which one isn't noted) | not noted | about an hour | RTC 14 % slow (86 %) |
| 2026-12-25, USB-C | v71 | short, "every time" | gained 1-2 s per off and on, with the 86 % guess |
| 2026-12-25, USB-C | v71 | about 5 to 10 min, not timed | learned 94.1 % (`rate_ppm` 940961) |
| 2026-12-25, USB-C | v72 | 5 times about 5 s | gained about 1.5 s, using the learned 94.1 % |
| 2026-12-25, USB-C | v73 | 5 times about 5 s | gained almost exactly 1 s in total |
| 2026-12-25, USB-C, `clockcheck.py` | v73 | on for a minute, never off | 0.00 s |
| 2026-12-25, USB-C, `clockcheck.py` | v73 | 5 times about 5 s | **lost** 0.165 s in total (the correction adds 0.13) |
| 2026-12-25, USB-C, `clockcheck.py` | v73 | once 25 s | **gained 2.22 s** (the correction adds 0.65) |
| 2026-12-25, USB-C, `clockcheck.py` | v74 | once 25 s | gained 0.82 s (the correction adds 0.65) |
| 2026-12-25, USB-C, `clockcheck.py` | v74 | once 25 s, again | **gained 4.07 s** (the correction adds 0.65) |

The gains without `clockcheck.py` are read by eye, good to half a second or so.

**What settled it**, 2026-12-25 on the USB-C badge: the clock test firmware (v74 plus
measuring) switched itself off and on, on USB power. "Before" is the speed register,
coarse / fine, when it switched off:

| Off for | Before | Speed while off |
|---|---|---|
| 5 s | 16 / 92 | 100.14 % |
| 5 s | 18 / 163 | **105.77 %** |
| 5 s | 13 / 78 | **94.48 %** |
| 5 s | 20 / 6 | **106.68 %** |
| 5 s | 15 / 153 | 99.67 % |
| 5 s | 16 / 85 | 100.16 % |
| 5 s | 14 / 250 | 99.84 % |
| 10 s | 20 / 3 | **106.60 %** |
| 10 s | 15 / 157 | 99.69 % |
| 20 s | 15 / 168 | 99.94 % |

The same badge with the checked calibration (v75 plus measuring), room temperature, 25-30 C
in the chip:

| Off for | Speed while off |
|---|---|
| 20 times 4 s | 99.6 % once, else 100.2 - 100.4 % |
| 30 s | 100.26 % |
| 60 s | 99.99 % |
| 5 min | 100.19 %, the clock 0.58 s fast |

And with v76: 12 times 5 s, 100.02 - 100.28 %; 2 minutes, 100.20 %. The 12 together put the
clock 0.10 s fast. One start again had the first calibration out (coarse 9), put right 6 s in.

- Before v75, coarse 14-16 was right, 13, 18 and 20 are 5-7 % out. In three of the four bad ones
  the RTC had already drifted by 0.3-0.5 s against the crystal while on.
- So the first explanations were wrong: neither a slowdown while off (v71-v73) nor
  the LED interrupt alone (v74). The learned 94.1 % was a bad calibration.
- One of the calibrations with v75 was still out: the first one of a start, coarse 9, and
  the RTC lost 0.6 s until the one 6 s later put it right. Why isn't known; perhaps the
  oscillator hadn't settled. From v76 the speed is checked at switch-off as well
  (switching off within those 6 s hasn't been tried on a badge).
- **A night**, 2026-12-25 to 26, the published v76, USB-C badge: the clock 14.97 s slow
  (`clockcheck.py read`, before anything set it). Setting it then taught the badge
  99.963 % (`rate_ppm` 999630), which puts the time off at about 11 h 15 min. The user
  didn't note when it was switched off, or whether it was unplugged (the plan was to).
  It showed dashes at the start, as it should: the speed wasn't learned yet.
- So the speed differs a little from one time off to the next, 99.96 to 100.28 % with v76.
  The learned speed can't correct for that. If a whole night ran at the fast end, that
  would be a minute or two; one night is all that has been measured.
- Not measured: a second night, with the learned speed; in the cold; other badges.

## How it works now

**While on** (`now_ticks()`, which must not work the time out with the interrupts off: a clock
asks a hundred times a second, the division takes 15 us, and the lit LEDs stayed lit that long,
v85 to v113): a reference (`a_rtc` = RTC ticks, `a_sys` = SysTick
count at that moment) plus the crystal's count since. The RTC itself is written
only when the time is set, at switch-off, and every 10 minutes if it's more than
1/4 s out (`rtc_discipline()`), as TMOS uses it for its own timers.

**At switch-off** (`rtc_poweroff()`): writes the crystal's time into the RTC and
saves in the persist page (EEPROM 0x7E00, `struct rtc_persist`): the time
(`off_*`), and flags:

| Flag | Meaning |
|---|---|
| `RTC_P_OFF` 1 | `off_*` counts; cleared once used |
| `RTC_P_RATE` 16 | `rate_ppm` is learned (2 up to v74: from bad calibrations, ignored) |
| `RTC_P_GOOD` 4 | the time was trusted at switch-off |
| `RTC_P_SET` 8 | and had been set since the start before, so it was right |

`doubt` is how many seconds the time may be wrong already.

**At the start** (`rtc_boot()`, a moment after the reset):

1. The RTC says a year before 2025: *unset*. `rtc_boot_unset()` looks again later
   in the boot, and only then starts it at 2020.
2. No `RTC_P_OFF`: a reset, not a switch-off. *Guess*, so dashes.
3. Else counted = RTC now - `off`, and the time is
   `RTC + counted x (1 / rate - 1)` with the learned rate, or just the RTC.
4. *Estimate* (shown) if the time was trusted at switch-off, and doubt is 60 s at
   most. Without a learned rate each time off adds 1/50 of itself to the
   doubt, so about 50 minutes off in all (v71-v75: 1/4, 4 minutes). With one it adds nothing. Setting the
   time clears it.

**Learning** (`learn()`, at the first setting after a start): needs 10 minutes
off or more, and `RTC_P_SET`. rate = counted / true time off; from the second
time on, the average of the old and the new one. 50 to 150 % is believed.

## What went wrong, in order

1. **WCH's `RTC_InitTime()` hung the badge** when the time was set over USB: the
   LED interrupt landed in the "safe access" window, the write was dropped, and it
   waited for ever. Now: interrupts off just for the write, every wait has a
   limit, five tries.
2. **15-20 % fast or slow while on.** `Calibration_LSI()` times the oscillator in
   software, and was run with the LED interrupt on. Now: interrupts off, at boot
   only, and the crystal while on.
3. **The clock wasn't set after a flash** (reported on v69). The web app did send
   the time, about a second after the badge came up. But `persist_load()`, and
   `rtc_boot()` in it, ran last in the boot and put the quality back to "guess".
   With 2 s of boot it had often gone unnoticed; the startup animation made it 6 s.
   Fixed in v70: loaded before the animation. That needed two more changes:
   - `tmos_clockInit()` started an unset RTC at 2020 with `rtc_set()`, which marks
     the time as *set*. Harmless before `rtc_boot()`, wrong after it. It's
     `rtc_boot_unset()` now, which leaves it *unset*.
   - `persist_save_later()` sets a TMOS event, and there are no tasks yet that
     early. It's kept in `save_waits` until there are.

   An overlay sent during the boot was lost in the same way; fixed as well.
4. **`--:--:--` after every off and on, even for a second** (v70, but as old as the
   learning). Without a learned rate, any time off was untrusted. In the emulator
   the time was 1.2 s out after 5 s off, and hidden. v71: the usual rate, and
   `doubt`. Found on the way: a time that was a guess became trusted after the next
   off and on, once a rate was known (`RTC_P_GOOD` now), and the badge could learn
   from a switch-off time that was wrong itself (`RTC_P_SET` now).
5. **Gained 1-2 s per off and on** (v71: 86 % guess). v72: 94 %, as measured. It
   still gained, see above. v73: hardly any correction for short times off.
6. **Learning from 1 minute** (v71, v72) was a mistake: in the first minute the
   oscillator hasn't slowed down yet, so it would learn close to 100 % and be far
   out after a night. Back to 10 minutes in v73.

7. **A random speed at each start** (up to v73). `BLE_LibInit()` calls
   `lsi_calib()` in `src/ble/setup.c`, once, about 6 s after the start, and that
   ran `Calibration_LSI()` with the LED interrupt on: mistake 2 again, in a place
   nobody had looked. It undid the good calibration from just before. Seen in the
   emulator by counting the calls. It would explain why the measured speed while
   off differs so much from one time to the next (about 99 %, then 106 %, for the
   two `clockcheck.py` runs above). v74 turns the interrupts off there too.
   **It wasn't the cause, or not the only one:** v74 gained 0.82 s and then 4.07 s in
   two runs that should have been the same. Until that's explained, no number above
   says much about the oscillator itself: `RATE_USUAL`, `SLOWS_OVER` and learned rates
   have to be measured again.

8. **The calibration itself failed now and then** (all versions up to v74, also with
   interrupts off). `Calibration_LSI()` goes on from the value the register has, gives
   up after three rounds and never checks. The fine part wraps around (8 bits), and
   then the speed is 5-7 % out until the next start. v75, `rtc_calibrate_lsi()`: always
   from the middle of the fine part, measure the result against the crystal
   (`lsi_error()`), and again from another coarse value if it's over 0.5 % out. The
   slowdown correction is gone, and rates learned before v75 aren't used.

## Still open

- **Charging while switched off loses the time** on the USB-C badge. Seen, never
  looked into. Not the same as the above: check first whether the RTC starts over
  (*unset*) or the badge restarts without `RTC_P_OFF` (*guess*).
- A reset without switching off (a crash, or the reset button) gives dashes until
  the time is set, although the RTC is right to about a second.

## If the clock is wrong again

1. **Ask what it does exactly:** dashes or a wrong time? Off for how long, how many
   times, and is the error for each or in total?
2. **Read the badge before anything sets it.** The web app sets the time on every
   connection, so close it first. This doesn't set it:

       python tools/badgetool.py --no-clock-sync status

   `clock` next to the computer's time is the error. `clock at start` says how the
   last start went, and the speed it uses. Plugging in USB doesn't restart a badge
   that's on, so it's still there. The same as bytes, in the reply to misc 3
   (`rtc_boot_report()`): 11 = quality + 1 (0: older than v71), 12 = the flags it
   found, 13 = doubt in s, 14-17 = `rate_ppm`.
3. **Compare with the sums.** gain = time off x (1 / rate - 1). If the error is that,
   it's the correction. If it's the same however long it was off, it's something at
   switch-off or at the start.
4. **Reproduce it in the emulator** before changing the code. An RTC that the
   firmware can set, and whose speed while off you choose, is in
   `two/chip.c` (`rtc()`, `call()`) of the developer's own test folder:
   `two/test_offon.py BUILD` (off and on) and `two/test_boot_clock.py BUILD` (set
   during the boot). Both take the finished firmware file. They run the
   oscillator at one speed that you choose, 86 % if you don't, and know nothing of
   bad calibrations.

**To measure properly**, not by eye: `clockcheck.py set`, then `clockcheck.py read`
in the developer's test folder give the error to some hundredths of a second, from
the moments the badge's second changes, and log it. Web app closed.

**To measure without a hand on the badge:** `clocktest.py` in the test folder turns a
copy of the source into the clock test firmware. `clockcurve.py off 5 5 20` then
switches the badge off for so long each time and prints the speed while off and the
speed register. `clockcurve.py live 10` is the speed while on. This is what found it,
after four wrong guesses from readings by hand: do this first.

Don't forget: a **Clean install** erases the learned rate, and an update doesn't.
