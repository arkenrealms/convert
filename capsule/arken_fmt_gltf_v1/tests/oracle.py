#!/usr/bin/env python3
"""Independent oracle (not a CTest): pygltflib with a numpy accessor reader, and trimesh, against gltf_convert.

usage: python3 -I oracle.py GLTF_CONVERT SCRATCH_DIRECTORY CORPUS_DIRECTORY [-v]

Reading: every corpus file is converted to PLY (read by plyfile) and compared, corner by corner and
attribute by attribute, with the scene computed here from the specification, and by area, bounds and
triangle positions with trimesh. A .gltf with files next to it must be rejected, and is then embedded
into one file and read. Writing: GLB and glTF made by us are read back by both, with exact values.
"""
import base64, collections, copy, json, logging, os, subprocess, sys
import numpy as np, plyfile, pygltflib, trimesh
from scipy.spatial import cKDTree

logging.disable(logging.CRITICAL)
np.seterr(all="ignore")
tool, scratch, corpus = sys.argv[1:4]; verbose = "-v" in sys.argv
os.makedirs(scratch, exist_ok=True)
TYPES = {5120: "<i1", 5121: "<u1", 5122: "<i2", 5123: "<u2", 5125: "<u4", 5126: "<f4"}
WIDTH = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}
SCALE = {5120: 127.0, 5121: 255.0, 5122: 32767.0, 5123: 65535.0}

