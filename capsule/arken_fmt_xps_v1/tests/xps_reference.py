#!/usr/bin/env python3
"""Independent XPS text extractor used only as a test oracle (never shipped).

zipfile + xml.etree + the reading-order rule of ../NOTES.md, written separately from the C++.
Usage: python3 -I xps_reference.py FILE          one paragraph per line (inner breaks as \\n)
       python3 -I xps_reference.py --compare EXTRACTOR FILE...
"""
import io, math, posixpath, re, struct, subprocess, sys, urllib.parse, zipfile
import xml.etree.ElementTree as ET
from collections import Counter

XPS = ("http://schemas.microsoft.com/xps/2005/06", "http://schemas.openxps.org/oxps/v1.0")
MC = "http://schemas.openxmlformats.org/markup-compatibility/2006"
KNOWN = set(XPS) | {MC, "http://www.w3.org/XML/1998/namespace"} | {n + "/resourcedictionary-key" for n in XPS}
SPACES = " \t\n\r\u00a0\u3000"


class Package:
    def __init__(self, data):
        self.zip = zipfile.ZipFile(io.BytesIO(data))
        self.names = {}
        for info in self.zip.infolist():
            self.names.setdefault(self.key(info.filename), []).append(info)

    @staticmethod
    def key(name):
        return urllib.parse.unquote(name).lstrip("/").lower()

    def read(self, name):
        key = self.key(name)
        if key in self.names:
            (info,) = self.names[key]
            return self.zip.read(info)
        out, i = [], 0
        while True:
            if f"{key}/[{i}].piece" in self.names:
                out.append(self.zip.read(self.names[f"{key}/[{i}].piece"][0]))
                i += 1
            else:
                out.append(self.zip.read(self.names[f"{key}/[{i}].last.piece"][0]))
                return b"".join(out)


def resolve(base, target):
    target = re.split("[#?]", target.strip())[0]
    return posixpath.normpath(posixpath.join("/" + posixpath.dirname(base), target)).lstrip("/")


class Node:
    def __init__(self, ns, name, attrs):
        self.ns, self.name, self.attrs, self.children = ns, name, attrs, []


def split(tag):
    return tag[1:].split("}", 1) if tag[0] == "{" else ("", tag)


def tree(data):
    """Element tree after markup-compatibility processing."""
    scopes, waiting, stack = [{"xml": "http://www.w3.org/XML/1998/namespace"}], [], []
    top = Node("", "", {})
    for event, value in ET.iterparse(io.BytesIO(data), events=("start-ns", "start", "end")):
        if event == "start-ns":
            waiting.append(value)
        elif event == "start":
            names = dict(scopes[-1])
            names.update(waiting)
            waiting = []
            scopes.append(names)
            ns, name = split(value.tag)
            attrs = {}
            for k, v in value.attrib.items():
                a_ns, a = split(k)
                attrs[(a_ns, a) if a_ns else a] = v
            node = Node(ns, name, attrs)
            node.scope = names
            (stack[-1] if stack else top).children.append(node)
            stack.append(node)
        else:
            stack.pop()
            scopes.pop()

    def process(node, ignorable, content):
        look = lambda key: [node.scope[p] for p in node.attrs.get((MC, key), "").split()]
        ignorable = ignorable | set(look("Ignorable"))
        content = content | {(node.scope[q.split(":")[0]], q.split(":")[1]) for q in node.attrs.get((MC, "ProcessContent"), "").split()}
        if node.ns == MC and node.name == "AlternateContent":
            for child in node.children:
                if child.name == "Fallback" or all(child.scope[p] in KNOWN for p in child.attrs["Requires"].split()):
                    return [r for c in child.children for r in process(c, ignorable, content)]
            return []
        if node.ns not in KNOWN:
            if node.ns in ignorable and ((node.ns, node.name) in content or (node.ns, "*") in content):
                return [r for c in node.children for r in process(c, ignorable, content)]
            return []
        if any(ns not in KNOWN for ns in look("MustUnderstand")):
            raise ValueError("MustUnderstand")
        out = Node(node.ns, node.name, node.attrs)
        out.children = [r for c in node.children for r in process(c, ignorable, content)]
        return [out]

    return process(top.children[0], frozenset(), frozenset())[0]


