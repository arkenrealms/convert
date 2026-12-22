#!/usr/bin/env python3
"""Independent oracle (not a CTest): trimesh, numpy-stl and plyfile against mesh_convert.

usage: python3 -I oracle.py MESH_CONVERT SCRATCH_DIRECTORY CORPUS_DIRECTORY

For every corpus file: our reading (exported as binary PLY, parsed by plyfile) must have exactly the
float32 triangles that trimesh reads from the original, as a multiset of rotation-normalized triangles.
Every format we write is then read back by trimesh (and numpy-stl for STL) with the same requirement.
"""
import collections, logging, os, subprocess, sys
import numpy as np
import plyfile, stl, trimesh

logging.disable(logging.CRITICAL)
tool, scratch, corpus = sys.argv[1:4]
os.makedirs(scratch, exist_ok=True)

def soup(triangles):
    t = np.asarray(triangles, dtype=np.float32).reshape(-1, 9) + np.float32(0)
    if not len(t):
        return t
    options = np.stack([t, np.roll(t, 3, axis=1), np.roll(t, 6, axis=1)], axis=1)
    keys = [np.ascontiguousarray(options[:, i]).astype(">f4") for i in range(3)]
    best = options[:, 0].copy()
    for i in (1, 2):
        less = np.zeros(len(t), bool); equal = np.ones(len(t), bool)
        for c in range(9):
            less |= equal & (options[:, i, c] < best[:, c]); equal &= options[:, i, c] == best[:, c]
        best[less] = options[less, i]
    return best[np.lexsort(best.T[::-1])]

def by_trimesh(path, kind):
    with open(path, "rb") as f:
        loaded = trimesh.load(f, file_type=kind, process=False, maintain_order=True)
    if isinstance(loaded, trimesh.Scene):
        parts = [g for g in loaded.dump() if isinstance(g, trimesh.Trimesh)]
        return np.concatenate([p.vertices[p.faces] for p in parts]) if parts else np.zeros((0, 3, 3))
    return loaded.vertices[loaded.faces] if hasattr(loaded, "faces") else np.zeros((0, 3, 3))

def by_plyfile(path):
    data = plyfile.PlyData.read(path)
    v = data["vertex"]; points = np.stack([v["x"], v["y"], v["z"]], axis=1)
    faces = np.array([list(f) for f in data["face"]["vertex_indices"]], dtype=np.int64).reshape(-1, 3)
    return points[faces]

def convert(source, target, path, out, *extra):
    r = subprocess.run([tool, source, target, path, out, *extra], capture_output=True, text=True, timeout=300)
    if r.returncode not in (0, 1):
        raise SystemExit(f"CRASH {path}: {r.returncode} {r.stderr[-500:]}")
    return r.returncode == 0, r.stdout.strip()

counts = collections.Counter(); problems = []
for root, _, names in sorted(os.walk(corpus)):
    for name in sorted(names):
        kind = name.rsplit(".", 1)[-1].lower(); path = os.path.join(root, name)
        if kind not in ("stl", "obj", "ply", "off") or os.path.getsize(path) > 25_000_000 or os.path.islink(path):
            continue
        label = os.path.relpath(path, corpus); counts[kind + " files"] += 1
        out = os.path.join(scratch, "model.ply")
        ok, text = convert(kind, "ply", path, out)
        try:
            expected = soup(by_trimesh(path, kind))
        except BaseException as error:
            expected = None; reason = type(error).__name__
        if not ok:
            counts[kind + " rejected"] += 1
            print("REJECT", label, "|", text, "| trimesh:", reason if expected is None else f"{len(expected)} triangles")
            continue
        counts[kind + " read"] += 1
        ours = soup(by_plyfile(out))
        if expected is None:
            counts[kind + " unreadable by trimesh"] += 1; print("ONLY-US", label, "|", reason, "|", text)
        elif expected.shape != ours.shape or not np.array_equal(expected, ours):
            counts[kind + " differ"] += 1; print("DIFF", label, "| trimesh", len(expected), "ours", len(ours), "|", text)
        else:
            counts[kind + " exact"] += 1
        if "-v" in sys.argv: print("OK", label, text)
        if not len(ours):
            continue
        for target, extra in (("stl", ()), ("stl", ("ascii",)), ("obj", ()), ("ply", ()), ("ply", ("ascii",)), ("off", ())):
            written = os.path.join(scratch, "out." + target)
            ok, text = convert(kind, target, path, written, *extra)
            if not ok:
                counts["write " + target + " failed"] += 1; print("WRITE-FAIL", label, target, extra, text); continue
            readers = [("trimesh", lambda: by_trimesh(written, target))]
            if target == "stl": readers.append(("numpy-stl", lambda: stl.mesh.Mesh.from_file(written).vectors))
            if target == "ply": readers.append(("plyfile", lambda: by_plyfile(written)))
            for reader, read in readers:
                try: same = np.array_equal(soup(read()), ours)
                except BaseException as error: same = False; print("  ", type(error).__name__, error)
                key = f"write {target}{' ascii' if extra else ''} by {reader}"
                counts[key + (" exact" if same else " DIFF")] += 1
                if not same: print("WRITE-DIFF", label, target, extra, reader)
for key in sorted(counts): print(f"{key}: {counts[key]}")
