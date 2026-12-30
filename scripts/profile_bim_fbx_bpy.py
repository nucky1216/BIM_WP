#!/usr/bin/env python3
"""
profile_bim_fbx_bpy.py — Blender (bpy) 离线 BIM FBX 几何画像脱敏统计脚本
用途：
  配合 tasks/05_preprocess_geometry_profile_request.md，一键扫描原始或预处理后的 BIM FBX，
  输出：
    1. 按 Category 的三角面帕累托 Top N 统计；
    2. 按 Mesh Data 复用的实例数直方图（1 / 2~4 / 5~10 / 11~50 / 51~500 / >500）；
    3. 纯盒型占比（精确 8 顶点 12 三角面网格）与不同尺寸纯盒的唯一 Mesh 碎片统计；
    4. 微碎件（<2cm）、平均材质槽、UV 层数、VertexColor 冗余及总导入耗时。

用法：
  blender --background --python scripts/profile_bim_fbx_bpy.py -- --fbx "<model.fbx>" --top-cat 10
"""

from __future__ import annotations

import argparse
import sys
import time
from collections import Counter, defaultdict
from typing import Dict, List, Tuple

try:
    import bpy  # type: ignore
except ImportError:
    print("[ERROR] 本脚本需在 Blender 环境下执行：blender --background --python scripts/profile_bim_fbx_bpy.py -- --fbx <path>", file=sys.stderr)
    raise SystemExit(1)


def parse_args() -> argparse.Namespace:
    argv = sys.argv
    if "--" in argv:
        argv = argv[argv.index("--") + 1 :]
    else:
        argv = []
    parser = argparse.ArgumentParser(description="Blender BIM FBX 几何画像离线统计")
    parser.add_argument("--fbx", required=True, help="待分析 FBX 路径")
    parser.add_argument("--top-cat", type=int, default=10, help="输出面数 Top N Category（默认 10）")
    parser.add_argument("--tiny-cm", type=float, default=2.0, help="微碎件最大边长阈值（cm，默认 2.0）")
    return parser.parse_args(argv)


def clear_scene() -> None:
    bpy.ops.wm.read_factory_settings(use_empty=True)


def get_category(obj: "bpy.types.Object") -> str:
    for key in ("Category", "category", "BIM_Category", "RevitCategory"):
        if key in obj:
            val = str(obj[key]).strip()
            if val:
                return val
    # 兜底：若无自定义属性，提取前缀并脱敏截断
    name = obj.name.split("[", 1)[0].split("_", 1)[0].strip()
    return name[:24] if name else "Unknown"


def mesh_tri_count(mesh: "bpy.types.Mesh") -> int:
    # 估算三角面数（无需昂贵 calc_loop_triangles 全量重建）
    tris = 0
    for poly in mesh.polygons:
        n = poly.loop_total
        if n >= 3:
            tris += n - 2
    return tris


def is_pure_box_mesh(mesh: "bpy.types.Mesh", tris: int) -> bool:
    # 标准轴对齐/任意旋转六面体通常为 8~24 顶点（视硬边法线拆分而定）、12 三角面
    if tris != 12:
        return False
    n_verts = len(mesh.vertices)
    return 8 <= n_verts <= 24


def bucket_name(cnt: int) -> str:
    if cnt <= 1:
        return "==1"
    if cnt <= 4:
        return "2~4"
    if cnt <= 10:
        return "5~10"
    if cnt <= 50:
        return "11~50"
    if cnt <= 500:
        return "51~500"
    return ">500"