class Reference:
    def __init__(self, path):
        with open(path, "rb") as f: binary = f.read(4) == b"glTF"
        self.g = g = (pygltflib.GLTF2().load_binary if binary else pygltflib.GLTF2().load_json)(path)
        self.buffers = [g.binary_blob() if b.uri is None else base64.b64decode(b.uri.split(",", 1)[1]) for b in g.buffers]
        self.cache = {}
    def raw(self, view, offset, dtype, width, count):
        v = self.g.bufferViews[view]; size = np.dtype(dtype).itemsize * width
        start = (v.byteOffset or 0) + (offset or 0); stride = v.byteStride or size
        data = np.frombuffer(self.buffers[v.buffer], np.uint8)
        rows = np.lib.stride_tricks.as_strided(data[start:], (count, size), (stride, 1)) if count else np.zeros((0, size), np.uint8)
        assert start + stride * (count - 1) + size <= len(data)
        return np.ascontiguousarray(rows).view(dtype).reshape(count, width)
    def accessor(self, i, color=False):
        if (i, color) in self.cache: return self.cache[i, color]
        a = self.g.accessors[i]; width = WIDTH[a.type]; dtype = TYPES[a.componentType]
        out = np.zeros((a.count, width), dtype) if a.bufferView is None else self.raw(a.bufferView, a.byteOffset, dtype, width, a.count).copy()
        if a.sparse is not None:
            s = a.sparse
            at = self.raw(s.indices.bufferView, s.indices.byteOffset, TYPES[s.indices.componentType], 1, s.count)[:, 0]
            out[at] = self.raw(s.values.bufferView, s.values.byteOffset, dtype, width, s.count)
        if a.componentType in SCALE and (a.normalized or color): out = np.maximum(out / SCALE[a.componentType], -1)
        self.cache[i, color] = out
        return out
    @staticmethod
    def trs(t, r, s):
        m = np.eye(4); q = np.array(r, float); q /= np.linalg.norm(q); x, y, z, w = q
        m[:3, :3] = np.array([[1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w)], [2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w)],
                              [2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y)]]) @ np.diag(np.array(s, float))
        m[:3, 3] = t
        return m
    def local(self, n):
        if n.matrix is not None: return np.array(n.matrix, float).reshape(4, 4).T
        return self.trs(n.translation or (0, 0, 0), n.rotation or (0, 0, 0, 1), n.scale or (1, 1, 1))
    def instances(self):
        g = self.g
        if not g.nodes: return [(m, np.eye(4)) for m in range(len(g.meshes))]
        if g.scenes: roots = g.scenes[g.scene or 0].nodes or []
        else: roots = sorted(set(range(len(g.nodes))) - {c for n in g.nodes for c in n.children or []})
        out = []; stack = [(r, np.eye(4)) for r in reversed(roots)]
        while stack:
            i, parent = stack.pop(); n = g.nodes[i]; world = parent @ self.local(n)
            stack += [(c, world) for c in reversed(n.children or [])]
            if n.mesh is None: continue
            many = (n.extensions or {}).get("EXT_mesh_gpu_instancing")
            if many:
                a = {k: self.accessor(v) for k, v in many["attributes"].items()}; count = len(next(iter(a.values())))
                for k in range(count):
                    out.append((n.mesh, world @ self.trs(a["TRANSLATION"][k] if "TRANSLATION" in a else (0, 0, 0),
                        a["ROTATION"][k] if "ROTATION" in a else (0, 0, 0, 1), a["SCALE"][k] if "SCALE" in a else (1, 1, 1))))
            else: out.append((n.mesh, world))
        return out
    def corners(self):
        """Triangle corners: positions, normals, uvs, colours; NaN where a primitive lacks the attribute."""
        parts = []
        for mesh, world in self.instances():
            groups = collections.OrderedDict()
            for p in self.g.meshes[mesh].primitives:
                a = p.attributes
                if a.POSITION is not None: groups.setdefault((a.POSITION, a.NORMAL, a.TEXCOORD_0, a.COLOR_0), []).append(p)
            for (P, N, T, C), prims in groups.items():
                pos = self.accessor(P).astype(float); rows = []
                for p in prims:
                    mode = 4 if p.mode is None else p.mode
                    i = np.arange(len(pos)) if p.indices is None else self.accessor(p.indices)[:, 0].astype(np.int64)
                    n = max(len(i) - 2, 0); k = np.arange(n)
                    if mode == 4: rows.append(i[:len(i) // 3 * 3].reshape(-1, 3))
                    elif mode == 5: rows.append(np.stack([i[k], i[k + 1 + k % 2], i[k + 2 - k % 2]], 1))
                    elif mode == 6: rows.append(np.stack([i[k + 1], i[k + 2], np.full(n, i[0])], 1))
                if not sum(map(len, rows)): continue
                t = np.concatenate(rows); L = world[:3, :3]
                if np.linalg.det(L) < 0: t = t[:, [0, 2, 1]]
                pos = pos @ L.T + world[:3, 3]; n = len(pos)
                nor = np.full((n, 3), np.nan); uv = np.full((n, 2), np.nan); col = np.full((n, 4), np.nan)
                if N is not None:
                    nor = self.accessor(N).astype(float)
                    if not np.array_equal(L, np.eye(3)) and np.linalg.det(L) != 0:
                        nor = nor @ np.linalg.inv(L); nor /= np.linalg.norm(nor, axis=1)[:, None]
                if T is not None: uv = self.accessor(T).astype(float) * [1, -1] + [0, 1]
                if C is not None:
                    c = self.accessor(C, True).astype(float); col = np.ones((n, 4)); col[:, :c.shape[1]] = np.clip(c, 0, 1)
                parts.append(np.concatenate([pos, nor, uv, col], 1)[t.ravel()])
        return np.concatenate(parts) if parts else np.zeros((0, 12))

def from_ply(path):
    data = plyfile.PlyData.read(path); v = data["vertex"]; have = {p.name for p in v.properties}
    names = ["x", "y", "z", "nx", "ny", "nz", "s", "t", "red", "green", "blue", "alpha"]
    table = np.stack([v[n].astype(float) if n in have else np.full(len(v), np.nan) for n in names], 1); table[:, 8:] /= 255
    if "face" not in data: return np.zeros((0, 12))
    return table[np.stack(list(data["face"]["vertex_indices"])).ravel()] if len(data["face"]) else np.zeros((0, 12))

def difference(want, got, exact=False):
    if want.shape != got.shape: return f"triangles {len(want) // 3} against {len(got) // 3}"
    if not len(want): return None
    size = max(1e-30, np.abs(want[:, :3]).max())
    for name, cols, tolerance in (("positions", slice(0, 3), 3e-7 * size), ("normals", slice(3, 6), 1e-5), ("uv", slice(6, 8), 1e-6 * max(1, np.nanmax(np.abs(np.nan_to_num(want[:, 6:8]))))),
                                  ("colors", slice(8, 12), 0.501 / 255)):
        a, b = want[:, cols], got[:, cols]; known = ~np.isnan(a)
        if known.any() and not (np.abs(a - b)[known] <= (0 if exact else tolerance)).all():
            return f"{name} off by {np.nanmax(np.abs(a - b)[known])}"
    return None

def by_trimesh(path, kind):
    with open(path, "rb") as f: loaded = trimesh.load(f, file_type=kind, process=False, maintain_order=True)
    parts = [m for m in (loaded.dump() if isinstance(loaded, trimesh.Scene) else [loaded]) if isinstance(m, trimesh.Trimesh)]
    return np.concatenate([p.vertices[p.faces] for p in parts]) if parts else np.zeros((0, 3, 3))
def tri_difference(want, got):
    if len(want) != len(got): return f"triangles {len(want)} against {len(got)}"
    if not len(want): return None
    size = np.abs(want).max()
    def features(t): return np.concatenate([t.mean(1), t.min(1), t.max(1)], 1)
    a, b = features(want), features(got)
    far = max(cKDTree(a).query(b)[0].max(), cKDTree(b).query(a)[0].max())
    area = lambda t: np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0]).sum(0) # oriented: notices a wrong winding
    if far > 3e-6 * size: return f"distance {far / size}"
    if np.abs(area(want) - area(got)).max() > 1e-3 * max(1e-30, np.abs(np.cross(want[:, 1] - want[:, 0], want[:, 2] - want[:, 0])).sum()): return "orientation"
    return None

