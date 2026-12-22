#!/usr/bin/env python3
"""Independent oracle for arken_fmt_woff2_v1 against fontTools (pip install fonttools brotli).

usage: python3 -I oracle.py <arken-fmt-woff2-woff2_tests> <corpus directory> <work directory> [quality]

1. Every .woff2 in the corpus is decoded by the capsule and by fontTools; tables must agree.
2. Every sfnt or collection in the corpus is encoded by the capsule; fontTools must read the
   result (or, for a collection, the capsule's own faces) with tables equal to the source.
3. Every sfnt is compressed by fontTools, with every combination of table transforms, and the
   capsule must decode it to the tables fontTools decodes.
glyf is compared glyph by glyph (coordinates, flags, end points, instructions, components, box).
"""
import collections, io, logging, os, struct, subprocess, sys
from fontTools.ttLib import TTFont, TTCollection
from fontTools.ttLib.sfnt import SFNTReader
from fontTools.ttLib.woff2 import WOFF2FlavorData, WOFF2Reader

logging.disable(logging.CRITICAL)
tool, corpus, work = sys.argv[1:4]
quality = sys.argv[4] if len(sys.argv) > 4 else "4"
os.makedirs(work, exist_ok=True)

def batch(name, lines):
    out = os.path.join(work, name)
    os.makedirs(out, exist_ok=True)
    listing = os.path.join(work, name + ".txt")
    with open(listing, "w") as f:
        f.write("".join(line + "\n" for line in lines))
    done = subprocess.run([tool, "--batch", listing, out, quality], capture_output=True, text=True)
    if done.returncode:
        raise SystemExit(f"{name}: tool failed ({done.returncode})\n{done.stderr[-3000:]}")
    rows = [r.split() for r in done.stdout.splitlines()]
    assert len(rows) == len(lines), (len(rows), len(lines))
    return out, [r[1] for r in rows], [int(r[2]) for r in rows]

def glyphs(font):
    if "glyf" not in font: return None
    glyf, out = font["glyf"], []
    for name in font.getGlyphOrder():
        g = glyf[name]
        if g.numberOfContours == 0: out.append(None); continue
        box = (g.numberOfContours, g.xMin, g.yMin, g.xMax, g.yMax)
        program = bytes(g.program.getBytecode()) if hasattr(g, "program") else b""
        if g.isComposite():
            parts = [(c.glyphName, c.flags, getattr(c, "x", None), getattr(c, "y", None), getattr(c, "firstPt", None),
                      getattr(c, "secondPt", None), getattr(c, "transform", None)) for c in g.components]
            out.append((box, parts, program))
        else:
            # Bit 0 is on-curve; bit 6 (overlap) counts on the first point only.
            out.append((box, list(g.coordinates), [f & 1 for f in g.flags], g.flags[0] & 0x40 if len(g.flags) else 0, list(g.endPtsOfContours), program))
    return out

