#!/usr/bin/env python3
"""Writes src/default_msgs.h: the messages of a badge that never had any.
Change them here and run it again."""
import os
import badgetool as bt

MESSAGES = [("4-bit FW by johsoderi", "slim"), ("https://qr.ax/badge", "slim")]
SPEED = 6

slots = [bt.make_slot(bt.text_blocks(t, f), "left", SPEED) for t, f in MESSAGES]
msgs = bytearray(bt.legacy_packet(slots))
msgs[38:44] = bytes(6)          # no time: the same file every run
texts = bt.texts_blob([(s["data"], t, f) for s, (t, f) in zip(slots, MESSAGES)])


def array(name, b):
    rows = [", ".join(f"0x{v:02x}" for v in b[i:i + 12]) for i in range(0, len(b), 12)]
    return f"static const uint8_t {name}[] = {{\n\t" + ",\n\t".join(rows) + "\n};\n"


out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src", "default_msgs.h")
with open(out, "w", newline="\n") as f:
    f.write("/* Made by tools/default_msgs.py, don't edit: the messages of a badge that\n"
            " * never had any, as an app would upload them, and their texts (textstore.c)\n"
            + "".join(f" *   {t}\n" for t, _ in MESSAGES) + " */\n#include <stdint.h>\n\n"
            + array("default_msgs", msgs) + "\n" + array("default_texts", texts))
print(f"{len(msgs)} + {len(texts)} bytes")
