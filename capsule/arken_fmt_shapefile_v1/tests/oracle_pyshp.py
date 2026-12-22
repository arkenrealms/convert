#!/usr/bin/env python3
"""Compare the shapefile capsule with pyshp (pip install pyshp) on real files.

    python3 -I oracle_pyshp.py TEST_EXECUTABLE DIRECTORY...

Every *.shp below the directories is packed with its .dbf/.shx/.prj/.cpg into a ZIP and
decoded as shapezip; the bare .shp is decoded as shp; every *.zip is decoded as it is.
Geometry types, coordinates and typed attributes must be equal. Not part of the test run.
"""
import collections, datetime, io, json, logging, math, pathlib, subprocess, sys, tempfile, warnings, zipfile

import shapefile

warnings.simplefilter("ignore")
logging.disable(logging.CRITICAL)
Z = {11, 13, 15, 18}


def run(exe, kind, path, *layer):
    out = subprocess.run([exe, "--json", kind, str(path), *layer], capture_output=True, timeout=600)
    if out.returncode:
        raise SystemExit(f"{path}: exit {out.returncode} {out.stderr[-300:]}")
    return json.loads(out.stdout.decode("utf-8"))


def geometry(shape):
    if shape is None or shape.shapeType == 0:
        return None
    zs = list(shape.z) if shape.shapeType in Z and getattr(shape, "z", None) is not None else None
    points = [tuple(p[:2]) for p in shape.points]
    if zs is not None:
        points = [p + (z,) for p, z in zip(points, zs, strict=True)]
    if len(points) == 1 and all(math.isnan(v) for v in points[0][:2]):
        points = []
    shape.points = points
    return json.loads(json.dumps(shape.__geo_interface__))


def value(v):
    return v.isoformat() if isinstance(v, datetime.date) else v


def expected(files, encoding):
    r = shapefile.Reader(**{k: io.BytesIO(v) for k, v in files.items() if k in ("shp", "dbf", "shx")}, encoding=encoding)
    shapes = [geometry(s) for s in r.iterShapes()]
    if "dbf" not in files:
        return [(g, {}) for g in shapes]
    names = [f[0] for f in r.fields if f[0] != "DeletionFlag"]
    rows = [None if rec is None else list(zip(names, map(value, rec))) for rec in r.dbf_reader.iterRecords(deleted_as_None=True)]
    return [(shapes[i] if i < len(shapes) else None, rows[i] if i < len(rows) else None) for i in range(max(len(shapes), len(rows)))]


def differs(got, want):
    if len(got) != len(want):
        return f"{len(got)} features, expected {len(want)}"
    for i, (feature, (geom, props)) in enumerate(zip(got, want)):
        if feature["geometry"] != geom:
            return f"feature {i} geometry: {json.dumps(feature['geometry'])[:200]} expected {json.dumps(geom)[:200]}"
        mine = feature["properties"]
        if props is None or props == {}:
            if mine != props:
                return f"feature {i} properties: {mine} expected {props}"
            continue
        # Positional, because this decoder renames repeated field names.
        for (name, a), (wname, b) in zip(mine.items(), props, strict=True):
            if type(a) is not type(b) or a != b:
                return f"feature {i} {name}/{wname}: {a!r} expected {b!r}"
    return None


def check(exe, label, files, results, archive=None, layer=()):
    with tempfile.TemporaryDirectory() as tmp:
        path = archive
        if path is None:
            path = pathlib.Path(tmp) / "a.zip"
            with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
                for k, v in files.items():
                    z.writestr("a." + k, v)
        got = run(exe, "shapezip", path, *layer)
        bare = None
        if archive is None:
            main = pathlib.Path(tmp) / "a.shp"
            main.write_bytes(files["shp"])
            bare = run(exe, "shp", main)
    if "error" in got:
        results["rejected: " + got["error"]].append(label)
        return
    report = dict(got["report"])
    encoding = report.get("encoding", "utf-8")
    try:
        want = expected(files, "utf-8" if encoding.startswith("cp9") else encoding)
    except Exception as e:  # pyshp cannot read it
        results[f"accepted, pyshp fails: {type(e).__name__}"].append(f"{label}: {str(e)[:150]}")
        return
    problem = differs(got["collection"]["features"], want)
    if problem is None and bare is not None and "index_ignored" not in report and "records_outside_index" not in report:
        if "error" in bare:
            problem = "bare .shp: " + bare["error"]
        elif [f["geometry"] for f in bare["collection"]["features"]] != [f["geometry"] for f in got["collection"]["features"][:len(bare["collection"]["features"])]]:
            problem = "bare .shp differs from the ZIP"
    # Where this decoder departs from pyshp on purpose (NOTES.md), the report says so.
    known = [name for name in ("rings_closed", "holes_outside_outer_rings", "polygons_wound_backwards", "points_outside_parts_dropped") if name in report]
    if problem and " geometry: " in problem and known:
        results["different by design: " + ", ".join(known)].append(label)
        return
    results["DIFFERENT" if problem else "equal"].append(label + (": " + problem if problem else ""))
    if not problem:
        results["features compared"].append(len(want))


def main():
    exe, results = sys.argv[1], collections.defaultdict(list)
    for root in map(pathlib.Path, sys.argv[2:]):
        for shp in sorted(p for p in root.rglob("*") if p.suffix.lower() == ".shp"):
            files = {"shp": shp.read_bytes()}
            for other in shp.parent.glob(shp.stem.replace("[", "[[]") + ".*"):
                if other.suffix.lower()[1:] in ("dbf", "shx", "prj", "cpg"):
                    files[other.suffix.lower()[1:]] = other.read_bytes()
            check(exe, str(shp), files, results)
        for path in sorted(root.rglob("*.zip")):
            layers = collections.defaultdict(dict)
            if not zipfile.is_zipfile(path):
                error = run(exe, "shapezip", path).get("error", "ACCEPTED")
                results["not a ZIP: " + error].append(str(path))
                continue
            with zipfile.ZipFile(path) as z:
                for name in z.namelist():
                    stem, dot, extension = name.rpartition(".")
                    if extension.lower() in ("shp", "dbf", "shx", "prj", "cpg"):
                        layers[stem][extension.lower()] = z.read(name)
            for stem, files in layers.items():
                if "shp" in files:
                    check(exe, f"{path}!{stem}", files, results, path, (stem,))
    for key, items in sorted(results.items()):
        print(f"{key}: {sum(items) if key == 'features compared' else len(items)}")
        if key not in ("equal", "features compared"):
            print("".join(f"    {item}\n" for item in items), end="")
    return 1 if results["DIFFERENT"] else 0


sys.exit(main())
