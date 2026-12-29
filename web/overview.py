"""The web app's Guide tab, made from 4BIT_FW.md every time the page is built,
so there is only one text to edit. Knows the Markdown that file uses: headings,
paragraphs, lists, tables, indented code, links, pictures, bold, italics, code,
and <details> (a line with its summary, and one that ends it)."""
import html, re

REPO = "https://github.com/johsoderi/badgemagic-firmware/blob/4bit-fw/"
RAW = "https://raw.githubusercontent.com/johsoderi/badgemagic-firmware/4bit-fw/"   # the pictures: too big to be in the page


def slug(text):
    """the anchor GitHub gives a heading"""
    return re.sub(r"[^\w\- ]", "", re.sub(r"[`*]", "", text).lower()).replace(" ", "-")


def link(m):
    text, to = m[1], m[2]
    if to.startswith("#"):
        return f'<a href="#ov-{to[1:]}">{text}</a>'
    if not re.match(r"https?:", to):
        to = REPO + to
    return f'<a href="{to}" target="_blank" rel="noopener">{text}</a>'


def inline(text):
    codes = []

    def keep(m):
        codes.append(f"<code>{html.escape(m[1], quote=False)}</code>")
        return f"\0{len(codes) - 1}\0"
    t = re.sub(r"`([^`]+)`", keep, text)
    t = t.replace("<br>", "\1")
    t = re.sub(r"<(https?://[^>]+)>", r"[\1](\1)", t)
    t = html.escape(t).replace("\1", "<br>")
    t = re.sub(r"!\[([^\]]*)\]\(([^)]+)\)", lambda m: f'<img loading="lazy" src="{RAW}{m[2]}" alt="{m[1]}">', t)
    t = re.sub(r"\[([^\]]+)\]\(([^)]+)\)", link, t)
    t = re.sub(r"\*\*(.+?)\*\*", r"<b>\1</b>", t, flags=re.S)
    t = re.sub(r"\*(?!\s)([^*]+?)(?<!\s)\*", r"<i>\1</i>", t)
    return re.sub("\0(\\d+)\0", lambda m: codes[int(m[1])], t)


def cells(line):
    return [c.strip().replace("\\|", "|") for c in re.split(r"(?<!\\)\|", line.strip().strip("|"))]


def render(md):
    lines, out, toc, i = md.split("\n"), [], [], 0
    item = re.compile(r"(- |\d+\. )")
    while i < len(lines):
        s = lines[i]
        if not s.strip():
            i += 1
        elif m := re.match(r"(#+) (.*)", s):
            n, text = len(m[1]), m[2]
            if n == 1:
                out.append(f"<h2>{inline(text)}</h2>")
            else:
                if n == 2:
                    if not toc:
                        out.append("\0toc")     # the contents: after the introduction
                    toc.append(f'<a href="#ov-{slug(text)}">{inline(text)}</a>')
                out.append(f'<h{n + 1} id="ov-{slug(text)}">{inline(text)}</h{n + 1}>')
            i += 1
        elif m := re.fullmatch(r"<details><summary>(.*)</summary>", s):
            out.append(f"<details><summary>{inline(m[1])}</summary>")
            i += 1
        elif s == "</details>":
            out.append(s)
            i += 1
        elif s.startswith("    "):
            code = []
            while i < len(lines) and (lines[i].startswith("    ") or not lines[i].strip()):
                code.append(lines[i][4:])
                i += 1
            out.append("<pre>" + html.escape("\n".join(code).rstrip(), quote=False) + "</pre>")
        elif s.startswith("|"):
            head, i, rows = cells(s), i + 2, []
            while i < len(lines) and lines[i].startswith("|"):
                rows.append(cells(lines[i]))
                i += 1
            t = "<tr>" + "".join(f"<th>{inline(c)}</th>" for c in head) + "</tr>" if any(head) else ""
            t += "".join("<tr>" + "".join(f"<td>{inline(c)}</td>" for c in r) + "</tr>" for r in rows)
            out.append(f'<div class="wide"><table>{t}</table></div>')
        elif item.match(s):
            tag, items = "ul" if s[0] == "-" else "ol", []
            while i < len(lines) and lines[i].strip():
                if item.match(lines[i]):
                    items.append(item.sub("", lines[i], count=1))
                else:
                    items[-1] += "\n" + lines[i].strip()
                i += 1
            out.append(f"<{tag}>" + "".join(f"<li>{inline(x)}</li>" for x in items) + f"</{tag}>")
        else:
            p = []
            while i < len(lines) and lines[i].strip() and not re.match(r"#+ |\||- ", lines[i]):
                p.append(lines[i].strip())
                i += 1
            if not p:
                raise SystemExit(f"4BIT_FW.md line {i + 1}: web/overview.py doesn't know this: {s}")
            out.append(f"<p>{inline(chr(10).join(p))}</p>")
    return "\n".join(out).replace("\0toc", '<p class="toc">' + " ".join(toc) + "</p>")
