#!/usr/bin/env python3
"""Independent oracle for arken_fmt_geo2_v1 over a corpus of real files.

    python3 -I oracle.py path/to/arken-fmt-geo2-geo2_tests CORPUS_DIR

Not part of ctest. Needs fitparse, python-tcxparser and shapely (oracle tools only). FIT is compared
with fitparse, TCX with xml.etree and python-tcxparser, KMZ with zipfile plus the KML reader on the
extracted document, TopoJSON with a decoder written here from the specification, WKT with shapely.
"""
import collections, json, math, os, random, subprocess, sys, tempfile, zipfile, datetime
import xml.etree.ElementTree as ET
import fitparse, shapely, shapely.wkt, shapely.geometry
import tcxparser

tool, corpus = sys.argv[1:3]
work = tempfile.mkdtemp(prefix="arken-geo2-oracle-")
total, problems, refused = collections.Counter(), [], collections.defaultdict(list)


def convert(source, target, path, *options):
    out = os.path.join(work, "out." + target)
    done = subprocess.run([tool, "--convert", source, target, path, out, *options], capture_output=True, text=True, errors="replace")
    if done.returncode not in (0, 2):
        problems.append((path, f"exit {done.returncode}"))
    return (out, done.stdout) if done.returncode == 0 else (None, done.stdout.strip())


def load(path):
    with open(path, encoding="utf-8") as handle:
        return json.load(handle)


def files(*extensions):
    found = []
    for base, _, names in os.walk(corpus):
        if ".git" not in base.split(os.sep):
            found += [os.path.join(base, n) for n in names if n.lower().endswith(extensions)]
    return sorted(found)


def close(a, b, tolerance=1e-9):
    if a is None or b is None or isinstance(a, str) or isinstance(b, str):
        return a == b
    return abs(a - b) <= tolerance * max(1, abs(b))


def rows(feature):
    """(position or None, {name: value}) of each point, whatever geometry holds them."""
    geometry, properties = feature["geometry"], feature["properties"]
    if geometry is None:
        columns = properties.get("samples", {})
        count = max([len(c) for c in columns.values()], default=0)
        return [(None, {k: c[i] for k, c in columns.items()}) for i in range(count)]
    if geometry["type"] == "Point":
        values = {("times" if k == "time" else k): v for k, v in properties.items()}
        return [(geometry["coordinates"], values)]
    columns = properties.get("coordinateProperties", {})
    return [(p, {k: c[i] for k, c in columns.items()}) for i, p in enumerate(geometry["coordinates"])]


