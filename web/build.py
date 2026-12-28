"""Builds index.html from panel.src.html, with every font taken from
tools/badgetool.py so the page renders exactly what badgetool sends."""
import base64, json, os, re, sys, unicodedata
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "tools"))
import badgetool as bt
import overview

# every character any font knows, plus Latin-1 and Latin Extended-A/B (the
# accented letters dandy and mini build from their base letter)
chars = set(chr(c) for c in range(33, 0x250))
chars |= {chr(k) for k in bt.FONT_4X6} | set(bt.FONT_DANDY) | set(bt.FONT_MINI)
chars |= set(bt.SLIM_FONT) | set(bt.BLOCKY_FONT) | set(bt.TEXT_SUBST) | set(bt._MINI_SUBST)
chars = sorted(c for c in chars if len(c) == 1 and c != " " and unicodedata.category(c)[0] != "C")


def cols_of(img):
    return [sum(1 << y for y in range(len(img)) if img[y][x]) for x in range(len(img[0]))]


# per font: the columns a character renders to on its own (bit y = row y),
# kept only where it differs from the '?' every unknown character falls back to
renders = {"slim": bt.slim_render, "4x6": bt.render_4x6, "dandy": bt.render_dandy,
           "mini": bt.render_mini}
glyphs = {}
for font, render in renders.items():
    q = cols_of(render("?"))
    tab = {"?": "".join(f"{c:03x}" for c in q)}
    for ch in chars:
        c = cols_of(render(ch))
        if c != q:
            tab[ch] = "".join(f"{v:03x}" for v in c)
    glyphs[font] = tab
q = bt.text_blocks("?", "blocky").hex()
glyphs["blocky"] = {"?": q}
for ch in chars + [" "]:
    h = bt.text_blocks(ch, "blocky").hex()
    if h != q:
        glyphs["blocky"][ch] = h

src = open(os.path.join(HERE, "panel.src.html"), encoding="utf-8").read()
out = (src.replace("__APPFONT__", json.dumps(bt.APP_FONT, ensure_ascii=False))
          .replace("__LUCAS__", bt.LUCASFONT_U8G2.hex())
          .replace("__GLYPHS__", json.dumps(glyphs, ensure_ascii=False, separators=(",", ":")))
          .replace("__TEXT_SUBST__", json.dumps(bt.TEXT_SUBST, ensure_ascii=False))
          .replace("__SLIM_SPACE__", str(bt.SLIM_SPACE))
          .replace("__MINI_TOP__", str(bt.MINI_TOP)))
for pic in ("usbc-button", "usbc-c3", "microusb"):   # in the page, so that it stays one file
    out = out.replace(f"__PIC_{pic}__", "data:image/jpeg;base64," + base64.b64encode(
        open(os.path.join(HERE, "guide", pic + ".jpg"), "rb").read()).decode())
# the built-in clock, which a new one starts from
blob = re.findall(r"0x(\w\w)", open(os.path.join(os.path.dirname(HERE), "src", "jumpy_default.h")).read())
out = out.replace("__CHEEZY__", base64.b64encode(bytes.fromhex("".join(blob))).decode())
# the Guide tab
out = out.replace("__OVERVIEW__", overview.render(open(os.path.join(os.path.dirname(HERE), "4BIT_FW.md"), encoding="utf-8").read()))
open(os.path.join(HERE, "index.html"), "w", encoding="utf-8").write(out)
# and the copy GitHub Pages serves (Settings > Pages: branch 4bit-fw, /docs)
os.makedirs(os.path.join(os.path.dirname(HERE), "docs"), exist_ok=True)
open(os.path.join(os.path.dirname(HERE), "docs", "index.html"), "w", encoding="utf-8").write(out)
print("index.html written,", len(out), "bytes; glyphs:",
      ", ".join(f"{k} {len(v)}" for k, v in glyphs.items()))
