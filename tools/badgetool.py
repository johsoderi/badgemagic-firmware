# badgetool.py: from https://github.com/Timon-sys/badgemagic-toolkit (Apache-2.0),
# changed for the 4bit-fw branch: fonts, overlay, clip, sprite, clock, playlist,
# read, backup, restore, grayscale, bootloader, clock sync.
"""badgetool - one tool for CH582 / LS32 LED name badges.

Run without arguments for an interactive menu, or use a command:

  python badgetool.py list                      what is plugged in
  python badgetool.py status                    everything the badge reports
  python badgetool.py battery [-w 5]            voltage / raw ADC / charging / chip temperature
  python badgetool.py time                      set the clock to the PC time
  python badgetool.py brightness 0-3            3 = brightest
  python badgetool.py grayscale better|brighter truest greys, or thin shapes brighter (v53)
  python badgetool.py ble on|off                always-on Bluetooth (reboots)
  python badgetool.py name "My Badge"           Bluetooth name, max 20 chars (reboots)
  python badgetool.py splash on|off             startup animation (on by default from v73)
  python badgetool.py plug-in on|off            the animation when power is plugged in (v103)
  python badgetool.py charging-screen 0-60      seconds it shows at boot, 0 = none; 'button' = until a press
  python badgetool.py security on|off           on = Bluetooth devices must pair with the PIN (USB only)
  python badgetool.py pin [123456|random]       show / set the pairing PIN (USB only)
  python badgetool.py bootloader                restart into the bootloader (v46, USB only)
  python badgetool.py forget-bonds              remove every paired device (USB only)
  python badgetool.py pair --ble                pair this PC with a badge (Windows); unpair undoes it
  python badgetool.py link [fast|default|saver]  show / set the Bluetooth link; --interval --adv --tx ...
  python badgetool.py text "Hi" "Second slot"   one message per slot (USB or BLE)
  python badgetool.py read [--toml FILE]        what the message slots hold (v38)
  python badgetool.py slot [1-8]                show a slot now; no number: which are filled
  python badgetool.py clip VIDEO|GIF|FILE.h     upload to Clips; --list --remove --export
  python badgetool.py sprite SHEET --script F   a clip from sprites
  python badgetool.py clock [SHEET|FILE.h]      Clocks: list, make, change; --show --remove --export
  python badgetool.py overlay "{time}"          text or a clock over demos, clips and clocks; --show --off
  python badgetool.py upload config.toml        full badgemagic config file
  python badgetool.py image pic.png [--invert]  static image into slot 1 (dark = lit)
  python badgetool.py stream white|off|pic.png  live picture (custom firmware)
  python badgetool.py backup [FILE]             everything on the badge in one file (v44, best over USB)
  python badgetool.py restore FILE              put it back; --only clips messages overlay settings pet
  python badgetool.py playlist [NAME ...]       show / set the clips and clocks that take turns (v67); --every --all --start
  python badgetool.py reset | off               reboot / power off (custom firmware)
  python badgetool.py flash pb6|normal|X.bin    flash the custom firmware (ISP mode)

Channel (default USB HID):
  --ble                 scan and pick a badge over Bluetooth
  --ble AA:BB:CC:DD:EE:FF   or a chip UID like 11-22-33-44-55-66-77-88
  --serial [PORT]       USB serial (COM port / ttyACM) instead of HID; without a
                        port the badge is found automatically (-i N picks one)
Over BLE everything works except flash and the PIN settings (security, pin,
forget-bonds: USB only). With firmware before 1.5.0, status and battery over
BLE show only the battery % and the device info.

Badges it knows:
  custom  CH582 with our patched FOSSASIA firmware ("FOSSASIA WAS HERE")
  stock   CH582 with factory firmware ("wch.cn" / "CH583") - text/image only
  ls32    older USB-only badge ("LS32 Custm HID")          - text/image only
Settings commands save to the badge's EEPROM. With several badges on USB, pick
one with -i N (see 'list').
"""
import argparse
import asyncio
import datetime
import io
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tomllib
import time

try:
    import hid  # pip install hidapi; only USB HID needs it
except ImportError:
    hid = None

HERE = os.path.dirname(os.path.abspath(__file__))
# wchisp: tools/wchisp-win-x64/ or tools/ next to this file, else PATH; None = not installed
WCHISP = next((c for c in (os.path.join(HERE, "tools", "wchisp-win-x64", "wchisp.exe"),
                           os.path.join(HERE, "tools", "wchisp.exe"),
                           os.path.join(HERE, "tools", "wchisp")) if os.path.isfile(c)),
              None) or shutil.which("wchisp")
# prebuilt firmware: pb6 = boards with LED line T on PB6 (dead columns and a
# flickering row on the normal build), normal = everything else. The separate
# -fastble builds are gone since 1.7.0 (the link is set with 'link' now); the
# old names still work and pick the same files.
FIRMWARE = {v: os.path.join(HERE, "firmware", f"badgemagic-ch582-2key{s}.bin")
            for v, s in (("normal", ""), ("pb6", "-pb6"),
                         ("normal-fastble", ""), ("pb6-fastble", "-pb6"))}

VID, PID = 0x0416, 0x5020
COLS, ROWS = 44, 11

# ng protocol (custom firmware only)
CMD_POWER, CMD_STREAM_SET, CMD_STREAM_BM, CMD_BLE = 1, 2, 3, 4
CMD_SAVE, CMD_MISC = 6, 8
MISC_SPLASH, MISC_BRIGHTNESS, MISC_TIME, MISC_BATTERY, MISC_STATUS, MISC_CHARGING = 0, 1, 2, 3, 4, 5
MISC_SECURITY, MISC_PIN, MISC_FORGET_BONDS = 6, 7, 8  # firmware 1.4.0, USB only
MISC_SLOT = 9  # firmware 1.5.0: show slot N / which slots are filled
MISC_LINK = 10  # firmware 1.7.0: Bluetooth link settings
MISC_BOOTLOADER = 18  # v46: restart into the bootloader, USB only
MISC_GREY = 19  # v53: better or brighter greys
MISC_PLAYLIST = 20  # v67: clips and clocks that take turns
MISC_PLUG = 22      # v103: the animation when power is plugged in
MISC_PET = 21       # v80: Pet Blob, for backups
MISC_OVERLAY = 12  # demos firmware: text/clock drawn over the demos and clips
# Bluetooth units: intervals 1.25 ms, timeout 10 ms, advertising 0.625 ms
LINK_FIELDS = ("conn_min", "conn_max", "latency", "timeout", "adv_min", "adv_max", "tx_dbm")
LINK_DEFAULT = dict(conn_min=12, conn_max=24, latency=0, timeout=400,
                    adv_min=100, adv_max=200, tx_dbm=6)
TX_LEVELS = (-16, -12, -8, -5, -3, -1, 0, 1, 2, 3, 4, 5, 6)  # the radio's steps in dBm
# connection interval presets (min, max in 1.25 ms units), the same as the web panel's
LINK_PRESETS = {"fast": (6, 6), "default": (12, 24), "saver": (40, 80)}
LINK_REFUSED = {0xFF: "connection interval out of range", 0xFE: "latency out of range",
                0xFD: "timeout out of range", 0xFC: "timeout too short for that interval and latency",
                0xFB: "advertising interval out of range", 0xFA: "bad radio power",
                0xF0: "payload too short"}
CHARGING_UNTIL_KEY = 255  # charging screen setting: wait for a button (firmware 1.5.0)
MODES = ["menu", "Classic", "BT pairing", "clock", "game", "power off"]
SHOWS = [None, "game", "demo", "FancyTxt", "clip", "clock", "playlist"]   # v48: what mode 4 is; SHOWS_* in demos.h


# 8x11 font of the FOSSASIA Badge Magic app (lib/others/data_to_bytearray_converter.dart):
# one character = one 8-column block = 11 row bytes, MSB = leftmost pixel.
APP_FONT = {
    '0': "007CC6CEDEF6E6C6C67C00", '1': "0018387818181818187E00", '2': "007CC6060C183060C6FE00",
    '3': "007CC606063C0606C67C00", '4': "000C1C3C6CCCFE0C0C1E00", '5': "00FEC0C0FC060606C67C00",
    '6': "007CC6C0C0FCC6C6C67C00", '7': "00FEC6060C183030303000", '8': "007CC6C6C67CC6C6C67C00",
    '9': "007CC6C6C67E0606C67C00", '#': "006C6CFE6C6CFE6C6C0000", '&': "00386C6C3876DCCCCC7600",
    '_': "00000000000000000000FF", '-': "0000000000FE0000000000", '?': "007CC6C60C181800181800",
    '@': "00003C429DA5ADB6403C00", '(': "000C183030303030180C00", ')': "0030180C0C0C0C0C183000",
    '=': "0000007E00007E00000000", '+': "00000018187E1818000000", '!': "00183C3C3C181800181800",
    "'": "1818081000000000000000", ':': "0000001818000018180000", '%': "006092966C106CD2920C00",
    '/': "000002060C183060C08000", '"': "6666222200000000000000", '[': "003C303030303030303C00",
    ']': "003C0C0C0C0C0C0C0C3C00", ' ': "0000000000000000000000", '*': "000000663CFF3C66000000",
    ',': "0000000000000030301020", '.': "0000000000000000303000", '$': "107CD6D6701CD6D67C1010",
    '~': "0076DC0000000000000000", '{': "000E181818701818180E00", '}': "00701818180E1818187000",
    '<': "00060C18306030180C0600", '>': "006030180C060C18306000", '^': "386CC60000000000000000",
    '`': "1818100800000000000000", ';': "0000001818000018180810", '\\': "0080C06030180C06020000",
    '|': "0018181818001818181800", 'a': "00000000780C7CCCCC7600", 'b': "00E060607C666666667C00",
    'c': "000000007CC6C0C0C67C00", 'd': "001C0C0C7CCCCCCCCC7600", 'e': "000000007CC6FEC0C67C00",
    'f': "001C363078303030307800", 'g': "00000076CCCCCC7C0CCC78", 'h': "00E060606C76666666E600",
    'i': "0018180038181818183C00", 'j': "0C0C001C0C0C0C0CCCCC78", 'k': "00E06060666C78786CE600",
    'l': "0038181818181818183C00", 'm': "00000000ECFED6D6D6C600", 'n': "00000000DC666666666600",
    'o': "000000007CC6C6C6C67C00", 'p': "000000DC6666667C6060F0", 'q': "0000007CCCCCCC7C0C0C1E",
    'r': "00000000DE76606060F000", 's': "000000007CC6701CC67C00", 't': "00103030FC303030341800",
    'u': "00000000CCCCCCCCCC7600", 'v': "00000000C6C6C66C381000", 'w': "00000000C6D6D6D6FE6C00",
    'x': "00000000C66C38386CC600", 'y': "000000C6C6C6C67E060CF8", 'z': "00000000FE8C183062FE00",
    'A': "00386CC6C6FEC6C6C6C600", 'B': "00FC6666667C666666FC00", 'C': "007CC6C6C0C0C0C6C67C00",
    'D': "00FC66666666666666FC00", 'E': "00FE66626878686266FE00", 'F': "00FE66626878686060F000",
    'G': "007CC6C6C0C0CEC6C67E00", 'H': "00C6C6C6C6FEC6C6C6C600", 'I': "003C181818181818183C00",
    'J': "001E0C0C0C0C0CCCCC7800", 'K': "00E6666C6C786C6C66E600", 'L': "00F060606060606266FE00",
    'M': "0082C6EEFED6C6C6C6C600", 'N': "0086C6E6F6DECEC6C6C600", 'O': "007CC6C6C6C6C6C6C67C00",
    'P': "00FC6666667C606060F000", 'Q': "007CC6C6C6C6C6D6DE7C06", 'R': "00FC6666667C6C6666E600",
    'S': "007CC6C660380CC6C67C00", 'T': "007E7E5A18181818183C00", 'U': "00C6C6C6C6C6C6C6C67C00",
    'V': "00C6C6C6C6C6C66C381000", 'W': "00C6C6C6C6D6FEEEC68200", 'X': "00C6C66C7C387C6CC6C600",
    'Y': "00666666663C1818183C00", 'Z': "00FEC6860C183062C6FE00", 'Á': "0810386CC6C6FEC6C6C600",
    'À': "2010386CC6C6FEC6C6C600", 'Â': "1028386CC6C6FEC6C6C600", 'Ä': "2800386CC6C6FEC6C6C600",
    'Å': "1028107CC6C6FEC6C6C600", 'É': "0810FE626878686266FE00", 'È': "2010FE626878686266FE00",
    'Ê': "1028FE626878686266FE00", 'Ë': "2800FE626878686266FE00", 'Ě': "2810FE626878686266FE00",
    'Í': "04083C1818181818183C00", 'Ì': "10083C1818181818183C00", 'Î': "08143C1818181818183C00",
    'Ï': "14003C1818181818183C00", 'Ó': "08107CC6C6C6C6C6C67C00", 'Ò': "20107CC6C6C6C6C6C67C00",
    'Ô': "10287CC6C6C6C6C6C67C00", 'Ö': "28007CC6C6C6C6C6C67C00", 'Ő': "14287CC6C6C6C6C6C67C00",
    'Ú': "0810C6C6C6C6C6C6C67C00", 'Ù': "2010C6C6C6C6C6C6C67C00", 'Û': "1028C6C6C6C6C6C6C67C00",
    'Ü': "2800C6C6C6C6C6C6C67C00", 'Ű': "1428C6C6C6C6C6C6C67C00", 'Ů': "102810C6C6C6C6C6C67C00",
    'Ý': "04086666663C1818183C00", 'Ÿ': "14006666663C1818183C00", 'á': "00000810780C7CCCCC7600",
    'à': "00002010780C7CCCCC7600", 'â': "00102800780C7CCCCC7600", 'ä': "00002800780C7CCCCC7600",
    'å': "00102810780C7CCCCC7600", 'é': "000008107CC6FEC0C67C00", 'è': "000020107CC6FEC0C67C00",
    'ê': "001028007CC6FEC0C67C00", 'ë': "000028007CC6FEC0C67C00", 'ě': "000028107CC6FEC0C67C00",
    'í': "0000081038181818183C00", 'ì': "0000201038181818183C00", 'î': "0008140038181818183C00",
    'ï': "0000140038181818183C00", 'ó': "000008107CC6C6C6C67C00", 'ò': "000020107CC6C6C6C67C00",
    'ô': "001028007CC6C6C6C67C00", 'ö': "000028007CC6C6C6C67C00", 'ő': "000014287CC6C6C6C67C00",
    'ú': "00000810CCCCCCCCCC7600", 'ù': "00002010CCCCCCCCCC7600", 'û': "00102800CCCCCCCCCC7600",
    'ü': "00002800CCCCCCCCCC7600", 'ű': "00001428CCCCCCCCCC7600", 'ů': "00102810CCCCCCCCCC7600",
    'ý': "000810C6C6C6C67E060CF8", 'ÿ': "002800C6C6C6C67E060CF8", 'Ç': "007CC6C6C0C0C0C67C1030",
    'ç': "000000007CC6C0467C1030", 'Ñ': "342CC6E6F6DECEC6C6C600", 'ñ': "00342C00DC666666666600",
    'Č': "28107CC6C6C0C0C6C67C00", 'č': "000028107CC6C0C0C67C00", 'Ď': "2810FC666666666666FC00",
    'ď': "02061C0C7CCCCCCCCC7600", 'Ň': "2810C6E6F6DECEC6C6C600", 'ň': "00002810DC666666666600",
    'Ř': "2810FC66667C6C6666E600", 'ř': "00002810DE76606060F000", 'Š': "28107CC6E0380CC6C67C00",
    'š': "000028107CC6701CC67C00", 'Ť': "14087E7E5A181818183C00", 'ť': "00143430FC303030341800",
    'Ž': "2810FE860C183062C6FE00",
}

# u8g2_font_lucasfont_alternate_tf (u8g2, olikraus) - the font badgemagic.exe uses.
# Lucasfont Alternate (c) Patrick Lauke 2012. Decoded by U8g2Font below.
LUCASFONT_U8G2 = bytes.fromhex(
    "a40003020404020405090b00ff07ff0700013a026806a62005002205210771a2c4100522073332456209230e75a24d29"
    "4906a53228a52401240c75a25536888338681100250a77227692a5dd9218260d76e28d16b56951a2454b00270631b2c4"
    "00280873225552aa15290973224556aa94002a0d57264e568986214ab20a002b0a55a655180d5218012c0732de4ca200"
    "2d0616eec5012e0621a284002f08772276da6700300a75a2cd92794b1600310975a25526761a04320a75a2cd928559db"
    "20330c75a2c59086c910868302340c75a25d2625a564d0c204350a75a2c5750db56401360c75a2cd9289439269c90237"
    "0a75a2c52066c52600380c75a2cd9269c99269c902390c75a2cd9269c9106ac9023a0641a644143b0862de4c9a28003c"
    "0874625dd4d8003d0835aac5a00e023e08746245d8d4063f0b75a2cd9285591d8a00400f7722cea0a492a25494611f14"
    "00410b75a2cd9269c390d902420d75a2c59064daa064daa000430975a2cd20761d02440a75a2c59064de0605450b75a2"
    "c5311c92301c04460a75a2c5311c92b008470c75a2cd9289c99069c902480a75a245661b86cc16490671a2c4214a0975"
    "a265472d59004b0d75a2452625252d892a59004c0875a245d8e3204d0c772246ba2d152952ad014e0c76e245b8299194"
    "68a3184f0a75a2cd92794b1600500c75a2c59064daa0844500510b75a2cd92b92452a404520d75a2c59064daa0942a59"
    "00530b75a2cd92a9ab962c00540975a2c520853d01550975a245e65bb200560a75a245e62da94500570b772246ea1429"
    "956d0d580b75a245a625b54a4d0b590a75a245664b6a61095a0a75a2c520661d07015b087322c510751a5c07772246de"
    "075d087322c5d469085f061722c621610a55a2cd9a0c5a3204620c65a245180e49a60d0a0063085462cd901507640a65"
    "a26565d0b46408650a55a2cd920d4a3a04660a646295120d495602670c659ecd9269c910260b00680a65a245180e4966"
    "0b690761a24432046a09731e551a9516006b0a646245561a92a6006c0762e284d2036d0c5722c6258aa4488aa4026e09"
    "55a2c590646e016f0955a2cd92d99205700c659ec59064daa0842100710a659ecda069c91016720955a2c59064621173"
    "0955a2cda01e1400740a65a2553448613501750955a245e6960c01760a55a245664b6a1100770c572246144991144995"
    "61780a55a24596d42ab500790b659e45664b863059007a0955a2c5a0b50d027b0a746295924561160a7c0671a2c4217d"
    "0b7462859885519648007e0726ee8d6401a10771a2443404a20d75a255b6549428a96c1100a30c75a2d5126643146683"
    "00a50c75a245a625b56890c208a60671a2c432a912885ed6908549640995509292301b2200ab0c56e655254aa22ccaa2"
    "00ac0735a6c52016ad0615aec520b10b75a255180d52980f02b60f76e2cd70199464c9922cc99200b70611ae4400bb0d"
    "56e6459445599444491401bf0b75a2550e65c52c5900c00da5a24d9a234ba60d43660bc10da5a25d1d59326d18325b00"
    "c20da5a25596e44ba60d43660bc30da5a28d295f326d18325b00c40c95a24d7dc9b461c86c01c50ea5a2559664d99269"
    "c390d902c61079a2ce410bb37018942cccc26c10c80da5a24d9a0f633824613808c90ca5a25d7d18c32109c341ca0ea5"
    "a25596c4c3180e49180e02cb0c95a24d7918c32109c341cc08a2e24494257dcd08a2238d96f405ce09a3224d63d41700"
    "cf0993224512467d01d00f76e2cd1065493628b5244b8604d10ea6e28d640f372592126d1403d20ca5a24d9a234be62d"
    "5900d30ba5a25d1d59326fc902d40ca5a25596e44be62d5900d50ba5a28d295f326fc902d60b85a245962c99b76401d7"
    "0a55a64596d42ab500d90ba5a24d9a67be250b00da0aa5a25d3df32d5900db0ba5a25596c4996fc902dc0a85a2459666"
    "de9205dd0ba5a25d3db325b5b004df0b845e8d12594a961a00e00c85a24d9a236b3268c910e10c85a25d1d5993414b86"
    "00e20c85a25596e46b3268c910e30c85a28d295f93414b8600e40b75a24d7d4d062d1902e50e95a255966439b2268396"
    "0c01e60d59a2ce354b8621c9d26508e80c85a24d9a234b3628e910e90c85a25d1d59b241498700ea0c85a25596e44b36"
    "28e910eb0b75a24d7dc906251d02ec0872e24494250ded0872e28c96b400ee0873224d63d402ef0963224512462d00f1"
    "0a85a28d291e92cc2df20c85a24d9a234b664b1600f30b85a25d1d59325bb200f40c85a25596e44b664b1600f50b85a2"
    "8d295f325bb200f60a75a24d7dc96cc902f70955a6553ee81100f90a85a24d9a676ec910fa0a85a25d3d734b8600fb0b"
    "85a25596c4995b3204fc0a75a24d39734b8600fd0c959e5d3db32543982c00ff0c859e4d39b32543982c0000000004ff"
    "ff00"
)


class U8g2Font:
    """Minimal decoder for u8g2's compressed font format (8-bit glyph table).

    Header (23 bytes): glyph count, bbx mode, bits per 0-run, bits per 1-run,
    bits for width/height/x/y/delta-x, ... Each glyph: [encoding][size] then a
    little-endian bit stream: w, h, x, y (signed), dx (signed), then RLE runs of
    0s and 1s, each run pair followed by a repeat bit.
    """

    def __init__(self, data):
        self.d = data
        (self.b0, self.b1, self.bw, self.bh, self.bx, self.by, self.bd) = data[2:9]
        self.glyphs = {}
        p = 23
        while p < len(data) and data[p + 1]:
            self.glyphs[data[p]] = p + 2
            p += data[p + 1]

    def _bits(self, pos):
        d = self.d
        bitpos = 0

        def get(n):
            nonlocal pos, bitpos
            v = 0
            for i in range(n):
                v |= ((d[pos] >> bitpos) & 1) << i
                bitpos += 1
                if bitpos == 8:
                    bitpos, pos = 0, pos + 1
            return v
        return get

    def glyph(self, ch):
        """-> (w, h, x_off, y_off, advance, pixels row-major) or None."""
        code = ord(ch)
        if code not in self.glyphs:
            return None
        get = self._bits(self.glyphs[code])
        sgn = lambda n: get(n) - (1 << (n - 1))
        w, h = get(self.bw), get(self.bh)
        x, y, dx = sgn(self.bx), sgn(self.by), sgn(self.bd)
        px = []
        while len(px) < w * h:
            a, b = get(self.b0), get(self.b1)
            while True:
                px += [0] * a + [1] * b
                if get(1) == 0:
                    break
        return w, h, x, y, dx, px[:w * h]

    def render(self, text, baseline=8, rows=11):
        """Like the badgemagic CLI: start at x=0, baseline row 8, advance per glyph."""
        pen = 0
        canvas = {}
        for ch in text:
            g = self.glyph(ch) or self.glyph("?")
            w, h, xo, yo, dx, px = g
            top = baseline + 1 - (h + yo)  # glyph bottom (y offset 0) lands ON the baseline row
            for r in range(h):
                for c in range(w):
                    if px[r * w + c]:
                        canvas[(pen + xo + c, top + r)] = True
            pen += dx
        width = max(pen, max((x + 1 for x, _ in canvas), default=0))
        return [[canvas.get((x, y), False) for x in range(width)] for y in range(rows)]


THIN_FONT = U8g2Font(LUCASFONT_U8G2)

# ---------------------------------------------------------------- discovery

def find_badges():
    out = []
    if hid is None:
        return out
    for d in hid.enumerate(VID, PID):
        if d.get("interface_number", 0) not in (0, -1):
            continue
        man, prod = d["manufacturer_string"] or "", d["product_string"] or ""
        if man == "FOSSASIA WAS HERE":
            kind = "custom"
        elif prod == "LS32 Custm HID":
            kind = "ls32"
        elif man == "wch.cn" or "CH583" in prod:
            kind = "stock"
        else:
            kind = "unknown"
        out.append({"kind": kind, "path": d["path"], "man": man, "prod": prod})
    return out