def check_fit(path):
    out, report = convert("fit", "geojson", path)
    try:
        messages = list(fitparse.FitFile(path).get_messages())
        error = None
    except Exception as failure:  # fitparse raises many types
        messages, error = [], f"{type(failure).__name__}: {failure}"
    records = [m for m in messages if m.name == "record"]
    relevant = records or [m for m in messages if m.name in ("lap", "session", "course", "course_point")]
    if out is None:
        refused["fit"].append((path, report, error or f"fitparse reads {len(relevant)} relevant messages"))
        return None if error or not relevant else "refused"
    if error and "Invalid field size" in error:
        total["fit accepted, field sizes fitparse refuses"] += 1  # SDK and fitdecode read such a field as bytes
        return None
    if error:
        return f"accepted, but fitparse says {error}"
    features = [f for f in load(out)["features"] if f["properties"]["kind"] != "course_point"]
    ours = [r for f in features for r in rows(f)]
    theirs = []
    for r in records:
        v = {}
        for f in r.fields:  # fitparse lets an invalid compressed_speed_distance hide a valid distance
            if v.get(f.name) is None:
                v[f.name] = f.value
        if v.get("position_lat") is not None and v.get("position_long") is not None:
            theirs.append((v, True))
        else:
            theirs.append((v, False))
    if any(position for position, _ in ours):
        theirs = [t for t in theirs if t[1]]
    if len(ours) != len(theirs):
        return f"{len(ours)} points for {len(theirs)} records"
    names = {"hr": "heart_rate", "cad": "cadence", "atemp": "temperature"}
    compared = 0
    for (position, values), (v, _) in zip(ours, theirs):
        if position:
            for mine, field in ((position[0], "position_long"), (position[1], "position_lat")):
                if not close(mine, v[field] * 180 / 2**31):
                    return f"{field} differs"
        elevation = position[2] if position and len(position) > 2 else values.get("ele")
        want = v.get("enhanced_altitude") if v.get("enhanced_altitude") is not None else v.get("altitude")
        if not close(elevation, want):
            return f"altitude {elevation} for {want}"
        for name, mine in values.items():
            if name in ("ele", "kind", "laps") or position and name not in values:
                continue
            if name == "times":
                want = v.get("timestamp")
                want = want.strftime("%Y-%m-%dT%H:%M:%SZ") if isinstance(want, datetime.datetime) else want
                if isinstance(want, int):  # seconds since power-on; dated like the FIT SDK does
                    want = (datetime.datetime(1989, 12, 31) + datetime.timedelta(seconds=want)).strftime("%Y-%m-%dT%H:%M:%SZ")
            else:
                field = names.get(name, name)
                want = v.get("enhanced_" + field) if v.get("enhanced_" + field) is not None else v.get(field)
                if isinstance(want, (str, tuple)) or name in ("activity_type", "left_right_balance", "stroke_type"):
                    continue  # enumerations are kept as numbers
            if not close(mine, want):
                return f"{name} is {mine}, fitparse has {want}"
            compared += 1
        for name in ("heart_rate", "cadence", "power", "distance", "temperature"):
            short = {v: k for k, v in names.items()}.get(name, name)
            if v.get(name) is not None and values.get(short) is None:
                return f"{name} was lost"
    total["fit values"] += compared
    for kind in ("lap", "session"):
        want = [{f.name: f.value for f in m.fields} for m in messages if m.name == kind]
        mine = [l for f in features for l in f["properties"].get("laps", [])] if kind == "lap" else [f["properties"] for f in features]
        if want and len(mine) != len(want):
            return f"{len(mine)} {kind}s for {len(want)}"
        for a, b in zip(mine, sorted(want, key=lambda m: m.get("start_time") or datetime.datetime.min)):
            for name in ("total_timer_time", "total_elapsed_time", "total_distance", "total_calories", "avg_heart_rate", "max_power", "sport", "intensity", "lap_trigger", "total_ascent"):
                if not close(a.get(name), b.get(name)) and not (name == "sport" and kind == "lap"):
                    return f"{kind} {name}: {a.get(name)} for {b.get(name)}"
                total["fit values"] += 1
    return ""


def local(e):
    return e.tag.rsplit("}", 1)[-1]


def under(e, *names):
    for name in names:
        e = next((c for c in e if local(c) == name), None) if e is not None else None
    return e.text.strip() if e is not None and e.text else None


def check_tcx(path):
    out, report = convert("tcx", "geojson", path)
    try:
        root = ET.parse(path).getroot()
    except ET.ParseError as error:
        refused["tcx"].append((path, report, str(error)))
        return None if out is None else "accepted malformed XML"
    if out is None:
        try:
            [float(e.text) for e in root.iter() if local(e) in ("LatitudeDegrees", "LongitudeDegrees")]
        except ValueError as error:
            refused["tcx"].append((path, report, str(error)))
            return None
        return "refused: " + report
    owners = [e for e in root.iter() if local(e) in ("Activity", "Course")]
    ours = [f for f in load(out)["features"] if f["properties"]["kind"] != "course_point"]
    if len(owners) != len(ours):
        return f"{len(ours)} features for {len(owners)}"
    for owner, feature in zip(owners, ours):
        points = [p for p in owner.iter() if local(p) == "Trackpoint"]
        located = [p for p in points if under(p, "Position", "LatitudeDegrees")]
        mine = rows(feature)
        if len(mine) != len(located or points):
            return f"{len(mine)} points for {len(located or points)}"
        for (position, values), p in zip(mine, located or points):
            number = lambda *names: None if under(p, *names) is None else float(under(p, *names))
            if located and not (close(position[0], number("Position", "LongitudeDegrees")) and close(position[1], number("Position", "LatitudeDegrees"))):
                return "position differs"
            if not close(position[2] if located and len(position) > 2 else values.get("ele"), number("AltitudeMeters")):
                return "altitude differs"
            for name, want in (("times", under(p, "Time")), ("distance", number("DistanceMeters")), ("hr", number("HeartRateBpm", "Value")), ("cad", number("Cadence")),
                               ("speed", number("Extensions", "TPX", "Speed")), ("power", number("Extensions", "TPX", "Watts"))):
                if name == "cad" and want is None:
                    want = number("Extensions", "TPX", "RunCadence")
                if not close(values.get(name), want):
                    return f"{name} is {values.get(name)}, not {want}"
                total["tcx values"] += 1
    if any(local(e) == "Activity" for e in owners):
        try:
            parser = tcxparser.TCXParser(path)
            if [r[1].get("hr") for r in rows(ours[0]) if r[1].get("hr")] != parser.hr_values() and len(owners) == 1 and all(under(p, "Position", "LatitudeDegrees") for p in owners[0].iter() if local(p) == "Trackpoint"):
                return "tcxparser heart rates differ"
        except Exception as error:
            total[f"tcxparser: {type(error).__name__}"] += 1
    # The writer's output describes the same activity and re-reads equal.
    again, _ = convert("geojson", "tcx", out)
    ET.parse(again)
    back, _ = convert("tcx", "geojson", again)
    for a, b in zip(ours, load(back)["features"]):
        if a["geometry"] and a["geometry"] != b["geometry"]:
            return "geometry changed by the TCX round trip"
    return ""


