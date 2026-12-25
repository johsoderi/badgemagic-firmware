# Bluetooth security (optional PIN)

On branch `4bit-fw`, as in the badgemagic-toolkit it builds on, Bluetooth
security is ordinary Bluetooth pairing with a 6-digit PIN. It replaces the
original project's 4-digit code, which was sent to `0xFEE1` in clear text and
only guarded message uploads.

Security is **off by default**: any app or tool can then connect as before, with
no PIN and no pairing.

## Switching it on

- on the badge: **Security** in the menu
- in the web app: **Bluetooth PIN** on the Badge tab (over USB)
- `python badgetool.py security on` (over USB)

`python badgetool.py pin 123456` sets the PIN, `pin random` makes one up and
`pin` shows it, all over USB only. A badge whose PIN was never set has 123456, so
choose your own.

## What happens then

1. Choose **BT Pairing** in the badge's menu. It shows the PIN.
2. Connect. The badge asks the phone or computer to pair, and that asks you for
   the PIN.
3. The pairing is kept on both sides, so each device needs the PIN only once.

The badge ignores what comes from a device that hasn't paired, messages and
settings alike. An app needs no code of its own for this: the phone or computer
handles the pairing.

**Letting one in without the PIN:** in **BT Pairing**, hold the top button (KEY4
on a badge with four). It lasts until you leave BT Pairing or an upload is done.

**Changing the PIN** removes every pairing. So does
`python badgetool.py forget-bonds` (USB only), for a lost phone, say.

The code is in `src/ble/peripheral.c` (`ble_apply_security()`).