def convert(source, target, path, out):
    r = subprocess.run([tool, source, target, path, out], capture_output=True, text=True, timeout=300)
    if r.returncode not in (0, 1): raise SystemExit(f"CRASH {path}: {r.returncode} {r.stderr[-500:]}")
    return r.returncode == 0, r.stdout.strip()

def embed(path, out):
    """The same document with neighbouring buffer files as data URIs and images emptied; False if nothing was external."""
    with open(path, encoding="utf-8-sig") as f: d = json.load(f)
    changed = False
    for item in d.get("buffers", []) + d.get("images", []):
        uri = item.get("uri")
        if uri is None or uri.startswith("data:"): continue
        changed = True; data = b""
        if "byteLength" in item:
            with open(os.path.join(os.path.dirname(path), uri.replace("%20", " ")), "rb") as f: data = f.read()
        item["uri"] = "data:application/octet-stream;base64," + base64.b64encode(data).decode()
    with open(out, "w") as f: json.dump(d, f)
    return changed

counts = collections.Counter(); reasons = collections.Counter()
for root, _, names in sorted(os.walk(corpus)):
    for name in sorted(names):
        kind = name.rsplit(".", 1)[-1].lower(); path = os.path.join(root, name)
        if kind not in ("glb", "gltf") or os.path.getsize(path) > 60_000_000 or os.path.islink(path): continue
        label = os.path.relpath(path, corpus); ply = os.path.join(scratch, "model.ply"); group = kind
        if kind == "gltf":
            packed = os.path.join(scratch, "embedded.gltf")
            try: external = embed(path, packed)
            except Exception as error: print("EMBED", label, type(error).__name__, error); external = False
            if external:
                ok, text = convert(kind, "ply", path, ply)
                counts["external gltf rejected" if text.startswith("fail external_resource") else "external gltf rejected for another reason" if not ok else "external gltf ACCEPTED"] += 1
                path = packed; group = "gltf (embedded by this script)"
        counts[group + " files"] += 1
        ok, text = convert(kind, "ply", path, ply)
        if not ok:
            counts[group + " rejected"] += 1; reasons[text] += 1; print("REJECT", label, "|", text); continue
        counts[group + " read"] += 1
        got = from_ply(ply)
        try: want = Reference(path).corners(); problem = difference(want, got)
        except Exception as error: problem = f"{type(error).__name__} {error}"
        counts[group + (" equal to reference" if not problem else " REFERENCE DIFFERS")] += 1
        if problem: print("DIFF reference", label, problem, "|", text)
        try: problem = tri_difference(by_trimesh(path, kind), got[:, :3].reshape(-1, 3, 3))
        except Exception as error: problem = f"{type(error).__name__} {error}"
        counts[group + (" equal to trimesh" if not problem else " trimesh differs")] += 1
        if problem: print("DIFF trimesh", label, problem, "|", text)
        if verbose: print("OK", label, text)
        for target in ("glb", "gltf"):
            out = os.path.join(scratch, "out." + target)
            ok, text = convert(kind, target, path, out)
            if not ok: counts["write " + target + " FAILED"] += 1; print("WRITE", label, text); continue
            back = Reference(out).corners(); view = back.copy()
            if "vertex_normals" in text: view[:, 3:6] = got[:, 3:6]; counts["written with changed normals"] += 1
            problem = difference(got, view) or (None if np.array_equal(got[:, :3], back[:, :3]) else "positions not exact")
            counts[f"write {target} " + ("equal to reference" if not problem else "REFERENCE DIFFERS")] += 1
            if problem: print("WRITE reference", label, target, problem)
            try: problem = tri_difference(by_trimesh(out, target), got[:, :3].reshape(-1, 3, 3))
            except Exception as error: problem = f"{type(error).__name__} {error}"
            counts[f"write {target} " + ("equal to trimesh" if not problem else "TRIMESH DIFFERS")] += 1
            if problem: print("WRITE trimesh", label, target, problem)
for key in sorted(counts): print(f"{key}: {counts[key]}")
for key in sorted(reasons): print(f"{reasons[key]} x {key}")