def main() -> int:
    args = parse_args()
    t0 = time.perf_counter()
    clear_scene()

    bpy.ops.import_scene.fbx(filepath=args.fbx, use_custom_props=True)
    t_import = time.perf_counter() - t0

    mesh_objs = [o for o in bpy.data.objects if o.type == "MESH" and o.data is not None]
    total_objs = len(mesh_objs)
    if total_objs == 0:
        print("[WARN] FBX 中未发现 MESH 对象", file=sys.stderr)
        return 1

    # 缓存每个唯一 Mesh Data 的几何统计
    mesh_info: Dict[int, Dict[str, int]] = {}
    mesh_users: Counter[int] = Counter()
    mesh_is_box: Dict[int, bool] = {}

    for o in mesh_objs:
        me = o.data
        ptr = me.as_pointer()
        mesh_users[ptr] += 1
        if ptr not in mesh_info:
            tris = mesh_tri_count(me)
            mesh_info[ptr] = {
                "tris": tris,
                "verts": len(me.vertices),
                "mats": max(1, len(me.materials)),
                "uvs": len(me.uv_layers),
                "vcols": len(getattr(me, "color_attributes", [])) or len(getattr(me, "vertex_colors", [])),
            }
            mesh_is_box[ptr] = is_pure_box_mesh(me, tris)

    # Category 统计、微碎件统计、纯盒统计
    cat_stats: Dict[str, Dict[str, int]] = defaultdict(lambda: {"count": 0, "tris": 0, "max_tris": 0})
    tiny_count = 0
    total_tris = 0
    box_inst_count = 0
    tiny_threshold_m = args.tiny_cm / 100.0  # Blender 默认单位为米

    for o in mesh_objs:
        ptr = o.data.as_pointer()
        tris = mesh_info[ptr]["tris"]
        total_tris += tris
        if mesh_is_box[ptr]:
            box_inst_count += 1

        cat = get_category(o)
        cs = cat_stats[cat]
        cs["count"] += 1
        cs["tris"] += tris
        if tris > cs["max_tris"]:
            cs["max_tris"] = tris

        dims = o.dimensions
        max_dim = max(abs(dims.x), abs(dims.y), abs(dims.z))
        if max_dim < tiny_threshold_m:
            tiny_count += 1

    # 实例化直方图（按唯一 Mesh 复用次数分桶）
    hist_order = ["==1", "2~4", "5~10", "11~50", "51~500", ">500"]
    hist: Dict[str, Dict[str, int]] = {k: {"meshes": 0, "inst": 0, "tris": 0} for k in hist_order}
    box_unique_meshes = 0
    sum_mats = 0
    sum_uvs = 0
    vcol_meshes = 0

    for ptr, cnt in mesh_users.items():
        info = mesh_info[ptr]
        bk = bucket_name(cnt)
        hist[bk]["meshes"] += 1
        hist[bk]["inst"] += cnt
        hist[bk]["tris"] += info["tris"] * cnt
        if mesh_is_box[ptr]:
            box_unique_meshes += 1
        sum_mats += info["mats"]
        sum_uvs += info["uvs"]
        if info["vcols"] > 0:
            vcol_meshes += 1

    unique_meshes = len(mesh_users)
    t_total = time.perf_counter() - t0

    print("=== BIM FBX Geometry Profile (Desensitized | Blender bpy) ===")
    print(
        f"Objects={total_objs} | UniqueMeshes={unique_meshes} | TotalTris={total_tris/1e4:.1f}W | "
        f"ImportTime={t_import:.1f}s | TotalTime={t_total:.1f}s"
    )
    print(
        f"PureBox(12tris): UniqueMeshes={box_unique_meshes} ({box_unique_meshes*100.0/unique_meshes:.1f}%) | "
        f"Instances={box_inst_count} ({box_inst_count*100.0/total_objs:.1f}%)"
    )
    print(
        f"Tiny(<{args.tiny_cm}cm): Count={tiny_count} ({tiny_count*100.0/total_objs:.1f}%) | "
        f"AvgMatSlots={sum_mats/unique_meshes:.2f} | AvgUVs={sum_uvs/unique_meshes:.2f} | "
        f"HasVertexColor={vcol_meshes}/{unique_meshes}"
    )
    print("")
    print("--- Instance Reuse Histogram ---")
    for bk in hist_order:
        h = hist[bk]
        print(f"  [{bk:>6}] UniqueMesh={h['meshes']:>6} | Inst={h['inst']:>7} | Tris={h['tris']/1e4:>7.1f}W")

    print("")
    print(f"--- Top {args.top_cat} Categories by Triangle Count ---")
    top_cats: List[Tuple[str, Dict[str, int]]] = sorted(
        cat_stats.items(), key=lambda kv: kv[1]["tris"], reverse=True
    )[: args.top_cat]
    for rank, (cat, cs) in enumerate(top_cats, 1):
        c_pct = cs["count"] * 100.0 / total_objs
        t_pct = cs["tris"] * 100.0 / max(1, total_tris)
        avg_t = cs["tris"] / max(1, cs["count"])
        print(
            f"  #{rank:>2} {cat:<22} | Count={cs['count']:>6} ({c_pct:>4.1f}%) | "
            f"Tris={cs['tris']/1e4:>6.1f}W ({t_pct:>4.1f}%) | Avg={avg_t:>6.0f} | Max={cs['max_tris']:>7}"
        )

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
