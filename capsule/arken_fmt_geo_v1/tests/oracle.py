#!/usr/bin/env python3
"""Independent oracle for arken_fmt_geo_v1 over a corpus of real files.

    python3 -I oracle.py path/to/arken-fmt-geo-geo_tests CORPUS_DIR [files per format]

Not part of ctest. The mappings below are written from NOTES.md with Python's json and
xml.etree (and gpxpy when installed), sharing no code with the capsule. For every file both
sides must agree on acceptance, or the disagreement is listed with its reason.
"""
import collections, json, math, os, re, subprocess, sys, tempfile
import xml.etree.ElementTree as ET
try:
    import gpxpy
except ImportError:
    gpxpy = None

tool, corpus, per_format = sys.argv[1], sys.argv[2], int(sys.argv[3]) if len(sys.argv) > 3 else 150
work = tempfile.mkdtemp(prefix="arken-geo-oracle-")
total = collections.Counter()
problems = []


def convert(source, target, path, *options):
    out = os.path.join(work, "out." + target)
    done = subprocess.run([tool, "--convert", source, target, path, out, *options], capture_output=True, text=True, errors="replace")
    if done.returncode not in (0, 2):
        problems.append((path, f"exit {done.returncode}"))
    return (out, done.stdout) if done.returncode == 0 else (None, done.stdout.strip())


def load(path):
    with open(path, encoding="utf-8") as handle:
        return json.load(handle)