def check_kmz(path):
    out, report = convert("kmz", "geojson", path)
    try:
        archive = zipfile.ZipFile(path)
        names = [n for n in archive.namelist() if n.lower().endswith(".kml") and not n.startswith("__MACOSX")]
        name = next((n for n in names if n.lower() == "doc.kml"), names[0] if names else None)
        text = archive.read(name) if name else None
    except Exception as error:
        refused["kmz"].append((path, report, str(error)))
        return None if out is None else "accepted a bad archive"
    if text is None:
        refused["kmz"].append((path, report, "no kml inside"))
        return None if out is None else "no kml inside"
    ours = load(out) if out else report
    kml = os.path.join(work, "in.kml")
    with open(kml, "wb") as handle:
        handle.write(text)
    direct, why = convert("kml", "geojson", kml)
    if direct is None:
        refused["kmz"].append((path, report, why))
        return None if out is None and why == report else "differs from the KML reader"
    if out is None:
        return "refused: " + report
    if load(direct) != ours:
        return "differs from the KML reader"
    marks = sum(1 for e in ET.fromstring(text).iter() if isinstance(e.tag, str) and local(e) == "Placemark")
    return "" if marks == len(ours["features"]) else f"{len(ours['features'])} features for {marks} placemarks"


def topo_features(t):
    """TopoJSON to GeoJSON, from the specification."""
    transform = t.get("transform")
    k, d = (transform["scale"], transform["translate"]) if transform else ((1, 1), (0, 0))
    point = lambda p: [p[0] * k[0] + d[0], p[1] * k[1] + d[1], *p[2:]] if transform else p
    arcs = []
    for arc in t["arcs"]:
        x = y = 0
        line = []
        for p in arc:
            if transform:
                x, y = x + p[0], y + p[1]
                line.append(point([x, y, *p[2:]]))
            else:
                line.append(p)
        arcs.append(line)

    def join(indices, least):
        line = []
        for i in indices:
            arc = arcs[i] if i >= 0 else arcs[~i][::-1]
            line = line[:-1] + arc
        while line and len(line) < least:
            line = line + [line[0]]
        return line

    def shape(g):
        kind = g.get("type")
        if kind is None:
            return None
        if kind == "GeometryCollection":
            return {"type": kind, "geometries": [s for s in map(shape, g["geometries"]) if s]}
        c = {"Point": lambda: point(g["coordinates"]), "MultiPoint": lambda: [point(p) for p in g["coordinates"]],
             "LineString": lambda: join(g["arcs"], 2), "MultiLineString": lambda: [join(a, 2) for a in g["arcs"]],
             "Polygon": lambda: [join(a, 4) for a in g["arcs"]], "MultiPolygon": lambda: [[join(a, 4) for a in p] for p in g["arcs"]]}[kind]()
        return {"type": kind, "coordinates": c}

    out = []
    for name, o in t["objects"].items():
        for g in o["geometries"] if o.get("type") == "GeometryCollection" else [o]:
            out.append((shape(g), g.get("id"), g.get("properties") or {}, name))
    return out


def near(a, b):
    if isinstance(a, list):
        return len(a) == len(b) and all(map(near, a, b))
    if isinstance(a, dict):
        return a.keys() == b.keys() and all(near(a[k], b[k]) for k in a)
    return close(a, b, 1e-12) if isinstance(a, (int, float)) and not isinstance(a, bool) else a == b


def check_topojson(path):
    out, report = convert("topojson", "geojson", path)
    if out is None:
        refused["topojson"].append((path, report, ""))
        return None
    theirs, ours = topo_features(load(path)), load(out)["features"]
    if len(theirs) != len(ours):
        return f"{len(ours)} features for {len(theirs)}"
    for (geometry, identity, properties, name), feature in zip(theirs, ours):
        mine = dict(feature["properties"])
        if len(load(path)["objects"]) > 1:
            mine = {k: v for k, v in mine.items() if v != name or k in properties}
        if not near(feature["geometry"], geometry) or feature.get("id") != identity or mine != properties:
            return f"feature {identity} differs"
        total["topojson features"] += 1
    return ""


