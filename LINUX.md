# The badge on Linux

The [web app](https://johsoderi.github.io/badgemagic-firmware/) installs and
updates the firmware on Linux too, and connects to the badge over USB. What's
different is that Linux doesn't let programs use a USB device until a rule says
so. That is set up once, and takes a minute.

The first install has been done on Linux, on a micro-USB badge, with rules like
the ones below for connecting and flashing. The one for badgetool and the one
for the bootloader's other id (`1a86`) haven't been tried yet. If something
doesn't work, see [When it doesn't work](#when-it-doesnt-work).

## 1. The rules

The badge is two different USB devices: one while it runs, and another in its
bootloader, where the firmware is written. A rule for only one of them is the
usual reason that connecting works and flashing doesn't, or the other way
round. Changing the permissions by hand (`chmod`) doesn't last either: the
device is a new one every time it's plugged in or restarts.

Paste this in a terminal:

```sh
sudo tee /etc/udev/rules.d/70-badgemagic.rules >/dev/null <<'EOF'
# LED badge, running: WebHID, Web Serial, and badgetool
KERNEL=="hidraw*", ATTRS{idVendor}=="0416", ATTRS{idProduct}=="5020", GROUP="dialout", MODE="0660", TAG+="uaccess"
SUBSYSTEM=="tty", ATTRS{idVendor}=="0416", ATTRS{idProduct}=="5020", GROUP="dialout", MODE="0660", TAG+="uaccess", ENV{ID_MM_DEVICE_IGNORE}="1"
SUBSYSTEM=="usb", ATTR{idVendor}=="0416", ATTR{idProduct}=="5020", GROUP="dialout", MODE="0660", TAG+="uaccess"
# LED badge, in its bootloader: flashing, with WebUSB or wchisp
SUBSYSTEM=="usb", ATTR{idVendor}=="4348", ATTR{idProduct}=="55e0", GROUP="dialout", MODE="0660", TAG+="uaccess"
SUBSYSTEM=="usb", ATTR{idVendor}=="1a86", ATTR{idProduct}=="55e0", GROUP="dialout", MODE="0660", TAG+="uaccess"
EOF
sudo udevadm control --reload-rules
```

Then unplug the badge and plug it in again.

`uaccess` gives the devices to whoever is logged in at the computer. It needs
systemd (or elogind), which most distributions have. Without it, or over SSH,
the group `dialout` has access too: add yourself with
`sudo usermod -aG dialout $USER`, and log out and in. On Arch the group is
called `uucp`: change it in the rules.

`ID_MM_DEVICE_IGNORE` keeps ModemManager from trying the badge's serial port as
a modem when it's plugged in.

The file's number has to be below 73, or `uaccess` does nothing.

## 2. The browser

Use Chrome, Chromium, Edge or Brave. Firefox can't do it: it has neither WebHID
nor WebUSB. If the browser is a **snap or a flatpak** it is shut in, and may not
reach USB whatever the rules say. Chromium on Ubuntu is a snap; Google's own
`.deb` of Chrome isn't.

## 3. Connect, install and update

From here it's as on any other computer:

- **A badge with its original firmware:** on the **Badge** tab, open **A badge
  with its original firmware?** and follow the steps. Choose the right connector
  there, micro-USB or USB-C.
- **A badge with this firmware:** connect with **USB HID**, and **Update** on the
  Badge tab.

More in [4BIT_FW.md](4BIT_FW.md#flash).

## badgetool

    python3 -m venv ~/badge && . ~/badge/bin/activate
    pip install hidapi pillow
    python tools/badgetool.py status

The rules above cover it as well. For clips from a video it needs `ffmpeg`, from
your distribution.

## When it doesn't work

See what the computer sees:

    lsusb | grep -iE '0416:5020|4348:55e0|1a86:55e0'

| `lsusb` says | the badge is |
|---|---|
| `0416:5020` | running, this firmware or the original |
| `4348:55e0` or `1a86:55e0` | in its bootloader, a single pixel lit: ready for flashing |
| nothing | not connected: try another cable, some only charge |

- **Access denied, or the device can't be opened:** the rules aren't in use. Is
  the file in `/etc/udev/rules.d`, with all five lines, and was the badge plugged
  in again afterwards? `udevadm info /dev/hidraw0` (or the number that `dmesg`
  tells) shows `uaccess` under `TAGS` when they are.
- **The list in the browser is empty:** for connecting, the badge has to be
  running. For flashing it has to be in the bootloader, and stays there for about 10
  seconds. `lsusb` tells which it is.
- **The badge keeps coming and going** (`dmesg` repeats `USB disconnect` and
  `Cannot enable. Maybe the USB cable is bad?`): on a micro-USB badge this was a
  fault in the web app before 27 December 2026, and is in `wchisp config reset`
  (0.3). The badge isn't broken: do the steps for the original firmware once more
  with the current page, [as told here](4BIT_FW.md#flash).
- `sudo dmesg -w` shows it all as it happens.