class Font:
    def __init__(self, data, name):
        if struct.unpack(">I", data[:4])[0] not in (0x10000, 0x4F54544F, 0x74727565, 0x74746366):
            guid = bytes.fromhex(re.sub("[-{}]", "", posixpath.basename(name).rsplit(".", 1)[0]))
            data = bytes(b ^ guid[15 - i % 16] for i, b in enumerate(data[:32])) + data[32:]
        base = struct.unpack(">I", data[12:16])[0] if data[:4] == b"ttcf" else 0
        tables = {}
        for i in range(struct.unpack(">H", data[base + 4:base + 6])[0]):
            tag, _, off, size = struct.unpack(">4sIII", data[base + 12 + i * 16:base + 28 + i * 16])
            tables[tag] = data[off:off + size]
        self.upem = struct.unpack(">H", tables[b"head"][18:20])[0]
        n = struct.unpack(">H", tables[b"hhea"][34:36])[0]
        self.widths = [struct.unpack(">H", tables[b"hmtx"][i * 4:i * 4 + 2])[0] for i in range(n)]
        self.map, rank = {}, 0
        cmap = tables.get(b"cmap", b"\0\0\0\0")
        for i in range(struct.unpack(">H", cmap[2:4])[0]):
            p, e, off = struct.unpack(">HHI", cmap[4 + i * 8:12 + i * 8])
            fmt = struct.unpack(">H", cmap[off:off + 2])[0]
            if fmt not in (4, 12):
                continue
            r = {(3, 10): 5, (3, 1): 3, (3, 0): 1}.get((p, e), (4 if fmt == 12 else 2) if p == 0 else 0)
            if r > rank:
                rank, self.symbol = r, r == 1
                self.map = self.format4(cmap[off:]) if fmt == 4 else self.format12(cmap[off:])

    @staticmethod
    def format12(t):
        out = {}
        for i in range(struct.unpack(">I", t[12:16])[0]):
            a, b, g = struct.unpack(">III", t[16 + i * 12:28 + i * 12])
            for c in range(a, b + 1):
                out[c] = g + c - a
        return out

    @staticmethod
    def format4(t):
        n = struct.unpack(">H", t[6:8])[0] // 2
        u = lambda at: struct.unpack(">H", t[at:at + 2])[0] if at + 2 <= len(t) else 0
        out = {}
        for i in range(n):
            end, start = u(14 + i * 2), u(16 + n * 2 + i * 2)
            delta, ro_at = u(16 + n * 4 + i * 2), 16 + n * 6 + i * 2
            ro = u(ro_at)
            for c in range(start, end + 1):
                g = (c + delta) & 0xFFFF if not ro else u(ro_at + ro + (c - start) * 2)
                if ro and g:
                    g = (g + delta) & 0xFFFF
                if g:
                    out.setdefault(c, g)
        return out

    def glyph(self, c):
        return self.map.get(c + 0xF000 if self.symbol and c < 256 else c, 0)

    def advance(self, g):
        return self.widths[min(g, len(self.widths) - 1)] / self.upem


def guess(c):
    if c in (32, 0xA0):
        return 0.25
    return 1.0 if c >= 0x1100 and not 0x1E00 <= c <= 0x2E7F else 0.5


def width(text, indices, font, sideways):
    """(advance width in em, [(characters before the gap, extra advance)])"""
    units, gaps = [], []
    for ch in text:
        units.append(ord(ch))
        if ord(ch) > 0xFFFF:
            units.append(None)

    def natural(c, g):
        if sideways:
            return 1.0
        if font is None:
            return guess(c)
        return font.advance(font.glyph(c) if g is None else g)

    total, at, cluster, current = 0.0, 0, 0, 0
    for entry in indices.split(";") if indices.strip() else []:
        entry = entry.strip()
        m = re.match(r"\((\d+)(?::(\d+))?\)", entry)
        wide = cluster > 1 or bool(m and int(m.group(2) or 1) > 1)  # several glyphs share the cluster
        if m:
            entry = entry[m.end():]
            current = units[at] if at < len(units) else current
            at += int(m.group(1))
            cluster = int(m.group(2) or 1)
        elif not cluster:
            if at < len(units):
                current = units[at] or current
            at += 1
        cluster = max(0, cluster - 1)
        fields = entry.split(",")
        g = int(fields[0]) if fields[0].isdigit() else None
        explicit = len(fields) > 1 and bool(fields[1].strip())
        advance = float(fields[1]) / 100 if explicit else natural(current, g)
        total += advance
        if font and not sideways and not cluster and not wide:
            before = len([c for c in units[:at] if c is not None])
            gaps.append((before, advance - font.advance(font.glyph(current) if g is None else g) if explicit else 0.0))
    if gaps:
        gaps += [(len(text), 0.0) for c in units[at:] if c is not None]
    return gaps, total + sum(natural(c, None) for c in units[at:] if c is not None)