def content(font):
    """tables by tag; font is a TTFont opened lazily"""
    tables = {}
    for tag in font.reader.keys():
        if tag in ("DSIG", "glyf", "loca"): continue
        data = font.reader[tag]
        if tag == "head":
            flags, = struct.unpack(">H", data[16:18])
            data = data[:8] + b"\0" * 4 + data[12:16] + struct.pack(">H", flags | 0x800) + data[18:50] + b"\0\0" + data[52:]
        tables[str(tag)] = data
    if "hmtx" in tables and "maxp" in tables:
        # fontTools recompiles a transformed hmtx and drops repeated trailing advances, so compare
        # the metrics of every glyph; the number of long metrics follows from the table length.
        data, count = tables["hmtx"], struct.unpack(">H", tables["maxp"][4:6])[0]
        long = min((len(data) - 2 * count) // 2, count)
        if long > 0:
            pairs = [struct.unpack(">HH", data[4 * i:4 * i + 4]) for i in range(long)]
            tables["hmtx"] = pairs + [(pairs[-1][0], struct.unpack(">H", data[4 * long + 2 * i:4 * long + 2 * i + 2])[0]) for i in range(count - long)]
    return font.reader.sfntVersion, tables, glyphs(font)

def differences(a, b):
    if a[0] != b[0]: return "flavor"
    if a[1].keys() != b[1].keys(): return f"table set {sorted(a[1].keys() ^ b[1].keys())}"
    for tag in a[1]:
        if a[1][tag] != b[1][tag]: return f"table {tag} ({len(a[1][tag])} vs {len(b[1][tag])})"
    if a[2] != b[2]:
        if a[2] is None or b[2] is None or len(a[2]) != len(b[2]): return "glyph count"
        return "glyph %d" % next(i for i, (x, y) in enumerate(zip(a[2], b[2])) if x != y)
    return None

def opened(data, number=-1): return TTFont(io.BytesIO(data), fontNumber=number, lazy=True, recalcBBoxes=False, recalcTimestamp=False)
def read(path):
    with open(path, "rb") as f: return f.read()
def attempt(f, *args):
    try: return f(*args), None
    except Exception as e: return None, f"{type(e).__name__}: {e}"[:110]

web, sfnt = [], []
for root, _, files in os.walk(corpus):
    for name in files:
        path = os.path.join(root, name)
        if os.path.islink(path) or os.path.getsize(path) == 0 or "|" in path or "\n" in path: continue
        if name.lower().endswith(".woff2"): web.append(path)
        elif name.lower().endswith((".ttf", ".otf", ".ttc", ".otc")): sfnt.append(path)
web.sort(); sfnt.sort()
failed = 0
def report(title, counts, notes):
    print("==", title)
    for key, value in sorted(counts.items(), key=lambda kv: -kv[1]): print(f"   {value:5d} {key}")
    for note in notes[:60]: print("     ", note)

# 1. foreign WOFF2
out, codes, faces = batch("decode", web)
counts, notes = collections.Counter(), []
for i, path in enumerate(web):
    data = read(path)
    collection = data[4:8] == b"ttcf"
    theirs, why = (None, "collection") if collection else attempt(lambda: content(opened(data)))
    if codes[i] != "none":
        counts["refused: " + codes[i]] += 1
        if theirs is not None: notes.append(f"refused {codes[i]}, fontTools reads: {os.path.relpath(path, corpus)}")
        continue
    ours, error = attempt(lambda: [content(opened(read(f"{out}/{i}.{f}.sfnt"))) for f in range(faces[i])])
    if ours is None: counts["OURS UNREADABLE"] += 1; notes.append(f"unreadable {path}: {error}"); failed += 1; continue
    if collection: counts["collection read"] += 1; continue
    if theirs is None: counts["read, fontTools refuses"] += 1; notes.append(f"fontTools refuses {os.path.relpath(path, corpus)}: {why}"); continue
    difference = differences(theirs, ours[0])
    if difference: counts["DIFFERENT"] += 1; notes.append(f"different {path}: {difference}"); failed += 1
    else: counts["equal"] += 1
report(f"decode {len(web)} WOFF2", counts, notes)

# 2. encode, single fonts and collections
lines, origin = [], []
faces_dir = os.path.join(work, "faces"); os.makedirs(faces_dir, exist_ok=True)
for n, path in enumerate(sfnt):
    data = read(path)
    if data[:4] != b"ttcf": lines.append(path); origin.append((path, [data])); continue
    pack, sources = [], []
    count, = struct.unpack(">L", data[8:12])
    for k in range(min(count, 64)):
        font, error = attempt(lambda: opened(data, k))
        if font is None: break
        # a standalone copy of the face, written table by table without recompiling
        tables = {str(t): font.reader[t] for t in font.reader.keys()}
        head = 12 + 16 * len(tables); body = b""; directory = b""
        for tag, table in sorted(tables.items()):
            directory += struct.pack(">4sLLL", tag.encode("latin1"), 0, head + len(body), len(table))
            body += table + b"\0" * (-len(table) % 4)
        face = font.reader.sfntVersion.encode("latin1") + struct.pack(">HHHH", len(tables), 0, 0, 0) + directory + body
        name = f"{faces_dir}/{n}.{k}.sfnt"
        with open(name, "wb") as f: f.write(face)
        pack.append(name); sources.append(face)
    if pack: lines.append("|".join(pack)); origin.append((path, sources))
out, codes, sizes = batch("encode", lines)
again = [f"{out}/{i}.woff2" for i in range(len(lines)) if codes[i] == "none"]
back, back_codes, back_faces = batch("again", again)
index = {name: k for k, name in enumerate(again)}
counts, notes = collections.Counter(), []
good = []
for i, (path, sources) in enumerate(origin):
    single = len(sources) == 1
    before, why = attempt(lambda: [content(opened(s)) for s in sources])
    if codes[i] != "none":
        counts["refused: " + codes[i]] += 1
        if before is not None: notes.append(f"refused {codes[i]}, fontTools reads: {os.path.relpath(path, corpus)}")
        continue
    if before is None: counts["written, fontTools refuses the source"] += 1; notes.append(f"{os.path.relpath(path, corpus)}: {why}"); continue
    if single: after, why = attempt(lambda: [content(opened(read(f"{out}/{i}.woff2")))])
    else: after, why = attempt(lambda: [content(opened(read(f"{back}/{index[f'{out}/{i}.woff2']}.{k}.sfnt"))) for k in range(len(sources))])
    if after is None: counts["UNREADABLE"] += 1; notes.append(f"unreadable {path}: {why}"); failed += 1; continue
    # surplus loca entries: compare the glyphs that maxp declares
    difference = next((d for d in map(differences, before, after) if d), None)
    if difference: counts["DIFFERENT"] += 1; notes.append(f"different {path}: {difference}"); failed += 1
    else: counts["equal" if single else "collection equal"] += 1; good.append((path, sources))
report(f"encode {len(lines)} sfnt files at quality {quality}", counts, notes)

# 3. fontTools as the encoder
import brotli
import fontTools.ttLib.woff2 as w2
class Fast: # quality 2 instead of 11: only the container matters here
    MODE_FONT, MODE_TEXT, Decompressor, error = brotli.MODE_FONT, brotli.MODE_TEXT, brotli.Decompressor, brotli.error
    compress = staticmethod(lambda data, mode=brotli.MODE_FONT: brotli.compress(data, mode=mode, quality=2))
w2.brotli = Fast
made = os.path.join(work, "made"); os.makedirs(made, exist_ok=True)
lines, notes, counts = [], [], collections.Counter()
for n, (path, sources) in enumerate(good):
    if len(sources) != 1 or len(sources[0]) > 3_000_000: continue
    for v, tables in enumerate((["glyf", "loca"], ["glyf", "loca", "hmtx"], ["hmtx"], [])):
        if v and b"glyf" not in sources[0][:600]: continue
        name = f"{made}/{n}.{v}.woff2"
        def make():
            font = opened(sources[0]); font.flavor = "woff2"; font.flavorData = WOFF2FlavorData(transformedTables=tables)
            made_bytes = io.BytesIO(); font.save(made_bytes, reorderTables=None)
            with open(name, "wb") as f: f.write(made_bytes.getvalue())
        _, why = attempt(make)
        if why: counts["fontTools cannot write"] += 1; notes.append(f"{path}: {why}"); continue
        lines.append(name)
out, codes, faces = batch("foreign", lines)
for i, name in enumerate(lines):
    theirs, why = attempt(lambda: content(opened(read(name))))
    if codes[i] != "none":
        counts["refused: " + codes[i]] += 1
        if theirs is not None: notes.append(f"refused {codes[i]}: {name} from {good[int(os.path.basename(name).split('.')[0])][0]}"); 
        continue
    if theirs is None: counts["read, fontTools refuses"] += 1; continue
    difference = differences(theirs, content(opened(read(f"{out}/{i}.0.sfnt"))))
    if difference: counts["DIFFERENT"] += 1; notes.append(f"different {name}: {difference}"); failed += 1
    else: counts["equal"] += 1
report(f"decode {len(lines)} WOFF2 files made by fontTools", counts, notes)
print("FAILED" if failed else "PASSED", failed)
sys.exit(bool(failed))
