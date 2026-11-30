#!/usr/bin/env python3
"""Build the low-poly SO-ARM100 meshes for the 3D view in mapping_editor.html.

Source: https://github.com/TheRobotStudio/SO-ARM100 (Apache-2.0), Simulation/SO100/assets/*.stl.
Each STL is simplified to a few hundred triangles, quantised to 16 bit and written as one base64 blob
between the /*ARM-MESH-BEGIN*/ and /*ARM-MESH-END*/ markers in tools/mapping_editor.html.

    pip install trimesh fast-simplification numpy
    python3 tools/mkarm.py <path to SO-ARM100/Simulation/SO100/assets>
    python3 tools/mkweb.py        # re-bake the page into the firmware
"""
import base64, json, os, re, struct, sys
import numpy as np
import trimesh, fast_simplification

HERE = os.path.dirname(os.path.abspath(__file__))
# link, file, target triangles, kind (0 = printed plastic, 1 = servo)
PARTS = [
    ("base",      "Base.stl",                  756, 0), ("base",      "Base_Motor.stl",            110, 1),
    ("shoulder",  "Rotation_Pitch.stl",        594, 0), ("shoulder",  "Rotation_Pitch_Motor.stl",  110, 1),
    ("upper_arm", "Upper_Arm.stl",             540, 0), ("upper_arm", "Upper_Arm_Motor.stl",       110, 1),
    ("lower_arm", "Lower_Arm.stl",             594, 0), ("lower_arm", "Lower_Arm_Motor.stl",       110, 1),
    ("wrist",     "Wrist_Pitch_Roll.stl",      540, 0), ("wrist",     "Wrist_Pitch_Roll_Motor.stl", 110, 1),
    ("gripper",   "Fixed_Jaw.stl",             540, 0), ("gripper",   "Fixed_Jaw_Motor.stl",       110, 1),
    ("jaw",       "Moving_Jaw.stl",            396, 0),
]

def main(src):
    meta, blob = [], bytearray()
    total = 0
    for link, fn, target, kind in PARTS:
        m = trimesh.load(os.path.join(src, fn))
        m.merge_vertices(); m.update_faces(m.nondegenerate_faces()); m.remove_unreferenced_vertices()
        v, f = np.asarray(m.vertices, np.float64), np.asarray(m.faces, np.int64)
        v2, f2 = fast_simplification.simplify(v.astype(np.float32), f.astype(np.int32), target_count=target, agg=5)
        if len(f2) > 1.4 * target:                      # simplifier got stuck (teeth, non-manifold bits): cluster vertices on a grid
            cell = float((v2.max(0) - v2.min(0)).max()) / 40
            while True:
                key = np.floor((v2 - v2.min(0)) / cell).astype(np.int64)
                _, first, inv = np.unique(key, axis=0, return_index=True, return_inverse=True)
                inv = inv.reshape(-1)
                nv = np.zeros((len(first), 3)); cnt = np.zeros(len(first))
                np.add.at(nv, inv, v2); np.add.at(cnt, inv, 1); nv /= cnt[:, None]
                ff = inv[f2]
                ok = (ff[:, 0] != ff[:, 1]) & (ff[:, 1] != ff[:, 2]) & (ff[:, 0] != ff[:, 2])
                ff = ff[ok]
                if len(ff) <= 1.3 * target or cell > 0.05: break
                cell *= 1.12
            used = np.unique(ff); remap = -np.ones(len(nv), np.int64); remap[used] = np.arange(len(used))
            v2, f2 = nv[used].astype(np.float32), remap[ff]
        lo, hi = v2.min(0), v2.max(0)
        sc = np.maximum((hi - lo) / 65535.0, 1e-9)
        q = np.round((v2 - lo) / sc).astype("<u2")
        fi = f2.astype("<u2")
        meta.append({"l": link, "k": kind, "o": [round(float(x), 6) for x in lo], "s": [float(x) for x in sc],
                     "nv": len(q), "nf": len(fi), "p": len(blob)})
        blob += q.tobytes() + fi.tobytes()
        total += len(fi)
        print("%-28s %6d -> %4d tris, %4d verts" % (fn, len(f), len(fi), len(q)))
    js = "/*ARM-MESH-BEGIN*/const ARM_MESH=%s;const ARM_BLOB='%s';/*ARM-MESH-END*/" % (
        json.dumps(meta, separators=(",", ":")), base64.b64encode(bytes(blob)).decode())
    html_path = os.path.join(HERE, "mapping_editor.html")
    html = open(html_path, encoding="utf-8").read()
    html, n = re.subn(r"/\*ARM-MESH-BEGIN\*/.*?/\*ARM-MESH-END\*/", lambda _m: js, html, flags=re.S)
    if n != 1:
        sys.exit("markers not found in mapping_editor.html")
    open(html_path, "w", encoding="utf-8").write(html)
    print("total %d triangles, blob %d bytes, js %d chars" % (total, len(blob), len(js)))

if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "SO-ARM100/Simulation/SO100/assets")