class Badge:
    def __init__(self, info):
        self.kind = info["kind"]
        self.info = info
        self.d = hid.device()
        self.d.open_path(info["path"])

    def close(self):
        try:
            self.d.close()
        except Exception:
            pass

    # raw 64-byte HID OUT reports, report ID 0 in front
    def write_reports(self, data):
        for i in range(0, len(data), 64):
            chunk = data[i:i + 64]
            self.d.write(b"\x00" + chunk + bytes(64 - len(chunk)))

    # --- ng (custom firmware) ---
    def need_custom(self):
        if self.kind != "custom":
            sys.exit(f"this needs the custom firmware; this badge is '{self.kind}'")

    def ng(self, payload):
        self.need_custom()
        self.write_reports(b"NG" + struct.pack("<H", len(payload)) + payload)

    def ng_query(self, payload, magic):
        self.d.set_nonblocking(0)
        self.ng(payload)
        r = bytes(self.d.read(64, 1000))
        if r[:3] != magic:
            raise RuntimeError("no reply from the badge; this needs the patched firmware "
                               "from this repo (try 'badgetool.py flash')")
        return r

    def status(self):
        return parse_status(self.ng_query(bytes([CMD_MISC, MISC_STATUS]), b"STA"))

    def battery_info(self):
        """(raw, mV, charging, chip temperature in C or None). The temperature
        is the CH582's internal sensor (die temperature, a few degrees rough);
        firmware before it leaves byte 10 at 0."""
        r = self.ng_query(bytes([CMD_MISC, MISC_BATTERY]), b"BAT")
        raw, mv = struct.unpack_from("<HH", r, 3)
        temp = struct.unpack_from("<h", r, 8)[0] / 10 if r[10] == 1 else None
        self.clock_start = r[11:18] if r[11] else None  # v71, rtc_boot_report() in rtc.c
        return raw, mv, bool(r[7]), temp

    def battery(self):
        return self.battery_info()[:3]

    def show_slot(self, slot=None):
        """slot 0-7: show it now; None: only ask. Returns (result, filled):
        result 0 = ok, 'empty' or 'busy'; filled = list of filled slot numbers
        (0-based). RuntimeError on firmware before 1.5.0."""
        r = self.ng_query(bytes([CMD_MISC, MISC_SLOT])
                          + (b"" if slot is None else bytes([slot])), b"SLT")
        res = {0: 0, 0xFF: "empty", 0xFC: "busy"}.get(r[3], r[3])
        return res, [i for i in range(8) if r[4] >> i & 1]

    def link(self, values=None):
        """Bluetooth link settings (dict of LINK_FIELDS, Bluetooth units).
        values: set all of them first (taken at once, kept after save()).
        Returns (result, settings, granted): result 0 = ok, else the reason it
        was refused; granted = (interval, latency, timeout) the connected
        client agreed to, None if nothing is connected. RuntimeError on
        firmware before 1.7.0."""
        payload = bytes([CMD_MISC, MISC_LINK])
        if values is not None:
            payload += struct.pack("<6Hb", *(values[k] for k in LINK_FIELDS))
        return parse_link(self.ng_query(payload, b"LNK"))

    def pin_info(self):
        """(pin, security on, paired devices), None on firmware before 1.4.0."""
        try:
            r = self.ng_query(bytes([CMD_MISC, MISC_PIN]), b"PIN")
        except RuntimeError:
            return None
        return struct.unpack_from("<I", r, 3)[0], bool(r[7]), r[8]

    def set_time(self, t=None):
        """Set the badge's clock. Milliseconds go along too (demos firmware
        v30+ uses them, older firmware ignores the extra bytes)."""
        t = t or datetime.datetime.now()
        self.ng(bytes([CMD_MISC, MISC_TIME]) + struct.pack("<H", t.year)
                + bytes([t.month, t.day, t.hour, t.minute, t.second])
                + struct.pack("<H", t.microsecond // 1000))

    def save(self):
        self.ng(bytes([CMD_SAVE]))
        time.sleep(1.0)

    def reset(self):
        self.ng(bytes([CMD_POWER, 2]))

    # --- legacy "wang" upload (works on every badge kind) ---
    def upload_slots(self, slots):
        self.upload_raw(legacy_packet(slots))

    def upload_raw(self, pkt):
        self.write_reports(pkt + bytes(-len(pkt) % 64))

    def upload_bitmap(self, img, mode="center", speed=4):
        self.upload_slots([make_slot(to_column_groups(img)[0], mode, speed)])


def parse_link(r):
    """The 64-byte 'LNK' reply (layout above cfg_ble_link() in ngctrl.c)."""
    res = 0 if r[3] == 0 else LINK_REFUSED.get(r[3], f"refused ({r[3]})")
    vals = dict(zip(LINK_FIELDS, struct.unpack_from("<6Hb", r, 4)))
    granted = struct.unpack_from("<3H", r, 18) if r[17] else None
    return res, vals, granted


def link_check(v):
    """The firmware's ble_link_check() with readable messages; None = fine."""
    if not 6 <= v["conn_min"] <= v["conn_max"] <= 3200:
        return "connection interval: 7.5 ms to 4 s, min not above max"
    if not 0 <= v["latency"] <= 499:
        return "latency: 0 to 499"
    if not 10 <= v["timeout"] <= 3200:
        return "timeout: 0.1 to 32 s"
    if v["timeout"] * 4 <= (1 + v["latency"]) * v["conn_max"]:
        need = (1 + v["latency"]) * v["conn_max"] * 2.5 / 1000
        return f"timeout must be longer than (1 + latency) x max interval x 2 = {need:g} s"
    if not 32 <= v["adv_min"] <= v["adv_max"] <= 16384:
        return "advertising interval: 20 ms to 10.24 s, min not above max"
    if v["tx_dbm"] not in TX_LEVELS:
        return "radio power: one of " + ", ".join(map(str, TX_LEVELS)) + " dBm"
    return None


def link_text(v, granted=None):
    def ms(u, step):
        return f"{u * step:.3f}".rstrip("0").rstrip(".")
    lines = [f"connection     {ms(v['conn_min'], 1.25)}-{ms(v['conn_max'], 1.25)} ms requested, "
             f"latency {v['latency']}, timeout {v['timeout'] / 100:g} s",
             f"advertising    {ms(v['adv_min'], 0.625)}-{ms(v['adv_max'], 0.625)} ms",
             f"radio power    {v['tx_dbm']:+d} dBm"]
    if granted:
        lines.append(f"connected now  {ms(granted[0], 1.25)} ms, latency {granted[1]}, "
                     f"timeout {granted[2] / 100:g} s  (what the client granted)")
    return "\n".join(lines)


def fw_no(firmware):
    """'4bit-fw v53' -> 53; 0 = some other firmware"""
    v = re.match(r"4bit-fw v(\d+)", firmware)
    return int(v[1]) if v else 0


def parse_status(r):
    """The 64-byte 'STA' reply (layout documented above cfg_status() in ngctrl.c)."""
    y = struct.unpack_from("<H", r, 30)[0]
    layout = r[3]
    return {
        "firmware": r[44:62 if layout >= 3 else 63 if layout >= 2 else 64].split(b"\0")[0].decode(errors="replace"),
        # layout 2 (firmware 1.3.0) added it; None = firmware too old to have the setting
        "charging_screen_s": r[63] if layout >= 2 else None,
        # layout 3 (v45): which board the firmware is built for
        "board": {1: "USB-C", 2: "micro-USB"}.get(r[62], "other") if layout >= 3 else None,
        "ble_always_on": bool(r[4]),
        "brightness": r[5],
        "splash_ms": struct.unpack_from("<H", r, 6)[0],
        "reset_after_upload": bool(r[8]),
        "ble_security": bool(r[9]),
        "ble_name": r[10:30].split(b"\0")[0].decode(errors="replace"),
        "time": f"{y:04d}-{r[32]:02d}-{r[33]:02d} {r[34]:02d}:{r[35]:02d}:{r[36]:02d}",
        "batt_raw": struct.unpack_from("<H", r, 37)[0],
        "batt_mv": struct.unpack_from("<H", r, 39)[0],
        "charging": bool(r[41]),
        "mode": (r[42] == 4 and SHOWS[r[43] >> 2 & 7 if (r[43] >> 2 & 7) < len(SHOWS) else 0]) or MODES[r[42]] if r[42] < len(MODES) else str(r[42]),
        "streaming": bool(r[43] & 1),
        "charging_screen": bool(r[43] & 2),
        "grayscale": ("better", "brighter")[r[43] >> 5 & 1],  # v53
        "plug_in": not r[43] >> 6 & 1 if fw_no(r[44:62].decode(errors="replace")) >= 100 else None,
    }


SLOT_MODES = ["left", "right", "up", "down", "center", "fast", "drop", "curtain", "laser"]
TEXT_SUBST = {"ß": "ss", "„": '"', "“": '"', "”": '"', "’": "'", "–": "-"}


# "blocky": 8x11 block font by johsoderi, inverted
# (https://github.com/johsoderi/led-name-badge-ls32, fonts/blocky.py).
# Each letter dark on a lit block of its own (until 2026-12-28 every pixel was
# the other way round, as in the original); one 8x11 block per char.
BLOCKY_FONT = {
    'A': "000000FE8292829292FE00", 'B': "000000FE8292869282FE00", 'C': "000000FE829E909E82FE00",
    'D': "000000FC8292929282FC00", 'E': "000000FE829E829E82FE00", 'F': "000000FE829E829E90F000",
    'G': "000000FE829E929282FE00", 'H': "000000FE9292829292FE00", 'I': "000000FE82EE28EE82FE00",
    'J': "000000FE82F2929282FE00", 'K': "000000FE9292869292FE00", 'L': "000000F09090909E82FE00",
    'M': "000000FE929282AAAAFE00", 'N': "000000FE8A8AAAA2A2FE00", 'O': "000000FE8292929282FE00",
    'P': "000000FE8292829E90F000", 'Q': "000000FE8292929682FE00", 'R': "000000FE8292869292FE00",
    'S': "000000FE828E82E282FE00", 'T': "000000FE82C64444447C00", 'U': "000000FE9292929282FE00",
    'V': "000000FE9292929286FE00", 'W': "000000FEAAAA829292FE00", 'X': "000000FE9292C69292FE00",
    'Y': "000000FE9292C644447C00", 'Z': "000000FE82F2829E82FE00", 'Å': "007C44548292829292FE00",
    'Ä': "007C547C8292829292FE00", 'Æ': "000000FE82AE86AEA2FE00", 'Ö': "007C547C8292929282FE00",
    'Ø': "000000FE82B2AA9A82FE00", 'a': "000000FE82F2829282FE00", 'b': "000000F09E82929282FE00",
    'c': "000000FE8292929E82FE00", 'd': "0000001EF282929282FE00", 'e': "000000FE8292829E82FE00",
    'f': "000000FE829E829E90F000", 'g': "000000FE829282F282FE00", 'h': "000000F09E82929292FE00",
    'i': "000000FE82EE28EE82FE00", 'j': "000000FE82F2929282FE00", 'k': "000000F09E92869292FE00",
    'l': "000000F09090909E82FE00", 'm': "000000FE929282AAAAFE00", 'n': "000000FE8292929292FE00",
    'o': "000000FE8292929282FE00", 'p': "000000FE829292829EF000", 'q': "000000FE82929282F21E00",
    'r': "000000FE8292929E90F000", 's': "000000FE828E82E282FE00", 't': "000000F09E829E9282FE00",
    'u': "000000FE9292929282FE00", 'v': "000000FE92929292C67C00", 'w': "000000FEAAAA829292FE00",
    'x': "000000FE9292C69292FE00", 'y': "000000FE929282F282FE00", 'z': "000000FE82F2829E82FE00",
    'å': "007C44D682F2829282FE00", 'ä': "007C54FE82F2829282FE00", 'æ': "000000FE82EA82AE82FE00",
    'ö': "007C54FE8292929282FE00", 'ø': "000000FE82B2AA9A82FE00", '0': "000000FE8292929282FE00",
    '1': "000000F888CE4ACA82FE00", '2': "000000FE82F2829E82FE00", '3': "000000FE82F282F282FE00",
    '4': "000000FE929282F2121E00", '5': "000000FE829E82F282FE00", '6': "000000FE829E829282FE00",
    '7': "000000FE829292F2121E00", '8': "000000FE8292C69282FE00", '9': "000000FE829282F282FE00",
    ' ': "0000000000000000000000", '@': "000000FE82BAAABE80FE00", '~': "0000007ECAA6FC00000000",
    '!': "000000FE8282447C447C00", '?': "000000FE82E2467C447C00", '+': "0000003828EE82EE283800",
    '-': "0000000000FE82FE000000", '=': "000000FE82FE00FE82FE00", '/': "0000000E1A366CD8B0E000",
    '\\': "000000E0B0D86C361A0E00", '"': "000000EEAAAAEE00000000", "'": "0000003C24243C00000000",
    '`': "00000070586C341C000000", '´': "0000001C346C5870000000", '&': "000000FC849EC29684FC00",
    '_': "00000000000000FE82FE00", '[': "000000FE828E888E82FE00", ']': "000000FE82E222E282FE00",
    '(': "0000007EC28E888EC27E00", ')': "000000FC86E222E286FC00", '{': "0000007EC28E888EC27E00",
    '}': "000000FC86E222E286FC00", '.': "0000000000003C24243C00", ',': "0000000000003C24644C78",
    '$': "000038EE828E82E282EE38", '%': "000000EEBAF66CDEBAEE00", ';': "0000003C243C003C644C78",
    ':': "0000003C243C003C243C00", '^': "000000386CD6BAEE000000", '>': "000000F09CE632E69CF000",
    '<': "0000001E72CE98CE721E00", '®': "000000FE82BAB2AA82FE00", '©': "000000FE82BAA2BA82FE00",
    '*': "000000FEAAC682C6AAFE00",
}

# "slim": condensed 4-px font for the 11x44 badge, by Claude for johsoderi.
# Caps and digits 8 rows tall (rows 1-8, baseline row 8, like 'thin'),
# lowercase x-height 5 with descenders into rows 9-10. Most glyphs 4 px
# wide, a few narrower or wider (M, W, m, w). One blank column between
# letters, a space is 2 px (so words are 4 blank columns apart).
_CAPS = {  # rows 1-8
 'A': ".##. #..# #..# #..# #### #..# #..# #..#",
 'B': "###. #..# #..# ###. #..# #..# #..# ###.",
 'C': ".##. #..# #... #... #... #... #..# .##.",
 'D': "###. #..# #..# #..# #..# #..# #..# ###.",
 'E': "#### #... #... ###. #... #... #... ####",
 'F': "#### #... #... ###. #... #... #... #...",
 'G': ".##. #..# #... #... #.## #..# #..# .###",
 'H': "#..# #..# #..# #### #..# #..# #..# #..#",
 'I': "### .#. .#. .#. .#. .#. .#. ###",
 'J': "..## ...# ...# ...# ...# #..# #..# .##.",
 'K': "#..# #..# #.#. ##.. #.#. #..# #..# #..#",
 'L': "#... #... #... #... #... #... #... ####",
 'M': "#...# ##.## #.#.# #...# #...# #...# #...# #...#",
 'N': "#..# #..# ##.# ##.# #.## #.## #..# #..#",
 'O': ".##. #..# #..# #..# #..# #..# #..# .##.",
 'P': "###. #..# #..# #..# ###. #... #... #...",
 'Q': ".##. #..# #..# #..# #..# #.#. #..# .#.#",
 'R': "###. #..# #..# #..# ###. #.#. #..# #..#",
 'S': ".##. #..# #... .##. ...# ...# #..# .##.",
 'T': "### .#. .#. .#. .#. .#. .#. .#.",
 'U': "#..# #..# #..# #..# #..# #..# #..# .##.",
 'V': "#..# #..# #..# #..# #..# #..# .##. .##.",
 'W': "#...# #...# #...# #...# #...# #.#.# ##.## #...#",
 'X': "#..# #..# #..# .##. .##. #..# #..# #..#",
 'Y': "#.# #.# #.# .#. .#. .#. .#. .#.",
 'Z': "#### ...# ...# ..#. .#.. #... #... ####",
 '0': ".##. #..# #..# #.## ##.# #..# #..# .##.",
 '1': ".#. ##. .#. .#. .#. .#. .#. ###",
 '2': ".##. #..# ...# ..#. .#.. #... #... ####",
 '3': ".##. #..# ...# .##. ...# ...# #..# .##.",
 '4': "#..# #..# #..# #### ...# ...# ...# ...#",
 '5': "#### #... #... ###. ...# ...# #..# .##.",
 '6': ".##. #..# #... ###. #..# #..# #..# .##.",
 '7': "#### ...# ...# ..#. ..#. .#.. .#.. .#..",
 '8': ".##. #..# #..# .##. #..# #..# #..# .##.",
 '9': ".##. #..# #..# #..# .### ...# #..# .##.",
 '?': ".##. #..# ...# ..#. .#.. .#.. .... .#..",
 '!': "# # # # # # . #",
 '&': ".#.. #.#. #.#. .#.. ##.# #.#. #.#. .#.#",
 '%': "#..# #..# ...# ..#. .#.. #... #..# #..#",
 '/': "..# ..# .#. .#. .#. .#. #.. #..",
 '(': ".# #. #. #. #. #. #. .#",
 ')': "#. .# .# .# .# .# .# #.",
 '@': ".###. #...# #.### #.#.# #.### #.... #...# .###.",
 '#': ".#.#. .#.#. ##### .#.#. .#.#. ##### .#.#. .#.#.",
 '$': ".##. #### #... .##. ...# ...# #### .##.",
}
_TALL = {  # rows 0-8 (accents above the caps)
 'Å': ".##. #..# .##. #..# #..# #### #..# #..# #..#",
 'Ä': "#..# .... .##. #..# #..# #### #..# #..# #..#",
 'Ö': "#..# .... .##. #..# #..# #..# #..# #..# .##.",
 'Ü': "#..# .... #..# #..# #..# #..# #..# #..# .##.",
 'É': "..#. .... #### #... #... ###. #... #... ####",
 'Ø': ".... ...# .### #.## #.## ##.# ##.# ###. #...",
 'Æ': ".... .... .### #.#. #.#. #### #.#. #.#. #.##",
}
_LOW = {  # rows 1-10: ascenders from row 1, x-height rows 4-8, descenders 9-10
 'a': ". . . .##. ...# .### #..# .### . .",
 'b': "#... #... #... ###. #..# #..# #..# ###. . .",
 'c': ". . . .##. #... #... #... .##. . .",
 'd': "...# ...# ...# .### #..# #..# #..# .### . .",
 'e': ". . . .##. #..# #### #... .##. . .",
 'f': ".## #.. #.. ### #.. #.. #.. #.. . .",
 'g': ". . . .### #..# #..# #..# .### ...# .##.",
 'h': "#... #... #... ###. #..# #..# #..# #..# . .",
 'i': ". # . # # # # # . .",
 'j': ". .# .. .# .# .# .# .# .# #.",
 'k': "#... #... #... #..# #.#. ##.. #.#. #..# . .",
 'l': "#. #. #. #. #. #. #. .# . .",
 'm': ". . . ####. #.#.# #.#.# #.#.# #.#.# . .",
 'n': ". . . ###. #..# #..# #..# #..# . .",
 'o': ". . . .##. #..# #..# #..# .##. . .",
 'p': ". . . ###. #..# #..# #..# ###. #... #...",
 'q': ". . . .### #..# #..# #..# .### ...# ...#",
 'r': ". . . #.# ##. #.. #.. #.. . .",
 's': ". . . .### #... .##. ...# ###. . .",
 't': ". .#. .#. ### .#. .#. .#. ..# . .",
 'u': ". . . #..# #..# #..# #..# .### . .",
 'v': ". . . #..# #..# #..# .##. .##. . .",
 'w': ". . . #...# #...# #.#.# #.#.# .#.#. . .",
 'x': ". . . #..# #..# .##. #..# #..# . .",
 'y': ". . . #..# #..# #..# #..# .### ...# .##.",
 'z': ". . . #### ..#. .#.. #... #### . .",
 'å': ".##. .##. . .##. ...# .### #..# .### . .",
 'ä': ". #..# . .##. ...# .### #..# .### . .",
 'ö': ". #..# . .##. #..# #..# #..# .##. . .",
 'ü': ". #..# . #..# #..# #..# #..# .### . .",
 'é': ". ..#. . .##. #..# #### #... .##. . .",
 'ø': ". . . .### #.## ##.# #..# ###. . .",
 'æ': ". . . .### ..#.# .#### #.#.. .##.# . .",
 '.': ". . . . . . . # . .",
 ',': ". . . . . . . .# #. .",
 ':': ". . . # . . # . . .",
 ';': ". . . .# . . .# #. .",
 '-': ". . . . ### . . . . .",
 '+': ". . . .#. ### .#. . . .",
 '=': ". . . ### . ### . . . .",
 '*': ". . #.# .#. #.# . . . . .",
 "'": "# # . . . . . . . .",
 '"': "#.# #.# . . . . . . . .",
 '_': ". . . . . . . . . ####",
 '<': ". ..# .#. #.. .#. ..# . . . .",
 '>': ". #.. .#. ..# .#. #.. . . . .",
 '♥': ". . .#.#. ##### ##### .###. ..#.. . . .",
 '~': ". . . .#.# #.#. . . . .",
}
SLIM_SPACE = 2


def _rows(spec, first, total=11):
    rows = spec.split()
    w = max(len(r) for r in rows)
    rows = [r.ljust(w, ".") if r != "." else "." * w for r in rows]
    out = ["." * w] * first + rows
    return out + ["." * w] * (total - len(out))


SLIM_FONT = {}
for _ch, _spec in _CAPS.items():
    SLIM_FONT[_ch] = _rows(_spec, 1)
for _ch, _spec in _TALL.items():
    SLIM_FONT[_ch] = _rows(_spec, 0)
for _ch, _spec in _LOW.items():
    SLIM_FONT[_ch] = _rows(_spec, 1)


def slim_render(text):
    """Text -> 11 rows of bools, 1 blank column between letters."""
    cols = []
    for ch in text:
        if ch == " ":
            cols += [[False] * 11] * SLIM_SPACE
            continue
        g = SLIM_FONT.get(ch) or SLIM_FONT.get(ch.upper()) or SLIM_FONT["?"]
        for x in range(len(g[0])):
            cols.append([g[y][x] == "#" for y in range(11)])
        cols.append([False] * 11)
    if cols and not any(cols[-1]):
        cols.pop()
    if not cols:
        cols = [[False] * 11]
    return [[c[y] for c in cols] for y in range(11)]


# "4x6": the public-domain X11 misc-fixed 4x6 font (Janne V. Kujala; from
# Markus Kuhn's ucs-fonts). Glyph cells are 4x6 (ascent 5, descent 1), one
# hex digit per row, MSB left. Rendered proportionally: each glyph's blank
# columns trimmed, one blank column between letters, a space 2 px.
FONT_4X6 = {
    32:'000000', 33:'444040', 34:'aa0000', 35:'afafa0', 36:'4ec2e4', 37:'824820',
    38:'4a4a50', 39:'440000', 40:'244442', 41:'844448', 42:'a4e4a0', 43:'44e440',
    44:'000048', 45:'00e000', 46:'000040', 47:'224880', 48:'4aea40', 49:'4c44e0',
    50:'4a24e0', 51:'e242c0', 52:'aae220', 53:'e8c2c0', 54:'68ca40', 55:'e24880',
    56:'6a4ac0', 57:'4a62c0', 58:'040040', 59:'040048', 60:'248420', 61:'0e0e00',
    62:'842480', 63:'c24040', 64:'6aa860', 65:'4aeaa0', 66:'cacac0', 67:'4a8a40',
    68:'caaac0', 69:'e8c8e0', 70:'e8c880', 71:'68aa60', 72:'aaeaa0', 73:'e444e0',
    74:'222a40', 75:'aacaa0', 76:'8888e0', 77:'aeeaa0', 78:'2aea80', 79:'4aaa40',
    80:'cac880', 81:'4aaa42', 82:'cacaa0', 83:'6842c0', 84:'e44440', 85:'aaaae0',
    86:'aaae40', 87:'aaeea0', 88:'aa4aa0', 89:'aa4440', 90:'e248e0', 91:'644460',
    92:'884220', 93:'c444c0', 94:'4a0000', 95:'00000e', 96:'420000', 97:'06aa60',
    98:'8caac0', 99:'068860', 100:'26aa60', 101:'04ac60', 102:'24e440',
    103:'06a62c', 104:'8caaa0', 105:'40c4e0', 106:'20222c', 107:'8acaa0',
    108:'c444e0', 109:'0aeaa0', 110:'0caaa0', 111:'04aa40', 112:'0cac88',
    113:'06aa62', 114:'0ac880', 115:'06c2c0', 116:'4e4420', 117:'0aaa60',
    118:'0aaa40', 119:'0aaea0', 120:'0a44a0', 121:'0aa62c', 122:'0e24e0',
    123:'24c442', 124:'444440', 125:'846448', 126:'5a0000', 160:'000000',
    161:'404440', 162:'4e8e40', 163:'2464a0', 164:'096690', 165:'a4e440',
    166:'440440', 167:'6ca62c', 168:'a00000', 169:'69dd96', 170:'6a60e0',
    171:'05a500', 172:'00e200', 173:'00e000', 174:'6fd600', 175:'e00000',
    176:'4a4000', 177:'4e40e0', 178:'c48c00', 179:'c48480', 180:'240000',
    181:'0aaac8', 182:'7dd550', 183:'004000', 184:'000240', 185:'4c4400',
    186:'4a40e0', 187:'0a5a00', 188:'888571', 189:'88b123', 190:'c485b1',
    191:'404860', 192:'84aea0', 193:'24aea0', 194:'c4aea0', 195:'6caea0',
    196:'a4aea0', 197:'44aea0', 198:'7afab0', 199:'4a8a48', 200:'8ec8e0',
    201:'2ec8e0', 202:'6ec8e0', 203:'aec8e0', 204:'8e44e0', 205:'2e44e0',
    206:'4e44e0', 207:'a444e0', 208:'e5d5e0', 209:'5aeea0', 210:'84aa40',
    211:'24aa40', 212:'44aa40', 213:'7eaa40', 214:'a4aa40', 215:'0a4a00',
    216:'6aeac0', 217:'84aae0', 218:'24aae0', 219:'40aae0', 220:'a0aae0',
    221:'20a440', 222:'8cac80', 223:'4acae8', 224:'846a60', 225:'246a60',
    226:'606a60', 227:'5a6a60', 228:'a06a60', 229:'406a60', 230:'07ba70',
    231:'04a864', 232:'84ac60', 233:'24ac60', 234:'c4ac60', 235:'a4ac60',
    236:'8444e0', 237:'2c44e0', 238:'4a44e0', 239:'a0c4e0', 240:'a46a40',
    241:'5acaa0', 242:'844a40', 243:'244a40', 244:'404a40', 245:'e04a40',
    246:'a04a40', 247:'40e040', 248:'06aac0', 249:'84aa60', 250:'24aa60',
    251:'40aa60', 252:'a0aa60', 253:'24ae2c', 254:'88cac8', 255:'a0ae2c',
    9829:'0aee40', 8364:'24e420', 8216:'246000', 8217:'624000', 8220:'5aa000',
    8221:'55a000', 8211:'00e000', 8212:'00f000', 8230:'0000b0', 8226:'04e400',
    8594:'02f200', 8592:'04f400', 8593:'04e440', 8595:'044e40', 9834:'464c80',
}
FONT_4X6_TOP = 3   # badge row of the cell's top row: caps on rows 3-7


def render_4x6(text, space=2):
    """Text -> 11 rows of bools; space = px per space character."""
    for k, v in TEXT_SUBST.items():
        if ord(k) not in FONT_4X6:
            text = text.replace(k, v)
    cols = []
    for ch in text:
        if ch == " ":
            cols += [[False] * ROWS] * space
            continue
        cell = FONT_4X6.get(ord(ch)) or FONT_4X6[ord("?")]
        bits = [int(d, 16) for d in cell]
        used = [x for x in range(4) if any(b & (8 >> x) for b in bits)]
        for x in range(used[0], used[-1] + 1) if used else range(1):
            col = [False] * ROWS
            for y, b in enumerate(bits):
                col[FONT_4X6_TOP + y] = bool(b & (8 >> x))
            cols.append(col)
        cols.append([False] * ROWS)
    if cols and not any(cols[-1]):
        cols.pop()
    if not cols:
        cols = [[False] * ROWS]
    return [[c[y] for c in cols] for y in range(ROWS)]


# "dandy": Dandy from Aleksi Eeben's Vortex Font Book (4x8 character sets
# for the C64 Vortex Reader, shared for use in other projects), sampled from
# a screenshot. Cells 4x8, one hex digit per row, MSB left; caps on cell
# rows 0-6, descenders on row 7. Rendered proportionally like 4x6.
# Accented letters (åäö, é ...) are the plain letter plus a mark above.
FONT_DANDY = {
    'A': '266aeaa0', 'B': 'cacaaec0', 'C': 'ca88ae40', 'D': '8caaec80',
    'E': 'e8e88ee0', 'F': 'ece88880', 'G': '4a8aae60', 'H': 'aaeeaaa0',
    'I': 'e44446e0', 'J': '2222aec0', 'K': 'aeccaaa0', 'L': '88888ee0',
    'M': '2eeeaaa0', 'N': 'ceaaaaa0', 'O': '6aaaaec0', 'P': '6aec8880',
    'Q': '6aaaec60', 'R': '6aecaaa0', 'S': '6ac2ae40', 'T': 'e6444440',
    'U': 'aaaaae40', 'V': 'aaaa6620', 'W': 'aaaeeea0', 'X': 'aa6ceaa0',
    'Y': 'aae64440', 'Z': 'e24c8ee0', '0': '4eaaaa40', '1': '4cc444e0',
    '2': '4ea248e0', '3': 'ce2422c0', '4': '26ae2220', '5': 'ee8c2a40',
    '6': '6e8caa40', '7': 'ee224440', '8': '4ea4aac0', '9': '4eaa6240',
    'a': '00426ae0', 'b': '88eaaec0', 'c': '00ea8860', 'd': '226aae60',
    'e': '00cae860', 'f': '6a8c8880', 'g': '004aae2c', 'h': '88caaaa0',
    'i': '40c44420', 'j': '206222a4', 'k': '88caeca0', 'l': 'c4444420',
    'm': '00aeeaa0', 'n': '00ceaaa0', 'o': '006aaec0', 'p': '00caec88',
    'q': '006ea622', 'r': '00cea880', 's': '006ce2c0', 't': '046e4460',
    'u': '00aaaec0', 'v': '00aa6620', 'w': '00aaeea0', 'x': '00a64ea0',
    'y': '00aae62c', 'z': '00e648e0', '!': '67640080', '"': '45920000',
    '#': '0a4aa4a0', '$': '468e6c40', '%': 'c8248260', '&': '4a4bae50',
    '(': '6c888420', ')': '842226c0', '*': '0a4c64a0', '+': '044e4400',
    ',': '00006624', '-': '000e0000', '.': '00000660', '/': '2224c880',
    ':': '06606600', ';': '06606624', '<': '026c6200', '=': '00e0e000',
    '>': '08c6c800', '?': '6b324040', '[': '66444460', '\\': '888c4420',
    ']': 'c4444cc0', '{': '24c84420', '|': '04444440', '}': '84426480',
    "'": '26400000', '^': '26e20000', '_': '000000ff', '`': '42200000',
    '~': '15a80000', '@': '4aa4e4a0',
}
FONT_DANDY_TOP = 2   # badge row of the cell's top row: caps on rows 2-8


# marks above accented letters: (cell row, 4-bit pattern); rows -2 and -1
# are the badge rows above the cell (free for capitals), lowercase marks go
# in the ascender rows 0-1
_DANDY_MARKS = {
    "\u0308": {True: [(-2, 0b1010)], False: [(0, 0b1010)]},             # diaeresis
    "\u030a": {True: [(-2, 0b0100), (-1, 0b1010)],
                False: [(-1, 0b0100), (0, 0b1010), (1, 0b0100)]},        # ring
    "\u0301": {True: [(-2, 0b0010)], False: [(0, 0b0010), (1, 0b0100)]}, # acute
    "\u0300": {True: [(-2, 0b1000)], False: [(0, 0b1000), (1, 0b0100)]}, # grave
    "\u0302": {True: [(-2, 0b0100)], False: [(0, 0b0100), (1, 0b1010)]}, # circumflex
    "\u0303": {True: [(-2, 0b0110)], False: [(0, 0b0110)]},             # tilde
}


def _dandy_cell(ch):
    """{cell row: 4-bit int} for a character, accents built from the base."""
    if ch in FONT_DANDY:
        return {y: int(d, 16) for y, d in enumerate(FONT_DANDY[ch])}
    import unicodedata
    base = unicodedata.normalize("NFD", ch)
    if len(base) == 2 and base[0] in FONT_DANDY and base[1] in _DANDY_MARKS:
        rows = {y: int(d, 16) for y, d in enumerate(FONT_DANDY[base[0]])}
        if base[0] == "i":          # dotless i under the mark
            rows[0] = rows[1] = 0
        for y, bits in _DANDY_MARKS[base[1]][base[0].isupper()]:
            rows[y] = rows.get(y, 0) | bits
        return rows
    sub = {"ß": "ss"}.get(ch)
    return _dandy_cell("?") if sub is None else None


def render_dandy(text, space=2):
    """Text -> 11 rows of bools."""
    cols = []
    for k, v in TEXT_SUBST.items():
        text = text.replace(k, v)
    for ch in text:
        if ch == " ":
            cols += [[False] * ROWS] * space
            continue
        bits = _dandy_cell(ch)
        used = [x for x in range(4) if any(b & (8 >> x) for b in bits.values())]
        for x in range(used[0], used[-1] + 1) if used else range(1):
            col = [False] * ROWS
            for y, b in bits.items():
                if 0 <= FONT_DANDY_TOP + y < ROWS:
                    col[FONT_DANDY_TOP + y] = bool(b & (8 >> x))
            cols.append(col)
        cols.append([False] * ROWS)
    if cols and not any(cols[-1]):
        cols.pop()
    if not cols:
        cols = [[False] * ROWS]
    return [[c[y] for c in cols] for y in range(ROWS)]

# "mini": a 3x5 minifont (x-height 3, ascender 1, descender 1), from the
# user's font sheet. Each glyph is 3 columns, two hex digits per column,
# bit y = font row y (0 = ascender / cap top, 4 = descender). Accented
# letters are the plain letter plus a mark from _MINI_MARKS above it.
FONT_MINI = {
    'A': '0f050f', 'B': '0f0b0e', 'C': '0f0909', 'D': '0f0906', 'E': '0f0b09',
    'F': '0f0501', 'G': '0f090d', 'H': '0f020f', 'I': '090f09', 'J': '090f01',
    'K': '0f0609', 'L': '0f0808', 'M': '0f070f', 'N': '0f010f', 'O': '0f090f',
    'P': '0f0507', 'Q': '07050f', 'R': '0f070b', 'S': '0b0d0d', 'T': '010f01',
    'U': '0f080f', 'V': '070807', 'W': '0f0e0f', 'X': '0b060d', 'Y': '030e03',
    'Z': '0d0b0b', '[': '000f09', ']': '090f00', '{': '020f09', '}': '090f02',
    'a': '040a0e', 'b': '0f0a0e', 'c': '0e0a0a', 'd': '0e0a0f', 'e': '0e0e0a',
    'f': '040f05', 'g': '16161e', 'h': '0f020e', 'i': '000d00', 'j': '101d00',
    'k': '0f040a', 'l': '0f0800', 'm': '0e060e', 'n': '0e020e', 'o': '0e0a0e',
    'p': '1e0a0e', 'q': '0e0a1e', 'r': '0e0202', 's': '080e02', 't': '020f0a',
    'u': '0e080e', 'v': '060806', 'w': '0e0c0e', 'x': '0a040a', 'y': '16140e',
    'z': '020e08', '\\': '010608', '/': '080601', '<': '040a0a', '>': '0a0a04',
    '1': '010f00', '2': '0d0d0b', '3': '090b0f', '4': '07040f', '5': '0b0b0d',
    '6': '0f0d0d', '7': '01050f', '8': '0f0b0f', '9': '0b0b0f', '0': '0f090f',
    '!': '000b00', '"': '030003', '$': '0b0f0d', '%': '0d040b', '^': '060106',
    '*': '050205', '(': '000609', ')': '000906', '`': '010200', "'": '000300',
    '-': '020202', '=': '050505', '_': '080808', '+': '020702', '?': '010903',
    '|': '000f00', '.': '080000', ',': '001018', ':': '000a00', ';': '101a00',
}
MINI_TOP = 3   # badge row of the font's row 0 (the accent row is one above)

# marks: (row, 3-bit pattern, MSB left); rows relative to the font's row 0,
# so -1 is the accent row above the capitals, 0 the ascender row, 4 the
# descender row. Capitals only have room for one row above.
_MINI_MARKS = {
    #            capitals          lowercase
    "\u0308": ([(-1, 0b101)], [(0, 0b101)]),                 # diaeresis ä ö ü ë ï ÿ
    "\u030a": ([(-1, 0b010)], [(-1, 0b010), (0, 0b101)]),    # ring å ů
    "\u0301": ([(-1, 0b001)], [(-1, 0b001), (0, 0b010)]),    # acute é á ó ú í ý ć ń ś ź
    "\u0300": ([(-1, 0b100)], [(-1, 0b100), (0, 0b010)]),    # grave è à ò ù ì
    "\u0302": ([(-1, 0b010)], [(0, 0b010)]),                 # circumflex ê â ô û î
    "\u0303": ([(-1, 0b011)], [(-1, 0b011), (0, 0b110)]),    # tilde ñ ã õ
    "\u030c": ([(-1, 0b101)], [(-1, 0b101), (0, 0b010)]),    # caron č š ž ř ě
    "\u0307": ([(-1, 0b010)], [(0, 0b010)]),                 # dot above ż ė
    "\u030b": ([(-1, 0b101)], [(-1, 0b101), (0, 0b101)]),    # double acute ő ű
    "\u0327": ([(4, 0b010)], [(4, 0b010)]),                  # cedilla ç ş ţ
    "\u0328": ([(4, 0b001)], [(4, 0b001)]),                  # ogonek ą ę
}
# letters with no mark to add: their nearest plain spelling
_MINI_SUBST = {"ß": "ss", "æ": "ae", "Æ": "AE", "œ": "oe", "Œ": "OE",
               "ø": "ö", "Ø": "Ö", "ł": "l", "Ł": "L", "đ": "d", "Đ": "D",
               "ð": "d", "Ð": "D", "þ": "p", "Þ": "P", "ı": "i"}


def _mini_cols(ch):
    """[columns], bit 0 = the accent row, 1..5 = font rows 0..4."""
    if ch in FONT_MINI:
        g = FONT_MINI[ch]
        return [int(g[i:i + 2], 16) << 1 for i in range(0, 6, 2)]
    import unicodedata
    d = unicodedata.normalize("NFD", ch)
    if len(d) >= 2 and d[0] in FONT_MINI:
        cols = _mini_cols(d[0])
        upper = d[0].isupper()
        if d[0] in "ij":            # dotless under the mark
            cols = [c & ~0b10 for c in cols]
        for m in d[1:]:
            for row, bits in _MINI_MARKS.get(m, ([], []))[0 if upper else 1]:
                for x in range(3):
                    if bits & (4 >> x):
                        cols[x] |= 1 << (row + 1)
        return cols
    return _mini_cols("?")


def render_mini(text, space=2):
    """Text -> 11 rows of bools."""
    text = "".join(_MINI_SUBST.get(c, c) for c in text)
    for k, v in TEXT_SUBST.items():
        text = text.replace(k, v)
    out = []
    for ch in text:
        if ch == " ":
            out += [0] * space
            continue
        cols = _mini_cols(ch)
        used = [x for x in range(3) if cols[x]]
        out += cols[used[0]:used[-1] + 1] if used else [0]
        out.append(0)
    if out and not out[-1]:
        out.pop()
    if not out:
        out = [0]
    top = MINI_TOP - 1
    return [[bool(c >> (y - top) & 1) if y >= top else False for c in out]
            for y in range(ROWS)]


FONTS = ["thin", "app", "blocky", "slim", "4x6", "dandy", "mini", "fit"]  # thin = badgemagic.exe's Lucasfont, app = Badge Magic app's 8x11, blocky = johsoderi's block font, slim = condensed 4 px, 4x6 = X11 misc-fixed 4x6, dandy = Aleksi Eeben's Vortex Dandy 4x8, mini = 3x5 minifont, fit = thin if it fits the screen, else 4x6


def _lit_width(img):
    lit = [x for x in range(len(img[0])) if any(r[x] for r in img)]
    return lit[-1] - lit[0] + 1 if lit else 0


def text_blocks(text, font="thin"):
    """Text -> 11-byte blocks. 'thin' renders proportionally like badgemagic.exe
    (baseline row 8, width rounded up to 8); 'app' uses one 8x11 block per
    character like the phone app; 'blocky' likewise, with johsoderi's font."""
    if font == "fit":   # thin when it fits on the screen, else 4x6
        img = THIN_FONT.render(text)
        if _lit_width(img) <= COLS:
            return to_column_groups(img, center=False)[0]
        img = render_4x6(text)
        if _lit_width(img) > COLS:   # tighter word spaces if that makes it fit
            tight = render_4x6(text, space=1)
            if _lit_width(tight) <= COLS:
                img = tight
        return to_column_groups(img, center=False)[0]
    if font in ("4x6", "dandy", "mini"):
        render = {"4x6": render_4x6, "dandy": render_dandy, "mini": render_mini}[font]
        img = render(text)
        if _lit_width(img) > COLS:   # 1 px word spaces if that makes it fit
            tight = render(text, space=1)
            if _lit_width(tight) <= COLS:
                img = tight
        return to_column_groups(img, center=False)[0]
    if font == "slim":
        return to_column_groups(slim_render(text), center=False)[0]
    if font == "thin":
        return to_column_groups(THIN_FONT.render(text), center=False)[0]
    if font == "blocky":
        out = bytearray()
        for ch in text:
            g = BLOCKY_FONT.get(ch)
            if g is None:   # not in the font: try the other case, then '?'
                g = BLOCKY_FONT.get(ch.swapcase(), BLOCKY_FONT["?"])
            out += bytes.fromhex(g)
        return bytes(out)
    for k, v in TEXT_SUBST.items():
        text = text.replace(k, v)
    out = bytearray()
    for ch in text:
        out += bytes.fromhex(APP_FONT.get(ch, APP_FONT["?"]))
    return bytes(out)


def make_slot(data, mode="left", speed=4, blink=False, border=False):
    """data: 11 bytes per 8-column block (from text_blocks or to_column_groups)."""
    if mode not in SLOT_MODES:
        raise ValueError(f"mode must be one of {', '.join(SLOT_MODES)}")
    return {"data": data, "groups": len(data) // 11, "mode": SLOT_MODES.index(mode),
            "speed": speed, "blink": blink, "border": border}


def legacy_packet(slots, year_byte=None):
    """The 'wang' upload the Badge Magic app sends (data_to_bytearray_converter.dart):
    0 'wang' 0 0 | 6 blink bits | 7 border bits | 8..15 speed<<4|mode per slot |
    16..31 slot lengths in 8-col blocks, big endian | 38..43 time | 64.. block data.
    year_byte: the CH582 firmware sets its clock from a BLE upload and decodes the
    year as (year & 0xFF)."""
    if not 1 <= len(slots) <= 8:
        raise ValueError("1 to 8 slots")
    hdr = bytearray(64)
    hdr[0:4] = b"wang"
    for i, sl in enumerate(slots):
        hdr[6] |= (1 << i) if sl["blink"] else 0
        hdr[7] |= (1 << i) if sl["border"] else 0
        hdr[8 + i] = (sl["speed"] << 4) | sl["mode"]
        hdr[16 + 2 * i], hdr[17 + 2 * i] = sl["groups"] >> 8, sl["groups"] & 0xFF
    t = time.localtime()
    y = t.tm_year % 100 if year_byte is None else year_byte
    hdr[38:44] = bytes([y, t.tm_mon, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec])
    return bytes(hdr) + b"".join(sl["data"] for sl in slots)


# ---------------------------------------------------------------- BLE

UUID = "0000{:04x}-0000-1000-8000-00805f9b34fb".format
NG_WRITE, NG_NOTIFY, LEGACY_WRITE = UUID(0xF057), UUID(0xF056), UUID(0xFEE1)
BATT_LEVEL = UUID(0x2A19)
DEVINFO = {"model": UUID(0x2A24), "firmware": UUID(0x2A26), "hardware": UUID(0x2A27)}


def ble_address(s):
    """Accept a BLE address or a chip UID (first 6 UID bytes reversed = address)."""
    parts = [p for p in s.replace("-", ":").split(":") if p]
    if len(parts) == 8:
        parts = parts[:6][::-1]
    if len(parts) != 6:
        sys.exit(f"'{s}' is neither a BLE address nor a chip UID")
    return ":".join(p.upper().zfill(2) for p in parts)


def ble_scan(seconds=6):
    from bleak import BleakScanner

    async def run():
        return await BleakScanner.discover(timeout=seconds, return_adv=True)
    found = []
    for addr, (dev, adv) in asyncio.run(run()).items():
        name = adv.local_name or dev.name or ""
        uuids = [u.lower() for u in adv.service_uuids]
        if (name in ("LED Badge Magic", "LSLED")
                or any(u.startswith(("0000f055", "0000fee0")) for u in uuids)):
            found.append((addr.upper(), name, adv.rssi))
    return sorted(found, key=lambda f: -f[2])


class BleBadge:
    """Same interface as Badge, over Bluetooth (bleak). keep=True leaves the
    connection open between commands (menu); close() then does nothing."""

    def __init__(self, address, keep=False):
        from bleak import BleakClient
        self.address, self.keep = address, keep
        self.loop = asyncio.new_event_loop()
        self.client = BleakClient(address, timeout=15)
        print(f"connecting to {address} over Bluetooth ...")
        for attempt in (1, 2):  # WinRT connects fail now and then; one retry fixes it
            try:
                self._run(self.client.connect())
                break
            except Exception as e:
                if attempt == 2:
                    if type(e).__name__ == "BleakDeviceNotFoundError":
                        raise RuntimeError(
                            f"{address} not found: switched off, out of range, or something else "
                            "is connected to it (it takes one connection at a time)") from e
                    raise
                print("  no luck, trying once more ...")
                time.sleep(2)
        uuids = {c.uuid for s in self.client.services for c in s.characteristics}
        self.kind = "custom" if NG_WRITE in uuids else "stock"
        self.info = {"man": "BLE", "prod": address}

    def _run(self, coro):
        return self.loop.run_until_complete(coro)

    def close(self, force=False):
        if self.keep and not force:
            return
        try:
            self._run(self.client.disconnect())
        except Exception:
            pass
        self.loop.close()

    need_custom = Badge.need_custom

    # Windows drops a GATT operation now and then: "Not connected", or with a
    # paired badge "operation canceled" (WinError -2147023673) while it sets
    # up encryption. Both pass on a retry; a dropped link gets reconnected.
    TRANSIENT = ("Not connected", "-2147023673", "abgebrochen", "canceled", "cancelled")

    def _retry(self, op):
        for attempt in range(3):
            try:
                return op()
            except Exception as e:
                if attempt == 2 or not any(k in str(e) for k in self.TRANSIENT):
                    raise
                time.sleep(1)
                if not self.client.is_connected:
                    self._run(self.client.connect())

    def _pin_hint(self, e):
        # ATT error 5 = insufficient authentication: security is on and
        # this PC hasn't paired with the badge (or paired with an old PIN)
        if any(k in str(e) for k in ("rotection", "uthenticat", "0x05")):
            raise RuntimeError(
                "the badge wants its pairing PIN: run 'badgetool.py pair --ble "
                f"{self.address}' once (after a PIN change: 'unpair' first)") from e

    def _write(self, uuid, data, retry=True):
        op = lambda: self._run(self.client.write_gatt_char(uuid, data, response=True))
        try:
            return self._retry(op) if retry else op()
        except Exception as e:
            self._pin_hint(e)
            raise

    def _read(self, uuid):
        return self._retry(lambda: self._run(self.client.read_gatt_char(uuid)))

    def ng(self, payload):
        # BLE carries the raw [cmd, args...] payload; the 'NG' len framing is USB-only
        self.need_custom()
        self._write(NG_WRITE, payload)

    def ng_query(self, payload, magic, timeout=3.0):
        """Firmware 1.5.0 sends the 64-byte replies as f056 notifications: one
        with an MTU of 67 or more (1.7.0, and the fastble builds before it),
        equal parts of 2+ bytes with a smaller MTU. The
        1-byte notifications are the ack ng_parse() sends after every command."""
        self.need_custom()

        async def run():
            buf, got = bytearray(), asyncio.Event()

            def on_notify(_, data):
                data = bytes(data)
                if len(data) < 2 or (not buf and not data.startswith(magic)):
                    return
                buf.extend(data)
                if len(buf) >= 64:
                    got.set()
            await self.client.start_notify(NG_NOTIFY, on_notify)
            try:
                await self.client.write_gatt_char(NG_WRITE, payload, response=True)
                await asyncio.wait_for(got.wait(), timeout)
            finally:
                try:
                    await self.client.stop_notify(NG_NOTIFY)
                except Exception:
                    pass
            return bytes(buf[:64])
        try:
            return self._retry(lambda: self._run(run()))
        except (asyncio.TimeoutError, TimeoutError) as e:
            raise RuntimeError("no reply over Bluetooth; replies over Bluetooth need "
                               "firmware 1.5.0 or later ('badgetool.py flash')") from e
        except Exception as e:
            self._pin_hint(e)
            raise

    def devinfo(self):
        s = {k: self._read(u).split(b"\0")[0].decode(errors="replace")
             for k, u in DEVINFO.items()}
        s["battery_pct"] = self.battery_pct()
        return s

    def status(self):
        """The full status like over USB; on firmware before 1.5.0 only the
        device info strings and the battery percentage (key 'battery_pct')."""
        try:
            return Badge.status(self)
        except RuntimeError as e:
            if "no reply" not in str(e):
                raise
            return self.devinfo()

    def battery_pct(self):
        return self._read(BATT_LEVEL)[0]

    battery = Badge.battery
    battery_info = Badge.battery_info
    show_slot = Badge.show_slot
    link = Badge.link

    def pin_info(self):
        return None  # the PIN reply is USB only, by design

    set_time = Badge.set_time
    save = Badge.save
    reset = Badge.reset

    def upload_slots(self, slots):
        self.upload_raw(legacy_packet(slots, year_byte=time.localtime().tm_year & 0xFF))

    def upload_raw(self, pkt):
        pkt += bytes(-len(pkt) % 16)

        def send():
            # the legacy service takes 16-byte writes, like the app. No retry of
            # single packets (a doubled one would shift the data); on a hiccup the
            # whole upload starts over, the header resets the badge's receiver.
            for i in range(0, len(pkt), 16):
                self._write(LEGACY_WRITE, pkt[i:i + 16], retry=False)
        self._retry(send)
        if self.kind == "custom":
            # the firmware sets its clock from the header timestamp only when the
            # transfer completes, so a slow BLE upload leaves it that far behind
            self.set_time()

    upload_bitmap = Badge.upload_bitmap


def find_serial_ports():
    """COM ports / ttyACM devices of badges (their USB serial interface)."""
    try:
        from serial.tools import list_ports
    except ImportError:
        return []
    return sorted(p.device for p in list_ports.comports() if (p.vid, p.pid) == (VID, PID))


class SerialBadge(Badge):
    """USB serial (the badge's second USB interface, a COM port / ttyACM).

    Same commands as HID: ng frames go out as a plain byte stream (no 64-byte
    padding) and status/battery replies come back on the port. Needs the
    firmware 1.3.0 or later ('status' shows v0.1-toolkit-1.3.0); older builds can't be opened on Windows
    (error 31) and only reply over HID.
    """

    def __init__(self, port):
        try:
            import serial
        except ImportError:
            sys.exit("USB serial needs pyserial: pip install pyserial")
        try:
            self.s = serial.Serial(port, 115200, timeout=1.0)  # the baud rate is ignored
        except serial.SerialException as e:
            raise RuntimeError(f"can't open {port}: {e}. Firmware older than toolkit 1.3.0 "
                               "can't be opened on Windows ('badgetool.py flash')")
        self.port = port
        self.kind = "custom"  # the stock firmwares have no serial interface we can use
        self.info = {"man": "serial", "prod": port}

    def close(self):
        try:
            self.s.close()
        except Exception:
            pass

    def write_reports(self, data):
        self.s.write(data)
        self.s.flush()

    def ng(self, payload):
        self.write_reports(b"NG" + struct.pack("<H", len(payload)) + payload)

    def ng_query(self, payload, magic):
        self.s.reset_input_buffer()
        self.ng(payload)
        r = self.s.read(64)
        if r[:3] != magic:
            raise RuntimeError("no reply over serial; replies over serial need the firmware "
                               "1.3.0 or later ('badgetool.py flash')")
        return r

    def upload_raw(self, pkt):
        # Unpadded, unlike HID: the firmware stores exactly what arrives. The
        # "wang" header has to start a fresh USB packet, so let anything
        # written just before go out first.
        time.sleep(0.05)
        self.write_reports(pkt)


def open_serial(port, idx=None):
    if port == "auto":
        ports = find_serial_ports()
        if not ports:
            sys.exit("no badge serial port found (plugged in? pyserial installed?)")
        idx = idx or 0
        if not 0 <= idx < len(ports):
            sys.exit(f"no serial badge #{idx}; found {', '.join(ports)}")
        if len(ports) > 1 and idx == 0:
            print(f"note: {len(ports)} serial badges ({', '.join(ports)}), using {ports[0]} (pick with -i N)")
        port = ports[idx]
    return SerialBadge(port)


# channel picked in the menu / by --ble / --serial; both None = USB HID
SESSION = {"ble": None, "serial": None}


CLOCK_SYNCED = [False]


def open_one(args=None):
    """Open the badge the arguments point at; on the custom firmware also
    set its clock (once per run) unless --no-clock-sync."""
    b = _open_one(args)
    if (not CLOCK_SYNCED[0] and getattr(b, "kind", None) == "custom"
            and not getattr(args, "no_clock_sync", False)):
        CLOCK_SYNCED[0] = True
        try:
            b.set_time(datetime.datetime.now())
        except Exception:
            pass        # a clock sync is never worth failing the command for
    return b


def _open_one(args=None):
    ble = getattr(args, "ble", None)
    port = getattr(args, "serial", None)
    if port:
        return open_serial(port, getattr(args, "index", None))
    if SESSION["serial"] is not None and ble is None:
        return SerialBadge(SESSION["serial"])
    if SESSION["ble"] is not None and ble is None:
        return SESSION["ble"]
    if ble:
        if ble == "scan":
            found = ble_scan()
            if not found:
                sys.exit("no badge found over Bluetooth (switched on? Bluetooth always-on or BT mode?)")
            for i, (addr, name, rssi) in enumerate(found):
                print(f"#{i}  {addr}  {name or '(no name)'}  {rssi} dBm")
            pick = int(input("which one? ")) if len(found) > 1 else 0
            ble = found[pick][0]
        return BleBadge(ble_address(ble))
    if hid is None:
        sys.exit("USB HID needs hidapi (pip install hidapi); or use --serial / --ble")
    badges = find_badges()
    if not badges:
        sys.exit("no badge found on USB (is it plugged in and switched on?)")
    idx = getattr(args, "index", 0) or 0
    if not 0 <= idx < len(badges):
        sys.exit(f"no badge #{idx} on USB; there {'is' if len(badges) == 1 else 'are'} "
                 f"{len(badges)} (see 'list')")
    if len(badges) > 1 and not getattr(args, "index", None):
        print(f"note: {len(badges)} badges connected, using #0 (pick one with -i N)")
    return Badge(badges[idx])


def wait_for_custom(timeout=30):
    time.sleep(3)  # let the old USB instance disappear first
    end = time.time() + timeout
    while time.time() < end:
        if any(b["kind"] == "custom" for b in find_badges()):
            time.sleep(1)
            return True
        time.sleep(1)
    return False


def reboot_and_restore_time(b):
    """Reboot. The RTC keeps running across the reset, but it drifts (internal RC
    oscillator), so set it to the PC time while we're at it."""
    if isinstance(b, BleBadge):
        addr, keep = b.address, b.keep
        try:
            b.reset()
        except Exception:
            pass  # the link drops as the badge resets
        b.close(force=True)
        print("badge rebooting ...")
        time.sleep(10)  # Bluetooth is up after the startup animation and charging screen
        try:
            b2 = BleBadge(addr, keep=keep)
        except Exception as e:
            print("could not reconnect:", e, "- set the time later with 'time'")
            SESSION["ble"] = None
            return
        b2.set_time()
        print("back up, clock restored")
        if keep:
            SESSION["ble"] = b2
        else:
            b2.close()
        return
    if isinstance(b, SerialBadge):
        port = b.port
        b.reset()
        b.close()
        print("badge rebooting ...")
        time.sleep(3)  # let the old port disappear first
        end = time.time() + 30
        while time.time() < end:
            if port in find_serial_ports():
                time.sleep(1)
                try:
                    b2 = SerialBadge(port)
                    b2.set_time()
                    b2.close()
                    print("back up, clock restored")
                    return
                except RuntimeError:
                    pass
            time.sleep(1)
        print("badge did not come back within 30 s; run 'badgetool.py time' later")
        return
    b.reset()
    b.close()
    print("badge rebooting ...")
    if wait_for_custom():
        b2 = Badge(next(x for x in find_badges() if x["kind"] == "custom"))
        b2.set_time()
        b2.close()
        print("back up, clock restored")
    else:
        print("badge did not come back within 30 s; run 'badgetool.py time' later")


# ---------------------------------------------------------------- images

def load_image(path, invert=False):
    from PIL import Image
    img = Image.open(path).convert("L")
    if img.height != ROWS:
        w = max(1, round(img.width * ROWS / img.height))
        img = img.resize((w, ROWS), Image.LANCZOS)
    return [[(img.getpixel((x, y)) >= 128) == invert for x in range(img.width)]
            for y in range(ROWS)]


def to_column_groups(img, center=True):
    """rows of bools -> (11 bytes per 8-px group, MSB left; group count)."""
    w = len(img[0])
    if w == 0:
        img, w = [[False] for _ in range(ROWS)], 1
    if center and w < COLS:  # centre on the display
        pad = (COLS - w) // 2
        img = [[False] * pad + r + [False] * (COLS - w - pad) for r in img]
        w = COLS
    groups = (w + 7) // 8
    out = bytearray()
    for g in range(groups):
        for r in range(ROWS):
            b = 0
            for bit in range(8):
                x = g * 8 + bit
                if x < w and img[r][x]:
                    b |= 0x80 >> bit
            out.append(b)
    return bytes(out), groups


def preview(img):
    for row in img:
        print("".join("#" if p else "." for p in row))


def cols_from_image(img):
    """rows of bools (cropped/padded to 44) -> 44 column words for streaming."""
    w = len(img[0])
    off = (w - COLS) // 2 if w > COLS else 0
    pad = (COLS - w) // 2 if w < COLS else 0
    cols = [0] * COLS
    for c in range(COLS):
        x = c - pad + off
        if 0 <= x < w:
            for r in range(ROWS):
                if img[r][x]:
                    cols[c] |= 1 << r
    return cols


# ---------------------------------------------------------------- commands

def cmd_list(a):
    if getattr(a, "ble", None):
        found = ble_scan()
        if not found:
            print("no badge found over Bluetooth")
        for i, (addr, name, rssi) in enumerate(found):
            print(f"#{i}  {addr}  {name or '(no name)'}  {rssi} dBm")
        return
    badges = find_badges()
    if hid is None:
        print("USB HID not checked (no hidapi: pip install hidapi)")
    elif not badges:
        print("no badge on USB")
    for i, b in enumerate(badges):
        what = {"custom": "CH582, custom firmware (full control)",
                "stock": "CH582, factory firmware (text/image only)",
                "ls32": "LS32 badge, factory firmware (text/image only)",
                "unknown": "unknown 0416:5020 device"}[b["kind"]]
        extra = ""
        if b["kind"] == "unknown":
            extra = f'  (manufacturer "{b["man"]}", product "{b["prod"]}")'
        if b["kind"] == "custom":
            try:
                bd = Badge(b)
                extra = f'  "{bd.status()["ble_name"]}"'
                bd.close()
            except Exception:
                pass
        print(f"#{i}  {what}{extra}")
    ports = find_serial_ports()
    if ports:
        print("serial ports (--serial):", ", ".join(ports))
    if WCHISP:
        r = subprocess.run([WCHISP, "probe"], capture_output=True, text=True)
        if "Found 0" not in (r.stdout + r.stderr) and "Device #" in (r.stdout + r.stderr):
            print("plus a badge in ISP (flash) mode")


def cmd_status(a):
    b = open_one(a)
    ble = isinstance(b, BleBadge)
    if ble:
        s = b.status() if b.kind == "custom" else b.devinfo()
        if "battery_pct" in s:  # firmware before 1.5.0, or the factory one
            b.close()
            print(f"""address        {b.address}
firmware       {s['firmware']}   ({s['model']}, hardware {s['hardware']})
battery        {s['battery_pct']} %
(clock, voltage and settings over Bluetooth need firmware 1.5.0 or later)""")
            return
    elif b.kind != "custom":
        print(f"badge kind: {b.kind} ({b.info['man']} / {b.info['prod']})")
        print("factory firmware cannot report anything back; text/image upload works")
        return
    else:
        s = b.status()
    pin = b.pin_info()
    temp = b.battery_info()[3]
    start = getattr(b, "clock_start", None)
    try:
        link = b.link()
    except RuntimeError:
        link = None  # firmware before 1.7.0
    b.close()
    if pin is None:
        sec = f"PIN {'on' if s['ble_security'] else 'off'}"
        if ble:
            sec += " (PIN and paired devices: USB only)"
    else:
        sec = (f"pairing PIN {pin[0]:06d} {'required' if pin[1] else 'off'}, "
               f"{pin[2]} device{'' if pin[2] == 1 else 's'} paired")
    if ble:
        print(f"address        {b.address}")
    print(f"""firmware       {s['firmware']}
mode           {'charging screen - press a button to finish booting (Bluetooth is off until then)' if s['charging_screen'] else s['mode']}{'  (streaming)' if s['streaming'] else ''}
clock          {s['time']}{'   <- not set' if s['time'].startswith('2020') else ''}
battery        {s['batt_mv']/1000:.3f} V  raw {s['batt_raw']}  {'charging' if s['charging'] else 'on battery'}
brightness     {s['brightness']} / 3
grayscale      {s['grayscale'] if fw_no(s['firmware']) >= 53 else '(needs firmware v53)'}
bluetooth      name "{s['ble_name']}", always-on {'yes' if s['ble_always_on'] else 'no'}, {sec}
startup anim   {'off' if s['splash_ms'] == 0 else 'on'}
plug-in anim   {'(needs firmware v103)' if s['plug_in'] is None else 'on' if s['plug_in'] else 'off'}
charging scr   {'(needs firmware 1.3.0)' if s['charging_screen_s'] is None else charging_text(s['charging_screen_s'])}""")
    if start:
        rate = struct.unpack_from("<i", start, 3)[0]
        print("clock at start " + ("not set", "not trusted: " + ("off for too long, its speed while off not learned yet" if start[1] & 4 else "it wasn't trusted before either" if start[1] & 1 else "restarted, not switched off"),
                                   "right by itself", "set")[start[0] - 1]
              + (f"  (runs at {rate / 1e4:.1f} % while off)" if rate else ""))
    if temp is not None:
        print(f"chip temp      {temp:.1f} C  (internal sensor, die temperature)")
    if link is not None:
        print(link_text(link[1], link[2]))


def cmd_battery(a):
    b = open_one(a)
    pct_only = False
    try:
        while True:
            reading = None
            if not pct_only:
                try:
                    reading = b.battery_info()
                except RuntimeError as e:
                    if not isinstance(b, BleBadge) or "no reply" not in str(e):
                        raise
                    pct_only = True  # firmware before 1.5.0: only the 0x180F level
            if pct_only:
                print(f"{time.strftime('%H:%M:%S')}  {b.battery_pct()} %  "
                      "(voltage over Bluetooth needs firmware 1.5.0)")
            else:
                raw, mv, chg, temp = reading
                print(f"{time.strftime('%H:%M:%S')}  {mv/1000:.3f} V  raw {raw:4d}  "
                      f"{'charging' if chg else 'on battery'}"
                      + (f"  chip {temp:.1f} C" if temp is not None else ""))
            if not a.watch:
                break
            time.sleep(a.watch)
    except KeyboardInterrupt:
        pass
    finally:
        b.close()


def cmd_slot(a):
    """Show slot N now (leaves clock, stopwatch, menu or BT-PAIRING), or with
    no number list the filled slots. Not saved: KEY2 goes on from there."""
    b = open_one(a)
    b.need_custom()
    try:
        res, filled = b.show_slot(None if a.n is None else a.n - 1)
    except RuntimeError as e:
        b.close()
        sys.exit(str(e) if "no reply" not in str(e)
                 else "this needs firmware 1.5.0 or later ('badgetool.py flash')")
    b.close()
    have = ", ".join(str(i + 1) for i in filled) or "none"
    if a.n is None:
        print(f"filled slots: {have}")
    elif res == 0:
        print(f"showing slot {a.n}")
    elif res == "empty":
        sys.exit(f"slot {a.n} is empty (filled: {have})")
    elif res == "busy":
        sys.exit("the badge is busy (a game, a stream or switched off); try again after that")
    else:
        sys.exit(f"the badge said {res}")


# The link values as people type them: (what, unit, lowest, highest, step).
# Ranges are the Bluetooth Core spec's; ble_link_check() in the firmware
# checks the same.
LINK_RANGES = {
    "interval": ("connection interval", "ms", 7.5, 4000, 1.25),
    "latency": ("latency", "", 0, 499, 1),
    "timeout": ("supervision timeout", "s", 0.1, 32, 0.01),
    "adv": ("advertising interval", "ms", 20, 10240, 0.625),
}


def _range_text(key):
    what, unit, lo, hi, step = LINK_RANGES[key]
    u = " " + unit if unit else ""
    return f"{lo:g} to {hi:g}{u}" + (f", in steps of {step:g}{u}" if step != 1 else "")


def _steps(text, key):
    """One value in the range of LINK_RANGES[key] -> whole steps; ValueError
    with a readable message otherwise."""
    what, unit, lo, hi, step = LINK_RANGES[key]
    try:
        x = float(text)
    except ValueError:
        raise ValueError(f"{what}: '{text}' is not a number ({_range_text(key)})") from None
    if not lo - 1e-9 <= x <= hi + 1e-9:
        raise ValueError(f"{what}: {x:g}{' ' + unit if unit else ''} is out of range ({_range_text(key)})")
    u = round(x / step)
    if abs(u * step - x) > 1e-6:
        raise ValueError(f"{what}: {x:g} is not a {'whole number' if step == 1 else f'multiple of {step:g} {unit}'}")
    return u


def _range_steps(text, key):
    """'7.5-15' or '15' -> (min, max) in steps; one value means min = max."""
    lo, _, hi = text.partition("-")
    a, b = _steps(lo.strip(), key), _steps((hi or lo).strip(), key)
    if a > b:
        raise ValueError(f"{LINK_RANGES[key][0]}: the first value is above the second")
    return a, b


def _ms_range(text, step, name):
    """CLI: 'interval' / 'advertising' option text -> (min, max) in steps."""
    try:
        return _range_steps(text, "interval" if name == "interval" else "adv")
    except ValueError as e:
        sys.exit(str(e))


def cmd_link(a):
    """Show or set the Bluetooth link: connection interval, latency,
    supervision timeout, advertising interval, radio power. Set values take
    effect at once (a connected client is asked for the new interval) and are
    saved; options left out keep their current value."""
    b = open_one(a)
    b.need_custom()
    try:
        res, cur, granted = b.link()
    except RuntimeError as e:
        b.close()
        sys.exit(str(e) if "no reply" not in str(e)
                 else "this needs firmware 1.7.0 or later ('badgetool.py flash')")
    if getattr(a, "_values", None):  # the menu's custom section, checked already
        new = dict(a._values)
    elif a.preset == "default":
        new = dict(LINK_DEFAULT)
    else:
        new = dict(cur)
        if a.preset:  # fast / saver: only the connection interval
            new["conn_min"], new["conn_max"] = LINK_PRESETS[a.preset]
    if a.interval:
        new["conn_min"], new["conn_max"] = _ms_range(a.interval, 1.25, "interval")
    try:
        if a.latency is not None:
            new["latency"] = _steps(str(a.latency), "latency")
        if a.timeout is not None:
            new["timeout"] = _steps(str(a.timeout), "timeout")
    except ValueError as e:
        b.close()
        sys.exit(str(e))
    if a.adv:
        new["adv_min"], new["adv_max"] = _ms_range(a.adv, 0.625, "advertising")
    if a.tx is not None:
        new["tx_dbm"] = a.tx
    if new == cur:
        b.close()
        print(link_text(cur, granted))
        return
    err = link_check(new)
    if err:
        b.close()
        sys.exit(err)
    old_tx = cur["tx_dbm"]
    res, cur, granted = b.link(new)
    if res != 0:
        b.close()
        sys.exit(f"the badge refused it: {res}")
    b.save()
    if cur["tx_dbm"] != old_tx:
        # The Bluetooth library copies the radio power into its advertising
        # when Bluetooth starts and keeps that copy: new power only reaches
        # the air after a restart (new connections would take it at once).
        print(link_text(cur))
        print("saved; restarting the badge for the new radio power ...")
        reboot_and_restore_time(b)
        return
    if isinstance(b, BleBadge):
        granted = b.link()[2]  # after save()'s pause the client has answered
    b.close()
    print(link_text(cur, granted))
    print("saved")


def cmd_time(a):
    a.no_clock_sync = True
    b = open_one(a)
    now = datetime.datetime.now()
    b.set_time(now)
    b.close()
    print("clock set to", now.strftime("%Y-%m-%d %H:%M:%S.%f")[:-3])


OVERLAY_FIELDS = {"{time}": (1, 27, 4)}  # name: (segment type, width, height)
OVERLAY_BLOB_MAX = 224   # the firmware keeps this much (demos.h)


def _mini_text_cols(text):
    """Text in the minifont as columns: bit 0 = accent row, 1-5 = font rows
    0-4. Spaces are kept (2 px each), one blank column after each glyph."""
    text = "".join(_MINI_SUBST.get(c, c) for c in text)
    for k, v in TEXT_SUBST.items():
        text = text.replace(k, v)
    out = []
    for ch in text:
        if ch == " ":
            out += [0, 0]
            continue
        cols = _mini_cols(ch)
        used = [x for x in range(3) if cols[x]]
        out += (cols[used[0]:used[-1] + 1] if used else [0]) + [0]
    return out


def overlay_item(template, font):
    """One overlay item: (w, h, segments), segments as (type, x, y, cols)."""
    import re
    parts = re.split(r"(\{[a-z]+\})", template)
    fields = [p for p in parts if p.startswith("{")]
    for f in fields:
        if f not in OVERLAY_FIELDS:
            sys.exit(f"overlay: unknown field {f} (there is {', '.join(OVERLAY_FIELDS)})")
    if fields and font != "mini":
        sys.exit("overlay: {time} is drawn in the mini font, so use it with --font mini")
    if font == "mini":
        text_cols, live = [], []        # live: (type, x, frame row, w, h)
        for p in parts:
            if p in OVERLAY_FIELDS:
                t, w, h = OVERLAY_FIELDS[p]
                live.append((t, len(text_cols), 1, w, h))   # digits on font rows 0-3
                text_cols += [0] * (w + 1)
            else:
                text_cols += _mini_text_cols(p)
        rows = [y for c in text_cols for y in range(6) if c >> y & 1]
        rows += [y for _, _, y0, _, h in live for y in (y0, y0 + h - 1)]
        xs = [x for x, c in enumerate(text_cols) if c]
        xs += [x for _, x0, _, w, _ in live for x in (x0, x0 + w - 1)]
    else:
        img = overlay_render(template, font)
        text_cols = [sum(1 << y for y in range(len(img)) if img[y][x])
                     for x in range(len(img[0]))]
        live = []
        rows = [y for c in text_cols for y in range(ROWS) if c >> y & 1]
        xs = [x for x, c in enumerate(text_cols) if c]
    if not xs:
        sys.exit("overlay: nothing to show")
    x0, x1, y0, y1 = min(xs), max(xs), min(rows), max(rows)
    w, h = x1 - x0 + 1, y1 - y0 + 1
    if w > COLS:
        sys.exit(f"overlay: '{template}' is {w} px wide, the screen is {COLS}")
    segs = []
    lit = [x for x in range(x0, x1 + 1) if text_cols[x]]
    if lit:
        cols = [text_cols[x] >> y0 for x in range(lit[0], lit[-1] + 1)]
        segs.append((0, lit[0] - x0, 0, cols))
    for t, fx, fy, _, _ in live:
        segs.append((t, fx - x0, fy - y0, None))
    return w, h, segs


def overlay_render(text, font):
    renders = {"4x6": render_4x6, "dandy": render_dandy,
               "slim": lambda t, space=2: slim_render(t),
               "thin": lambda t, space=2: THIN_FONT.render(t)}
    render = renders[font]
    img = render(text)
    if _lit_width(img) > COLS:
        try:
            tight = render(text, space=1)
            if _lit_width(tight) <= COLS:
                img = tight
        except TypeError:
            pass
    return img


def overlay_blob(items, every, places=None):
    """v4 (firmware v39+): every_s n_items, then per item x y flags w h
    n_segs and its segments. places: (x, y, outline) per item."""
    places = places or [(0, 0, False)] * len(items)
    blob = bytearray([every, len(items)])
    for (w, h, segs), (x, y, outline) in zip(items, places):
        blob += bytes([x & 0xFF, y & 0xFF, 1 if outline else 0, w, h, len(segs)])
        for t, x, y, cols in segs:
            blob += bytes([t, x, y])
            if t == 0:
                blob += bytes([len(cols)]) + struct.pack(f"<{len(cols)}H", *cols)
    if len(blob) > OVERLAY_BLOB_MAX:
        sys.exit(f"overlay: too much ({len(blob)} bytes, the badge keeps {OVERLAY_BLOB_MAX}); "
                 "use shorter or fewer texts")
    return bytes(blob)


def overlay_preview(item, ox=0, oy=0, outline=False):
    """the item where it goes on the 44 x 11 screen: # lit, o the dark
    outline, . the demo behind"""
    w, h, segs = item
    now = datetime.datetime.now()
    grid = [[False] * w for _ in range(h)]
    for t, x, y, cols in segs:
        if t == 0:
            for i, c in enumerate(cols):
                for r in range(h):
                    if c >> r & 1:
                        grid[r][x + i] = True
        else:       # draw the clock as the badge would, at the current time
            clk = _mini_text_cols(now.strftime("%H:%M:%S"))
            # the badge uses fixed-width digits: pad each digit to 3 columns
            digits, xx = now.strftime("%H%M%S"), x
            for k, d in enumerate(digits):
                g = FONT_MINI[d]
                for c in range(3):
                    v = int(g[2 * c:2 * c + 2], 16)
                    for r in range(4):
                        if v >> r & 1 and y + r < h:
                            grid[y + r][xx + c] = True
                xx += 4
                if k in (1, 3):
                    for r in (1, 3):
                        grid[y + r][xx] = True
                    xx += 2
    lit = [[False] * 44 for _ in range(11)]
    for r in range(h):
        for c in range(w):
            if grid[r][c] and 0 <= oy + r < 11 and 0 <= ox + c < 44:
                lit[oy + r][ox + c] = True
    # the outline: next to an item pixel (8 ways), also one just off screen
    dark = [[False] * 44 for _ in range(11)]
    if outline:
        for r in range(h):
            for c in range(w):
                if grid[r][c]:
                    for dr in (-1, 0, 1):
                        for dc in (-1, 0, 1):
                            R, C = oy + r + dr, ox + c + dc
                            if 0 <= R < 11 and 0 <= C < 44 and not lit[R][C]:
                                dark[R][C] = True
    for R in range(11):
        print("".join("#" if lit[R][C] else "o" if dark[R][C] else "." for C in range(44)))
    print(f"{w} x {h} px at x {ox}, y {oy}" + (", outlined" if outline else ""))


def cmd_overlay(a):
    if a.show:
        b = open_one(a)
        try:
            blob = overlay_read(b)
            known = ovtexts_parse(store_read(b, MISC_OVTEXTS, b"OVT")) if blob else None
        except Exception:
            b.close()
            sys.exit("overlay --show: the badge didn't answer (firmware v40 or later reads it back)")
        b.close()
        if not blob:
            print("no overlay stored")
            return
        every, items = overlay_parse(blob)
        texts = overlay_known(blob, known)
        print(f"{len(items)} text{'s' if len(items) > 1 else ''}" +
              (f", taking turns every {every} s" if len(items) > 1 else ""))
        for k, (x, y, outl, item) in enumerate(items):
            what = (f"{texts[k][0]!r} in {texts[k][1]}" if texts and texts[k][0] is not None
                    else "(pixels, its text isn't known)")
            print(f"text {k + 1}: {what}, at x {x}, y {y}" + (", outlined" if outl else ""))
            if not texts or texts[k][0] is None:
                overlay_preview(item, x, y, outl)
        return
    if a.off or not a.text:
        blob = b""
    else:
        if not 1 <= a.every <= 255:
            sys.exit("overlay: --every is 1-255 seconds")
        n = len(a.text)

        def per_text(vals, name):
            if len(vals) == 1:
                return vals * n
            if len(vals) != n:
                sys.exit(f"overlay: give --{name} once (for every text) or once per text ({n})")
            return vals
        xs, ys = per_text(a.x, "x"), per_text(a.y, "y")
        if not all(-44 <= x <= 44 for x in xs) or not all(-11 <= y <= 11 for y in ys):
            sys.exit("overlay: --x is -44 to 44 and --y -11 to 11 (off the screen in part is fine)")
        if a.outline is None:
            outl = [False] * n
        elif not a.outline:
            outl = [True] * n           # --outline alone: all of them
        else:
            if not all(1 <= k <= n for k in a.outline):
                sys.exit(f"overlay: --outline takes text numbers 1-{n}")
            outl = [k + 1 in a.outline for k in range(n)]
        places = list(zip(xs, ys, outl))
        items = [overlay_item(t, a.font) for t in a.text]
        blob = overlay_blob(items, a.every, places)
        if a.preview:
            for i, it in enumerate(items):
                if n > 1:
                    print(f"text {i + 1}:")
                overlay_preview(it, *places[i])
            print(f"{len(blob)} of {OVERLAY_BLOB_MAX} bytes")
            return
    b = open_one(a)
    b.ng(bytes([CMD_MISC, MISC_OVERLAY]) + blob)
    if blob and getattr(b, "kind", None) == "custom":
        try:        # the texts too, so 'overlay --show' and the web app get them back
            store_write(b, ovtexts_blob(blob, [(t, a.font) for t in a.text]), MISC_OVTEXTS, b"OVT")
        except Exception:
            pass    # firmware before v40 keeps only the pixels
    b.close()
    if blob:
        n = len(a.text)
        turns = f", {n} items taking turns every {a.every} s" if n > 1 else ""
        print(f"overlay set{turns}, shown: in a demo or clip, the bottom button "
              "hides and shows it")
    else:
        print("overlay removed")


# ------------------------------------------------------------------ clips
# The badge's clip library (firmware v41+, see src/userclip.c there): clips in
# its flash, shown in Clips under their names. A clip with a name that is
# there already replaces it. Firmware v33-v40 keeps just one clip.

MISC_UCLIP = 13
CLIP_W, CLIP_H = 44, 11
CLIP_N = CLIP_W * CLIP_H
CLIP_HDR = 36
CLIP_BLOCK = 4096
CLIP_MAX = 48 * CLIP_BLOCK - CLIP_HDR
CLIP_MAX_V40 = 0x10000 - 32
CLIP_KIND_CLIP, CLIP_KIND_CLOCK = 0, 1      # Clips, Clocks


def clip_levels(px):
    """CLIP_N perceived-brightness floats 0..1 -> levels 0..15 (even steps for
    the eye, from v52)."""
    return [int(15 * max(0.0, min(1.0, v)) + 0.5) for v in px]


def clip_encode(frames):
    """Frames of CLIP_N levels -> the firmware's clip format: each frame as
    changes to the one before (the first to black). 0x00-0x7F: skip n+1
    pixels; 0x80-0xFF: (n&0x7F)+1 new levels follow, two a byte."""
    out = bytearray()
    prev = [0] * CLIP_N
    for f in frames:
        i = 0
        while i < CLIP_N:
            if f[i] == prev[i]:
                n = 1
                while i + n < CLIP_N and n < 128 and f[i + n] == prev[i + n]:
                    n += 1
                out.append(n - 1)
                i += n
            else:
                n = 1
                while i + n < CLIP_N and n < 128:
                    if f[i + n] != prev[i + n]:
                        n += 1
                        continue
                    gap = 1
                    while (i + n + gap < CLIP_N and f[i + n + gap] == prev[i + n + gap]
                           and gap < 3):
                        gap += 1
                    if gap < 3 and i + n + gap < CLIP_N and n + gap < 128:
                        n += gap
                    else:
                        break
                out.append(0x80 | (n - 1))
                vals = f[i:i + n]
                for k in range(0, n, 2):
                    out.append((vals[k] << 4) | (vals[k + 1] if k + 1 < n else 0))
                i += n
        prev = list(f)
    return bytes(out)


def clip_preview(path, frames, frame_ms):
    """A simulated-LED GIF of the frames"""
    from PIL import Image, ImageDraw
    S, R = 10, 3.6
    col = (255, 60, 200)
    perc = [l / 15 for l in range(16)]
    imgs = []
    for f in frames:
        im = Image.new("RGB", (CLIP_W * S, CLIP_H * S), (10, 8, 12))
        g = ImageDraw.Draw(im)
        for y in range(CLIP_H):
            for x in range(CLIP_W):
                b = perc[f[y * CLIP_W + x]]
                cx, cy = x * S + S / 2, y * S + S / 2
                g.ellipse((cx - R, cy - R, cx + R, cy + R),
                          fill=tuple(int(v * b) for v in col) if b > 0 else (26, 24, 28))
        imgs.append(im)
    imgs[0].save(path, save_all=True, append_images=imgs[1:], duration=frame_ms, loop=0)


def _uclip(b, step, payload=b""):
    r = b.ng_query(bytes([CMD_MISC, MISC_UCLIP, step]) + payload, b"UCL")
    st = struct.unpack("b", r[4:5])[0]
    if r[3] != step:
        raise RuntimeError("the badge answered out of step")
    return st, r


def clip_space(b):
    """The library's space, or None on firmware before v41"""
    st, r = _uclip(b, 5)
    if st:
        return None
    return dict(zip(("version", "blocks", "free", "run", "clips", "clocks", "tidying"), r[5:12]))


def clip_blocks(length):
    return (length + CLIP_HDR + CLIP_BLOCK - 1) // CLIP_BLOCK


def clip_header(r):
    """struct uclip_hdr -> dict"""
    ln, crc, frames, ms = struct.unpack_from("<IIHH", r, 4)
    extra, src, cid, kind = struct.unpack_from("<HHBB", r, 28)
    return {"len": ln, "crc": crc, "frames": frames, "ms": ms, "extra": extra, "src": src,
            "id": cid, "kind": kind & 15, "rot": (kind >> 4 & 3) * 90, "name": r[16:28].split(b"\0")[0].decode("latin-1")}


def clip_info(b, n):
    """The nth in Clips, or (n + CLOCK_INFO) in Clocks; None: no such"""
    st, r = _uclip(b, 4, bytes([n]))
    return None if st else clip_header(r[5:5 + CLIP_HDR])


CLOCK_INFO = 0x80   # the first is the built-in one, id 0; status 1 when it was removed
BUILTIN_SPACE = 5   # clip_space()'s version from which it can be (firmware v109)


def builtin_clock(b):
    """-> (its header, whether it's on the badge): the firmware keeps it when it's removed"""
    st, r = _uclip(b, 4, bytes([CLOCK_INFO]))
    return clip_header(r[5:5 + CLIP_HDR]), st == 0


def builtin_clock_set(b, on):
    st, _ = _uclip(b, 8) if on else _uclip(b, 3, bytes([0]))
    if st:
        sys.exit(f"clock: the badge refused it ({st})")


def clip_library(b):
    return [c for c in (clip_info(b, i) for i in range(clip_space(b)["clips"])) if c]


def clock_library(b):
    space = clip_space(b)
    if not space or space["version"] < 3:
        sys.exit("clock: Clocks needs firmware v44 or later")
    return [c for c in (clip_info(b, CLOCK_INFO + i) for i in range(space["clocks"] + 1)) if c]


def clip_read(b, cid, off, n):
    out = b""
    while len(out) < n:
        k = min(56, n - len(out))
        st, r = _uclip(b, 7, struct.pack("<BIB", cid, off + len(out), k))
        if st:
            raise RuntimeError(f"reading the clip back failed ({st})")
        out += r[5:5 + k]
    return out


def clip_tidy(b):
    """Moves the clips together, so the free space is in one piece"""
    st, _ = _uclip(b, 6)
    if st:
        sys.exit(f"clip: tidying up failed ({st})")
    print("tidying up the badge's flash, keep it plugged in ...", end="", flush=True)
    for _ in range(300):
        time.sleep(0.2)
        if not clip_space(b)["tidying"]:
            print(" done")
            return
    sys.exit("\nclip: the tidying doesn't end; restart the badge and try again")


def piece_of(b):
    """bytes a step: over USB one packet with its command, as another program or
    the web app can send something between two packets, which would ruin a piece"""
    return 128 if isinstance(b, BleBadge) else 52


def clip_send(b, data, nframes, frame_ms, name, extra=0, src=0, kind=CLIP_KIND_CLIP, rot=0):
    """data: the frames, then `extra` bytes of clock, then `src` of source;
    rot: how it's turned onto the badge (kept from firmware v42 on)"""
    import zlib
    space = clip_space(b)
    if space is None:
        data, src, kind = data[:len(data) - src], 0, CLIP_KIND_CLIP  # the old one has no place for them
    elif kind == CLIP_KIND_CLOCK and space["version"] < 3:
        sys.exit("clock: Clocks needs firmware v44 or later")
    if space and space["version"] >= 2:
        kind |= rot // 90 << 4
    top = CLIP_MAX if space else CLIP_MAX_V40
    if len(data) > top:
        sys.exit(f"clip: {len(data)} bytes, the badge has room for {top} at most; "
                 "use fewer frames (shorter, lower --fps)")
    nm = name.encode("latin-1", "replace")[:11]
    begin = (struct.pack("<IHH", len(data), nframes, frame_ms) + nm.ljust(12, b"\0")
             + struct.pack("<H", extra) + (struct.pack("<HB", src, kind) if space else b""))
    st, _ = _uclip(b, 0, begin)
    if st == -7:                # room, but in pieces
        clip_tidy(b)
        st, _ = _uclip(b, 0, begin)
    if st == -6:
        sys.exit(f"clip: it takes {clip_blocks(len(data)) * 4} KB and {space['free'] * 4} KB is free: "
                 "remove something first (clip --list shows what's there)")
    if st:
        sys.exit(f"clip: the badge refused it ({st})")
    padded = data + b"\0" * (-len(data) % 4)
    k = piece_of(b)
    for off in range(0, len(padded), k):
        st, _ = _uclip(b, 1, struct.pack("<I", off) + padded[off:off + k])
        if st:
            sys.exit(f"clip: writing at {off} failed ({st})")
        print(f"\ruploading {min(off + k, len(data)) * 100 // len(data):3d} %", end="", flush=True)
    print()
    st, _ = _uclip(b, 2, struct.pack("<I", zlib.crc32(data) & 0xFFFFFFFF))
    if st:
        sys.exit(f"clip: the badge's copy didn't check out ({st}); try again")
    where = ("in Clocks" if kind & 15 == CLIP_KIND_CLOCK else
             "in Clips" if space else "last in Demos")
    what = f"{nframes} frames, {frame_ms} ms each, " if nframes > 1 or not extra else ""
    print(f"'{name}': {what}{len(data)} bytes - {where}")
    if space:
        print(f"{clip_space(b)['free'] * 4} of {space['blocks'] * 4} KB free")


def clip_upload(b, frames, frame_ms, name, extra=b"", src=b"", kind=CLIP_KIND_CLIP, rot=0):
    clip_send(b, clip_encode(frames) + extra + src, len(frames), frame_ms, name,
              len(extra), len(src), kind, rot)


# Clip files: a clip or clock as C source, the comments saying what it is. The
# web app writes the same text (clipFileText) and reads the same (clipFileParse).
#   /* type: clip */  or clock
#   /* orientation: landscape */  or portrait; ", turned N": N degrees clockwise
#                                from upright onto the badge (portrait: 270 unless it says)
#   /* menu name: Waves */
#   /* 160 frames, 50 ms each, 9705 bytes */
#   /* of them 180 bytes clock, 908 bytes settings */  after the frames; if any
# Files from before type and orientation are landscape clips.
CLIP_TYPES = ("clip", "clock")          # by CLIP_KIND_*


def clip_ident(name):
    return re.sub("[^a-z0-9]", "_", name.lower()) or "clip"


def clip_file_text(c, title="a clip for the LED badge (4bit-fw)"):
    """c: data (frames, clock, settings), frames, ms, name, type, rot, extra, src"""
    rot = c["rot"]
    turned = f", turned {rot}" if rot else ""
    title, name = (re.sub(r"[\r\n]", " ", v).replace("*/", "* /") for v in (title, c["name"]))
    ident = clip_ident(name)
    out = [f"/* {title} */", f"/* type: {c['type']} */",
           f"/* orientation: {'portrait' if rot % 180 else 'landscape'}{turned} */",
           f"/* menu name: {name} */",
           f"/* {c['frames']} frames, {c['ms']} ms each, {len(c['data'])} bytes */"]
    if c["extra"] or c["src"]:
        out.append(f"/* of them {c['extra']} bytes clock, {c['src']} bytes settings */")
    out.append(f"static const uint8_t clip_{ident}[] = {{")
    for i in range(0, len(c["data"]), 16):
        out.append("\t" + ", ".join(f"0x{v:02x}" for v in c["data"][i:i + 16]) + ",")
    out += ["};", f"#define CLIP_{ident.upper()}_FRAMES {c['frames']}",
            f"#define CLIP_{ident.upper()}_MS {c['ms']}"]
    return "\n".join(out) + "\n"


def clip_file_parse(text):
    """-> what clip_file_text() takes; ValueError says what's wrong with it"""
    def field(pat):
        return re.search(r"/\*\s*" + pat + r"\s*\*/", text, re.I)
    name = field(r"menu name:[ \t]*(.*?)")
    size = field(r"(\d+) frames, (\d+) ms each, (\d+) bytes")
    body = re.search(r"clip_\w+\[\]\s*=\s*\{(.*?)\};", text, re.S)
    if not (name and size and body):
        raise ValueError("not a clip or clock file")
    kind, turn = field(r"type:\s*(.*?)"), field(r"orientation:\s*(\w+)(?:,\s*turned\s+(\d+))?")
    kind = kind.group(1).lower() if kind else "clip"
    if kind not in CLIP_TYPES:
        raise ValueError(f"its type, '{kind}', is not one this version knows")
    n, ms, ln = map(int, size.groups())
    data = bytes(int(v, 16) for v in re.findall(r"0x([0-9a-fA-F]{1,2})\b", body.group(1)))
    if len(data) != ln:
        raise ValueError(f"it says {ln} bytes and has {len(data)}")
    parts = field(r"of them (\d+) bytes clock, (\d+) bytes settings")
    extra, src = map(int, parts.groups()) if parts else (0, 0)
    side = bool(turn) and turn.group(1).lower() == "portrait"
    rot = int(turn.group(2)) if turn and turn.group(2) else 270 if side else 0
    if rot not in (0, 90, 180, 270) or side != bool(rot % 180):
        raise ValueError("its orientation doesn't make sense")
    if not 1 <= n <= 65535 or not 10 <= ms <= 2000 or not clip_whole(data[:max(0, ln - extra - src)], n):
        raise ValueError("its frames are damaged")
    return {"data": data, "frames": n, "ms": ms, "name": name.group(1)[:11] or "Clip",
            "type": kind, "rot": rot, "extra": extra, "src": src}


def clip_whole(data, frames):
    """the bytes are exactly that many frames"""
    p = 0
    for _ in range(frames):
        i = 0
        while i < CLIP_N:
            if p >= len(data):
                return False
            n = (data[p] & 127) + 1
            p += 1 + ((n + 1) // 2 if data[p] & 128 else 0)
            i += n
        if i != CLIP_N:
            return False
    return p == len(data)


def clip_from_h(path):
    try:
        with open(path, encoding="utf-8") as f:
            return clip_file_parse(f.read())
    except (OSError, ValueError) as e:
        sys.exit(f"clip: {path}: {e}")


def clip_export(b, h, folder):
    """a clip on the badge -> a clip file"""
    import zlib
    data = clip_read(b, h["id"], 0, h["len"])
    if zlib.crc32(data) != h["crc"]:
        sys.exit(f"clip: '{h['name']}' didn't come across right, try again")
    c = dict(h, data=data, type=CLIP_TYPES[h["kind"]])
    os.makedirs(folder, exist_ok=True)
    base = path = os.path.join(folder, clip_ident(h["name"]))
    n = 1
    while os.path.exists(path + ".h"):  # never over a file that's there
        n += 1
        path = f"{base}-{n}"
    with open(path + ".h", "w", encoding="utf-8", newline="\n") as f:
        f.write(clip_file_text(c))
    print(f"'{h['name']}' -> {path}.h ({c['type']}, {h['frames']} frames, {len(data)} bytes)")


def clip_view_filter(zoom, center, rotate=0):
    """ffmpeg filters for a part of the picture, as the web app frames it:
    zoom 1 = the picture just fills the screen, less shows more of it with
    black round it; center = the shown part's centre, as fractions of the
    picture's width and height (0.5,0.5 = the middle)"""
    try:
        cx, cy = (float(v) for v in center.split(","))
    except ValueError:
        sys.exit("clip: --center is X,Y as fractions of the picture, e.g. 0.5,0.3")
    if not 0.25 <= zoom <= 8 or not (-0.5 <= cx <= 1.5 and -0.5 <= cy <= 1.5):
        sys.exit("clip: --zoom is 0.25-8, --center -0.5 to 1.5 each")
    # a badge held on its side: the part shown is 11 x 44, turned onto it after
    W, H = (CLIP_H, CLIP_W) if rotate % 180 else (CLIP_W, CLIP_H)
    # scale so the shown part is W x H, pad with black round it (room for a
    # centre half a picture beyond an edge), then crop the part out
    return (f"scale=w='iw*max({W}/iw\\,{H}/ih)*{zoom}':h='ih*max({W}/iw\\,{H}/ih)*{zoom}':flags=area,"
            f"pad=w='iw*2+{2 * W}':h='ih*2+{2 * H}':x='iw/2+{W}':y='ih/2+{H}',"
            f"crop={W}:{H}:x='{cx}*(iw-{2 * W})/2-{W / 2}+(iw-{2 * W})/4+{W}'"
            f":y='{cy}*(ih-{2 * H})/2-{H / 2}+(ih-{2 * H})/4+{H}'" + CLIP_TURN[rotate % 360])


# the picture turned clockwise onto the badge
CLIP_TURN = {0: "", 90: ",transpose=1", 180: ",hflip,vflip", 270: ",transpose=2"}


def clip_list(b):
    space = clip_space(b)
    if space is None:
        st, r = _uclip(b, 4)
        if st:
            print("no clip uploaded")
        else:
            ln, _, frames, ms = struct.unpack_from("<IIHH", r, 5 + 4)
            name = r[5 + 16:5 + 28].split(b"\0")[0].decode("latin-1")
            print(f"'{name}': {frames} frames, {ms} ms each, {ln} bytes")
        return
    for c in clip_library(b):
        scripted = c["frames"] == 1 and c["extra"]
        print(f"{c['name']:12s}" + (f"{'':16s}" if scripted else
                                    f"{c['frames'] * c['ms'] / 1000:6.1f} s  {1000 / c['ms']:3.0f} fps")
              + f"{clip_blocks(c['len']) * 4:5d} KB" + ("  (sprites)" if c["src"] else ""))
    if not space["clips"]:
        print("no clips yet")
    if space["version"] >= 3:
        print("\nclocks:")
        for c in clock_library(b):
            print(f"{c['name']:12s}" + (f"{'':16s}{clip_blocks(c['len']) * 4:5d} KB" if c["id"] else "  built in"))
        h, on = builtin_clock(b)
        if not on:
            print(f"({h['name']}, the built-in one, is removed: 'clock --restore' brings it back)")
        print()
    print(f"{space['free'] * 4} of {space['blocks'] * 4} KB free"
          + (f", {space['run'] * 4} KB in one piece" if space["run"] < space["free"] else ""))


def clip_find(cl, name, what="clip"):
    hit = [c for c in cl if c["name"] == name] or [c for c in cl if c["name"].lower() == name.lower()]
    if not hit:
        sys.exit(f"{what}: there is no '{name}' (clip --list shows them)")
    if len(hit) > 1:
        sys.exit(f"{what}: '{name}' could be " + " or ".join(f"'{c['name']}'" for c in hit))
    return hit[0]


def clip_remove(b, name):
    space = clip_space(b)
    if space is None:
        st, _ = _uclip(b, 3)
    else:
        if not name:
            sys.exit("clip: which one? --remove NAME (clip --list shows them)")
        # as on the badge, else whatever the case
        st, _ = _uclip(b, 3, bytes([clip_find(clip_library(b), name)["id"]]))
    print("removed" if st == 0 else f"failed ({st})")


def cmd_clip(a):
    if a.remove is not None or a.list or a.tidy or a.export is not None:
        b = open_one(a)
        if a.export is not None:
            cl = clip_library(b) if clip_space(b) else sys.exit("clip: --export needs firmware v41 or later")
            for c in [clip_find(cl, a.export)] if a.export else cl:
                clip_export(b, c, a.out)
            if not cl:
                print("no clips yet")
        if a.remove is not None:
            clip_remove(b, a.remove)
        if a.tidy:
            if clip_space(b) is None:
                sys.exit("clip: --tidy needs firmware v41 or later")
            clip_tidy(b)
        if a.list:
            clip_list(b)
        b.close()
        return
    if a.video and a.video.lower().endswith(".h"):
        c = clip_from_h(a.video)
        name = a.name or c["name"]
        if a.dry_run:
            print(f"'{name}': a {c['type']}, {c['frames']} frames, {len(c['data'])} bytes (not uploaded)")
            return
        b = open_one(a)
        clip_send(b, c["data"], c["frames"], c["ms"], name, c["extra"], c["src"],
                  CLIP_TYPES.index(c["type"]), c["rot"])
        b.close()
        return
    if not a.video or not a.name:
        sys.exit("clip: give a video or GIF and --name (or --list / --remove NAME)")
    if not shutil.which("ffmpeg"):
        sys.exit("clip: needs ffmpeg (brew install ffmpeg)")
    W, H = (CLIP_H, CLIP_W) if a.rotate % 180 else (CLIP_W, CLIP_H)
    fit = {"crop": f"scale={W}:{H}:force_original_aspect_ratio=increase:flags=area,"
                   f"crop={W}:{H}",
           "pad": f"scale={W}:{H}:force_original_aspect_ratio=decrease:flags=area,"
                  f"pad={W}:{H}:(ow-iw)/2:(oh-ih)/2",
           "stretch": f"scale={W}:{H}:flags=area"}[a.fit] + CLIP_TURN[a.rotate]
    if a.zoom is not None or a.center:
        fit = clip_view_filter(a.zoom or 1.0, a.center or "0.5,0.5", a.rotate)
    cmd = ["ffmpeg", "-v", "error"]
    if a.start:
        cmd += ["-ss", str(a.start)]
    if a.seconds:
        cmd += ["-t", str(a.seconds)]
    cmd += ["-i", a.video, "-vf", f"fps={a.fps}," + fit, "-pix_fmt", "gray",
            "-f", "rawvideo", "-"]
    raw = subprocess.run(cmd, capture_output=True, check=True).stdout
    frames = []
    for i in range(0, len(raw) - CLIP_N + 1, CLIP_N):
        px = [v / 255.0 for v in raw[i:i + CLIP_N]]
        if a.invert:
            px = [1 - v for v in px]
        frames.append(clip_levels(px))
    if not frames:
        sys.exit("clip: no frames came out of that file")
    ms = int(round(1000 / a.fps))
    if a.preview:
        clip_preview(a.preview, frames, ms)
        print(f"preview: {a.preview}")
    if a.dry_run:
        print(f"{len(frames)} frames, {len(clip_encode(frames))} bytes (not uploaded)")
        return
    b = open_one(a)
    clip_upload(b, frames, ms, a.name, rot=a.rotate)
    b.close()


# ------------------------------------------------------------------ sprites

def sprite_sheet(path, gap, scale, tile=None):
    """Find the sprites in a sheet (or the frames of an animated GIF); tile:
    (width, height), cut it up in even tiles instead, the empty ones left out.
    Returns [(x, y, levels-grid)], each grid a list of rows of perceived
    brightness 0..1 (None = background), at the sprites' own pixel size."""
    from PIL import Image
    im = Image.open(path)
    sheets = []
    try:
        n = getattr(im, "n_frames", 1)
    except Exception:
        n = 1
    for i in range(n):
        im.seek(i)
        sheets.append(im.convert("RGBA"))
    out = []
    for si, img in enumerate(sheets):
        w, h = img.size
        px = img.load()
        # background: transparency, or the most common colour round the edge
        if any(px[x, y][3] < 128 for x in range(w) for y in (0, h - 1)):
            bg = None
        else:
            from collections import Counter
            edge = [px[x, y][:3] for x in range(w) for y in (0, h - 1)]
            edge += [px[x, y][:3] for y in range(h) for x in (0, w - 1)]
            bg = Counter(edge).most_common(1)[0][0]

        def ink(x, y):
            p = px[x, y]
            if p[3] < 128:
                return False
            return bg is None or sum(abs(p[k] - bg[k]) for k in range(3)) > 48

        mask = [[ink(x, y) for x in range(w)] for y in range(h)]
        light_bg = bg is not None and sum(bg) / 3 > 127

        def cut(bx0, by0, bw, bh, k):
            grid = []
            for gy in range(bh // k):
                row = []
                for gx in range(bw // k):
                    x, y = bx0 + gx * k + k // 2, by0 + gy * k + k // 2
                    if not mask[y][x]:
                        row.append(None)
                        continue
                    r, g, bb, _ = px[x, y]
                    lum = (0.299 * r + 0.587 * g + 0.114 * bb) / 255
                    # in 1/255ths, so they can be kept on the badge exactly
                    row.append(int((1 - lum if light_bg else lum) * 255 + 0.5) / 255)
                grid.append(row)
            return grid
        if tile:
            tw, th = tile
            for ty in range(h // th):
                for tx in range(w // tw):
                    g = cut(tx * tw, ty * th, tw, th, scale or 1)
                    if any(v is not None for row in g for v in row):
                        out.append((si, tx * tw, ty * 8, g))
            continue
        seen = [[False] * w for _ in range(h)]
        boxes = []
        for y0 in range(h):
            for x0 in range(w):
                if not mask[y0][x0] or seen[y0][x0]:
                    continue
                stack = [(x0, y0)]
                seen[y0][x0] = True
                bx0 = bx1 = x0
                by0 = by1 = y0
                while stack:
                    x, y = stack.pop()
                    bx0, bx1, by0, by1 = min(bx0, x), max(bx1, x), min(by0, y), max(by1, y)
                    for dx in (-1, 0, 1):
                        for dy in (-1, 0, 1):
                            nx, ny = x + dx, y + dy
                            if 0 <= nx < w and 0 <= ny < h and mask[ny][nx] and not seen[ny][nx]:
                                seen[ny][nx] = True
                                stack.append((nx, ny))
                boxes.append([bx0, by0, bx1, by1])
        # parts closer than `gap` belong to the same sprite
        merged = True
        while merged:
            merged = False
            for i in range(len(boxes)):
                for j in range(i + 1, len(boxes)):
                    A, B = boxes[i], boxes[j]
                    if (A[0] - gap <= B[2] and B[0] - gap <= A[2]
                            and A[1] - gap <= B[3] and B[1] - gap <= A[3]):
                        boxes[i] = [min(A[0], B[0]), min(A[1], B[1]),
                                    max(A[2], B[2]), max(A[3], B[3])]
                        del boxes[j]
                        merged = True
                        break
                if merged:
                    break
        for bx0, by0, bx1, by1 in boxes:
            bw, bh = bx1 - bx0 + 1, by1 - by0 + 1
            k = scale or _sprite_scale(px, mask, bx0, by0, bw, bh)
            out.append((si, bx0, by0, cut(bx0, by0, bw, bh, k)))
    # reading order: by sheet, then rows (by top), then left to right
    out.sort(key=lambda s: (s[0], s[2] // 8, s[1]))
    return [g for _, _, _, g in out]


def _sprite_scale(px, mask, x0, y0, w, h):
    """The size of one sprite pixel in an enlarged sheet: the largest block
    size that divides the box and leaves (nearly) every block one colour"""
    for k in range(min(w, h, 32), 1, -1):
        if w % k or h % k:
            continue
        good = total = 0
        for by in range(0, h, k):
            for bx in range(0, w, k):
                ref = px[x0 + bx, y0 + by]
                total += 1
                if all(px[x0 + bx + i, y0 + by + j] == ref for i in range(k) for j in range(k)):
                    good += 1
        if good >= 0.9 * total:
            return k
    return 1


def sprite_ascii(grid):
    chars = " .:-=+*#%@"
    return ["".join(" " if v is None else chars[max(1, min(9, int(v * 9 + 0.5)))]
                    for v in row) for row in grid]


CLOCK_FONTS = {"dandy": lambda t: render_dandy(t), "mini": lambda t: render_mini(t),
               "4x6": lambda t: render_4x6(t), "thin": lambda t: THIN_FONT.render(t),
               "slim": lambda t: slim_render(t)}   # app and blocky: too wide for 2 digits


def _turn(grid, rot):
    """turn a grid (list of rows) clockwise rot quarter turns, like the stage"""
    for _ in range(rot % 4):
        grid = [list(r) for r in zip(*grid[::-1])]
    return grid


def sprite_clock(a, cw, ch, bg, fg):
    """The clock behind the sprites: hours over minutes (like the stage is
    held), drawn by the badge from these digits. Returns the start of the
    extra block (src/script.h)."""
    render = CLOCK_FONTS[a.clock_font]
    chars = "0123456789-"
    imgs = {c: render(c) for c in chars}
    rows = sorted({y for im in imgs.values() for y in range(len(im)) if any(im[y])})
    y0, y1 = rows[0], rows[-1]
    dh = y1 - y0 + 1
    widths = {}
    for c, im in imgs.items():
        xs = [x for x in range(len(im[0])) if any(im[y][x] for y in range(len(im)))]
        widths[c] = (xs[0], xs[-1]) if xs else (0, -1)
    dw = max(widths[c][1] - widths[c][0] + 1 for c in "0123456789")
    glyphs = {}
    for c, im in imgs.items():
        x0, x1 = widths[c]
        while x1 - x0 + 1 > dw:     # a dash wider than the digits: shorten it
            x1 -= 1
            if x1 - x0 + 1 > dw:
                x0 += 1
        w = x1 - x0 + 1
        pad = (dw - w) // 2               # centred, an odd pixel to the left
        g = [[False] * dw for _ in range(dh)]
        for y in range(dh):
            for x in range(w):
                g[y][pad + x] = bool(im[y0 + y][x0 + x])
        glyphs[c] = g
    # on the stage: two digits a line, hours over minutes
    total = 2 * dw + 1
    sx = (cw - total + 1) // 2 + (a.clock_x or 0)
    sy = a.clock_top
    lines = 3 if a.clock_seconds else 2      # hours, minutes (, seconds)
    slots = []
    for ln in range(lines):
        y = sy + ln * (dh + a.clock_gap)
        slots += [(sx, y, 2 * ln), (sx + dw + 1, y, 2 * ln + 1)]
    tall = lines * dh + (lines - 1) * a.clock_gap
    base = (cw - total + 1) // 2
    if sx < 0 or sx + total > cw:
        lo, hi = -base, cw - total - base
        sys.exit(f"sprite: the clock is {total} px wide and the stage {cw}: --clock-x "
                 + (f"from {lo} to {hi} fits" if lo <= hi else "can't help, it's too wide; try --clock-font mini"))
    if sy + tall > ch:
        sys.exit(f"sprite: the clock is {tall} px tall and the stage {ch}: --clock-top up to "
                 f"{ch - tall} fits" if tall <= ch else
                 f"sprite: the clock is {tall} px tall and the stage {ch}: a smaller --clock-gap, "
                 "no --clock-seconds or --clock-font mini")
    rot = (a.rotate // 90) % 4
    # where each slot lands on the badge: turn a stage with the slot filled in
    bslots = []
    for x, y, field in slots:
        st = [[False] * cw for _ in range(ch)]
        for yy in range(dh):
            for xx in range(dw):
                st[y + yy][x + xx] = True
        t = _turn(st, rot)
        pts = [(X, Y) for Y, r in enumerate(t) for X, v in enumerate(r) if v]
        bslots.append((min(p[0] for p in pts), min(p[1] for p in pts), field))
    bglyphs = [_turn(glyphs[c], rot) for c in chars]
    gh, gw = len(bglyphs[0]), len(bglyphs[0][0])
    extra = bytearray([2, bg, fg, len(bslots), gw, gh, len(chars), 0])
    for x, y, f in bslots:
        extra += bytes([x, y, f])
    for g in bglyphs:
        for x in range(gw):
            extra += struct.pack("<H", sum(1 << y for y in range(gh) if g[y][x]))
    return bytes(extra)


def sprite_palette(sprites):
    """every shade the sheet uses, dark to bright"""
    return sorted({v for g in sprites if g for r in g for v in r if v is not None})


def sprite_even_shades(sprites, vals=None):
    """the shades the sprites use, spread evenly from 0 to 1 by their order
    (a sheet with a few close shades, e.g. two light greys, gets its contrast
    back; a Game Boy sheet's 4 shades land on 0, 1/3, 2/3 and 1). vals: the
    whole sheet's, when only some of its sprites are here"""
    vals = vals or sprite_palette(sprites)
    if len(vals) < 2:
        return sprites
    to = {v: i / (len(vals) - 1) for i, v in enumerate(vals)}
    return [g and [[None if v is None else to[v] for v in r] for r in g] for g in sprites]


# ------------------------------------------------------------------ scripts
# What the sprites do, as text; the badge plays the compiled bytes (src/script.h
# describes them). 4BIT_FW.md explains the language, tools/cheezy.txt is an
# example. The web app compiles the same way (scriptParse, scriptPack): the same
# bytes and the same messages.

SCRIPT_DAY = 86400000
SCRIPT_MOVES = ("hop", "up", "down", "left", "right", "move")
SCRIPT_WORDS = SCRIPT_MOVES + ("steady", "once", "clock", "hide", "show", "flip", "on", "off", "end",
                               "always", "every", "at", "press", "pick", "chance", "priority",
                               "after", "character", "x", "y")
SCRIPT_UNITS = {"ms": 1, "s": 1000, "m": 60000, "h": 3600000}
SCR_SHOW, SCR_MOVE, SCR_FLIP, SCR_HIDE = range(4)
SCR_STEADY, SCR_UP, SCR_DOWN, SCR_HOP = range(4)
SCRIPT_CHARS = 4


class _Script:
    """one script being read"""

    def __init__(self, sprites):
        self.sprites, self.seqs, self.moves = sprites, {}, {}
        self.chars, self.char, self.event, self.tl, self.ids = [], None, None, None, {}
        self.line = 0

    def fail(self, msg, line=None):
        raise ValueError(f"line {line or self.line}: {msg}")

    def time(self, tok, what):
        m = re.match(r"^([0-9]*\.?[0-9]+)(ms|s|m|h)$", tok)
        if not m:
            self.fail(f'"{tok}" isn\'t {what}, like 0.6s or 120ms')
        return int(float(m[1]) * SCRIPT_UNITS[m[2]] + 0.5)

    # --- names
    def define(self, name, words):
        if not re.match(r"^[a-z_][a-z0-9_-]*$", name):
            self.fail(f'"{name}" can\'t be a name: letters, digits, - and _, a letter first')
        if name in SCRIPT_WORDS:
            self.fail(f'"{name}" is a word of the language, use another name')
        if name in self.seqs or name in self.moves:
            self.fail(f'there is already a "{name}"')
        parts = [p.split() for p in " ".join(words).split(",")]
        if not words:
            self.fail(f'"{name}" is empty')
        first = parts[0][0] if parts[0] else ""
        if first in SCRIPT_MOVES or first in self.moves:
            out, at = [], 0
            for p in parts:
                if not p:
                    self.fail("there is a comma too many")
                mv, took = self.movement(p)
                out += [(at + o, *m) for o, *m in mv]
                at += took
            self.moves[name] = (out, at)
        else:
            self.seqs[name] = self.sequence(words, False)

    def movement(self, w):
        """-> ([(starts, shape, right, up, ms)], ms in all)"""
        a, args = w[0], w[1:]
        if a in self.moves:
            if args:
                self.fail(f'"{a}" is all set where it\'s defined, nothing goes after it')
            return self.moves[a]
        if a not in SCRIPT_MOVES:
            self.fail(f'"{a}" isn\'t a movement')
        steady = args[-1:] == ["steady"]
        if steady:
            args = args[:-1]
        n = 2 if a == "move" else 1
        px = []
        for t in args[:n]:
            m = re.match(r"^([+-]?[0-9]+)(px)?$" if a == "move" else r"^([0-9]+)(px)?$", t)
            if not m:
                self.fail(f'"{t}" isn\'t a number of pixels')
            if abs(int(m[1])) > 127:
                self.fail("127 pixels at most")
            px.append(int(m[1]))
        if len(px) < n:
            self.fail("how far? Like move 3px 2px 0.5s (right, up)" if a == "move" else f"how far? Like {a} 5px 0.5s")
        if len(args) > n + 1:
            self.fail(f'"{args[n + 1]}" is too much here')
        ms = self.time(args[n], "a time") if len(args) > n else 0
        if ms > 65535:
            self.fail("a movement takes 65 s at most")
        if a == "hop" and not ms:
            self.fail("how long is the hop? Like hop 5px 0.6s")
        shape = SCR_HOP if a == "hop" else SCR_STEADY if steady else {"up": SCR_UP, "down": SCR_DOWN}.get(a, SCR_STEADY)
        dx, dy = {"left": (-px[0], 0), "right": (px[0], 0), "down": (0, -px[0]), "move": (px[0], px[-1])}.get(a, (0, px[0]))
        return [(0, shape, dx, dy, ms)], ms

    def sequence(self, words, use=True):
        """-> (sprite numbers, ms each or None, stay on the last)"""
        nums, ms, once = [], None, False
        own = None
        for t in " ".join(words).replace(",", " ").split():
            m = re.match(r"^([0-9]+)(?:-([0-9]+))?$", t)
            if t == "once":
                once = True
            elif m:
                a, b = int(m[1]), int(m[2] or m[1])
                if max(a, b) > 65535:
                    self.fail(f'there is no sprite {max(a, b)}')
                nums += range(a, b + 1) if a <= b else range(a, b - 1, -1)
            elif t in self.seqs:
                s = self.seqs[t]
                nums += s[0]
                own = own or s[1]
                once = once or s[2]
            elif re.match(r"^[0-9.]", t):
                ms = self.time(t, "a time")
                if not 10 <= ms <= 65535:
                    self.fail("a sprite shows for 10 ms to 65 s")
            else:
                self.fail(f'"{t}" isn\'t a sprite, a sequence or a movement')
        if not nums:
            self.fail("which sprites?")
        if len(nums) > 250:
            self.fail("250 sprites in a sequence at most")
        if use:
            for i in nums:
                if not 1 <= i <= len(self.sprites):
                    self.fail(f"there is no sprite {i}, they go from 1 to {len(self.sprites)}")
                if self.sprites[i - 1] is None:
                    self.fail(f"sprite {i} isn't on the badge, open its sheet to use it")
        return nums, ms or own, once

    # --- sections
    def character(self, new=False):
        if new or not self.char:
            if len(self.chars) == SCRIPT_CHARS:
                self.fail(f"{SCRIPT_CHARS} characters at most")
            self.char = {"x": 0, "y": 0, "flip": 0, "always": None, "events": []}
            self.chars.append(self.char)
            self.event = self.tl = None
        return self.char

    def timeline(self, always=False):
        self.tl = {"steps": [], "end": None, "line": self.line, "always": always}
        return self.tl

    def section(self, w):
        c = self.character()
        if w[0] == "always":
            if len(w) > 1:
                self.fail("always stands alone on its line")
            if c["always"]:
                self.fail("there is already an always for this character")
            self.event = None
            c["always"] = self.timeline(True)
            return
        e = {"kind": 0, "period": SCRIPT_DAY, "phase": 0, "chance": 100, "priority": 0, "pick": False,
             "tls": [], "line": self.line}
        if w[0] == "on":
            if w[1:2] != ["press"]:
                self.fail("on press is the only one there is")
            e["kind"] = 1
        elif w[0] == "every":
            if len(w) < 2:
                self.fail("every what? Like every 10s, every 60s or every 1h")
            e["period"] = self.time(w[1], "a time")
            if not 100 <= e["period"] <= SCRIPT_DAY:
                self.fail("every 0.1s to every 24h")
        else:
            m = re.match(r"^([0-9]{1,2}):([0-9]{2})(?::([0-9]{2}))?$", w[1] if len(w) > 1 else "")
            if not m or int(m[1]) > 23 or int(m[2]) > 59 or int(m[3] or 0) > 59:
                self.fail("at what time? Like at 13:37 or at 7:30:15")
            e["phase"] = (int(m[1]) * 3600 + int(m[2]) * 60 + int(m[3] or 0)) * 1000
        i = 2
        while i < len(w):
            arg = w[i + 1] if i + 1 < len(w) else ""
            if w[i] == "pick":
                e["pick"] = True
                i += 1
                continue
            if w[i] == "after" and w[0] == "every":
                e["phase"] = self.time(arg, "a time")
                if e["phase"] >= e["period"]:
                    self.fail("after has to be shorter than every")
            elif w[i] == "chance":
                m = re.match(r"^([0-9]+)%$", arg)
                if not m or not 1 <= int(m[1]) <= 100:
                    self.fail("what chance? Like chance 30%")
                e["chance"] = int(m[1])
            elif w[i] == "priority" and not e["kind"]:
                if not re.match(r"^[0-9]{1,3}$", arg):
                    self.fail("what priority? A number, the higher one wins")
                e["priority"] = int(arg)
            else:
                self.fail(f'"{w[i]}" doesn\'t belong here')
            i += 2
        if len(c["events"]) == 100:
            self.fail("100 events for a character at most")
        # the same line in two characters: the same chance, so they can act together
        key = [e[k] for k in ("kind", "period", "phase", "chance", "pick")]
        key = tuple(key + [sum(o["key"][:5] == tuple(key) for o in c["events"])])
        e["key"], e["id"] = key, self.ids.setdefault(key, len(self.ids))
        c["events"].append(e)
        self.event, self.tl = e, None
        if not e["pick"]:
            e["tls"].append(self.timeline())

    def step(self, w):
        tl = self.tl
        if not tl:
            self.fail("under pick, each choice starts with a dash, like - wave" if self.event else
                      "when? Put it under always, every, at or on press")
        t = 0
        m = re.match(r"^([+-]?)([0-9]*\.?[0-9]+)(ms|s|m|h)?$", w[0])
        if tl["always"]:
            timed = m and len(w) > 1 and (m[1] or m[3] or "." in m[2])
        else:
            timed = m
            if not m:
                self.fail("it starts with a time in seconds, like 0.50 or -1.00")
        if timed:
            t = int(float(m[2]) * SCRIPT_UNITS[m[3] or "s"] + 0.5)
            if t >= SCRIPT_DAY:
                self.fail("that's more than a day")
            if m[1] == "-":
                t = -t
            w = w[1:]
            if not w:
                self.fail("what happens at this time?")
        if t < 0 and (tl["always"] or self.event["kind"]):
            self.fail("always starts at 0" if tl["always"] else "nothing can happen before the press")
        who = 0
        if w[0] == "clock":
            who, w = 1, w[1:]
            if not w:
                self.fail("what should the clock do? hide, show or a movement")
        a = w[0]
        put = lambda at, *s: tl["steps"].append((at, self.line, *s))
        if a in ("end", "hide", "show", "flip") and len(w) > (2 if a == "flip" else 1):
            self.fail(f'"{w[-1]}" is too much here')
        if a == "end" and not who:
            if tl["end"] is not None:
                self.fail("it already has an end")
            if tl["always"] and not t:
                self.fail("when? Like 5.0 end, to start always over every 5 s")
            tl["end"] = t
        elif a in ("hide", "show"):
            put(t, SCR_HIDE, who, int(a == "hide"))
        elif a == "flip" and not who:
            if w[1:] not in ([], ["on"], ["off"]):
                self.fail("flip, or flip off")
            put(t, SCR_FLIP, int(w[1:] != ["off"]))
        elif a in SCRIPT_MOVES or a in self.moves:
            for o, shape, dx, dy, ms in self.movement(w)[0]:
                put(t + o, SCR_MOVE, who, shape, dx, dy, ms)
        elif who:
            self.fail(f'the clock can\'t "{a}": it can hide, show and move')
        else:
            nums, ms, once = self.sequence(w)
            put(t, SCR_SHOW, nums, ms or 100, once)

    # --- all of it
    def read(self, text):
        for self.line, line in enumerate(text.split("\n"), 1):
            line = line.split("#")[0].strip().lower()
            d = re.match(r"^([^\s=]+)\s*=(.*)$", line)
            if d:
                self.define(d[1], d[2].split())
                continue
            w = re.sub(r"\s*:$", "", line).split()
            if not w:
                continue
            if w[0] == "character":
                self.character(True)
            elif w[0] in ("x", "y", "flip") and not self.tl and not self.event:
                c = self.character()
                if w[0] == "flip":
                    if len(w) > 1:
                        self.fail(f'"{w[1]}" is too much here')
                    c["flip"] = 1
                else:
                    if len(w) != 2 or not re.match(r"^[+-]?[0-9]{1,3}(px)?$", w[1]) or abs(int(w[1].replace("px", ""))) > 127:
                        self.fail(f"{w[0]} is a number of pixels, like {w[0]} 3 or {w[0]} -3")
                    c[w[0]] = int(w[1].replace("px", ""))
            elif w[0] in ("x", "y"):
                self.fail(f"{w[0]} comes before always and the events of its character")
            elif w[0] in ("always", "every", "at", "on"):
                self.section(w)
            elif w[0][0] == "-" and not re.match(r"^-[0-9.]", w[0]):
                if not self.event or not self.event["pick"]:
                    self.fail("a dash starts a choice, after a line with pick")
                if len(self.event["tls"]) == 100:
                    self.fail("100 choices at most")
                self.event["tls"].append(self.timeline())
            else:
                self.step(w)
        if not self.chars:
            self.fail("the script is empty", 1)
        for c in self.chars:
            for tl in [c["always"]] * bool(c["always"]):
                self.finish(tl, 0, tl["end"] or 0)
            for e in c["events"]:
                if not e["tls"]:
                    self.fail("nothing to pick from: each choice starts with a dash, like - wave", e["line"])
                for tl in e["tls"]:
                    self.finish(tl, 0 if e["kind"] else None, tl["end"])
                e["from"], e["to"] = min(t["start"] for t in e["tls"]), max(t["stop"] for t in e["tls"])
                if e["to"] - e["from"] > e["period"]:
                    self.fail("it takes longer than the time until the next one", e["line"])
        return self.chars

    def finish(self, tl, start, end):
        steps = tl["steps"] = sorted(tl["steps"], key=lambda s: s[0])
        if not steps:
            self.fail("nothing happens in it", tl["line"])
        if len(steps) > 255:
            self.fail("255 steps at most", tl["line"])
        tl["start"] = steps[0][0] if start is None else start
        if end is None:     # when the last thing is over
            end = max(s[0] + (s[7] if s[2] == SCR_MOVE else len(s[3]) * s[4] if s[2] == SCR_SHOW else 0) for s in steps)
            if end <= tl["start"]:
                self.fail("when is it over? Add a line with end, like 1.00 end", tl["line"])
        if not tl["always"] and end <= steps[-1][0] and tl["end"] is not None or tl["always"] and end and end <= steps[-1][0]:
            self.fail("this comes after the end", steps[-1][1])
        if abs(end) > SCRIPT_DAY or abs(tl["start"]) >= SCRIPT_DAY or abs(steps[-1][0]) >= SCRIPT_DAY:
            self.fail("that's more than a day", tl["line"])
        tl["stop"] = end


def script_parse(text, sprites):
    """-> the characters; ValueError says what's wrong and on which line"""
    return _Script(sprites).read(text)


def script_used(chars):
    """the sprites it shows, by number (from 1)"""
    return sorted({i for c in chars for tl in [c["always"], *(t for e in c["events"] for t in e["tls"])] if tl
                   for s in tl["steps"] if s[2] == SCR_SHOW for i in s[3]})


def script_pack(chars, used):
    at = {n: i for i, n in enumerate(used)}

    def timeline(tl):
        out = b""
        for t, _, op, *a in tl["steps"]:
            if op == SCR_SHOW:
                b = struct.pack("<HB", a[1], a[2]) + bytes(at[n] for n in a[0])
            elif op == SCR_MOVE:
                b = struct.pack("<BBbbH", *a)
            else:
                b = bytes(a)
            out += struct.pack("<iBB", t, op, len(b)) + b
        return size(struct.pack("<iiB", tl["start"], tl["stop"], len(tl["steps"])), out)

    def size(head, body):
        if len(body) > 65535:
            raise ValueError("the script is too long")
        return head + struct.pack("<H", len(body)) + body
    out = bytes([len(chars)])
    for c in chars:
        body = timeline(c["always"] or {"start": 0, "stop": 0, "steps": []})
        # the most important first; the button's come last, they wait for the clock's
        events = sorted(c["events"], key=lambda e: (e["kind"], -e["priority"], -e["period"]))
        body += bytes([len(events)])
        for e in events:
            body += size(bytes([e["kind"], e["chance"], len(e["tls"]), e["id"]]),
                         struct.pack("<iiii", e["period"], e["phase"], e["from"], e["to"])
                         + b"".join(timeline(t) for t in e["tls"]))
        out += size(struct.pack("<bbB", c["x"], c["y"], c["flip"]), body)
    return out


# A scripted clip has one dark frame (what firmware before v49 shows), then what
# the badge plays (src/script.h), then what it was made from, so it can be read
# back and changed; the badge doesn't look at that. The web app writes the same bytes.
#   version (2), sprites in the whole sheet u16, n, n shades (u8, dark to bright:
#   a sprite pixel's value v is shade v - 1), n, n x the number of a kept sprite
#   (u16, from 1, in the order they're stored), then the settings: length u16, JSON
SPRITE_CONF = [("script", ""), ("rotate", 0), ("ground", 0), ("invert", False), ("negative", False),
               ("shades", "sheet"), ("gap", 3), ("scale", 0), ("split", ""), ("clock", False),
               ("clock_seconds", False), ("clock_font", "dandy"), ("clock_top", 2), ("clock_gap", 1),
               ("clock_x", 0)]
SPRITE_SHADES = 15


def sprite_conf(a):
    """the settings of a parsed command, the way they're kept"""
    out = {}
    for k, d in SPRITE_CONF:
        v = getattr(a, k, d)
        out[k] = d if v is None else v
    return out


def sprite_read(paths, gap, scale, split=""):
    """the sprites of one or more pictures; split: "" finds them, "whole" takes
    each picture as one, "11x11" cuts it up in tiles of that size"""
    tile = re.match(r"^([1-9][0-9]{0,3})x([1-9][0-9]{0,3})$", split)
    if split not in ("", "whole") and not tile:
        sys.exit("sprite: --split is whole or a size like 11x11")
    out = []
    for p in [paths] if isinstance(paths, str) else paths:
        out += sprite_sheet(p, 1 << 20 if split == "whole" else gap, scale,
                            (int(tile[1]), int(tile[2])) if tile else None)
    # the badge keeps 15 shades: more than that become 15 evenly spread ones
    if len(sprite_palette(out)) > SPRITE_SHADES:
        def near(v):
            return ((int(v * 255 + 0.5) * 28 + 255) // 510 * 510 + 14) // 28 / 255
        out = [[[None if v is None else near(v) for v in r] for r in g] for g in out]
    return out


def sprite_levels(shades, conf):
    """-> (the LED level of each shade, of the background, of the ground)"""
    n = len(shades)
    even = conf["shades"] == "even" and n > 1

    def level(v):
        return clip_levels([1 - v if conf["negative"] else v])[0]
    vals = [i / (n - 1) if even else s for i, s in enumerate(shades)]
    # never quite dark, or it would melt into the background
    return [level(max(1 - v if conf["invert"] else v, 0.08)) for v in vals], level(0.0), level(0.35)


def sprite_clip(sprites, shades, conf):
    """-> (what the badge plays, what it was made from); ValueError: what's wrong"""
    chars = script_parse(conf["script"], sprites)
    used = script_used(chars)
    if len(used) > 255:
        raise ValueError("255 different sprites at most")
    if any(len(sprites[i - 1]) > 255 or len(sprites[i - 1][0]) > 255 for i in used):
        raise ValueError("a sprite is over 255 pixels: is the sheet's scale right?")
    side = conf["rotate"] % 180 != 0
    levels, bg, ground = sprite_levels(shades, conf)
    head = bytes([2, bg, 15 - bg, 0, 0, 0, 0, conf["rotate"] // 90])
    if conf["clock"]:
        cw, ch = (CLIP_H, CLIP_W) if side else (CLIP_W, CLIP_H)
        clk = sprite_clock(argparse.Namespace(**conf), cw, ch, bg, 15 - bg)
        head = clk[:7] + head[7:] + clk[8:]
    head += bytes([len(levels), *levels, conf["ground"], ground, len(used)])
    play = script_pack(chars, used)
    at = len(head) + 4 * len(used) + len(play)
    table = pixels = b""
    value = {v: i + 1 for i, v in enumerate(shades)}
    for i in used:
        g = sprites[i - 1]
        px = [0 if v is None else value[v] for r in g for v in r] + [0]
        table += struct.pack("<HBB", min(at + len(pixels), 65535), len(g[0]), len(g))
        pixels += bytes(px[k] << 4 | px[k + 1] for k in range(0, len(px) - 1, 2))
    if at + len(pixels) > 65535:
        raise ValueError("too much for one clip: fewer or smaller sprites")
    js = json.dumps(conf, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
    src = (struct.pack("<BHB", 2, len(sprites), len(shades)) + bytes(int(v * 255 + 0.5) for v in shades)
           + bytes([len(used)]) + b"".join(struct.pack("<H", i) for i in used) + struct.pack("<H", len(js)) + js)
    if len(src) > 65535:
        raise ValueError("the script is too long")
    return head + table + play + pixels, src


def sprite_src_parse(extra, src):
    """-> (sprites, one per number in the sheet with None for those that aren't
    on the badge; the sheet's shades; settings)"""
    if src[:1] != b"\2" or extra[:1] != b"\2":
        raise ValueError("made before scripts (firmware v49): make it again from its sprites" if src[:1] == b"\1"
                         else "made with a newer version of this tool")
    _, total, n = struct.unpack_from("<BHB", src, 0)
    shades = [v / 255 for v in src[4:4 + n]]
    p = 4 + n
    used = struct.unpack_from(f"<{src[p]}H", src, p + 1)
    p += 1 + 2 * len(used)
    k = struct.unpack_from("<H", src, p)[0]
    conf = dict(SPRITE_CONF)
    conf.update(json.loads(src[p + 2:p + 2 + k].decode("utf-8")))
    q = 8 + (extra[3] * 3 + extra[6] * extra[4] * 2 if extra[3] else 0)
    q += 1 + extra[q] + 2
    sprites = [None] * total
    for i, num in enumerate(used):
        off, w, h = struct.unpack_from("<HBB", extra, q + 1 + 4 * i)
        px = [v for byte in extra[off:off + (w * h + 1) // 2] for v in (byte >> 4, byte & 15)]
        sprites[num - 1] = [[shades[v - 1] if v else None for v in px[y * w:y * w + w]] for y in range(h)]
    return sprites, shades, conf


def sprite_args(conf):
    """the settings as badgetool options, those that aren't the default"""
    out = []
    for k, d in SPRITE_CONF:
        v = conf[k]
        if v != d and k != "script":
            opt = "--" + k.replace("_", "-")
            out.append(opt if v is True else f"{opt} {v}")
    return " ".join(out)


def sprite_print(sprites):
    """the sprites as text; those that aren't here as '?', runs of them in one line"""
    i = 0
    while i < len(sprites):
        g = sprites[i]
        if g is None:
            j = i
            while j + 1 < len(sprites) and sprites[j + 1] is None:
                j += 1
            print(f"#{i + 1}  ?  not on the badge" if i == j else f"#{i + 1}-{j + 1}  ?  not on the badge")
            i = j + 1
            continue
        print(f"#{i + 1}  {len(g[0])} x {len(g)} px")
        for line in sprite_ascii(g):
            print("    " + line)
        i += 1


def script_file(path):
    try:
        with open(path, encoding="utf-8") as f:
            return f.read().rstrip()
    except (OSError, UnicodeDecodeError) as e:
        sys.exit(f"script: {path}: {e}")


PLAYLIST_FW, PLAYLIST_MAX = 67, 50


def _playlist(b, step, payload=b""):
    r = b.ng_query(bytes([CMD_MISC, MISC_PLAYLIST, step]) + payload, b"PLL")
    if r[3] != step:
        raise RuntimeError("the badge answered out of step")
    return struct.unpack("b", r[4:5])[0], {"playing": bool(r[5]), "secs": struct.unpack("<H", r[6:8])[0], "ids": list(r[9:9 + r[8]])}


def playlist_read(b):
    st, pl = _playlist(b, 0)
    if st:
        raise RuntimeError(f"the badge refused to show its playlist ({st})")
    return pl


def playlist_set(b, secs, ids):
    """no ids: everything on the badge"""
    st, pl = _playlist(b, 1, struct.pack("<HB", secs, len(ids)) + bytes(ids))
    if st or (pl["secs"], pl["ids"]) != (secs, list(ids)):
        raise RuntimeError(f"the badge refused the playlist ({st})")
    time.sleep(0.2)             # it's saving it


def playlist_find(lib, name):
    """NAME, or clip:NAME / clock:NAME when there's one of each"""
    kind, _, rest = name.partition(":")
    if kind in CLIP_TYPES and rest:
        lib, name = [c for c in lib if CLIP_TYPES[c["kind"]] == kind], rest
    hit = [c for c in lib if c["name"] == name] or [c for c in lib if c["name"].lower() == name.lower()]
    if not hit:
        sys.exit(f"playlist: there is no '{name}' on the badge (clip --list shows what is)")
    if len(hit) > 1:
        sys.exit(f"playlist: which '{name}'? " + " or ".join(f"{CLIP_TYPES[c['kind']]}:{c['name']}" for c in hit))
    return hit[0]["id"]


def cmd_playlist(a):
    if a.all and a.names:
        sys.exit("playlist: either names or --all")
    b = open_one(a)
    b.need_custom()
    if fw_no(b.status()["firmware"]) < PLAYLIST_FW:
        sys.exit(f"playlist: this needs firmware v{PLAYLIST_FW} or later")
    lib, pl = clip_library(b) + clock_library(b), playlist_read(b)
    if a.names or a.all or a.every is not None:
        ids = [playlist_find(lib, n) for n in a.names] if a.names else [] if a.all else pl["ids"]
        if len(ids) > PLAYLIST_MAX:
            sys.exit(f"playlist: {PLAYLIST_MAX} at most")
        playlist_set(b, pl["secs"] if a.every is None else a.every, ids)
    if a.start:
        st, _ = _playlist(b, 2)
        if st:
            sys.exit("playlist: not now, the badge is in a game or shows a live picture" if st == -4 else f"playlist: it didn't start ({st})")
    pl = playlist_read(b)
    of = {c["id"]: c for c in lib}
    for c in [of[i] for i in pl["ids"] if i in of] if pl["ids"] else lib:
        print(f"{c['name']:12s}{CLIP_TYPES[c['kind']]}")
    print(f"{'everything on the badge, ' if not pl['ids'] else ''}{pl['secs']} s each"
          + (", playing now" if pl["playing"] or a.start else ""))
    b.close()


def cmd_sprite(a):
    sprites = sprite_read(a.sheet, a.gap, a.scale, a.split)
    if not sprites:
        sys.exit("sprite: found nothing on a plain background in that picture")
    if a.list or not a.name:
        sprite_print(sprite_even_shades(sprites) if a.shades == "even" else sprites)
        if not a.name:
            print("\nwrite a script with these numbers and give it with --script FILE and a --name")
        return
    if not a.script:
        sys.exit("sprite: what should they do? --script FILE (clock --show Cheezy prints an example)")
    a.script = script_file(a.script)
    sprite_send(a, sprites, sprite_palette(sprites), a.name)


def cmd_clock(a):
    """Clocks: list, show, change; a changed or new one starts from one on the badge"""
    given = {k: v for k, v in vars(a).items() if k in dict(SPRITE_CONF)}
    if a.sheet and a.sheet[0].lower().endswith(".h"):
        a.video, a.remove, a.list, a.tidy, a.export = a.sheet[0], None, False, False, None
        return cmd_clip(a)
    if "script" in given:
        given["script"] = script_file(given["script"])
    b = open_one(a)
    clocks = clock_library(b)
    if a.remove:
        h = clip_find(clocks, a.remove, "clock")
        if not h["id"]:
            if clip_space(b)["version"] < BUILTIN_SPACE:
                sys.exit(f"clock: {h['name']} is built in: removing it needs firmware v109")
            builtin_clock_set(b, False)
            print(f"removed; 'clock --restore' brings {h['name']} back")
        else:
            st, _ = _uclip(b, 3, bytes([h["id"]]))
            print("removed" if st == 0 else f"failed ({st})")
    elif a.restore:
        h, on = builtin_clock(b)
        if on:
            print(f"{h['name']} is there already")
        elif any(c["name"] == h["name"] for c in clocks):
            sys.exit(f"clock: one of yours is called {h['name']}: remove it first, or give it another name")
        else:
            builtin_clock_set(b, True)
            print(f"{h['name']} is back")
    elif a.export is not None:
        for h in [clip_find(clocks, a.export, "clock")] if a.export else clocks:
            clip_export(b, h, a.out)
    elif a.show:
        h = clip_find(clocks, a.show, "clock")
        sprites, shades, conf = clock_source(b, h)
        print(f"# '{h['name']}'{'' if h['id'] else ' (built in)'}: {h['len']} bytes")
        print(f"# {sprite_args(conf)}\n\n{conf['script']}\n")
        if a.sprites:
            sprite_print(sprite_even_shades(sprites, shades) if conf["shades"] == "even" else sprites)
    elif not (given or a.sheet or a.name or a.base):
        clip_list(b)
    else:
        clock_change(a, b, clocks, given)
    b.close()


def clock_source(b, h):
    if not h["src"]:
        sys.exit(f"clock: '{h['name']}' was uploaded without its settings")
    d = clip_read(b, h["id"], h["len"] - h["src"] - h["extra"], h["extra"] + h["src"])
    try:
        return sprite_src_parse(d[:h["extra"]], d[h["extra"]:])
    except ValueError as e:
        sys.exit(f"clock: '{h['name']}' was {e}")


def clock_change(a, b, clocks, given):
    if not a.name:
        sys.exit("clock: which one? --name NAME: one of your clocks to change it, a new name for a new one\n"
                 "(yours: " + (", ".join(h["name"] for h in clocks if h["id"]) or "none yet") + ")")
    mine = [h for h in clocks if h["name"] == a.name[:11]]
    if any(not h["id"] for h in mine):
        sys.exit(f"clock: {a.name} is built in: give yours another name")
    # from: the one named with --from, else itself, else the built-in one
    h = clip_find(clocks, a.base, "clock") if a.base else mine[0] if mine else builtin_clock(b)[0]
    sprites, shades, conf = clock_source(b, h)
    conf.update(given)
    for k, v in conf.items():
        setattr(a, k, v)
    if a.sheet:
        sprites = sprite_read(a.sheet, a.gap, a.scale, a.split)
        shades = sprite_palette(sprites)
    if not sprites:
        sys.exit("clock: found no sprites in that")
    if not a.clock:
        sys.exit("clock: without --clock it's a clip: 'sprite' makes those")
    sprite_send(a, sprites, shades, a.name, b)


def sprite_send(a, sprites, shades, name, b=None):
    """compile and upload it: with a clock it's one for Clocks"""
    kind = CLIP_KIND_CLOCK if a.clock else CLIP_KIND_CLIP
    try:
        extra, src = sprite_clip(sprites, shades, sprite_conf(a))
    except ValueError as e:
        sys.exit(f"sprite: {e}")
    frame = [[0] * CLIP_N]
    if a.dry_run:
        print(f"{len(clip_encode(frame)) + len(extra) + len(src)} bytes (not uploaded)")
        return
    mine = b is None
    b = b or open_one(a)
    if (clip_space(b) or {"version": 0})["version"] < 4:
        sys.exit("sprite: scripts need firmware v49 or later")
    clip_upload(b, frame, 20, name, extra, src, kind, a.rotate)
    if mine:
        b.close()


def cmd_brightness(a):
    b = open_one(a)
    b.ng(bytes([CMD_MISC, MISC_BRIGHTNESS, a.level]))
    time.sleep(0.2)
    b.save()
    b.close()
    print(f"brightness {a.level} saved")


def cmd_grayscale(a):
    b = open_one(a)
    if fw_no(b.status()["firmware"]) < 53:
        b.close()
        sys.exit("grayscale: needs firmware v53")
    b.ng(bytes([CMD_MISC, MISC_GREY, a.look == "brighter"]))
    time.sleep(0.2)
    b.save()
    b.close()
    print(f"grayscale {a.look} saved")


def cmd_ble(a):
    b = open_one(a)
    b.ng(bytes([CMD_BLE, 0, 1 if a.state == "on" else 0]))
    time.sleep(0.2)
    b.save()
    print(f"always-on Bluetooth {a.state}, saved")
    reboot_and_restore_time(b)


def cmd_name(a):
    raw = a.name.encode("ascii", "replace")
    if len(raw) > 20:
        sys.exit("name too long (max 20 characters)")
    b = open_one(a)
    b.ng(bytes([CMD_BLE, 1]) + raw)
    time.sleep(0.2)
    b.save()
    print(f'Bluetooth name "{a.name}" saved')
    reboot_and_restore_time(b)


def cmd_splash(a):
    b = open_one(a)
    ms = 0 if a.state == "off" else 50
    b.ng(bytes([CMD_MISC, MISC_SPLASH]) + struct.pack("<H", ms))
    time.sleep(0.2)
    b.save()
    b.close()
    print(f"startup animation {a.state}, saved")


def cmd_plug(a):
    b = open_one(a)
    if fw_no(b.status()["firmware"]) < 100:
        b.close()
        sys.exit("plug-in animation: needs firmware v103")
    b.ng(bytes([CMD_MISC, MISC_PLUG, a.state == "on"]))
    time.sleep(0.2)
    b.save()
    b.close()
    print(f"plug-in animation {a.state}, saved")


def cmd_charging(a):
    secs = CHARGING_UNTIL_KEY if str(a.seconds) == "button" else int(a.seconds)
    if not (0 <= secs <= 60 or secs == CHARGING_UNTIL_KEY):
        sys.exit("charging screen: 0-60 seconds, or 'button' to wait for a button press")
    b = open_one(a)
    b.ng(bytes([CMD_MISC, MISC_CHARGING, secs]))
    time.sleep(0.2)
    b.save()
    b.close()
    print("charging screen " + charging_text(secs) + ", saved")


def charging_text(secs):
    if secs == 0:
        return "off: the badge boots straight to the slots"
    if secs == CHARGING_UNTIL_KEY:
        return ("stays until a button press (firmware 1.5.0; older ones give up after 255 s); "
                "Bluetooth is off until then")
    return f"{secs} s at boot"


def open_usb_pin(a):
    """The PIN and the security switch only change over USB (firmware rule)."""
    b = open_one(a)
    if isinstance(b, BleBadge):
        b.close()
        sys.exit("the PIN and Bluetooth security can only be changed over USB")
    if b.pin_info() is None:
        b.close()
        sys.exit("this needs the patched firmware 1.4.0 or later ('badgetool.py flash')")
    return b


def cmd_security(a):
    b = open_usb_pin(a)
    b.ng(bytes([CMD_MISC, MISC_SECURITY, 1 if a.state == "on" else 0]))
    time.sleep(1.0)  # saved to flash right away
    pin, on, _ = b.pin_info()
    b.close()
    if on:
        print(f"Bluetooth security on, saved: devices must pair with PIN {pin:06d} "
              "(Windows: 'badgetool.py pair --ble')")
    else:
        print("Bluetooth security off, saved: anyone in range can connect and send commands")


def cmd_pin(a):
    b = open_usb_pin(a)
    if a.pin is None:
        pin, on, n = b.pin_info()
        b.close()
        print(f"PIN {pin:06d}, security {'on' if on else 'off'}, "
              f"{n} device{'' if n == 1 else 's'} paired")
        return
    if a.pin == "random":
        import secrets
        new = secrets.randbelow(1000000)
    elif len(a.pin) == 6 and a.pin.isdigit():
        new = int(a.pin)
    else:
        b.close()
        sys.exit("the PIN has 6 digits (Bluetooth passkeys always do), or use 'random'")
    b.ng(bytes([CMD_MISC, MISC_PIN]) + struct.pack("<I", new))
    time.sleep(1.0)
    pin, on, _ = b.pin_info()
    b.close()
    if pin != new:
        sys.exit("the badge didn't take the new PIN")
    print(f"PIN {pin:06d} saved; every pairing was removed, so devices pair again "
          "(remove the old pairing on them first, Windows: 'badgetool.py unpair --ble')")
    if not on:
        print("note: security is off, so the PIN isn't asked for ('badgetool.py security on')")


def cmd_bootloader(a):
    """Restart into the chip's own bootloader, for flashing (firmware v46, USB only)."""
    b = open_one(a)
    if isinstance(b, BleBadge) or fw_no(b.status()["firmware"]) < 46:
        sys.exit("this needs a USB connection and firmware v46: hold the button nearest USB "
                 "for 2-3 s instead, until a single pixel is lit")
    try:
        b.ng(bytes([CMD_MISC, MISC_BOOTLOADER]) + b"GO")
    except Exception:
        pass            # it is gone before it answers
    print("the badge is restarting into its bootloader; it goes on by itself if nothing flashes it")


# ---------------------------------------------------------------- backup
# Everything the user put on the badge, in one JSON file: the bytes as the badge
# has them, base64. The web app writes and reads the same (bakRead, bakParse).
BACKUP_FORMAT = "4bit-fw badge backup"
BACKUP_PARTS = ("clips", "messages", "overlay", "settings", "pet")
PET_FW, PET_LEN = 80, 32
PURSE_FW, PURSE_LEN = 81, 12        # its money: after the pet, and apart from it in the file
# setting: its name in status(), and the command that sets it
BACKUP_SET = {
    "brightness": ("brightness", lambda v: bytes([CMD_MISC, MISC_BRIGHTNESS, v])),
    "grayscale": ("grayscale", lambda v: bytes([CMD_MISC, MISC_GREY, v])),
    "splash_ms": ("splash_ms", lambda v: bytes([CMD_MISC, MISC_SPLASH]) + struct.pack("<H", v)),
    "charging_screen_s": ("charging_screen_s", lambda v: bytes([CMD_MISC, MISC_CHARGING, v])),
    "plug_in": ("plug_in", lambda v: bytes([CMD_MISC, MISC_PLUG, bool(v)])),
    "ble_always_on": ("ble_always_on", lambda v: bytes([CMD_BLE, 0, int(v)])),
    "ble_name": ("ble_name", lambda v: bytes([CMD_BLE, 1]) + v.encode()[:20]),
}


def messages_raw(b):
    """the messages as they're stored, None if there never were any"""
    def get(off, n):
        out = b""
        while len(out) < n:
            k = min(56, n - len(out))
            r = b.ng_query(bytes([CMD_MISC, MISC_SLOTS]) + struct.pack("<HB", off + len(out), k), b"SLT")
            if r[4]:
                raise RuntimeError(f"the badge refused the read ({struct.unpack('b', r[4:5])[0]})")
            out += r[5:5 + k]
        return out
    hdr = get(0, 64)
    return hdr + get(64, sum(struct.unpack(">8H", hdr[16:32])) * 11) if hdr[:4] == b"wang" else None


def backup_clips(b):
    """clips, then clocks, without the built-in one"""
    return clip_library(b) + [c for c in clock_library(b) if c["id"]]


def backup_playlist(b):
    """the playlist by name, as ids change when clips are written again; None: older firmware"""
    if fw_no(b.status()["firmware"]) < PLAYLIST_FW:
        return None
    pl = playlist_read(b)
    of = {c["id"]: {"name": c["name"] if c["id"] else None, "type": CLIP_TYPES[c["kind"]]} for c in clip_library(b) + clock_library(b)}
    return {"seconds": pl["secs"], "items": [of[i] for i in pl["ids"] if i in of]}


def backup_playlist_set(b, want):
    """name None: the built-in clock. No items: everything"""
    if not want or fw_no(b.status()["firmware"]) < PLAYLIST_FW:
        return
    of = {(CLIP_TYPES[c["kind"]], c["name"]): c["id"] for c in backup_clips(b)} | {("clock", None): 0}
    ids = [of[k] for k in ((i["type"], i["name"]) for i in want["items"]) if k in of]
    pl = playlist_read(b)
    if (pl["secs"], pl["ids"]) != (want["seconds"], ids):
        playlist_set(b, want["seconds"], ids)


def pet_whole(d):
    """a pet as the badge has it (struct pet_state in src/pet.c)"""
    return len(d) == PET_LEN and d[0] == 0x47 and _pet_check(d, 23)


def purse_whole(d):
    """its money (struct purse)"""
    return len(d) == PURSE_LEN and d[0] == 0x24 and _pet_check(d, 1) and purse_of(d)[0] <= 999


def _pet_check(d, at):
    c = 0x96
    for i, v in enumerate(d):
        if i != at:
            c = (c << 1 & 0xFF | c >> 7) ^ v
    return c == d[at]


def purse_of(d):
    """-> ($ it has, $ it owes)"""
    return struct.unpack("<H", d[4:6])[0], d[2]


def pet_age(d):
    """-> (minutes old, minutes it still has to catch up)"""
    return struct.unpack("<II", d[24:32])


def pet_same(a, b):
    """but for how far behind they are"""
    return a[:23] + a[24:28] == b[:23] + b[24:28] and (min(len(a), len(b)) == PET_LEN or a[34:38] + a[40:44] == b[34:38] + b[40:44])


def _pet(b, step, payload=b""):
    r = b.ng_query(bytes([CMD_MISC, MISC_PET, step]) + payload, b"PET")
    if r[3] != step:
        raise RuntimeError("the badge answered out of step")
    st = struct.unpack("b", r[4:5])[0]
    if st:
        raise RuntimeError(f"the badge refused the pet ({st})")
    return bytes(r[8:8 + PET_LEN + (PURSE_LEN if r[6] == PURSE_LEN else 0)]) if r[5] else None


def backup_pet(b):
    """the pet and, from v81, its money; None: there isn't one, or older firmware"""
    return _pet(b, 0) if fw_no(b.status()["firmware"]) >= PET_FW else None


def backup_pet_set(b, want):
    if fw_no(b.status()["firmware"]) < PURSE_FW:
        want = want[:PET_LEN]
    _pet(b, 1, want)
    time.sleep(1.0)
    got = _pet(b, 0)            # on show it has gone on living meanwhile
    (age, behind), (now, _) = pet_age(want), pet_age(got or bytes(PET_LEN))
    money = purse_of(want[PET_LEN:]) if len(want) > PET_LEN else None      # it may have had its allowance
    has = purse_of(got[PET_LEN:]) if money and got else None
    if not got or money and (not has or got[40:44] != want[40:44] or has[1] != money[1] or has[0] < money[0]) or got[21] & want[21] != want[21] or got[1] < want[1] or want[1] and not age <= now <= age + behind + 3:
        raise RuntimeError("the pet on the badge isn't as in the backup, try again")


def backup_settings(b):
    st = b.status()
    out = {k: st[f] for k, (f, _) in BACKUP_SET.items()}
    out["grayscale"] = ("better", "brighter").index(st["grayscale"]) if fw_no(st["firmware"]) >= 53 else None
    pin = b.pin_info()
    return out | {"ble_security": st["ble_security"], "pin": pin[0] if pin else None, "link": b.link()[1]}


def backup_read(b):
    import base64
    import zlib
    enc = lambda d: base64.b64encode(d).decode()
    clips = []
    for c in backup_clips(b):
        print(f"reading '{c['name']}' ...", flush=True)
        data = clip_read(b, c["id"], 0, c["len"])
        if zlib.crc32(data) != c["crc"]:
            sys.exit(f"backup: '{c['name']}' didn't come across right, try again")
        clips.append({"name": c["name"], "type": CLIP_TYPES[c["kind"]],
                      **{k: c[k] for k in ("rot", "frames", "ms", "extra", "src", "crc")}, "data": enc(data)})
    m, pet = messages_raw(b), backup_pet(b)
    return {"format": BACKUP_FORMAT, "version": 1,
            "made": datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="milliseconds").replace("+00:00", "Z"),
            "firmware": b.status()["firmware"], "settings": backup_settings(b),
            "messages": enc(m) if m else None, "texts": enc(store_read(b)), "overlay": enc(overlay_read(b)),
            "overlay_texts": enc(store_read(b, MISC_OVTEXTS, b"OVT")), "clips": clips, "playlist": backup_playlist(b),
            "builtin_clock": builtin_clock(b)[1],
            "pet": enc(pet[:PET_LEN]) if pet else None,
            "pet_money": enc(pet[PET_LEN:]) if pet and len(pet) > PET_LEN else None}


def backup_parse(text):
    """the file's text -> what's in it, as bytes; ValueError says what's wrong with it"""
    import base64
    import zlib
    try:
        j = json.loads(text)
        if j["format"] != BACKUP_FORMAT:
            raise ValueError
    except (ValueError, KeyError, TypeError):
        raise ValueError("it isn't a backup of a badge") from None
    if j["version"] != 1:
        raise ValueError("it's made by a newer version of this tool")

    def dec(v, what):
        try:
            return base64.b64decode(v or "", validate=True)
        except ValueError:
            raise ValueError(f"its {what} are damaged") from None
    out = {"settings": j.get("settings") or {}, "messages": dec(j.get("messages"), "messages") or None,
           "texts": dec(j.get("texts"), "texts"), "overlay": dec(j.get("overlay"), "overlay texts"),
           "overlay_texts": dec(j.get("overlay_texts"), "overlay texts"), "clips": [],
           "pet": dec(j.get("pet"), "pet") or None}
    if out["pet"] and not pet_whole(out["pet"]):
        raise ValueError("its pet is damaged")
    money = dec(j.get("pet_money"), "pet")
    if out["pet"] and money:
        if not purse_whole(money):
            raise ValueError("its pet's money is damaged")
        out["pet"] += money
    m = out["messages"]
    if m and (len(m) < 64 or m[:4] != b"wang" or len(m) > 0x7C00 or len(m) != 64 + sum(struct.unpack(">8H", m[16:32])) * 11):
        raise ValueError("its messages are damaged")
    if max(len(out["texts"]), len(out["overlay_texts"])) > TEXTS_MAX or len(out["overlay"]) > OVERLAY_BLOB_MAX:
        raise ValueError("its texts are damaged")
    p = out["playlist"] = j.get("playlist")
    if p and not (isinstance(p["seconds"], int) and 3 <= p["seconds"] <= 3600 and len(p["items"]) <= PLAYLIST_MAX
                  and all(i["type"] in CLIP_TYPES and "name" in i for i in p["items"])):
        raise ValueError("its playlist is damaged")
    # was the built-in clock there? Older backups don't say: it stays as it is, but for a playlist with it
    on = j.get("builtin_clock")
    out["builtin"] = True if p and any(i["name"] is None for i in p["items"]) else on if isinstance(on, bool) else None
    for c in j.get("clips") or []:
        data = dec(c["data"], "clips")
        if c["type"] not in CLIP_TYPES or zlib.crc32(data) != c["crc"] or c["rot"] not in (0, 90, 180, 270) \
                or not clip_whole(data[:max(0, len(data) - c["extra"] - c["src"])], c["frames"]):
            raise ValueError(f"'{c['name']}' in it is damaged")
        out["clips"].append(dict(c, kind=CLIP_TYPES.index(c["type"]), len=len(data), data=data))
    return out


def backup_plan(have, want):
    """Clips and clocks each have an order, and new ones go last: the first ones
    that are as in the backup stay, the rest goes and is uploaded -> (keep, drop, add)"""
    same = lambda x, y: all(x[k] == y[k] for k in ("name", "kind", "rot", "frames", "ms", "extra", "src", "crc", "len"))
    keep, drop, add = [], [], []
    for kind in (CLIP_KIND_CLIP, CLIP_KIND_CLOCK):
        h, w = [c for c in have if c["kind"] == kind], [c for c in want if c["kind"] == kind]
        n = 0
        while n < min(len(h), len(w)) and same(h[n], w[n]):
            n += 1
        keep += h[:n]
        drop += h[n:]
        add += w[n:]
    return keep, drop, add


def backup_set(b, want):
    """the settings -> whether the badge has to restart for them"""
    usb = not isinstance(b, BleBadge)

    def differ():
        now = backup_settings(b)
        return [k for k, v in want.items() if v is not None and now.get(k) is not None and now[k] != v
                and (usb or k not in ("pin", "ble_security"))], now
    todo, was = differ()
    for k in todo:
        if k in BACKUP_SET:
            b.ng(BACKUP_SET[k][1](want[k]))
            time.sleep(0.2)
    if "link" in todo:
        res = b.link(want["link"])[0]
        if res != 0:
            raise RuntimeError(f"the badge refused the Bluetooth link settings: {res}")
    if set(todo) - {"pin", "ble_security"}:
        b.save()
    if "pin" in todo:           # the badge saves these two itself
        b.ng(bytes([CMD_MISC, MISC_PIN]) + struct.pack("<I", want["pin"]))
        time.sleep(1.0)
    if "ble_security" in todo:
        b.ng(bytes([CMD_MISC, MISC_SECURITY, int(want["ble_security"])]))
        time.sleep(1.0)
    left, now = differ()
    if left:
        raise RuntimeError("the badge didn't take " + ", ".join(left).replace("_", " "))
    return bool({"ble_name", "ble_always_on"} & set(todo)) or was["link"]["tx_dbm"] != now["link"]["tx_dbm"]


def backup_need(b):
    b.need_custom()
    if fw_no(b.status()["firmware"]) < 44:
        sys.exit("this needs the 4bit-fw firmware, v44 or later")


def cmd_backup(a):
    path = a.file or f"badge-backup-{datetime.date.today()}.json"
    if os.path.exists(path):
        sys.exit(f"backup: {path} is there already, give another name")
    b = open_one(a)
    backup_need(b)
    d = backup_read(b)
    b.close()
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(d, f, indent=1, ensure_ascii=False)
    n = sum(c["type"] == "clock" for c in d["clips"])
    print(f"{len(d['clips']) - n} clips, {n} clocks, messages, overlay{', settings and Pet Blob' if d['pet'] else ' and settings'} -> {path}")
    print("the Bluetooth PIN is in it, so keep it to yourself" if d["settings"]["pin"] is not None
          else "without the PIN: that can only be read over USB")


def cmd_restore(a):
    try:
        with open(a.file, encoding="utf-8") as f:
            d = backup_parse(f.read())
    except (OSError, ValueError, KeyError, TypeError) as e:
        sys.exit(f"restore: {a.file}: {e}")
    parts = a.only or BACKUP_PARTS
    b = open_one(a)
    backup_need(b)
    pet = d["pet"] if "pet" in parts else None
    if a.only and "pet" in parts and not pet:
        sys.exit("restore: there's no pet in the backup")
    if pet and fw_no(b.status()["firmware"]) < PET_FW:
        if a.only:
            sys.exit(f"restore: the pet needs firmware v{PET_FW} or later")
        print(f"Pet Blob is left out: that needs firmware v{PET_FW} or later")
        pet = None
    if pet and not a.yes:
        now = backup_pet(b)
        if now and not pet_same(now, pet):
            print("the pet on the badge is replaced by the one in the backup")
            if input("go on? [y/N] ").strip().lower() not in ("y", "yes"):
                sys.exit("nothing was changed")
    if "clips" in parts:
        space, (keep, drop, add) = clip_space(b), backup_plan(backup_clips(b), d["clips"])
        need = sum(clip_blocks(c["len"]) for c in keep + add)
        if need > space["blocks"]:
            sys.exit(f"restore: the clips take {need * 4} KB, and the badge has {space['blocks'] * 4}")
        if space["version"] < 4 and any(c["src"] and c["frames"] == 1 for c in d["clips"]):
            sys.exit("restore: scripts need firmware v49 or later")
        gone = [c["name"] for c in drop if not any(o["kind"] == c["kind"] and o["name"] == c["name"] for o in add)]
        if gone and not a.yes:
            print("not in the backup, so removed from the badge: " + ", ".join(gone))
            if input("go on? [y/N] ").strip().lower() not in ("y", "yes"):
                sys.exit("nothing was changed")
        for c in drop:
            st, _ = _uclip(b, 3, bytes([c["id"]]))
            if st:
                sys.exit(f"restore: removing '{c['name']}' failed ({st})")
        for c in add:
            clip_send(b, c["data"], c["frames"], c["ms"], c["name"], c["extra"], c["src"], c["kind"], c["rot"])
        if any(backup_plan(backup_clips(b), d["clips"])[1:]):
            sys.exit("restore: the clips on the badge aren't as in the backup, try again")
        if d["builtin"] is not None and space["version"] >= BUILTIN_SPACE and builtin_clock(b)[1] != d["builtin"]:
            builtin_clock_set(b, d["builtin"])
        backup_playlist_set(b, d["playlist"])
        print(f"clips and clocks: {len(keep)} were there already, {len(add)} written")
    if "messages" in parts and d["messages"]:
        m = d["messages"]

        def same():             # but for the time they were sent
            got = messages_raw(b)
            return bool(got) and got[:38] + got[44:] == m[:38] + m[44:]
        if not same():
            t = time.localtime()
            year = t.tm_year & 0xFF if isinstance(b, BleBadge) else t.tm_year % 100
            b.upload_raw((m[:38] + bytes([year, *t[1:6]]) + m[44:]).ljust(128, b"\0"))   # the badge waits for more than the header
            time.sleep(1.0)
            if not same():
                sys.exit("restore: the messages on the badge aren't as in the backup, try again")
        if d["texts"]:
            store_write(b, d["texts"])
        else:
            _texts(b, 5)
        print("messages: as in the backup")
    if "overlay" in parts:
        if overlay_read(b) != d["overlay"]:
            b.ng(bytes([CMD_MISC, MISC_OVERLAY]) + d["overlay"])
            time.sleep(1.0)
            if overlay_read(b) != d["overlay"]:
                sys.exit("restore: the overlay on the badge isn't as in the backup, try again")
        if d["overlay_texts"]:
            store_write(b, d["overlay_texts"], MISC_OVTEXTS, b"OVT")
        else:
            _texts(b, 5, b"", MISC_OVTEXTS, b"OVT")
        print("overlay: as in the backup")
    if pet:
        backup_pet_set(b, pet)
        print("Pet Blob: as in the backup, and it goes on from there")
    if "settings" in parts:
        restart = backup_set(b, d["settings"])
        print("settings: as in the backup" + (" (but the PIN: that needs USB)" if isinstance(b, BleBadge) else ""))
        if restart:
            reboot_and_restore_time(b)
            return
    b.close()


def cmd_forget(a):
    b = open_usb_pin(a)
    b.ng(bytes([CMD_MISC, MISC_FORGET_BONDS]))
    time.sleep(1.0)
    n = b.pin_info()[2]
    b.close()
    print(f"pairings removed ({n} left); remove the badge on those devices too")


def pick_ble_address(a):
    ble = getattr(a, "ble", None) or "scan"
    if ble != "scan":
        return ble_address(ble)
    found = ble_scan()
    if not found:
        sys.exit("no badge found over Bluetooth (switched on? Bluetooth always-on or BT mode?)")
    for i, (addr, name, rssi) in enumerate(found):
        print(f"#{i}  {addr}  {name or '(no name)'}  {rssi} dBm")
    pick = int(input("which one? ")) if len(found) > 1 else 0
    return found[pick][0]


def winrt_pairing(address):
    if sys.platform != "win32":
        sys.exit("pair/unpair is for Windows; on Linux: bluetoothctl, 'pair ADDR', "
                 "then type the PIN")
    from winrt.windows.devices.bluetooth import BluetoothLEDevice
    dev = BluetoothLEDevice.from_bluetooth_address_async(int(address.replace(":", ""), 16))
    return dev


def winrt_is_paired(address):
    async def run():
        dev = await winrt_pairing(address)
        if dev is None:
            return False
        try:
            return dev.device_information.pairing.is_paired
        finally:
            dev.close()
    return asyncio.run(run())


def cmd_pair(a):
    """Pair this PC with a badge that has security on. The badge asks for
    pairing as soon as something connects, and Windows answers with its own
    "Add device" notification, where you type the PIN. Typing it through
    WinRT from here collided with that notification, so this connects to
    bring it up and stays connected until Windows reports the pairing: if
    the link is gone by the time you click, Windows says "connection error"."""
    from bleak import BleakClient
    address = pick_ble_address(a)
    if winrt_is_paired(address):
        print("already paired (after a PIN change: 'badgetool.py unpair' first)")
        return

    async def run():
        async with BleakClient(address, timeout=15) as c:
            print("Windows shows an 'Add device' notification for the badge now: click it and type\n"
                  "the PIN ('badgetool.py pin' over USB shows it, the badge's Connect menu, BT Pairing, too).\n"
                  "Waiting up to 2 minutes ...")
            for _ in range(60):
                dev = await winrt_pairing(address)
                try:
                    if dev is not None and dev.device_information.pairing.is_paired:
                        return True
                finally:
                    if dev is not None:
                        dev.close()
                if not c.is_connected:
                    break
                await asyncio.sleep(2)
        return False
    print(f"connecting to {address} ...")
    if asyncio.run(run()):
        print("paired; this PC can now use --ble with this badge")
    else:
        sys.exit("not paired; no notification? Settings > Bluetooth > Add device also works")


def cmd_unpair(a):
    address = pick_ble_address(a)

    async def run():
        dev = await winrt_pairing(address)
        if dev is None:
            raise RuntimeError(f"{address} not known to Windows")
        try:
            if not dev.device_information.pairing.is_paired:
                return None
            return (await dev.device_information.pairing.unpair_async()).status
        finally:
            dev.close()

    status = asyncio.run(run())
    print("not paired" if status is None else f"unpaired ({status})")


def preview_blocks(data, width=None):
    """ASCII preview of 11-byte blocks (first `width` columns)."""
    n = len(data) // 11
    cols = n * 8 if width is None else min(width, n * 8)
    for r in range(ROWS):
        print("".join("#" if data[(x // 8) * 11 + r] & (0x80 >> (x % 8)) else "."
                      for x in range(cols)))


# ------------------------------------------------------------ reading back
# The badge keeps the messages as pixels; firmware v38+ can send them back
# (misc 14) and keeps the texts they were made from (misc 15), with a CRC of
# each message's pixels, so a reader can tell whether the text still fits
# (another app may have changed the messages since). The texts format is
# ours; the badge doesn't look inside:
#   'B' 'T' 1 n, then per slot: crc32 u32 (of the slot's 11-byte blocks),
#   kind u8 (0 = not text: a picture, 1 = text), font: len u8 + ASCII,
#   text: len u16 + UTF-8

MISC_SLOTS, MISC_TEXTS = 14, 15
MISC_OVREAD, MISC_OVTEXTS = 16, 17      # firmware v40+: the overlay read back, and its texts
TEXTS_MAX = 4096 - 16


def texts_blob(entries):
    """entries: per uploaded slot (data, text or None, font)"""
    import zlib
    out = bytearray(b"BT\x01" + bytes([len(entries)]))
    for data, text, font in entries:
        t = (text or "").encode("utf-8")
        f = (font or "").encode("ascii")
        out += struct.pack("<IB", zlib.crc32(data) & 0xFFFFFFFF, 1 if text is not None else 0)
        out += bytes([len(f)]) + f + struct.pack("<H", len(t)) + t
    return bytes(out)


def texts_parse(blob):
    """-> list of (crc, text or None, font); [] if it isn't ours"""
    if len(blob) < 4 or blob[:3] != b"BT\x01":
        return []
    out, i = [], 4
    try:
        for _ in range(blob[3]):
            crc, kind = struct.unpack_from("<IB", blob, i)
            i += 5
            f = blob[i + 1:i + 1 + blob[i]].decode("ascii")
            i += 1 + blob[i]
            n = struct.unpack_from("<H", blob, i)[0]
            t = blob[i + 2:i + 2 + n].decode("utf-8")
            i += 2 + n
            out.append((crc, t if kind == 1 else None, f))
    except (struct.error, IndexError, UnicodeDecodeError):
        return []
    return out


def _texts(b, step, payload=b"", misc=MISC_TEXTS, tag=b"TXT"):
    r = b.ng_query(bytes([CMD_MISC, misc, step]) + payload, tag)
    if r[3] != step:
        raise RuntimeError("the badge answered out of step")
    return struct.unpack("b", r[4:5])[0], r


def store_write(b, blob, misc=MISC_TEXTS, tag=b"TXT"):
    """write one of the badge's text stores (misc 15 or 17); raises if refused"""
    import zlib
    st, _ = _texts(b, 0, struct.pack("<H", len(blob)), misc, tag)
    if st:
        raise RuntimeError(st)
    padded = blob + b"\0" * (-len(blob) % 4)
    k = piece_of(b)
    for off in range(0, len(padded), k):
        st, _ = _texts(b, 1, struct.pack("<H", off) + padded[off:off + k], misc, tag)
        if st:
            raise RuntimeError(st)
    st, _ = _texts(b, 2, struct.pack("<I", zlib.crc32(blob) & 0xFFFFFFFF), misc, tag)
    if st:
        raise RuntimeError(st)


def store_read(b, misc=MISC_TEXTS, tag=b"TXT"):
    """-> the bytes in one of the text stores, b"" if none"""
    st, r = _texts(b, 4, b"", misc, tag)
    if st:
        return b""
    n = struct.unpack_from("<H", r, 5)[0]
    blob = b""
    while len(blob) < n:
        k = min(56, n - len(blob))
        st, r = _texts(b, 3, struct.pack("<HB", len(blob), k), misc, tag)
        if st:
            return b""
        blob += r[5:5 + k]
    return blob


# The overlay's texts (misc 17): 'B' 'O' 1, crc32 u32 of the overlay blob
# they go with, n, then per item: kind u8 (1 = text), font (len u8 + ASCII),
# text (len u16 + UTF-8). Positions and outlines are in the blob itself.
def ovtexts_blob(ov_blob, items):
    import zlib
    out = bytearray(b"BO\x01") + struct.pack("<I", zlib.crc32(ov_blob) & 0xFFFFFFFF)
    out.append(len(items))
    for text, font in items:
        t, f = (text or "").encode("utf-8"), (font or "").encode("ascii")
        out += bytes([1 if text is not None else 0, len(f)]) + f + struct.pack("<H", len(t)) + t
    return bytes(out)


def ovtexts_parse(blob):
    """-> (crc, [(text or None, font)]) or None"""
    if len(blob) < 8 or blob[:3] != b"BO\x01":
        return None
    try:
        crc = struct.unpack_from("<I", blob, 3)[0]
        out, i = [], 8
        for _ in range(blob[7]):
            kind, fl = blob[i], blob[i + 1]
            f = blob[i + 2:i + 2 + fl].decode("ascii")
            i += 2 + fl
            n = struct.unpack_from("<H", blob, i)[0]
            t = blob[i + 2:i + 2 + n].decode("utf-8")
            i += 2 + n
            out.append((t if kind == 1 else None, f))
        return crc, out
    except (struct.error, IndexError, UnicodeDecodeError):
        return None


# the firmware's own overlay (v57+, ov_default in src/main.c): no texts are kept for it
OV_DEFAULT = ("qr.ax/badge", "mini", 0, 0, False, 8)     # text, font, x, y, outline, every


def overlay_known(blob, kept):
    """the kept texts if they go with this overlay, else None"""
    import zlib
    text, font, x, y, outline, every = OV_DEFAULT
    if blob == overlay_blob([overlay_item(text, font)], every, [(x, y, outline)]):
        return [(text, font)]
    return kept[1] if kept and kept[0] == zlib.crc32(blob) and len(kept[1]) == blob[1] else None


def overlay_read(b):
    """-> the overlay blob on the badge (b"" if none)"""
    r = b.ng_query(bytes([CMD_MISC, MISC_OVREAD, 0, 56]), b"OVL")
    if r[4]:
        return b""
    n = r[5]
    blob = r[8:8 + min(56, n)]
    while len(blob) < n:
        r = b.ng_query(bytes([CMD_MISC, MISC_OVREAD, len(blob), 56]), b"OVL")
        blob += r[8:8 + min(56, n - len(blob))]
    return bytes(blob)


def overlay_parse(blob):
    """the blob -> (every, [(x, y, outline, (w, h, segs))])"""
    every, n, i, items = blob[0], blob[1], 2, []
    for _ in range(n):
        x, y = struct.unpack_from("bb", blob, i)
        fl, w, h, ns = blob[i + 2:i + 6]
        i += 6
        segs = []
        for _ in range(ns):
            t, sx, sy = blob[i:i + 3]
            i += 3
            cols = None
            if t == 0:
                nc = blob[i]
                cols = list(struct.unpack_from(f"<{nc}H", blob, i + 1))
                i += 1 + 2 * nc
            segs.append((t, sx, sy, cols))
        items.append((x, y, bool(fl & 1), (w, h, segs)))
    return every, items


def texts_save(b, entries):
    """Keep the texts on the badge after an upload; quietly skipped on
    firmware without it (or another kind of badge)."""
    import zlib
    if getattr(b, "kind", None) != "custom":
        return
    blob = texts_blob(entries)
    if len(blob) > TEXTS_MAX:
        print("(the texts are too long to keep on the badge; reading back will "
              "show them as pictures)")
        return
    try:
        time.sleep(0.3)         # let the badge finish saving the messages
        st, _ = _texts(b, 0, struct.pack("<H", len(blob)))
        if st:
            raise RuntimeError(st)
        padded = blob + b"\0" * (-len(blob) % 4)
        for off in range(0, len(padded), 128):
            st, _ = _texts(b, 1, struct.pack("<H", off) + padded[off:off + 128])
            if st:
                raise RuntimeError(st)
        st, _ = _texts(b, 2, struct.pack("<I", zlib.crc32(blob) & 0xFFFFFFFF))
        if st:
            raise RuntimeError(st)
    except Exception:
        print("(the texts weren't kept on the badge: firmware v38 or later "
              "keeps them for reading back)")


def slots_read(b):
    """-> list of 8 dicts (data, mode, speed, blink, border) or None per slot,
    or None if no messages are stored"""
    def get(off, n):
        out = b""
        while n > 0:
            k = min(56, n)
            r = b.ng_query(bytes([CMD_MISC, MISC_SLOTS]) + struct.pack("<HB", off, k), b"SLT")
            if r[4]:
                raise RuntimeError(f"the badge refused the read ({struct.unpack('b', r[4:5])[0]})")
            out += r[5:5 + k]
            off += k
            n -= k
        return out
    hdr = get(0, 64)
    if hdr[:4] != b"wang":
        return None
    slots, off = [], 64
    for i in range(8):
        groups = hdr[16 + 2 * i] << 8 | hdr[17 + 2 * i]
        if not groups:
            slots.append(None)
            continue
        slots.append({"data": get(off, groups * 11), "mode": hdr[8 + i] & 0x0F,
                      "speed": hdr[8 + i] >> 4, "blink": bool(hdr[6] >> i & 1),
                      "border": bool(hdr[7] >> i & 1)})
        off += groups * 11
    return slots


def texts_read(b):
    st, r = _texts(b, 4)
    if st:
        return []
    n = struct.unpack_from("<H", r, 5)[0]
    blob = b""
    while len(blob) < n:
        k = min(56, n - len(blob))
        st, r = _texts(b, 3, struct.pack("<HB", len(blob), k))
        if st:
            return []
        blob += r[5:5 + k]
    return texts_parse(blob)


def blocks_pixels(data):
    """11-byte blocks -> the '#'/'.' rows toml 'pixels' takes, every column"""
    n = len(data) // 11
    return ["".join("#" if data[(x // 8) * 11 + r] & (0x80 >> (x % 8)) else "."
                    for x in range(n * 8)) for r in range(ROWS)]


def cmd_read(a):
    import zlib
    b = open_one(a)
    try:
        slots = slots_read(b)
    except Exception:
        b.close()
        sys.exit("read: the badge didn't answer (firmware v38 or later reads back)")
    texts = texts_read(b) if slots else []
    b.close()
    if not slots or not any(slots):
        print("no messages stored")
        return
    toml = []
    for i, sl in enumerate(slots):
        if not sl:
            continue
        mode = SLOT_MODES[sl["mode"]] if sl["mode"] < len(SLOT_MODES) else str(sl["mode"])
        extra = (", blink" if sl["blink"] else "") + (", border" if sl["border"] else "")
        known = texts[i] if i < len(texts) else None
        text = known[1] if known and known[0] == zlib.crc32(sl["data"]) & 0xFFFFFFFF else None
        font = known[2] if text is not None else None
        head = f"slot {i + 1}: {mode}, speed {sl['speed']}{extra}"
        m = [f'mode = "{mode}"', f"speed = {sl['speed']}"]
        if sl["blink"]:
            m.append("blink = true")
        if sl["border"]:
            m.append("border = true")
        if text is not None:
            print(f"{head}, font {font}: {text!r}")
            m.insert(0, "text = " + json.dumps(text, ensure_ascii=False))
            if font and font != "thin":
                m.append(f'font = "{font}"')
        else:
            print(f"{head} (pixels{'' if not texts else ', not from a known text'}):")
            px = blocks_pixels(sl["data"])
            for r in px:
                print("  " + r[:88])
            m.insert(0, "pixels = \'\'\'\n" + "\n".join(px) + "\n\'\'\'")
            m.insert(1, "center = false")
        toml.append("[[message]]\n" + "\n".join(m) + "\n")
    if a.toml:
        with open(a.toml, "w", encoding="utf-8") as f:
            f.write("\n".join(toml))
        print(f"written to {a.toml} (badgetool.py upload {a.toml} sends it back)")


def cmd_text(a):
    """Render with the Badge Magic app font and upload, like the app does.
    Works over USB HID and Bluetooth; replaces all slots."""
    if not 1 <= len(a.messages) <= 8:
        sys.exit("1 to 8 messages")
    slots = [make_slot(text_blocks(m, a.font), a.mode, a.speed, a.blink, a.border)
             for m in a.messages]
    preview_blocks(slots[0]["data"], 88)
    if getattr(a, "preview", False):
        return
    b = open_one(a)
    b.upload_slots(slots)
    texts_save(b, [(sl["data"], m, a.font) for sl, m in zip(slots, a.messages)])
    b.close()
    via = ("Bluetooth" if isinstance(b, BleBadge)
           else "USB serial" if isinstance(b, SerialBadge) else "USB")
    print(f"uploaded {len(slots)} message(s) over {via} "
          f"({sum(sl['groups'] for sl in slots) * 8} px wide in total, mode {a.mode}, speed {a.speed})")


def toml_speed(m, path):
    sp = m.get("speed", 4)
    if not isinstance(sp, int) or not 0 <= sp <= 7:
        raise ValueError(f"{path}: speed must be 0-7, got {sp!r} (message {m.get('text', '')!r})")
    return sp


def toml_data(m, path, font):
    """A message's 11-byte blocks: its text, `image = "pic.png"` (path relative to
    the toml file; dark = lit, `invert = true` for light, centred like 'image'), or
    `pixels`, the picture drawn right in the file: one line per row, '#' lit, any
    other character dark, up to 11 rows (fewer are centred vertically)."""
    if "pixels" in m:
        lines = str(m["pixels"]).split("\n")
        while lines and not lines[-1].strip():  # the newline before the closing '''
            lines.pop()
        if not 1 <= len(lines) <= ROWS:
            raise ValueError(f"{path}: pixels needs 1 to {ROWS} rows, got {len(lines)}")
        w = max(len(l) for l in lines)
        img = [[c == "#" for c in l.ljust(w)] for l in lines]
        top = (ROWS - len(img)) // 2
        img = [[False] * w] * top + img + [[False] * w] * (ROWS - len(img) - top)
        # center = false: exactly these columns (as 'read --toml' writes them)
        return to_column_groups(img, bool(m.get("center", True)))[0]
    if "image" in m:
        pic = os.path.join(os.path.dirname(os.path.abspath(path)), m["image"])
        if not os.path.exists(pic):
            raise ValueError(f"{path}: image not found: {m['image']}")
        return to_column_groups(load_image(pic, bool(m.get("invert", False))))[0]
    return text_blocks(m.get("text", ""), font)


def cmd_upload(a):
    """badgemagic-style config.toml: [[message]] text/mode/speed/blink/border.
    Rendered like 'text' (thin font by default), so it works over USB and BLE.
    A message can hold an image instead of text (see toml_data)."""
    # utf-8-sig: PowerShell writes UTF-8 with a BOM, which tomllib rejects
    with open(a.file, encoding="utf-8-sig") as f:
        cfg = tomllib.loads(f.read())
    msgs = cfg.get("message", [])
    if not 1 <= len(msgs) <= 8:
        sys.exit(f"{a.file}: needs 1 to 8 [[message]] blocks")
    for m in msgs:      # a message may name its own font (as 'read --toml' writes)
        if m.get("font", "thin") not in FONTS:
            sys.exit(f"{a.file}: unknown font {m['font']!r} ({', '.join(FONTS)})")
    slots = [make_slot(toml_data(m, a.file, m.get("font", getattr(a, "font", "thin"))),
                       m.get("mode", "left"),
                       toml_speed(m, a.file), bool(m.get("blink", False)),
                       bool(m.get("border", False))) for m in msgs]
    b = open_one(a)
    b.upload_slots(slots)
    texts_save(b, [(sl["data"],
                    m.get("text", "") if "pixels" not in m and "image" not in m else None,
                    m.get("font", getattr(a, "font", "thin")))
                   for sl, m in zip(slots, msgs)])
    b.close()
    via = ("Bluetooth" if isinstance(b, BleBadge)
           else "USB serial" if isinstance(b, SerialBadge) else "USB")
    print(f"uploaded {len(slots)} slot(s) from {os.path.basename(a.file)} over {via}")


def cmd_image(a):
    img = load_image(a.file, a.invert)
    preview(img)
    if a.preview:
        return
    b = open_one(a)
    b.upload_bitmap(img)
    b.close()
    print("image uploaded to slot 1 (replaces all slots)")


def cmd_stream(a):
    b = open_one(a)
    if a.what == "off":
        b.ng(bytes([CMD_STREAM_SET, 1]))
        print("streaming off")
    else:
        if a.what == "white":
            cols = [0x7FF] * COLS
        else:
            img = load_image(a.what, a.invert)
            preview(img)
            cols = cols_from_image(img)
        b.ng(bytes([CMD_STREAM_SET, 0]))
        time.sleep(0.05)
        b.ng(bytes([CMD_STREAM_BM]) + b"".join(struct.pack("<H", c & 0x7FF) for c in cols))
        print("showing it now; 'badgetool.py stream off' goes back")
    b.close()


def cmd_reset(a):
    b = open_one(a)
    reboot_and_restore_time(b)


def cmd_off(a):
    b = open_one(a)
    b.ng(bytes([CMD_POWER, 0]))
    b.close()
    print("badge switched off (top button switches it on)")


def cmd_flash(a):
    fw = FIRMWARE.get(a.firmware, a.firmware)
    if not os.path.exists(fw):
        sys.exit("firmware not found: " + fw)
    if not WCHISP:
        sys.exit("wchisp not found: get it from https://github.com/ch32-rs/wchisp/releases "
                 "and put it in tools/ or on your PATH")
    print("Put the badge in ISP mode. Patched firmware: hold the button nearest USB for 2-3 s.")
    print("Factory firmware: power it up from nothing with that button held (see README, Flashing).")
    print("Waiting up to 5 minutes ...")
    end = time.time() + 300
    while time.time() < end:
        r = subprocess.run([WCHISP, "probe"], capture_output=True, text=True)
        if "Device #" in r.stdout + r.stderr:
            break
        time.sleep(0.4)
    else:
        sys.exit("timed out")
    # Factory badges ship with read-out protection on and debug off. 'config reset'
    # writes WCH's default option bytes (unprotected, debug enabled, reset pin on)
    # so the flash write and verify are allowed; nothing else on the chip changes.
    # Not on a micro-USB badge: it has LEDs on the reset pin, and would restart for ever.
    with open(fw, "rb") as f:
        micro = b"4bit-fw board micro-usb" in f.read() or re.search("micro-?usb", os.path.basename(fw), re.I)
    if not micro:
        subprocess.run([WCHISP, "config", "reset"])
    r = subprocess.run([WCHISP, "flash", fw])
    if r.returncode != 0:
        sys.exit("flash failed" + (": the first install on a micro-USB badge has to be made with the web app, "
                                   "https://johsoderi.github.io/badgemagic-firmware/" if micro else ""))
    print("flashed; setting the clock once it is back ...")
    if wait_for_custom():
        b = Badge(next(x for x in find_badges() if x["kind"] == "custom"))
        b.set_time()
        b.close()
        print("done")


# ---------------------------------------------------------------- menu

def pick_channel():
    """Menu start: choose how to talk to the badge and which badge."""
    while True:
        print("\nHow do you want to talk to the badge?")
        print(" 1  USB HID")
        print(" 2  USB serial (COM port / ttyACM)")
        print(" 3  Bluetooth")
        print(" q  quit")
        c = input("> ").strip().lower()
        if c in ("q", ""):
            return False
        if c == "1":
            badges = find_badges()
            if not badges:
                print("no badge on USB - plug one in (switched on) and try again")
                continue
            cmd_list(ns())
            return True
        if c == "2":
            ports = find_serial_ports()
            if not ports:
                print("no badge serial port - plugged in? (needs pyserial: pip install pyserial)")
                continue
            for i, port in enumerate(ports):
                print(f"#{i}  {port}")
            pick = input("which one? ").strip() if len(ports) > 1 else "0"
            try:
                port = ports[int(pick or 0)]
                SerialBadge(port).close()  # fail here, not in the first command
            except (ValueError, IndexError):
                continue
            except RuntimeError as e:
                print(e)
                continue
            SESSION["serial"] = port
            print("using", port)
            return True
        if c == "3":
            print(" 1  scan for badges")
            print(" 2  enter address or chip UID")
            how = input("> ").strip()
            try:
                if how == "1":
                    print("scanning 6 s ...")
                    found = ble_scan()
                    if not found:
                        print("nothing found - is the badge on, with Bluetooth always-on or in BT mode?")
                        continue
                    for i, (addr, name, rssi) in enumerate(found):
                        print(f"#{i}  {addr}  {name or '(no name)'}  {rssi} dBm")
                    pick = input("which one? ").strip() or "0"
                    addr = found[int(pick)][0]
                elif how == "2":
                    addr = ble_address(input("address or UID: ").strip())
                else:
                    continue
                SESSION["ble"] = BleBadge(addr, keep=True)
                print("connected - while this menu is open the badge stays connected and is "
                      "invisible to other devices (phone app, other scans)")
                return True
            except SystemExit as e:
                print(e)
            except Exception as e:
                print("could not connect:", e)


def menu_upload():
    path = os.path.join(HERE, "config.toml")
    if not os.path.exists(path):
        print(f"{path} is missing; it comes with the repo (eight example messages)")
        return
    cmd_upload(ns(file=path, font="thin"))


def menu_text():
    msgs = [m for m in iter(lambda: input("slot text (empty = done): "), "")][:8]
    if not msgs:
        return
    mode = input(f"mode [{'/'.join(SLOT_MODES)}] (enter = left): ").strip() or "left"
    speed = input("speed 0-7 (enter = 4): ").strip() or "4"
    font = input("font thin/app/blocky/slim/4x6/dandy/mini/fit (enter = thin): ").strip() or "thin"
    cmd_text(ns(messages=msgs, mode=mode, speed=int(speed), font=font,
                blink=input("blink? y/N: ").strip().lower() == "y",
                border=input("border? y/N: ").strip().lower() == "y"))


def menu_slot():
    b = open_one(ns())
    try:
        _, filled = b.show_slot()
    except RuntimeError as e:
        print(e if "no reply" not in str(e) else "this needs firmware 1.5.0 or later ('flash firmware')")
        return
    finally:
        b.close()
    if not filled:
        print("no slots filled yet - upload something first")
        return
    have = [str(i + 1) for i in filled]
    cmd_slot(ns(n=int(ask(f"which slot ({', '.join(have)}): ", have))))


def menu_image(live=False):
    path = input("image path: ").strip('" ')
    invert = input("light pixels light up instead of dark ones? y/N: ").strip().lower() == "y"
    if live:
        cmd_stream(ns(what=path, invert=invert))
    else:
        cmd_image(ns(file=path, invert=invert, preview=False))


def menu_link():
    keep = dict(preset=None, interval=None, latency=None, timeout=None, adv=None, tx=None)
    cmd_link(ns(**keep))  # show what is set and what the client granted
    c = ask("\nfast (7.5 ms) / default / saver (50-100 ms) / custom, or enter to keep: ",
            ("fast", "default", "saver", "custom", ""))
    if c in ("fast", "default", "saver"):
        cmd_link(ns(**{**keep, "preset": c}))
    elif c == "custom":
        b = open_one(ns())
        try:
            cur = b.link()[1]
        finally:
            b.close()
        v = dict(cur)

        def field(label, now, rule, parse):
            """Ask until the answer parses; enter keeps the current value."""
            while True:
                t = input(f"\n{label}\n  now {now}; allowed: {rule}\n  new value (enter = keep): ").strip()
                if not t:
                    return None
                try:
                    return parse(t)
                except ValueError as e:
                    print("  " + str(e))

        def ms(u, step):
            return f"{u * step:.3f}".rstrip("0").rstrip(".")

        print("\nOne value or min-max for the intervals. Enter keeps a value as it is.")
        r = field("Connection interval (ms)", f"{ms(v['conn_min'], 1.25)}-{ms(v['conn_max'], 1.25)} ms",
                  _range_text("interval"), lambda t: _range_steps(t, "interval"))
        if r:
            v["conn_min"], v["conn_max"] = r
        r = field("Latency (connection events the badge may skip)", str(v["latency"]),
                  _range_text("latency"), lambda t: _steps(t, "latency"))
        if r is not None:
            v["latency"] = r
        need = (1 + v["latency"]) * v["conn_max"] * 2.5 / 1000  # seconds

        def timeout(t):
            u = _steps(t, "timeout")
            if u * 4 <= (1 + v["latency"]) * v["conn_max"]:
                raise ValueError(f"supervision timeout: has to be longer than {need:g} s "
                                 "with this interval and latency")
            return u
        r = field("Supervision timeout (s)", f"{v['timeout'] / 100:g} s",
                  _range_text("timeout") + f", and longer than {need:g} s with this interval and latency",
                  timeout)
        if r is not None:
            v["timeout"] = r
        r = field("Advertising interval (ms)", f"{ms(v['adv_min'], 0.625)}-{ms(v['adv_max'], 0.625)} ms",
                  _range_text("adv"), lambda t: _range_steps(t, "adv"))
        if r:
            v["adv_min"], v["adv_max"] = r

        def tx(t):
            try:
                d = int(t.lstrip("+"))
            except ValueError:
                raise ValueError(f"radio power: '{t}' is not a whole number of dBm") from None
            if d not in TX_LEVELS:
                raise ValueError("radio power: not one of the radio's steps")
            return d
        r = field("Radio power (dBm)", f"{v['tx_dbm']:+d} dBm",
                  "one of " + " ".join(map(str, TX_LEVELS)), tx)
        if r is not None:
            v["tx_dbm"] = r
        err = link_check(v)
        if err:  # a timeout kept from before can be too short for a new interval
            print("\nnot set: " + err)
            return
        cmd_link(ns(**keep, _values=v))


def menu_flash():
    v = input("build (normal / pb6) or the path to a .bin file: ").strip().strip('"')
    if v:
        cmd_flash(ns(firmware=v))


def menu_pin():
    if SESSION["ble"] is not None:
        print("the PIN can only be shown or changed over USB")
        return
    new = input("new 6-digit PIN, 'random', or enter to just show it: ").strip().lower()
    cmd_pin(ns(pin=new or None))


def menu_pairing(fn):
    """pair/unpair open their own Bluetooth link, which can't coexist with the
    menu's: drop the menu's link for the duration and connect again after."""
    s = SESSION["ble"]
    if s is not None:
        s.close(force=True)
    try:
        fn(ns(ble=s.address if s is not None else "scan"))
    finally:
        if s is not None:
            SESSION["ble"] = BleBadge(s.address, keep=True)


def menu():
    if not pick_channel():
        return
    try:
        _menu()
    finally:
        if SESSION["ble"] is not None:
            SESSION["ble"].close(force=True)


def _menu():
    on_off = ("on", "off")
    # a str entry is a heading; every other entry is (label, action)
    items = [
        "Info",
        ("status", lambda: cmd_status(ns())),
        ("battery (live, Ctrl+C to stop)", lambda: cmd_battery(ns(watch=2))),
        ("set clock to PC time", lambda: cmd_time(ns())),
        "Slots and pictures",
        ("show slot N now", menu_slot),
        ("upload text (replaces all slots)", menu_text),
        ("upload config.toml", menu_upload),
        ("upload image (replaces all slots)", menu_image),
        ("live picture (slots untouched)", lambda: menu_image(live=True)),
        ("full white test screen", lambda: cmd_stream(ns(what="white"))),
        ("stop streaming", lambda: cmd_stream(ns(what="off"))),
        "Settings",
        ("brightness", lambda: cmd_brightness(ns(level=int(ask("level 0-3: ", "0123"))))),
        ("Bluetooth always-on", lambda: cmd_ble(ns(state=ask("on/off: ", on_off)))),
        ("Bluetooth name", lambda: cmd_name(ns(name=input("new name (max 20): ").strip()))),
        ("startup animation", lambda: cmd_splash(ns(state=ask("on/off: ", on_off)))),
        ("plug-in animation", lambda: cmd_plug(ns(state=ask("on/off: ", on_off)))),
        ("charging screen at boot", lambda: cmd_charging(ns(seconds=ask(
            "seconds 0-60 (0 = boot straight to the slots), or 'button' (until a button press): ",
            tuple(map(str, range(61))) + ("button",))))),
        ("Bluetooth link (interval, power)", menu_link),
        "Bluetooth PIN (USB only)",
        ("show / set the PIN", menu_pin),
        ("PIN required on/off", lambda: cmd_security(ns(state=ask("on/off: ", on_off)))),
        ("forget all paired devices", lambda: ask("every device has to pair again - sure? y/n: ", "yn") == "y"
            and cmd_forget(ns())),
        ("pair this PC (Windows)", lambda: menu_pairing(cmd_pair)),
        ("unpair this PC (Windows)", lambda: menu_pairing(cmd_unpair)),
        "Power and firmware",
        ("reboot", lambda: cmd_reset(ns())),
        ("power off", lambda: cmd_off(ns())),
        ("flash firmware", menu_flash),
    ]
    actions = [it for it in items if not isinstance(it, str)]
    listing = menu_columns(items)
    last = None  # (label, output) of the previous command, shown under the list
    while True:
        os.system("cls" if os.name == "nt" else "clear")
        if SESSION["ble"] is not None:
            print(f"Bluetooth: {SESSION['ble'].address}")
        else:
            cmd_list(ns())
        print("\n" + listing + "\n\n q  quit")
        if last:
            label, out = last
            lines = out.rstrip("\n").splitlines() or ["(no output)"]
            if len(lines) > MENU_OUTPUT_LINES:  # a long battery watch: keep the end
                lines = ["..."] + lines[-MENU_OUTPUT_LINES:]
            print(f"\n--- {label} " + "-" * max(3, 60 - len(label)))
            print("\n".join(lines))
        try:
            c = input("\n> ").strip().lower()
        except EOFError:  # Ctrl+Z / Ctrl+D, or piped input ran out
            return
        if c in ("q", "quit", "exit"):
            return
        if not (c.isdigit() and 1 <= int(c) <= len(actions)):
            last = None
            continue
        label, action = actions[int(c) - 1]
        # the command prints live as usual (prompts included); the copy is what
        # shows under the list once the screen is redrawn
        tee = Tee(sys.stdout)
        sys.stdout = tee
        try:
            action()
        except SystemExit as e:
            if e.code not in (None, 0):
                print(e)
        except KeyboardInterrupt:
            print()
        except EOFError:
            return
        except Exception as e:
            print("error:", e)
        finally:
            sys.stdout = tee.real
        last = (label, tee.buf.getvalue())


MENU_OUTPUT_LINES = 25


class Tee:
    """stdout that also keeps a copy of everything written."""

    def __init__(self, real):
        self.real, self.buf = real, io.StringIO()

    def write(self, s):
        self.buf.write(s)
        return self.real.write(s)

    def flush(self):
        self.real.flush()

    def __getattr__(self, name):
        return getattr(self.real, name)


def menu_columns(items):
    """The menu in two columns when the terminal is wide enough (it no longer
    fits on one screen otherwise), sections kept whole."""
    blocks, n = [], 0
    for it in items:
        if isinstance(it, str):
            blocks.append([f"    {it}"])
        else:
            n += 1
            blocks[-1].append(f"{n:2d}  {it[0]}")
    one = "\n\n".join("\n".join(b) for b in blocks)
    left_w = max(len(line) for b in blocks for line in b) + 3
    if shutil.get_terminal_size((80, 24)).columns < 2 * left_w:
        return one
    # split between sections where the taller column is shortest
    size = [len(b) + 1 for b in blocks]
    cut = min(range(1, len(blocks)), key=lambda k: max(sum(size[:k]), sum(size[k:])))
    left = [line for b in blocks[:cut] for line in b + [""]]
    right = [line for b in blocks[cut:] for line in b + [""]]
    rows = max(len(left), len(right))
    left += [""] * (rows - len(left))
    right += [""] * (rows - len(right))
    return "\n".join(f"{l:<{left_w}}{r}".rstrip() for l, r in zip(left, right)).rstrip("\n")


def ns(**kw):
    kw.setdefault("index", None)
    return argparse.Namespace(**kw)


def ask(prompt, valid):
    while True:
        v = input(prompt).strip().lower()
        if v in valid:
            return v


def sprite_options(s, change=False):
    """the options of sprite and clock"""
    # change: an option that isn't given keeps the badge's setting, so the
    # switches need an off position too (--no-clock)
    switch = {"action": argparse.BooleanOptionalAction} if change else {"action": "store_true"}

    def add(name, default=None, **kw):
        s.add_argument(name, **kw, **({} if change else {"default": default}))

    if not change:
        s.add_argument("--list", action="store_true", help="show the sprites found, numbered")
        s.add_argument("--name", help="menu name, up to 11 characters")
    add("--script", metavar="FILE", help="a text file with what the sprites do and when "
        "(4BIT_FW.md explains it; clock --show Cheezy prints an example)")
    add("--rotate", type=int, choices=[0, 90, 180, 270], default=0,
        help="turn the picture, e.g. 90 to show tall sprites on the badge turned on its side")
    add("--ground", type=int, default=0, help="rows of ground under the sprites (0: none)")
    add("--invert", False, **switch,
        help="flip the sprites' shades (dark parts bright), background stays dark")
    add("--shades", choices=["sheet", "even"], default="sheet",
        help="even: the sheet's shades spread evenly from dark to bright, for sheets "
             "with few, close shades (default: as in the sheet)")
    add("--negative", False, **switch,
        help="the whole picture as a negative: lit background, dark sprites")
    add("--clock", False, **switch,
        help="a live clock behind the sprites: hours over minutes. With it, it goes to Clocks")
    add("--clock-seconds", False, **switch, help="seconds too, under the minutes")
    add("--clock-font", choices=sorted(CLOCK_FONTS), default="dandy")
    add("--clock-top", type=int, default=2, help="pixels above the clock (default 2)")
    add("--clock-gap", type=int, default=1, help="pixels between hours and minutes")
    add("--clock-x", type=int, default=0, help="move the clock across (+ = right; it's centred)")
    add("--gap", type=int, default=3, help="parts closer than this belong to one sprite")
    add("--scale", type=int, default=0, help="pixels per sprite pixel in the sheet (default: found)")
    add("--split", default="", metavar="HOW", help="whole: each picture is one sprite; 11x11: the sheet is "
        "cut up in tiles of that many pixels, for sprites side by side (default: the sprites are found)")
    s.add_argument("--dry-run", action="store_true", default=False, help="don't upload")


def main():
    if len(sys.argv) == 1:
        return menu()
    p = argparse.ArgumentParser(description="LED badge tool", epilog=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("-i", "--index", type=int, help="badge number from 'list' (USB)")
    p.add_argument("--no-clock-sync", action="store_true",
                   help="don't set the badge's clock (normally every command does, on the custom firmware)")
    p.add_argument("--ble", nargs="?", const="scan", metavar="ADDR_OR_UID",
                   help="use Bluetooth; without a value: scan and pick")
    p.add_argument("--serial", nargs="?", const="auto", metavar="PORT",
                   help="use USB serial (COM port / ttyACM); without a value: find it")
    # the channel options also work after the command ("list --ble")
    common = argparse.ArgumentParser(add_help=False)
    common.add_argument("-i", "--index", type=int, default=argparse.SUPPRESS)
    common.add_argument("--ble", nargs="?", const="scan", default=argparse.SUPPRESS)
    common.add_argument("--serial", nargs="?", const="auto", default=argparse.SUPPRESS)
    sub = p.add_subparsers(dest="cmd", required=True)
    _add = sub.add_parser
    sub.add_parser = lambda *a, **kw: _add(*a, parents=[common], **kw)
    sub.add_parser("list").set_defaults(f=cmd_list)
    sub.add_parser("status").set_defaults(f=cmd_status)
    s = sub.add_parser("battery"); s.add_argument("-w", "--watch", type=float); s.set_defaults(f=cmd_battery)
    sub.add_parser("time").set_defaults(f=cmd_time)
    s = sub.add_parser("slot", help="show slot N (1-8) now; no number = list the filled slots")
    s.add_argument("n", nargs="?", type=int, choices=range(1, 9), metavar="N"); s.set_defaults(f=cmd_slot)
    s = sub.add_parser("grayscale", help="better: a grey looks the same everywhere; brighter: thin shapes get more light (v53)")
    s.add_argument("look", choices=["better", "brighter"]); s.set_defaults(f=cmd_grayscale)
    s = sub.add_parser("brightness"); s.add_argument("level", type=int, choices=range(4)); s.set_defaults(f=cmd_brightness)
    s = sub.add_parser("clip", help="upload a video or GIF to Clips, list and remove them")
    s.add_argument("video", nargs="?", help="a video or GIF, or a clip or clock file (.h) from --export or "
                   "mkclip.py (a clock goes to Clocks)")
    s.add_argument("--name", help="menu name, up to 11 characters")
    s.add_argument("--fps", type=float, default=15)
    s.add_argument("--fit", choices=["crop", "pad", "stretch"], default="crop")
    s.add_argument("--zoom", type=float, help="instead of --fit: 1 = the picture fills the screen, "
                   "less shows more of it (black round it), more zooms in (0.25-8)")
    s.add_argument("--center", metavar="X,Y", help="with --zoom: the centre of the part shown, as "
                   "fractions of the picture (default 0.5,0.5); the web app shows the values")
    s.add_argument("--rotate", type=int, choices=[0, 90, 180, 270], default=0,
                   help="the picture turned clockwise onto the badge; 90 and 270 for a badge "
                        "held on its side (the part shown is then 11 x 44)")
    s.add_argument("--start", help="start time in the source, e.g. 0:24")
    s.add_argument("--seconds", type=float, help="how much to take")
    s.add_argument("--invert", action="store_true")
    s.add_argument("--preview", metavar="GIF", help="also write a simulated-LED GIF")
    s.add_argument("--dry-run", action="store_true", help="don't upload")
    s.add_argument("--list", "--info", action="store_true", help="the clips on the badge, and the space left")
    s.add_argument("--remove", nargs="?", const="", metavar="NAME", help="remove a clip")
    s.add_argument("--tidy", action="store_true", help="move the clips together, so the free space is "
                   "in one piece (an upload that needs it does it by itself)")
    s.add_argument("--export", nargs="?", const="", metavar="NAME", help="save a clip from the badge as a "
                   "clip file, NAME.h; without a name, all of them")
    s.add_argument("--out", metavar="FOLDER", default=".", help="with --export: where to (default: here)")
    s.set_defaults(f=cmd_clip)
    s = sub.add_parser("playlist", help="clips and clocks that take turns by themselves: show it, or name "
                       "the ones to have, in order (firmware v67+)")
    s.add_argument("names", nargs="*", metavar="NAME", help="clip:NAME or clock:NAME if there's one of each")
    s.add_argument("--all", action="store_true", help="everything in Clips, then Clocks")
    s.add_argument("--every", type=int, choices=range(3, 3601), metavar="S", help="seconds each, 3 to 3600; a clip plays on to its end")
    s.add_argument("--start", action="store_true", help="play it now"); s.set_defaults(f=cmd_playlist)
    s = sub.add_parser("sprite", help="animate sprites from a sprite sheet into a clip in Clips, or "
                       "with --clock a clock in Clocks")
    s.add_argument("sheet", nargs="+", help="PNG/GIF sprite sheet (sprites on a plain or transparent "
                   "background), or an animated GIF (one sprite a frame); several are numbered on")
    sprite_options(s)
    s.set_defaults(f=cmd_sprite)
    s = sub.add_parser("clock", help="Clocks: list them (no options), show, change, export and remove "
                       "them. A new one starts from one on the badge: only what you give changes",
                       argument_default=argparse.SUPPRESS)
    s.add_argument("sheet", nargs="*", default=None, help="your own sprite sheet or sheets (without: the "
                   "sprites on the badge), or a clock file (.h) to upload")
    s.add_argument("--name", default=None, help="the clock to change, or a new one's name (up to 11 characters)")
    s.add_argument("--from", dest="base", default=None, metavar="NAME", help="start from this clock's settings "
                   "and sprites (default: its own, for a new one the built-in one's)")
    s.add_argument("--show", default=None, metavar="NAME", help="its settings and script")
    s.add_argument("--sprites", action="store_true", default=False, help="with --show: its sprites too")
    s.add_argument("--remove", default=None, metavar="NAME", help="remove a clock")
    s.add_argument("--restore", action="store_true", default=False, help="bring the built-in clock back after removing it")
    s.add_argument("--export", nargs="?", const="", default=None, metavar="NAME", help="save a clock as a clip "
                   "file, NAME.h; without a name, all of them")
    s.add_argument("--out", metavar="FOLDER", default=".", help="with --export: where to (default: here)")
    sprite_options(s, True)
    s.set_defaults(f=cmd_clock)
    s = sub.add_parser("overlay", help="text or a clock drawn over the demos, clips and clocks (bottom "
                       "button: on/off); kept apart from the messages")
    s.add_argument("text", nargs="*", help="one or more texts, taking turns; {time} = a live "
                   "HH:MM:SS clock (mini font)")
    s.add_argument("--every", type=int, default=8, help="seconds each text shows (default 8)")
    s.add_argument("--x", type=int, nargs="+", default=[0], help="left edge in pixels, 0-43, "
                   "once for all texts or once per text (default 0; negative or past the edge "
                   "puts part of it off the screen)")
    s.add_argument("--y", type=int, nargs="+", default=[0], help="top edge in pixels, 0-10, "
                   "once for all texts or once per text (default 0)")
    s.add_argument("--outline", type=int, nargs="*", metavar="N",
                   help="a dark ring round the pixels: alone for every text, or the "
                        "numbers of the texts that get one (e.g. --outline 2)")
    s.add_argument("--font", choices=["mini", "4x6", "dandy", "slim", "thin"], default="mini")
    s.add_argument("--off", action="store_true", help="remove the overlay")
    s.add_argument("--show", action="store_true", help="what the badge has now (firmware v40+)")
    s.add_argument("--preview", action="store_true", help="only show the pixels")
    s.set_defaults(f=cmd_overlay)
    s = sub.add_parser("ble"); s.add_argument("state", choices=["on", "off"]); s.set_defaults(f=cmd_ble)
    s = sub.add_parser("name"); s.add_argument("name"); s.set_defaults(f=cmd_name)
    s = sub.add_parser("splash"); s.add_argument("state", choices=["on", "off"]); s.set_defaults(f=cmd_splash)
    s = sub.add_parser("plug-in", help="the animation when power is plugged in while the badge is on (v103)")
    s.add_argument("state", choices=["on", "off"]); s.set_defaults(f=cmd_plug)
    s = sub.add_parser("charging-screen", help="seconds the charging screen shows at boot, 0 = skip, "
                       "'button' = until a button press")
    s.add_argument("seconds", metavar="0-60|button"); s.set_defaults(f=cmd_charging)
    s = sub.add_parser("security", help="on = Bluetooth clients must pair with the PIN (USB only)")
    s.add_argument("state", choices=["on", "off"]); s.set_defaults(f=cmd_security)
    s = sub.add_parser("pin", help="show or set the 6-digit pairing PIN (USB only)")
    s.add_argument("pin", nargs="?", metavar="NNNNNN|random"); s.set_defaults(f=cmd_pin)
    sub.add_parser("bootloader", help="restart into the bootloader, ready for wchisp (v46, USB only)").set_defaults(f=cmd_bootloader)
    sub.add_parser("forget-bonds", help="remove every device paired with the badge (USB only)").set_defaults(f=cmd_forget)
    sub.add_parser("pair", help="pair this PC with a badge over Bluetooth (Windows)").set_defaults(f=cmd_pair)
    sub.add_parser("unpair", help="remove this PC's pairing with a badge (Windows)").set_defaults(f=cmd_unpair)
    s = sub.add_parser("link", help="show or set the Bluetooth link (firmware 1.7.0)")
    s.add_argument("preset", nargs="?", choices=["fast", "default", "saver"],
                   help="fast = 7.5 ms, saver = 50-100 ms (connection interval only); "
                        "default = everything back to 15-30 ms, latency 0, 4 s, 62.5-125 ms, +6 dBm")
    s.add_argument("--interval", metavar="MS", help="connection interval: one value or min-max, "
                   + _range_text("interval") + " (e.g. 15 or 7.5-15)")
    s.add_argument("--latency", metavar="N", help="how many connection events in a row the badge may skip: "
                   + _range_text("latency"))
    s.add_argument("--timeout", metavar="S", help="supervision timeout: " + _range_text("timeout")
                   + ", longer than (1 + latency) x max interval x 2")
    s.add_argument("--adv", metavar="MS", help="advertising interval: one value or min-max, "
                   + _range_text("adv") + " (e.g. 100 or 62.5-125)")
    s.add_argument("--tx", type=int, metavar="DBM", help="radio power in dBm: one of "
                   + " ".join(map(str, TX_LEVELS)))
    s.set_defaults(f=cmd_link)
    s = sub.add_parser("text"); s.add_argument("messages", nargs="+")
    s.add_argument("--mode", default="left",
                   choices=["left", "right", "up", "down", "center", "fast", "drop", "curtain", "laser"])
    s.add_argument("--speed", type=int, default=4, choices=range(8))
    s.add_argument("--blink", action="store_true"); s.add_argument("--border", action="store_true")
    s.add_argument("--preview", action="store_true", help="show the first slot, don't upload")
    s.add_argument("--font", choices=FONTS, default="thin",
                   help="thin = badgemagic.exe font (default), app = phone app 8x11 font, "
                        "blocky = johsoderi's block font, dark letters on lit blocks, slim = condensed 4 px font, "
                        "4x6 = small X11 4x6 font, dandy = Vortex Dandy 4x8 font, mini = 3x5 minifont, "
                        "fit = thin if the message fits on the screen, otherwise 4x6 "
                        "(with 1 px word spaces if that makes it fit)")
    s.set_defaults(f=cmd_text)
    s = sub.add_parser("read", help="what the 8 message slots hold: the text if this tool or the "
                       "web app sent it, otherwise the pixels (firmware v38+)")
    s.add_argument("--toml", metavar="FILE", help="also write them as a config.toml for 'upload'")
    s.set_defaults(f=cmd_read)
    s = sub.add_parser("backup", help="clips, clocks, playlist, messages, overlay, settings and Pet Blob in one file (firmware v44+)")
    s.add_argument("file", nargs="?", help="default: badge-backup-DATE.json"); s.set_defaults(f=cmd_backup)
    s = sub.add_parser("restore", help="put a backup back on the badge")
    s.add_argument("file")
    s.add_argument("--only", nargs="+", choices=BACKUP_PARTS, help="just these parts")
    s.add_argument("-y", "--yes", action="store_true", help="don't ask before removing clips that aren't in the backup, or replacing the pet")
    s.set_defaults(f=cmd_restore)
    s = sub.add_parser("upload"); s.add_argument("file")
    s.add_argument("--font", choices=FONTS, default="thin"); s.set_defaults(f=cmd_upload)
    s = sub.add_parser("image"); s.add_argument("file")
    s.add_argument("--invert", action="store_true", help="light pixels light up (default: dark pixels do)"); s.add_argument("--preview", action="store_true")
    s.set_defaults(f=cmd_image)
    s = sub.add_parser("stream"); s.add_argument("what", help="white | off | image file")
    s.add_argument("--invert", action="store_true", help="light pixels light up (default: dark pixels do)"); s.set_defaults(f=cmd_stream)
    sub.add_parser("reset").set_defaults(f=cmd_reset)
    sub.add_parser("off").set_defaults(f=cmd_off)
    s = sub.add_parser("flash"); s.add_argument("firmware", metavar="normal|pb6|FILE.bin",
                                                help="prebuilt variant from firmware/, or your own build")
    s.set_defaults(f=cmd_flash)
    a = p.parse_args()
    try:
        a.f(a)
    except (RuntimeError, ValueError, OSError, tomllib.TOMLDecodeError) as e:
        sys.exit(f"error: {e}")  # badge problems or bad input: a message, not a traceback


if __name__ == "__main__":
    main()