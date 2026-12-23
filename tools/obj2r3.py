#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
obj2r3.py -- 扫描目录下的 OBJ 文件，按序号转换为 LightBleed 引擎的数据头 model_data.h

用法:
  python obj2r3.py                      # 扫描脚本所在目录（该目录没有 OBJ 时再扫描一级子目录）
  python obj2r3.py <目录>               # 扫描指定目录
  python obj2r3.py <目录> --index 2     # 直接选第 2 个，不交互
  python obj2r3.py <目录> --out <输出目录> --name model_data.h
  python obj2r3.py <目录> --scale 0.5 --ns myscene --emissive window,lamp
  python obj2r3.py <目录> --struct island_base,tower --tiny flowers,grass

输出（只生成这一个文件，不生成其他东西）:
  <输出目录>/model_data.h   引擎数据头：namespace <模型名> 数据 + 别名 namespace model = <模型名>;
                            输出目录默认是所选 OBJ 所在目录，可用 --out / --name 修改。
                            把它覆盖到 LightBleedViewer 工程文件夹即可编译烧录。

支持:
  * OBJ: v / vn / vt / f（任意边数多边形，耳切三角化）、o / g / usemtl / mtllib、负下标
  * MTL: Kd（反照率）、d / Tr（透明度，< 1 的件自动排到不透明件之后）
  * 扩展顶点色 v x y z r g b（0..1 或 0..255 均可），有顶点色时优先于 Kd
  * 法线按面重算（平面着色）；多边形朝向按 Newell 法线与 vn 判定
  * 剔除档位：默认 1 普通；包围球半径 <= 0.30 m 且最长边 <= 0.55 m 自动归 2 小件；
    --struct / --tiny 可按对象名强制指定；--emissive 指定的材质拆成自发光件（room |= 0x40）
