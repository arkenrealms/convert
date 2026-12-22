#!/usr/bin/env python3
"""Independent oracle (not a CTest): trimesh and a small lxml reader against threemf_convert.

usage: python3 -I oracle.py THREEMF_CONVERT SCRATCH_DIRECTORY CORPUS_DIRECTORY [-v]
needs: pip install trimesh lxml networkx scipy plyfile

Every corpus file is read by us (exported as binary PLY, parsed by plyfile) and must give the triangles that
the lxml reader below gives, in the same order; 3MF is also compared with trimesh, as a set of triangles.
Every package we write is read back by trimesh (3MF) and lxml (AMF); every readable model is also exported by
trimesh to 3MF and read by us.
"""
import collections, io, logging, os, re, subprocess, sys, zipfile
import numpy as np, plyfile, trimesh
from lxml import etree
from scipy.spatial import cKDTree

logging.disable(logging.CRITICAL)
tool, scratch, corpus = sys.argv[1:4]
os.makedirs(scratch, exist_ok=True)
UNITS = {"micron": .001, "micrometer": .001, "millimeter": 1, "centimeter": 10, "inch": 25.4, "foot": 304.8, "feet": 304.8, "meter": 1000,
         "millimeters": 1}
PATH = "{http://schemas.microsoft.com/3dmanufacturing/production/2015/06}path"

def local(e): return etree.QName(e).localname if isinstance(e.tag, str) else ""
def kids(e, name): return [c for c in e if local(c) == name]
def parse(data): return etree.fromstring(data, etree.XMLParser(resolve_entities=False, huge_tree=True))
def matrix(e):
    m = np.eye(4)
    if e.get("transform"): m[:, :3] = np.array(e.get("transform").split(), float).reshape(4, 3)
    return m                                      # row vectors
def place(v, m): return (np.c_[v, np.ones(len(v))] @ m)[:, :3]
def emit(out, v, f, m):
    if len(f):
        if np.linalg.det(m[:3, :3]) < 0: f = f[:, [0, 2, 1]]
        out.append(place(v, m)[f])

def lxml_3mf(path):
    z = zipfile.ZipFile(path); names = {n.lower(): n for n in z.namelist()}
    part = lambda n: parse(z.read(names[n.strip("/").lower()]))
    root = "3D/3dmodel.model"
    for r in part("_rels/.rels"):
        if r.get("Type", "").endswith("/3dmodel"): root = r.get("Target")
    docs = {}
    def doc(n):
        n = n.strip("/").lower()
        if n not in docs:
            objects = {}
            d = part(n)
            for o in [o for r in kids(d, "resources") for o in kids(r, "object")]: objects[o.get("id")] = o
            docs[n] = d, objects
        return docs[n]
    out = []
    def walk(n, i, m):
        o = doc(n)[1][i]
        for mesh in kids(o, "mesh"):
            v = np.array([[float(p.get(k)) for k in "xyz"] for vs in kids(mesh, "vertices") for p in kids(vs, "vertex")]).reshape(-1, 3)
            f = np.array([[int(t.get(k)) for k in ("v1", "v2", "v3")] for ts in kids(mesh, "triangles") for t in kids(ts, "triangle")], int).reshape(-1, 3)
            emit(out, v, f, m)
        for c in [c for cs in kids(o, "components") for c in kids(cs, "component")]: walk(c.get(PATH) or n, c.get("objectid"), matrix(c) @ m)
    d, objects = doc(root)
    scale = np.diag([UNITS[d.get("unit", "millimeter")]] * 3 + [1.0])
    items = [i for b in kids(d, "build") for i in kids(b, "item")]
    for i in items: walk(i.get(PATH) or root, i.get("objectid"), matrix(i) @ scale)
    if not items: return None
    return np.concatenate(out) if out else np.zeros((0, 3, 3))

def lxml_amf(path):
    data = open(path, "rb").read()
    if data[:2] == b"PK":
        z = zipfile.ZipFile(path); data = z.read([n for n in z.namelist() if n.lower().endswith(".amf")][0])
    d = parse(data); objects = {}; used = set(); out = []
    for e in d:
        if local(e) in ("object", "constellation"): objects[e.get("id")] = e
        used |= {i.get("objectid") for i in kids(e, "instance")} if isinstance(e.tag, str) else set()
    def walk(i, m):
        e = objects[i]
        for mesh in kids(e, "mesh"):
            v = np.array([[float(p.find("{*}coordinates/{*}" + k).text) for k in "xyz"] for vs in kids(mesh, "vertices") for p in kids(vs, "vertex")]).reshape(-1, 3)
            for volume in kids(mesh, "volume"):
                emit(out, v, np.array([[int(t.find("{*}" + k).text) for k in ("v1", "v2", "v3")] for t in kids(volume, "triangle")], int).reshape(-1, 3), m)
        for n in kids(e, "instance"):
            g = lambda k, default=0.0: float(n.findtext("{*}" + k) or default)
            x, y, zz = np.radians([g("rx"), g("ry"), g("rz")]); c, s = np.cos, np.sin
            rx = np.array([[1, 0, 0], [0, c(x), -s(x)], [0, s(x), c(x)]]); ry = np.array([[c(y), 0, s(y)], [0, 1, 0], [-s(y), 0, c(y)]])
            rz = np.array([[c(zz), -s(zz), 0], [s(zz), c(zz), 0], [0, 0, 1]])
            t = np.eye(4); t[:3, :3] = (rz @ ry @ rx).T; t[3, :3] = g("deltax"), g("deltay"), g("deltaz")
            walk(n.get("objectid"), t @ m)
    for i in objects:
        if i not in used: walk(i, np.diag([UNITS[(d.get("unit") or "millimeter").lower()]] * 3 + [1.0]))
    return np.concatenate(out) if out else np.zeros((0, 3, 3))

