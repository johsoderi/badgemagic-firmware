# The clock: how it works, and what went wrong

Read this before changing anything about the time. The code is `src/rtc.c`
(`rtc.h` for the rest of the firmware), `persist_load()` in `src/main.c`, and
`fwClock()` in `web/panel.src.html`. State: v73, 2026-12-25.

## In short

- On: the time comes from the crystal, and is as good as that.
- Off: only the RTC runs, on the chip's own RC oscillator. There's no 32 kHz
  crystal on the board. **It keeps its speed for the first seconds, then slows
  down.** One ratio for every time off is wrong; that was tried (v71, v72).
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

The gains are read by eye against another clock, so good to half a second or so, and the times
off are rough.

The v72 one led to v73: 25 s x (1 / 0.941 - 1) = 1.57 s. The whole gain is the
correction itself, so over 5 s the oscillator runs at close to 100 %. The
emulator gives +1.60 s for v72 and +0.16 s for v73.

What isn't certain:

- **v73 should have gained 0.13 s and gained 1 s.** So 0.9 s isn't explained:
  about 0.17 s for each off and on, or an oscillator that runs 3-4 % fast at
  first. The v72 result leaves nothing unexplained, so the two don't quite agree;
  measured by eye, both can be half a second out. To tell a fixed error from a
  fast oscillator, compare 5 times 5 s with once 25 s, measured properly (below).
- The 94.1 % came from an untimed period. The badge showed dashes at that start,
  so it was off for more than the 4 minutes or so that v71 allowed; it was less
  than the 10 minutes between two readings.
- **How** it slows down isn't measured. v73 lets the correction grow evenly over
  the first minute (`SLOWS_OVER`). That's a guess which fits the points above.
  94 % after some minutes and 86 % after an hour could mean that it goes on
  slowing down, but the older test had another firmware, with a calibration of
  the oscillator that may have been worse.
- Why it slows down. The chip cooling is a guess (it was 32 C while on).
- Other badges, and the micro-USB kind: nothing measured.

## How it works now

**While on** (`now_ticks()`): a reference (`a_rtc` = RTC ticks, `a_sys` = SysTick
count at that moment) plus the crystal's count since. The RTC itself is written
only when the time is set, at switch-off, and every 10 minutes if it's more than
1/4 s out (`rtc_discipline()`), as TMOS uses it for its own timers.

**At switch-off** (`rtc_poweroff()`): writes the crystal's time into the RTC and
saves in the persist page (EEPROM 0x7E00, `struct rtc_persist`): the time
(`off_*`), and flags:

| Flag | Meaning |
|---|---|
| `RTC_P_OFF` 1 | `off_*` counts; cleared once used |
| `RTC_P_RATE` 2 | `rate_ppm` is learned |
| `RTC_P_GOOD` 4 | the time was trusted at switch-off |
| `RTC_P_SET` 8 | and had been set since the start before, so it was right |

`doubt` is how many seconds the time may be wrong already.

**At the start** (`rtc_boot()`, a moment after the reset):

1. The RTC says a year before 2025: *unset*. `rtc_boot_unset()` looks again later
   in the boot, and only then starts it at 2020.
2. No `RTC_P_OFF`: a reset, not a switch-off. *Guess*, so dashes.
3. Else counted = RTC now - `off`, and the time is
   `RTC + counted x (1 / rate - 1) x min(1, counted / 60 s)`, with the learned
   rate, or 94 % (`RATE_USUAL`).
4. *Estimate* (shown) if the time was trusted at switch-off, and doubt is 60 s at
   most. Without a learned rate each time off adds a quarter of itself to the
   doubt, so about 4 minutes off in all. With one it adds nothing. Setting the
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

## Still open

- **Charging while switched off loses the time** on the USB-C badge. Seen, never
  looked into. Not the same as the above: check first whether the RTC starts over
  (*unset*) or the badge restarts without `RTC_P_OFF` (*guess*).
- A reset without switching off (a crash, or the reset button) gives dashes until
  the time is set, although the RTC is right to about a second.
- The curve of the first minutes, see above.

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
   during the boot). Both take the finished firmware file. They only know the
   oscillator as well as this page does: 100 % under a minute, then 86 %.

**To measure properly**, not by eye: `clockcheck.py set`, then `clockcheck.py read`
in the developer's test folder give the error to some hundredths of a second, from
the moments the badge's second changes, and log it. Web app closed.

**To measure the curve** (nobody has yet): connect, so that the time is set. Unplug,
switch off for a timed 15 s, switch on, read it with `--no-clock-sync`, and note the
error and the learned rate. Set it again, and the same for 30 s, 1, 2, 5, 10 and 60
minutes. The oscillator's real speed for each is
(time off + error - correction) / time off. Then replace `SLOWS_OVER`
with something that follows it, and update the table above.

Don't forget: a **Clean install** erases the learned rate, and an update doesn't.