def mul(m, o):
    a, b, c, d, e, f = m
    A, B, C, D, E, F = o
    return (a * A + b * C, a * B + b * D, c * A + d * C, c * B + d * D, e * A + f * C + E, e * B + f * D + F)


UNIT = (1.0, 0.0, 0.0, 1.0, 0.0, 0.0)
floats = lambda s: tuple(float(x) if math.isfinite(float(x)) else 0.0 for x in re.split("[ ,]+", s.strip()))


class PageText:
    def __init__(self, package, part, fonts):
        self.package, self.part, self.fonts, self.runs = package, part, fonts, []
        root = tree(package.read(part))
        assert root.ns in XPS and root.name == "FixedPage"
        self.draw(root, UNIT, {}, None)

    def resources(self, node, known):
        known = dict(known)
        for prop in node.children:
            if prop.name in ("FixedPage.Resources", "Canvas.Resources"):
                for d in prop.children:
                    source = d.attrs.get("Source")
                    if source:
                        d = tree(self.package.read(resolve(self.part, source)))
                    for item in d.children:
                        if item.name == "MatrixTransform":
                            key = [v for k, v in item.attrs.items() if isinstance(k, tuple) and k[1] == "Key"]
                            known[key[0]] = floats(item.attrs["Matrix"])
                        elif item.name in ("VisualBrush", "Canvas", "Path", "Glyphs"):
                            known[[v for k, v in item.attrs.items() if isinstance(k, tuple) and k[1] == "Key"][0]] = item
        return known

    def matrix(self, node, name, known):
        out = UNIT
        text = node.attrs.get(name)
        if text:
            m = re.match(r"\{StaticResource (.*)\}", text)
            out = known[m.group(1).strip()] if m else floats(text)
        for prop in node.children:
            if prop.name == node.name + "." + name:
                out = floats(prop.children[0].attrs["Matrix"])
        return out

    def draw(self, node, ctm, known, clip):
        inner = self.resources(node, known)
        for child in node.children:
            if child.ns not in XPS:
                continue
            if child.name == "Canvas":
                self.draw(child, mul(self.matrix(child, "RenderTransform", inner), ctm), inner, clip)
            elif child.name == "Path":
                m = mul(self.matrix(child, "RenderTransform", inner), ctm)
                keyed = lambda text: inner.get(text[16:-1].strip()) if text.startswith("{StaticResource ") else None
                brushes = [b for fill in child.children if fill.name == "Path.Fill" for b in fill.children] + [keyed(child.attrs.get("Fill", ""))]
                for brush in brushes:
                    if getattr(brush, "name", "") != "VisualBrush":
                        continue
                    box, port = floats(brush.attrs["Viewbox"]), floats(brush.attrs["Viewport"])
                    view = UNIT
                    if box[2] > 0 and box[3] > 0:
                        view = mul((1, 0, 0, 1, -box[0], -box[1]), (port[2] / box[2], 0, 0, port[3] / box[3], port[0], port[1]))
                    visuals = [v for v in brush.children if v.name == "VisualBrush.Visual"]
                    visual = keyed(brush.attrs.get("Visual", ""))
                    if visual is not None:
                        visuals.append(Node(visual.ns, "VisualBrush.Visual", {}))
                        visuals[-1].children = [visual]
                    for visual in visuals:
                        shift = mul(self.matrix(brush, "Transform", inner), m)
                        points = [mul((1, 0, 0, 1, x, y), shift)[4:] for x in (port[0], port[0] + port[2]) for y in (port[1], port[1] + port[3])]
                        rect = [f(p[i] for p in points) for i in (0, 1) for f in (min, max)]
                        if clip:
                            rect = [max(rect[0], clip[0]), min(rect[1], clip[1]), max(rect[2], clip[2]), min(rect[3], clip[3])]
                        self.draw(visual, mul(view, shift), inner, rect)
            elif child.name == "Glyphs":
                self.glyphs(child, mul(self.matrix(child, "RenderTransform", inner), ctm), clip)

    def font(self, uri):
        name = resolve(self.part, uri) if uri else ""
        if name not in self.fonts:
            try:
                self.fonts[name] = Font(self.package.read(name), name)
            except Exception:
                self.fonts[name] = None
        return self.fonts[name]

    def glyphs(self, node, m, clip):
        text = node.attrs.get("UnicodeString", "")
        text = text[2:] if text.startswith("{}") else text
        if not text:
            return
        em = float(node.attrs["FontRenderingEmSize"])
        x, y = float(node.attrs["OriginX"]), float(node.attrs["OriginY"])
        gaps, w = width(text, node.attrs.get("Indices", ""), self.font(node.attrs.get("FontUri", "")), node.attrs.get("IsSideways") == "true")
        along, up = math.sqrt(m[0] ** 2 + m[1] ** 2), math.sqrt(m[2] ** 2 + m[3] ** 2)
        text = spaced(text, gaps)
        rtl = int(node.attrs.get("BidiLevel", "0")) % 2 == 1
        direction = (m[0] / along, m[1] / along) if along else (1, 0)
        left, top = x * m[0] + y * m[2] + m[4], x * m[1] + y * m[3] + m[5]
        w = w * em * along
        if clip:
            half = -w / 2 if rtl else w / 2
            px = left + direction[0] * half + direction[1] * em * up * 0.3
            py = top + direction[1] * half - direction[0] * em * up * 0.3
            if not (clip[0] <= px <= clip[1] and clip[2] <= py <= clip[3]):
                return
        if rtl and backwards(text):
            text, rtl, left, top = text[::-1], False, left - direction[0] * w, top - direction[1] * w
        self.runs.append(dict(text=text, x=left, y=top, d=direction, size=em * up, width=w, rtl=rtl))