def random_geometry(r, kind, z, depth=0):
    p = lambda: tuple(round(r.uniform(-90, 90), r.randrange(0, 15)) for _ in range(3 if z else 2))
    ring = lambda: (lambda c: c + [c[0]])([p() for _ in range(r.randrange(3, 7))])
    make = shapely.geometry
    if kind == "GeometryCollection":
        return make.GeometryCollection([random_geometry(r, k, z, depth + 1) for k in r.choices(KINDS[:-1] if depth > 2 else KINDS, k=r.randrange(1, 4))])
    return {"Point": lambda: make.Point(p()), "LineString": lambda: make.LineString([p() for _ in range(r.randrange(2, 9))]), "Polygon": lambda: make.Polygon(ring(), [ring() for _ in range(r.randrange(3))]),
            "MultiPoint": lambda: make.MultiPoint([p() for _ in range(r.randrange(1, 5))]), "MultiLineString": lambda: make.MultiLineString([[p(), p(), p()] for _ in range(r.randrange(1, 4))]),
            "MultiPolygon": lambda: make.MultiPolygon([(ring(), [ring()] * r.randrange(2)) for _ in range(r.randrange(1, 4))]), "LinearRing": lambda: make.LinearRing(ring())}[kind]()


KINDS = ["Point", "LineString", "Polygon", "MultiPoint", "MultiLineString", "MultiPolygon", "LinearRing", "GeometryCollection"]


def check_wkt():
    r = random.Random(7)
    source = os.path.join(work, "in.wkt")
    for round_ in range(300):
        shapes = [random_geometry(r, r.choice(KINDS), r.random() < 0.4) for _ in range(6)]
        with open(source, "w") as handle:
            for s in shapes:
                handle.write(r.choice([lambda: s.wkt, lambda: shapely.to_wkt(s, rounding_precision=-1), lambda: shapely.to_wkt(s, rounding_precision=-1, old_3d=True)])() + "\n")
        with open(source) as handle:
            theirs = [shapely.wkt.loads(l) for l in handle]
        out, report = convert("wkt", "geojson", source)
        if out is None:
            return problems.append((source, report))
        for f, s in zip(load(out)["features"], theirs, strict=True):
            want = json.loads(json.dumps(shapely.geometry.mapping(s)).replace("LinearRing", "LineString"))
            if not near(f["geometry"], want):
                return problems.append((source, f"differs: {f['geometry']} / {want}"))
        written, _ = convert("wkt", "wkt", source)
        with open(written) as handle:
            for line, s in zip(handle, theirs, strict=True):
                again = shapely.wkt.loads(line)
                if json.dumps(shapely.geometry.mapping(again)) != json.dumps(shapely.geometry.mapping(s)).replace("LinearRing", "LineString"):
                    return problems.append((source, "written WKT differs in shapely: " + line[:200] + " / " + s.wkt[:200]))
                total["wkt geometries"] += 1


def topologies():
    for path in files(".topojson", ".json"):
        try:
            if load(path).get("type") == "Topology":
                yield path
        except (ValueError, AttributeError):
            pass


for kind, check, paths in (("fit", check_fit, files(".fit")), ("tcx", check_tcx, files(".tcx")), ("kmz", check_kmz, files(".kmz")), ("topojson", check_topojson, topologies())):
    for path in paths:
        verdict = check(path)
        total[kind + " files"] += 1
        total[kind + (" equal" if verdict == "" else " refused by both" if verdict is None else " DIFFERENT")] += 1
        if verdict:
            problems.append((path, verdict))
        if verdict == "":
            for target in ("kml", "gpx", "tcx", "wkt"):  # other writers
                out, report = convert(kind, target, path)
                total[f"{kind} to {target} " + ("written" if out else report.split(":")[0])] += 1
                if out and convert(target, "geojson", out)[0] is None:
                    problems.append((path, f"the {target} output does not re-read"))
check_wkt()
for name, count in sorted(total.items()):
    print(f"{count:8} {name}")
for kind, entries in refused.items():
    for path, ours, theirs in entries:
        print(f"refused {kind} {os.path.relpath(path, corpus)}: {ours} / {theirs}")
for path, why in problems:
    print("PROBLEM", path, why)
sys.exit(bool(problems))