def by_trimesh(path):
    with open(path, "rb") as f: s = trimesh.load_scene(f, file_type="3mf", process=False, maintain_order=True)
    out = []
    for node in s.graph.nodes_geometry:           # instances, not merged and not processed
        m, name = s.graph[node]; g = s.geometry[name]
        emit(out, np.asarray(g.vertices), np.asarray(g.faces), np.asarray(m).T)
    return (np.concatenate(out) if out else np.zeros((0, 3, 3))) * UNITS[(s.units or "millimeter")]

def by_plyfile(path):
    data = plyfile.PlyData.read(path); v = data["vertex"]
    faces = np.array([list(f) for f in data["face"]["vertex_indices"]], dtype=np.int64).reshape(-1, 3)
    return np.stack([v["x"], v["y"], v["z"]], axis=1)[faces]

def tolerance(a): return 4e-7 * max(float(np.abs(a).max()) if len(a) else 0, 1e-30) * 3
def ordered(a, b):
    if a.shape != b.shape: return "DIFF"
    a = a.astype(np.float32); b = b.astype(np.float32)
    return "exact" if np.array_equal(a, b) else "rounding" if np.abs(a.astype(float) - b).max() <= tolerance(a) else "DIFF"
def as_set(a, b):
    if a.shape != b.shape: return "DIFF"
    if not len(a): return "exact"
    a = a.astype(np.float32).astype(float).reshape(-1, 9); b = b.astype(np.float32).astype(float).reshape(-1, 9)
    turns = lambda t: np.concatenate([t, np.roll(t, 3, 1), np.roll(t, 6, 1)])
    d = max(cKDTree(turns(a)).query(b)[0].max(), cKDTree(turns(b)).query(a)[0].max())
    return "exact" if d == 0 else "rounding" if d <= tolerance(a) * 3 else "DIFF"

def convert(source, target, path, out):
    r = subprocess.run([tool, source, target, path, out], capture_output=True, text=True, timeout=300)
    if r.returncode not in (0, 1): raise SystemExit(f"CRASH {path}: {r.returncode} {r.stderr[-500:]}")
    return r.returncode == 0, r.stdout.strip()
def attempt(read, *a):
    try: return read(*a), None
    except Exception as e: return None, type(e).__name__

counts = collections.Counter()
def note(key, verdict, label, text=""):
    counts[f"{key}: {verdict}"] += 1
    if verdict not in ("exact", "rounding") or "-v" in sys.argv: print(verdict, key, "|", label, "|", text)
ply, three, amf, theirs = (os.path.join(scratch, n) for n in ("m.ply", "m.3mf", "m.amf", "t.3mf"))
for folder, _, files in sorted(os.walk(corpus)):
    for file in sorted(files):
        path = os.path.join(folder, file); kind = file.rsplit(".", 1)[-1].lower()
        if kind not in ("3mf", "amf") or os.path.islink(path): continue
        label = os.path.relpath(path, corpus); id = "threemf" if kind == "3mf" else "amf"
        counts[kind + " files"] += 1
        ok, text = convert(id, "ply", path, ply)
        reference, why = attempt(lxml_3mf if kind == "3mf" else lxml_amf, path)
        if not ok:
            counts[kind + " rejected"] += 1
            print("REJECT", label, "|", text, "| lxml:", why or (len(reference) if reference is not None else "empty build")); continue
        counts[kind + " read"] += 1
        ours = by_plyfile(ply)
        note(kind + " by lxml", why or ("empty build" if reference is None else ordered(reference, ours)), label, text)
        if kind == "3mf":
            other, why = attempt(by_trimesh, path)
            note("3mf by trimesh", why or as_set(other, ours), label, text)
        if not len(ours): continue
        usable = ours[[len(np.unique(t)) == 3 for t in plyfile.PlyData.read(ply)["face"]["vertex_indices"]]]
        if not len(usable): print("only degenerate triangles", label); continue
        ok, text = convert(id, "threemf", path, three); assert ok, (label, text)
        note("write 3mf by trimesh", as_set(by_trimesh(three), usable), label, text)
        note("write 3mf by lxml", ordered(lxml_3mf(three), usable), label, text)
        ok, text = convert(id, "amf", path, amf); assert ok, (label, text)
        note("write amf by lxml", ordered(lxml_amf(amf), usable), label, text)
        s = trimesh.Scene(); v, f = usable.reshape(-1, 3).astype(float), np.arange(len(usable) * 3).reshape(-1, 3)
        turn = trimesh.transformations.rotation_matrix(0.3, [1, 2, 3], [4, 5, 6])
        s.add_geometry(trimesh.Trimesh(v, f, process=False), transform=np.eye(4)); s.add_geometry(trimesh.Trimesh(v, f, process=False), transform=turn)
        open(theirs, "wb").write(s.export(file_type="3mf"))
        ok, text = convert("threemf", "ply", theirs, ply); assert ok, (label, text)
        out = []; emit(out, v, f, np.eye(4)); emit(out, v, f, turn.T)
        note("trimesh export read by us", as_set(np.concatenate(out), by_plyfile(ply)), label, text)
for key in sorted(counts): print(f"{key}: {counts[key]}")