"""

import argparse
import collections
import math
import os
import re
import sys

DEFAULT_KD = (0.8, 0.8, 0.8)

# ---------------------------------------------------------------- 工具函数
def clamp(v, lo, hi):
    return lo if v < lo else (hi if v > hi else v)


def sanitize_ns(name):
    s = re.sub(r"[^0-9A-Za-z_]", "_", name).lower()
    s = re.sub(r"_+", "_", s).strip("_")
    if not s:
        s = "scene"
    if s[0].isdigit():
        s = "m_" + s
    return s


def i16(v):
    q = int(round(v * 1024.0))
    return max(-32767, min(32767, q))


def i8(v):
    q = int(round(v * 127.0))
    return max(-127, min(127, q))


def norm(v):
    l = math.sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2])
    if l < 1e-12:
        return (0.0, 1.0, 0.0)
    return (v[0] / l, v[1] / l, v[2] / l)


# ---------------------------------------------------------------- OBJ / MTL 解析
def parse_mtl(path):
    mats = {}
    cur = None
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            s = line.split("#", 1)[0].strip()
            if not s:
                continue
            t = s.split()
            k = t[0]
            if k == "newmtl":
                cur = " ".join(t[1:])
                mats.setdefault(cur, {"kd": DEFAULT_KD, "alpha": 1.0, "has_kd": False})
            elif cur is None:
                continue
            elif k == "Kd" and len(t) >= 4:
                try:
                    mats[cur]["kd"] = (clamp(float(t[1]), 0.0, 1.0),
                                       clamp(float(t[2]), 0.0, 1.0),
                                       clamp(float(t[3]), 0.0, 1.0))
                    mats[cur]["has_kd"] = True
                except ValueError:
                    pass
            elif k == "d" and len(t) >= 2:
                try:
                    val = float(t[2]) if (t[1] == "-halo" and len(t) >= 3) else float(t[1])
                    mats[cur]["alpha"] = clamp(val, 0.0, 1.0)
                except ValueError:
                    pass
            elif k == "Tr" and len(t) >= 2:
                try:
                    mats[cur]["alpha"] = clamp(1.0 - float(t[1]), 0.0, 1.0)
                except ValueError:
                    pass
    return mats


def parse_obj(path):
    """返回 verts[(x,y,z,col|None)], norms[(x,y,z)], faces[(group, mat, [(vi,ni)])], mtllibs[]"""
    verts, norms, faces, mtllibs = [], [], [], []
    group, mat = "default", None
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        for ln, line in enumerate(f, 1):
            s = line.split("#", 1)[0].strip()
            if not s:
                continue
            t = s.split()
            op = t[0]
            if op == "v" and len(t) >= 4:
                x, y, z = float(t[1]), float(t[2]), float(t[3])
                col = None
                if len(t) >= 7:
                    try:
                        r, g, b = float(t[4]), float(t[5]), float(t[6])
                        if max(r, g, b) > 1.5:
                            r, g, b = r / 255.0, g / 255.0, b / 255.0
                        col = (clamp(r, 0.0, 1.0), clamp(g, 0.0, 1.0), clamp(b, 0.0, 1.0))
                    except ValueError:
                        col = None
                verts.append((x, y, z, col))
            elif op == "vn" and len(t) >= 4:
                norms.append((float(t[1]), float(t[2]), float(t[3])))
            elif op == "mtllib":
                mtllibs.append(" ".join(t[1:]))
            elif op in ("o", "g"):
                group = " ".join(t[1:]) or "default"
            elif op == "usemtl":
                mat = " ".join(t[1:]) or None
            elif op == "f":
                if len(t) < 4:
                    raise ValueError("第 %d 行面顶点不足: %s" % (ln, s[:60]))
                corners = []
                for tok in t[1:]:
                    p = tok.split("/")
                    v = int(p[0])
                    vi = v - 1 if v > 0 else len(verts) + v
                    ni = -1
                    if len(p) >= 3 and p[2]:
                        n = int(p[2])
                        ni = n - 1 if n > 0 else len(norms) + n
                    corners.append((vi, ni))
                faces.append((group, mat, corners))
    for g, m, corners in faces:
        for v, n in corners:
            if not (0 <= v < len(verts)):
                raise ValueError("顶点下标越界: %d" % v)
            if n >= len(norms):
                raise ValueError("法线下标越界: %d" % n)
    return verts, norms, faces, mtllibs


# ---------------------------------------------------------------- 三角化
def newell_normal(pts):
    nx = ny = nz = 0.0
    n = len(pts)
    for i in range(n):
        a = pts[i]
        b = pts[(i + 1) % n]
        nx += (a[1] - b[1]) * (a[2] + b[2])
        ny += (a[2] - b[2]) * (a[0] + b[0])
        nz += (a[0] - b[0]) * (a[1] + b[1])
    return (nx, ny, nz)


def triangulate_poly(pts):
    """耳切三角化（在最佳拟合平面的 2D 投影上进行，兼容非凸与轻微非平面）。"""
    n = len(pts)
    if n == 3:
        return [(0, 1, 2)]
    nx, ny, nz = newell_normal(pts)
    ax, ay, az = abs(nx), abs(ny), abs(nz)
    if az >= ax and az >= ay:
        u = [p[0] for p in pts]; v = [p[1] for p in pts]; flip = nz < 0
    elif ax >= ay:
        u = [p[1] for p in pts]; v = [p[2] for p in pts]; flip = nx < 0
    else:
        u = [p[2] for p in pts]; v = [p[0] for p in pts]; flip = ny < 0
    if flip:
        v = [-x for x in v]

    def area2(i, j, k):
        return (u[j] - u[i]) * (v[k] - v[i]) - (u[k] - u[i]) * (v[j] - v[i])

    def strictly_inside(p, a, b, c):
        d1 = (u[b] - u[a]) * (v[p] - v[a]) - (v[b] - v[a]) * (u[p] - u[a])
        d2 = (u[c] - u[b]) * (v[p] - v[b]) - (v[c] - v[b]) * (u[p] - u[b])
        d3 = (u[a] - u[c]) * (v[p] - v[c]) - (v[a] - v[c]) * (u[p] - u[c])
        return d1 > 1e-9 and d2 > 1e-9 and d3 > 1e-9

    idx = list(range(n))
    tris = []
    guard = 0
    while len(idx) > 3 and guard < n * n + 4:
        guard += 1
        m = len(idx)
        found = False
        for k in range(m):
            i0, i1, i2 = idx[(k - 1) % m], idx[k], idx[(k + 1) % m]
            if area2(i0, i1, i2) <= 1e-12:
                continue
            ok = True
            for q in idx:
                if q == i0 or q == i1 or q == i2:
                    continue
                if strictly_inside(q, i0, i1, i2):
                    ok = False
                    break
            if ok:
                tris.append((i0, i1, i2))
                idx.pop(k)
                found = True
                break
        if not found:
            break
    if len(idx) == 3:
        tris.append(tuple(idx))
    elif len(idx) > 3:
        for k in range(1, len(idx) - 1):
            tris.append((idx[0], idx[k], idx[k + 1]))
    return tris


# ---------------------------------------------------------------- 转换
class Mesh:
    def __init__(self, name, group, cls=1, room=0x0F, alpha=255):
        self.name = name
        self.group = group
        self.cls = cls
        self.room = room
        self.alpha = alpha
        self.tris = []      # (p0, p1, p2, n, col)

    def bounds(self):
        qs = [(i16(p[0]), i16(p[1]), i16(p[2]))
              for tri in self.tris for p in (tri[0], tri[1], tri[2])]
        xs = [q[0] for q in qs]; ys = [q[1] for q in qs]; zs = [q[2] for q in qs]
        cx = (min(xs) + max(xs)) // 2
        cy = (min(ys) + max(ys)) // 2
        cz = (min(zs) + max(zs)) // 2
        r2 = 0
        for (x, y, z) in qs:
            d = (x - cx) ** 2 + (y - cy) ** 2 + (z - cz) ** 2
            if d > r2:
                r2 = d
        rad = int(math.ceil(math.sqrt(r2)))
        longest = max(max(xs) - min(xs), max(ys) - min(ys), max(zs) - min(zs))
        return cx, cy, cz, rad, longest


def convert(obj_path, scale=1.0, struct_set=(), tiny_set=(), emissive_set=()):
    obj_dir = os.path.dirname(os.path.abspath(obj_path))
    obj_stem = os.path.splitext(os.path.basename(obj_path))[0]

    verts, norms, faces, mtllibs = parse_obj(obj_path)

    # ---- 查找并解析 MTL
    mtl_paths = []
    for m in mtllibs:
        cand = os.path.join(obj_dir, m)
        if os.path.isfile(cand):
            mtl_paths.append(cand)
        else:
            print("  警告: OBJ 引用的材质库不存在: %s" % m)
    if not mtl_paths:
        auto = os.path.join(obj_dir, obj_stem + ".mtl")
        if os.path.isfile(auto):
            mtl_paths.append(auto)
    mats = {}
    for mp in mtl_paths:
        mats.update(parse_mtl(mp))

    if scale != 1.0:
        verts = [(v[0] * scale, v[1] * scale, v[2] * scale, v[3]) for v in verts]

    # ---- 逐面三角化（平面法线，按 Newell 法线与 vn 定朝向）
    face_tris = []
    missing_mats = set()
    n_degen = n_rev = n_bowtie = n_vnflip = 0
    for (g, mt, corners) in faces:
        pts = [verts[v][:3] for v, _ in corners]
        fn = newell_normal(pts)
        if fn[0] * fn[0] + fn[1] * fn[1] + fn[2] * fn[2] < 1e-18 and len(corners) == 4:
            corners = [corners[0], corners[1], corners[3], corners[2]]
            pts = [verts[v][:3] for v, _ in corners]
            fn = newell_normal(pts)
            n_bowtie += 1
        if fn[0] * fn[0] + fn[1] * fn[1] + fn[2] * fn[2] < 1e-18:
            n_degen += 1
            face_tris.append([])
            continue
        vx = vy = vz = 0.0
        for _, ni in corners:
            if ni >= 0:
                vn = norms[ni]
                vx += vn[0]; vy += vn[1]; vz += vn[2]
        if vx * vx + vy * vy + vz * vz > 1e-12:
            if fn[0] * vx + fn[1] * vy + fn[2] * vz < 0.0:
                corners = corners[::-1]
                pts = pts[::-1]
                fn = (-fn[0], -fn[1], -fn[2])
                n_vnflip += 1

        # 材质与颜色
        mat_name = mt or "default"
        if mt is None:
            kd, alpha = DEFAULT_KD, 1.0
        elif mt in mats:
            kd, alpha = mats[mt]["kd"], mats[mt]["alpha"]
        else:
            if mt not in missing_mats:
                missing_mats.add(mt)
            kd, alpha = DEFAULT_KD, 1.0

        cols = [verts[v][3] for v, _ in corners]
        if all(c is not None for c in cols):
            col = (int(round(255.0 * sum(c[0] for c in cols) / len(cols))),
                   int(round(255.0 * sum(c[1] for c in cols) / len(cols))),
                   int(round(255.0 * sum(c[2] for c in cols) / len(cols))))
        else:
            col = (int(round(kd[0] * 255.0)), int(round(kd[1] * 255.0)), int(round(kd[2] * 255.0)))
        col = (clamp(col[0], 0, 255), clamp(col[1], 0, 255), clamp(col[2], 0, 255))
        alpha_byte = int(round(clamp(alpha, 0.0, 1.0) * 255.0))
        if alpha_byte >= 255:
            alpha_byte = 255

        out = []
        for (a, b, c) in triangulate_poly(pts):
            p0, p1, p2 = pts[a], pts[b], pts[c]
            ux, uy, uz = p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]
            vx2, vy2, vz2 = p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2]
            cn = (uy * vz2 - uz * vy2, uz * vx2 - ux * vz2, ux * vy2 - uy * vx2)
            l2 = cn[0] * cn[0] + cn[1] * cn[1] + cn[2] * cn[2]
            if l2 < 1e-16:
                n_degen += 1
                continue
            if cn[0] * fn[0] + cn[1] * fn[1] + cn[2] * fn[2] < 0:
                p1, p2 = p2, p1
                cn = (-cn[0], -cn[1], -cn[2])
                n_rev += 1
            out.append((p0, p1, p2, norm(cn), col, alpha_byte, mat_name))
        face_tris.append(out)

    # ---- 拆件：按 (group, 自发光, 半透明) 分桶；不透明在前、半透明在后
    group_order = []
    buckets = collections.OrderedDict()
    for i, (g, mt, _) in enumerate(faces):
        if g not in group_order:
            group_order.append(g)
        for (p0, p1, p2, n, col, alpha_byte, mat_name) in face_tris[i]:
            emis = mat_name in emissive_set
            trans = (alpha_byte < 255)
            key = (g, emis, trans)
            if key not in buckets:
                buckets[key] = []
            buckets[key].append((p0, p1, p2, n, col, alpha_byte))

    used_names = set()
    meshes = []
    order_keys = []
    for trans in (False, True):
        for g in group_order:
            for emis in (False, True):
                key = (g, emis, trans)
                if key in buckets and buckets[key]:
                    order_keys.append(key)

    for key in order_keys:
        g, emis, trans = key
        tris = buckets[key]
        alpha_val = tris[0][5]
        name = g.lower().replace(" ", "_") or "mesh"
        if emis:
            name += "_emissive"
        if trans:
            name += "_alpha"
        base = name
        k = 2
        while name in used_names:
            name = "%s_%d" % (base, k)
            k += 1
        used_names.add(name)
        m = Mesh(name, g, cls=1, room=(0x0F | (0x40 if emis else 0)), alpha=(alpha_val if trans else 255))
        m.tris = [(p0, p1, p2, n, col) for (p0, p1, p2, n, col, _a) in tris]
        meshes.append(m)

    # ---- 剔除档位
    for m in meshes:
        cx, cy, cz, rad, longest = m.bounds()
        rad_m = rad / 1024.0
        longest_m = longest / 1024.0
        if m.group in struct_set:
            m.cls = 0
        elif m.group in tiny_set:
            m.cls = 2
        elif (m.room & 0x40):
            m.cls = 1
        elif rad_m <= 0.30 + 1e-9 and longest_m <= 0.55 + 1e-9:
            m.cls = 2
        else:
            m.cls = 1

    stats = {
        "verts": len(verts), "norms": len(norms), "faces": len(faces), "mats": len(mats),
        "degen": n_degen, "flipped": n_rev, "bowtie": n_bowtie, "vnflip": n_vnflip,
        "tris": sum(len(m.tris) for m in meshes),
        "missing_mats": sorted(missing_mats),
        "mtl": [os.path.basename(p) for p in mtl_paths],
    }
    return meshes, stats


# ---------------------------------------------------------------- 场景常量估算
def scene_constants(meshes):
    xs, ys, zs = [], [], []
    for m in meshes:
        for (p0, p1, p2, _n, _c) in m.tris:
            for p in (p0, p1, p2):
                xs.append(p[0]); ys.append(p[1]); zs.append(p[2])
    minx, maxx = min(xs), max(xs)
    miny, maxy = min(ys), max(ys)
    minz, maxz = min(zs), max(zs)
    cx = (minx + maxx) * 0.5
    cy = (miny + maxy) * 0.5
    cz = (minz + maxz) * 0.5
    rad = max(math.sqrt((x - cx) ** 2 + (y - cy) ** 2 + (z - cz) ** 2) for x, y, z in zip(xs, ys, zs))
    rad = max(rad, 0.05)

    eye_h = clamp(cy + max(0.35, 0.25 * rad), 0.4, 30.0)
    dist = max(1.2, rad * 2.2)
    hero_x, hero_z = cx, cz + dist
    yaw = 3.1416
    pitch = clamp(math.atan2(cy - eye_h, dist), -0.6, 0.6)
    far_z = clamp(dist + rad * 2.5, 8.0, 32.0)
    tiny_far = clamp(far_z * 0.75, 4.0, far_z)
    fog_near = far_z * 0.40
    fog_far = far_z * 0.95
    warn = (dist + rad * 1.15) > 32.0 or max(abs(minx), abs(maxx), abs(miny), abs(maxy),
                                             abs(minz), abs(maxz)) > 31.9
    return {
        "cx": cx, "cy": cy, "cz": cz, "rad": rad,
        "hero_x": hero_x, "hero_z": hero_z, "yaw": yaw, "pitch": pitch,
        "eye_h": eye_h, "far_z": far_z, "tiny_far": tiny_far,
        "fog_near": fog_near, "fog_far": fog_far, "warn": warn,
        "bounds": (minx, maxx, miny, maxy, minz, maxz),
    }


# ---------------------------------------------------------------- 输出数据头
def emit_header(meshes, ns, src_obj, stats, cst, path):
    ns_upper = ns.upper()
    opaque_count = sum(1 for m in meshes if m.alpha >= 255)
    n_trans = sum(1 for m in meshes if m.alpha < 255)
    cls_cnt = [sum(1 for m in meshes if m.cls == c) for c in (0, 1, 2)]

    vtx_lines = []
    mesh_lines = []
    cls_vals = []
    off = 0
    total_tris = 0
    for m in meshes:
        ntri = len(m.tris)
        total_tris += ntri
        cx, cy, cz, rad, _ = m.bounds()
        row = []
        for (p0, p1, p2, n, col) in m.tris:
            for p in (p0, p1, p2):
                row.append("{%d,%d,%d,%d,%d,%d,%d,%d,%d}" % (
                    i16(p[0]), i16(p[1]), i16(p[2]),
                    i8(n[0]), i8(n[1]), i8(n[2]),
                    col[0], col[1], col[2]))
        for i in range(0, len(row), 3):
            vtx_lines.append("  " + ", ".join(row[i:i + 3]) + ",")
        mesh_lines.append("  { g_vtx + %5d, %5d, %6d, %6d, %6d, %5d, %3d, %3d },  // %s" % (
            off, ntri * 3, cx, cy, cz, rad, m.room, m.alpha, m.name))
        cls_vals.append(m.cls)
        off += ntri * 3

    sx, sy, sz = norm((-0.34, 0.62, 0.70))
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("// =====================================================================\n")
        f.write("// %s -- 自动生成，请勿手动修改。生成器：tools/obj2r3.py\n" % os.path.basename(path))
        f.write("// 来源：%s（%s）：%d 件 / %d 三角形 / %d 顶点 / %.0f KB 顶点\n" % (
            os.path.basename(src_obj), ", ".join(stats["mtl"]) if stats["mtl"] else "无 MTL",
            len(meshes), total_tris, off, off * 12 / 1024.0))
        f.write("// 剔除档位：结构 %d / 普通 %d / 小件 %d；半透明件 %d 件\n" % (
            cls_cnt[0], cls_cnt[1], cls_cnt[2], n_trans))
        f.write("// =====================================================================\n")
        f.write("#pragma once\n\n#include \"gfx.h\"\n\nnamespace %s {\n\n" % ns)
        f.write("// x,y,z：1/1024 m   nx,ny,nz：/127   r,g,b：反照率\n")
        f.write("static const r3::MeshVtx g_vtx[] = {\n")
        f.write("\n".join(vtx_lines))
        f.write("\n};\n\n")
        f.write("// 不透明件在前，半透明件（alpha < 255）在后\n")
        f.write("static const r3::Mesh g_mesh[] = {\n")
        f.write("\n".join(mesh_lines))
        f.write("\n};\n\n")
        f.write("enum { MESH_OPAQUE = %d, MESH_COUNT = %d, MESH_TRIS = %d };\n\n" % (
            opaque_count, len(meshes), total_tris))
        f.write("// 剔除优先级（0 结构 / 1 普通 / 2 小件）\n")
        f.write("#define %s_CULL_COUNT %d\n" % (ns_upper, len(cls_vals)))
        f.write("static const uint8_t g_cullCls[%s_CULL_COUNT] = {\n" % ns_upper)
        for i in range(0, len(cls_vals), 32):
            f.write("    " + ", ".join(str(v) for v in cls_vals[i:i + 32]) + ",\n")
        f.write("};\n\n")
        f.write("// 场景默认参数（按模型包围盒自动估算，可手动修改）\n")
        f.write("// 包围盒：x[%.2f, %.2f] y[%.2f, %.2f] z[%.2f, %.2f] m，半径 %.2f m\n" % (
            cst["bounds"][0], cst["bounds"][1], cst["bounds"][2], cst["bounds"][3],
            cst["bounds"][4], cst["bounds"][5], cst["rad"]))
        f.write("static const float HERO_X = %.2ff, HERO_Z = %.2ff, HERO_YAW = %.4ff, HERO_PITCH = %.4ff;\n" % (
            cst["hero_x"], cst["hero_z"], cst["yaw"], cst["pitch"]))
        f.write("static const float EYE_H = %.2ff, FOV_Y = 1.05f;\n" % cst["eye_h"])
        f.write("static const float FAR_Z = %.1ff, TINY_FAR = %.1ff, FOG_NEAR = %.1ff, FOG_FAR = %.1ff;\n" % (
            cst["far_z"], cst["tiny_far"], cst["fog_near"], cst["fog_far"]))
        f.write("static const int FOG_R = 196, FOG_G = 224, FOG_B = 242;\n")
        f.write("static const float SUN_DIR_X = %.4ff, SUN_DIR_Y = %.4ff, SUN_DIR_Z = %.4ff;\n" % (sx, sy, sz))
        f.write("static const float SUN_R = 0.920f, SUN_G = 0.840f, SUN_B = 0.680f;\n")
        f.write("static const float SKY_A_R = 0.500f, SKY_A_G = 0.600f, SKY_A_B = 0.760f;\n")
        f.write("static const float GND_R = 0.340f, GND_G = 0.330f, GND_B = 0.300f;\n")
        f.write("static const float RIM_R = 0.260f, RIM_G = 0.340f, RIM_B = 0.460f;\n")
        f.write("static const float SKY_R0 = 78.0f, SKY_G0 = 152.0f, SKY_B0 = 226.0f;\n")
        f.write("static const float SKY_R1 = 206.0f, SKY_G1 = 234.0f, SKY_B1 = 248.0f;\n\n")
        f.write("}  // namespace %s\n\n" % ns)
        f.write("// 通用查看器入口：LightBleedViewer.ino 只引用固定名字 model，换模型无需改 .ino\n")
        f.write("namespace model = %s;\n" % ns)
    return off


# ---------------------------------------------------------------- 主流程
def scan_objs(scan_dir):
    objs = []
    try:
        names = sorted(os.listdir(scan_dir))
    except OSError:
        return objs
    for n in names:
        if n.lower().endswith(".obj") and os.path.isfile(os.path.join(scan_dir, n)):
            objs.append(os.path.join(scan_dir, n))
    if not objs:
        for n in names:
            sub = os.path.join(scan_dir, n)
            if not os.path.isdir(sub):
                continue
            for m in sorted(os.listdir(sub)):
                if m.lower().endswith(".obj") and os.path.isfile(os.path.join(sub, m)):
                    objs.append(os.path.join(sub, m))
    return objs


def quick_info(path):
    nv = nf = 0
    mtllib = ""
    try:
        with open(path, "r", encoding="utf-8", errors="replace") as f:
            for line in f:
                if line.startswith("v "):
                    nv += 1
                elif line.startswith("f "):
                    nf += 1
                elif line.startswith("mtllib ") and not mtllib:
                    mtllib = line.split(None, 1)[1].strip()
    except OSError:
        pass
    size_kb = os.path.getsize(path) / 1024.0
    return nv, nf, size_kb, mtllib


def main():
    script_dir = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser(description="扫描目录下的 OBJ 文件，按序号转换为 LightBleed 数据头")
    ap.add_argument("dir", nargs="?", default=None, help="扫描目录（默认：脚本所在目录）")
    ap.add_argument("--index", "-i", type=int, default=None, help="直接选择第 N 个（1 起），不交互")
    ap.add_argument("--out", default=None, help="输出目录（默认：所选 OBJ 所在目录）")
    ap.add_argument("--name", default="model_data.h", help="输出文件名（默认 model_data.h）")
    ap.add_argument("--ns", default=None, help="数据头内部命名空间（默认由 OBJ 文件名生成）")
    ap.add_argument("--scale", type=float, default=1.0, help="对顶点坐标乘的缩放系数（默认 1.0）")
    ap.add_argument("--struct", default="", help="强制归为结构档（0）的对象名，逗号分隔")
    ap.add_argument("--tiny", default="", help="强制归为小件档（2）的对象名，逗号分隔")
    ap.add_argument("--emissive", default="", help="自发光材质名（room |= 0x40），逗号分隔")
    args = ap.parse_args()

    scan_dir = os.path.abspath(args.dir) if args.dir else script_dir
    objs = scan_objs(scan_dir)
    if not objs:
        print("在 %s 下没有找到 .obj 文件。" % scan_dir)
        return 1

    print("找到 %d 个 OBJ 文件：" % len(objs))
    for i, p in enumerate(objs, 1):
        nv, nf, kb, mtl = quick_info(p)
        rel = os.path.relpath(p, scan_dir)
        print("  [%2d] %-40s %7.1f KB  v=%-6d f=%-6d %s" % (
            i, rel, kb, nv, nf, ("mtl=" + mtl) if mtl else "无 mtllib"))

    if args.index is not None:
        idx = args.index
    else:
        while True:
            try:
                raw = input("输入序号 (1-%d，q 退出): " % len(objs)).strip()
            except (EOFError, KeyboardInterrupt):
                print()
                return 1
            if raw.lower() in ("q", "quit", "exit"):
                return 0
            if raw.isdigit() and 1 <= int(raw) <= len(objs):
                idx = int(raw)
                break
            print("  无效序号，请重新输入。")
    if not (1 <= idx <= len(objs)):
        print("序号超出范围: %d" % idx)
        return 1

    obj_path = objs[idx - 1]
    obj_name = os.path.basename(obj_path)
    stem = os.path.splitext(obj_name)[0]
    ns = sanitize_ns(args.ns if args.ns else stem)
    out_dir = os.path.abspath(args.out) if args.out else os.path.dirname(obj_path)
    header_name = os.path.basename(args.name) or "model_data.h"
    os.makedirs(out_dir, exist_ok=True)

    def _set(x):
        return set(v.strip() for v in x.split(",") if v.strip())

    print("\n转换: %s -> namespace %s" % (obj_name, ns))
    try:
        meshes, stats = convert(obj_path, scale=args.scale, struct_set=_set(args.struct),
                                tiny_set=_set(args.tiny), emissive_set=_set(args.emissive))
    except Exception as e:
        print("转换失败: %s" % e)
        return 1
    if not meshes or stats["tris"] == 0:
        print("转换失败: 没有得到有效三角形。")
        return 1

    cst = scene_constants(meshes)
    header_path = os.path.join(out_dir, header_name)
    total_vtx = emit_header(meshes, ns, obj_path, stats, cst, header_path)

    cls_cnt = [sum(1 for m in meshes if m.cls == c) for c in (0, 1, 2)]
    print("  OBJ: %d 顶点 / %d 法线 / %d 面 / %d 材质%s" % (
        stats["verts"], stats["norms"], stats["faces"], stats["mats"],
        (" / MTL: " + ", ".join(stats["mtl"])) if stats["mtl"] else ""))
    print("  三角形 %d（退化 %d，翻转 %d，蝴蝶结 %d，vn 翻转 %d）" % (
        stats["tris"], stats["degen"], stats["flipped"], stats["bowtie"], stats["vnflip"]))
    print("  输出: %d 件（不透明 %d / 半透明 %d）/ %d 顶点 / %.0f KB 顶点" % (
        len(meshes), sum(1 for m in meshes if m.alpha >= 255),
        sum(1 for m in meshes if m.alpha < 255), total_vtx, total_vtx * 12 / 1024.0))
    print("  剔除档位: 结构 %d / 普通 %d / 小件 %d" % (cls_cnt[0], cls_cnt[1], cls_cnt[2]))
    if stats["missing_mats"]:
        print("  警告: MTL 中找不到材质 %s，已用默认灰色" % ", ".join(stats["missing_mats"]))
    print("  场景估算: 半径 %.2f m，机位 (%.2f, %.2f) 朝向 %.2f，farZ %.1f m" % (
        cst["rad"], cst["hero_x"], cst["hero_z"], cst["yaw"], cst["far_z"]))
    if cst["warn"]:
        print("  警告: 模型尺寸或坐标超出引擎建议范围（int16 坐标 ±31.99 m / R3_MAX_FAR 32 m），"
              "建议用 --scale 缩小或拆分模型")
    print("  已生成: %s" % header_path)
    return 0


if __name__ == "__main__":
    sys.exit(main())
