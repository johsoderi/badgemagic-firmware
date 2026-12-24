"""Puts a firmware build next to the web app, for its Update button:

    python web/firmware.py usbc.bin microusb.bin

Checks that they are the same version, for the two boards, and writes
docs/firmware/ with latest.json."""
import json, os, re, sys, zlib
OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "docs", "firmware")
files, versions = {}, set()
for path in sys.argv[1:]:
    b = open(path, "rb").read()
    v, board = re.search(rb"4bit-fw v(\d+)", b), re.search(rb"4bit-fw board ([a-z-]+)", b)
    if not v or not board or board[1] == b"other" or b[20:24] != b"\xa9\xbd\xf9\xf5" or len(b) > 248 * 1024:
        sys.exit(f"{path}: not a 4bit-fw build (v45 or later) for one of the two boards")
    versions.add(int(v[1])); files[board[1].decode()] = b
if len(sys.argv) != 3 or set(files) != {"usb-c", "micro-usb"} or len(versions) != 1:
    sys.exit("give one USB-C and one micro-USB build of the same version")
os.makedirs(OUT, exist_ok=True)
for board, b in files.items():
    open(os.path.join(OUT, board + ".bin"), "wb").write(b)
json.dump({"version": versions.pop(), "files": {k: {"name": k + ".bin", "crc": zlib.crc32(b)} for k, b in sorted(files.items())}},
          open(os.path.join(OUT, "latest.json"), "w"), indent=1)
print(open(os.path.join(OUT, "latest.json")).read())