def files(extension):
    found = []
    for base, _, names in os.walk(corpus):
        found += [os.path.join(base, n) for n in names if n.lower().endswith("." + extension)]
    groups = collections.defaultdict(list)
    for path in sorted(found):
        groups[os.path.relpath(path, corpus).split(os.sep)[0]].append(path)
    picked = []  # evenly from every repository
    share = max(1, per_format // max(1, len(groups)))
    for group in sorted(groups.values(), key=len):
        share = max(1, (per_format - len(picked)) // max(1, len(groups)))
        step = max(1, math.ceil(len(group) / max(share, 20)))
        picked += group[::step]
    return picked


def local(element):
    return element.tag.rsplit("}", 1)[-1] if isinstance(element.tag, str) else ""


def text(element):
    return "".join(element.itertext())


def kids(element, name):
    return [c for c in element if local(c) == name]


def kml_tuples(value):
    # white space around commas is tolerated
    return [[float(p) for p in t.split(",") if p][:3] for t in re.sub(r"\s*,\s*", ",", value).split()]


def area(ring):
    return sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(ring, ring[1:]))


def kml_parts(g):
    name = local(g)
    if name in ("Point", "LineString", "LinearRing"):
        c = [t for k in kids(g, "coordinates") for t in kml_tuples(text(k))]
        if not c:
            return []
        return [("Point", c[0])] if name == "Point" or len(c) == 1 else [("LineString", c)]
    if name == "Polygon":
        rings = []
        for side in ("outerBoundaryIs", "innerBoundaryIs"):
            for b in kids(g, side):
                for r in kids(b, "LinearRing"):
                    c = [t for k in kids(r, "coordinates") for t in kml_tuples(text(k))]
                    if len(c) > 2 and c[0] != c[-1]:
                        c.append(c[0])
                    rings.append((side, c))
        if not rings or not rings[0][1]:
            return []
        if len(rings[0][1]) < 4:
            return [("Point", rings[0][1][0])] if len(rings[0][1]) == 1 else [("LineString", rings[0][1])]
        return [("Polygon", [c for _, c in rings if len(c) >= 4])]
    if name == "Track":
        c = [[float(v) for v in text(k).split()] for k in kids(g, "coord") if text(k).split()]
        return [] if not c else [("Point", c[0])] if len(c) == 1 else [("LineString", c)]
    if name == "Model":
        l = kids(g, "Location")[0]
        return [("Point", [float(text(kids(l, k)[0])) for k in ("longitude", "latitude", "altitude") if kids(l, k)])]
    if name in ("MultiGeometry", "MultiTrack"):
        return [p for c in g for p in kml_parts(c)]
    return []


def normal(kind, coordinates):
    """Rings are compared without their direction, which the reader may correct."""
    if kind != "Polygon":
        return (kind, coordinates)
    return (kind, [min(r, r[::-1]) for r in coordinates])


def parts(geometry):
    if geometry is None:
        return []
    kind = geometry["type"]
    if kind == "GeometryCollection":
        return [p for g in geometry["geometries"] for p in parts(g)]
    if kind.startswith("Multi"):
        return [normal(kind[5:], c) for c in geometry["coordinates"]]
    return [normal(kind, geometry["coordinates"])] if geometry["coordinates"] else []


def three(value):
    """Positions cut to longitude, latitude and elevation, all KML and GPX can hold."""
    if isinstance(value, (list, tuple)):
        return value[:3] if value and isinstance(value[0], (int, float)) else [three(v) for v in value]
    return value


def check_kml(path, root, out):
    ours = load(out)["features"]
    theirs = [e for e in root.iter() if local(e) == "Placemark"]
    if len(ours) != len(theirs):
        return f"{len(ours)} features for {len(theirs)} placemarks"
    parents = {c: p for p in root.iter() for c in p}
    for mine, p in zip(ours, theirs):
        want = [normal(*x) for g in p for x in kml_parts(g)]
        if parts(mine["geometry"]) != want:
            return f"geometry differs: {str(parts(mine['geometry']))[:150]} / {str(want)[:150]}"
        for name in ("name", "description"):
            found = kids(p, name)
            if (mine["properties"].get(name) if found else None) != (text(found[0]) if found else None):
                return f"{name} differs"
        folders, up = [], parents.get(p)
        while up is not None:
            if local(up) in ("Folder", "Document"):
                outer = local(up) == "Document" and local(parents.get(up, root)) in ("kml", "Document") and (parents.get(up) is None or local(parents[up]) == "kml")
                name = "" if outer or not kids(up, "name") else text(kids(up, "name")[0]).strip()
                folders += [name] if name else []
            up = parents.get(up)
        if "/".join(reversed(folders)) != mine["properties"].get("folder", "") and not any(d.get("name") == "folder" for d in p.iter()):
            return f"folder differs: {folders} / {mine['properties'].get('folder')}"
        seen = {"name", "description", "snippet", "timestamp", "begin", "end", "address", "phoneNumber", "visibility", "open", "folder"}
        for data in (d for e in kids(p, "ExtendedData") for d in e.iter() if local(d) in ("Data", "SimpleData")):
            key = data.get("name")
            if key in seen or key is None:
                continue
            seen.add(key)
            value = text(data) if local(data) == "SimpleData" else (text(kids(data, "value")[0]) if kids(data, "value") else None)
            got = mine["properties"].get(key, "<missing>")
            same = got == value or (isinstance(got, bool) and got == (value.strip() in ("1", "true"))) \
                or (isinstance(got, (int, float)) and float(value) == got) or (got is None and not (value or "").strip())
            if not same:
                return f"property {key}: {got!r} / {value!r}"
    return None


def gpx_expected(root):
    def position(p):
        e = [text(x).strip() for x in kids(p, "ele")]
        try:
            return [float(p.get("lon")), float(p.get("lat"))] + ([float(e[0])] if e else [])
        except ValueError:
            return [float(p.get("lon")), float(p.get("lat"))]
    rows = []
    for e in root:
        name = local(e)
        title = text(kids(e, "name")[0]) if kids(e, "name") else None
        if name == "wpt":
            rows.append(([("Point", position(e))], title, None))
        elif name in ("rte", "trk"):
            lines = [kids(e, "rtept")] if name == "rte" else [kids(s, "trkpt") for s in kids(e, "trkseg")]
            times = [[text(kids(p, "time")[0]).strip() if kids(p, "time") else None for p in l] for l in lines if len(l) > 1]
            rows.append(([("LineString", [position(p) for p in l]) for l in lines if len(l) > 1], title, times))
            rows += [([("Point", position(l[0]))], text(kids(l[0], "name")[0]) if kids(l[0], "name") else None, None) for l in lines if len(l) == 1]
    return rows


def check_gpx(path, root, out):
    ours, want = load(out)["features"], gpx_expected(root)
    if len(ours) != len(want):
        return f"{len(ours)} features for {len(want)}"
    for mine, (geometry, name, times) in zip(ours, want):
        if parts(mine["geometry"]) != geometry:
            return "geometry differs"
        if mine["properties"].get("name") != name:
            return "name differs"
        if times and any(t for line in times for t in line):
            got = mine["properties"]["coordinateProperties"]["times"]
            got = got if mine["geometry"]["type"].startswith("Multi") else [got]
            if [[t.strip() if t else t for t in line] for line in got] != times:
                return "times differ"
    return None


def count_positions(node):
    if isinstance(node, list):
        return 1 if node and isinstance(node[0], (int, float)) else sum(map(count_positions, node))
    return sum(count_positions(g) for g in node.get("geometries", [])) + count_positions(node.get("coordinates", [])) if node else 0


def follow_up(kind, path, first):
    """The other two writers: our KML and GPX must be readable by other software and hold every position."""
    collection = load(first)
    positions = sum(count_positions(f["geometry"]) for f in collection["features"])
    for target in ("kml", "gpx"):
        out, note = convert(kind, target, path)
        if out is None:
            total[f"{kind} to {target} refused: {note.split(':')[0]}"] += 1
            continue
        root = ET.parse(out).getroot()
        if target == "kml":
            got = sum(len(text(e).split()) for e in root.iter() if local(e) == "coordinates") + sum(1 for e in root.iter() if local(e) == "coord")
        else:
            got = sum(1 for e in root.iter() if local(e) in ("wpt", "rtept", "trkpt"))
            if gpxpy:
                with open(out, encoding="utf-8") as handle:
                    parsed = gpxpy.parse(handle)
                other = len(parsed.waypoints) + sum(len(r.points) for r in parsed.routes) + sum(len(s.points) for t in parsed.tracks for s in t.segments)
                if other != got:
                    problems.append((path, f"gpxpy reads {other} of {got} points"))
        if got != positions:
            problems.append((path, f"{target}: {got} positions written of {positions}"))
        again, note = convert(target, "geojson", out)
        if again is None:
            problems.append((path, f"own {target} rejected: {note}"))
            continue
        back = [p for f in load(again)["features"] for p in parts(f["geometry"])]
        if target == "kml" and three(back) != three([p for f in collection["features"] for p in parts(f["geometry"])]):
            problems.append((path, "KML round trip changed a geometry"))
        total[f"{kind} to {target}"] += 1


for kind, check in (("kml", check_kml), ("gpx", check_gpx), ("geojson", None)):
    for path in files(kind):
        total[kind + " files"] += 1
        out, note = convert(kind, "geojson", path)
        if out is not None:
            kept = os.path.join(work, "first.geojson")
            os.replace(out, kept)
            out = kept
        try:
            reference = load(path) if kind == "geojson" else ET.parse(path).getroot()
        except (ValueError, ET.ParseError, LookupError) as error:
            reference = None
            if out is not None:
                total[f"{kind} accepted, python refuses: {str(error)[:40]}"] += 1
                follow_up(kind, path, out)
                continue
        if out is None:
            total[f"{kind} rejected: {note}"] += 1
            if os.environ.get("VERBOSE"):
                print("rejected", path, note, "" if reference is not None else "(python refuses too)")
            continue
        total[kind + " accepted"] += 1
        if kind == "geojson":
            mine = load(out)
            same = mine == reference or mine["features"] == [reference] or (mine["features"] and mine["features"][0].get("geometry") == reference)
            difference = None if same else "GeoJSON changed"
        else:
            difference = check(path, reference, out)
        if kind == "gpx" and gpxpy and not difference:
            try:
                with open(path, "rb") as handle:
                    parsed = gpxpy.parse(handle)
                n = len(parsed.waypoints) + sum(len(r.points) for r in parsed.routes) + sum(len(s.points) for t in parsed.tracks for s in t.segments)
                if n != sum(count_positions(f["geometry"]) for f in load(out)["features"]):
                    difference = f"gpxpy reads {n} points"
                total["gpx compared with gpxpy"] += 1
            except Exception as error:  # gpxpy rejects what the reference mapping accepts
                total[f"gpx refused by gpxpy: {type(error).__name__}"] += 1
        if difference:
            problems.append((path, difference))
        follow_up(kind, path, out)
for name, count in sorted(total.items()):
    print(f"{count:6} {name}")
for path, what in problems:
    print("PROBLEM", path, what)
sys.exit(1 if problems else 0)