def spaced(text, gaps):
    """Insert the word gaps a producer expressed only as advances."""
    extras = sorted(e for _, e in gaps)
    base = min(0.5, max(0.0, extras[(len(extras) - 1) // 2])) if len(extras) >= 3 else 0.0
    out, start = "", 0
    for at, extra in gaps:
        if extra - base <= 0.15 or not 0 < at < len(text) or {text[at - 1], text[at]} & {" ", "\u00a0"}:
            continue
        if ord(text[at]) >= 0x2E80 or 0x300 <= ord(text[at]) < 0x370:
            continue
        out += text[start:at] + " "
        start = at
    return out + text[start:]


def backwards(text):
    if any(0x590 <= ord(c) <= 0x8FF or 0xFB1D <= ord(c) <= 0xFDFF or 0xFE70 <= ord(c) <= 0xFEFF
           or 0x10800 <= ord(c) <= 0x10FFF or 0x1E800 <= ord(c) <= 0x1EFFF for c in text):
        return False
    return any(c.isascii() and c.isalpha() or 0xC0 <= ord(c) <= 0x24F or 0x370 <= ord(c) <= 0x52F for c in text)


cjk = lambda c: 0x2E80 <= c <= 0x9FFF or 0xF900 <= c <= 0xFAFF or 0xFF00 <= c <= 0xFFEF or 0x20000 <= c <= 0x3FFFF
BULLETS = "\u2022\u2023\u25aa\u25a0\u25cf\u25cb\u25e6\u00b7\uf0b7\uf0a7"
blank = lambda t: all(c in SPACES for c in t)


def same_line(low, high):
    return max(0.6 * low, 0.45 * high) if high <= 2 * low else 0.6 * low


def visual_to_logical(items):
    count = Counter()
    for r in items:
        count[r["rtl"]] += len(r["text"])
    rtl = count[True] > count[False]
    if rtl:
        items = items[::-1]
    out, group = [], []
    for r in items:
        if r["rtl"] != rtl:
            group.insert(0, r)
        else:
            out += group + [r]
            group = []
    return out + group, rtl


def layout(runs):
    flows = {0: []}
    for r in runs:
        dx, dy = r["d"]
        angle = 0 if dy == 0 and dx > 0 else round(math.degrees(math.atan2(dy, dx))) % 360
        u, v = {0: (1, 0), 90: (0, 1), 180: (-1, 0), 270: (0, -1)}.get(angle) or (math.cos(math.radians(angle)), math.sin(math.radians(angle)))
        origin = r["x"] * u + r["y"] * v
        r["base"] = r["y"] * u - r["x"] * v
        r["start"], r["end"] = (origin - r["width"], origin) if r["rtl"] else (origin, origin + r["width"])
        flows.setdefault(angle, []).append(r)
    out = []
    for flow in flows.values():
        lines = []
        for r in sorted(flow, key=lambda r: r["base"]):
            if not lines or r["base"] - lines[-1][0] > same_line(*sorted((r["size"], lines[-1][1]))):
                lines.append([r["base"], r["size"], [r]])
            else:
                if r["size"] > lines[-1][1]:
                    lines[-1][:2] = [r["base"], r["size"]]
                lines[-1][2].append(r)
        paragraph, state = "", []
        for base, size, items in lines:
            kept = []
            for r in sorted(items, key=lambda r: r["start"]):
                if not any(o["text"] == r["text"] and max(abs(o["start"] - r["start"]), abs(o["base"] - r["base"])) <= 0.15 * min(o["size"], r["size"])
                           for o in kept[-8:]):
                    kept.append(r)
            solid = [r for r in kept if not blank(r["text"])]
            if not solid:
                continue
            left = solid[0]["start"]
            kept, rtl = visual_to_logical(kept)
            text, columns = kept[0]["text"], False
            for a, b in zip(kept, kept[1:]):
                gap = b["start"] - a["end"] if b["start"] >= a["start"] else a["start"] - b["end"]
                low, high = sorted((a["size"], b["size"]))
                if gap > 2 * high:
                    text += "\t"
                    columns = True
                elif (gap > 0.15 * low or gap < -0.5 * high) and a["text"][-1] not in SPACES and b["text"][0] not in SPACES:
                    text += " "
                text += b["text"]
            fresh = not state
            if state:
                p = state[-1]
                spacing = base - p[0]
                high, low = max(size, p[1]), min(size, p[1])
                fresh = (spacing > 1.8 * high or high > 1.25 * low or text[0] in BULLETS or re.match(r"([0-9]{1,2}[.)]|[A-Za-z]\))[ \t]", text)
                         or len(state) >= 2 and spacing > 1.3 * (state[1][0] - state[0][0])
                         or len(state) >= 2 and not rtl and left - p[2] > size and abs(p[2] - state[-2][2]) < 0.2 * size)
            if fresh:
                out.append(paragraph)
                paragraph, state = text, []
            elif columns or state[-1][3]:
                paragraph += "\n" + text
            elif paragraph[-1] in SPACES or text[0] in SPACES or cjk(ord(paragraph[-1])) and cjk(ord(text[0])):
                paragraph += text
            else:
                paragraph += " " + text
            state.append((base, size, left, columns))
        out.append(paragraph)
    return [p for p in (p.strip(" \t\r\n") for p in out) if p]


def extract(data):
    package, out, fonts = Package(data), [], {}
    rels = ET.fromstring(package.read("_rels/.rels"))
    sequence = [r.get("Target") for r in rels if r.get("Type") in [n + "/fixedrepresentation" for n in XPS]][0]
    sequence = resolve("", sequence)
    for reference in tree(package.read(sequence)).children:
        document = resolve(sequence, reference.attrs["Source"])
        for content in tree(package.read(document)).children:
            out += layout(PageText(package, resolve(document, content.attrs["Source"]), fonts).runs)
    return out


def compare(extractor, files):
    total = Counter()
    for name in files:
        run = subprocess.run([extractor, "--extract", name], capture_output=True)
        ours = run.stdout.decode()
        try:
            expected = extract(open(name, "rb").read())
            problem = "" if expected else "no text"
        except Exception as error:  # the reference has no typed failures
            expected, problem = None, f"{type(error).__name__}: {str(error)[:60]}"
        code = "" if run.returncode == 0 else run.stderr.decode().strip() or f"status {run.returncode}"
        got = [p.replace("\x01", "\n") for p in ours.split("\n") if p]
        words = lambda t: " ".join(t or []).split()
        if not problem and not code:
            kind = "equal" if got == expected else "same words" if words(got) == words(expected) else "DIFFERENT"
            total["words"] += len(words(expected)) if kind != "DIFFERENT" else 0
        elif problem and code:
            kind = "both reject"
        else:
            kind = "ONLY REFERENCE READS" if code else "only converter reads"
        total[kind] += 1
        if kind not in ("equal", "both reject"):
            print(f"{kind}: {posixpath.basename(name)} [{code or 'ok'}] [{problem or 'ok'}]")
        elif kind == "both reject":
            print(f"rejected: {posixpath.basename(name)} [{code}] [{problem}]")
        if kind == "DIFFERENT":
            a, b = words(got), words(expected)
            i = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))
            print("   ", a[max(0, i - 3):i + 4], "\n   ", b[max(0, i - 3):i + 4])
    print(dict(total))
    return any(total[k] for k in ("DIFFERENT", "ONLY REFERENCE READS"))


if __name__ == "__main__":
    if sys.argv[1] == "--compare":
        sys.exit(compare(sys.argv[2], sys.argv[3:]))
    sys.stdout.reconfigure(encoding="utf-8", newline="\n")
    for text in extract(open(sys.argv[1], "rb").read()):
        print(text.replace("\n", "\x01"))
