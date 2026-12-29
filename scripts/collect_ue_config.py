#!/usr/bin/env python3
"""
collect_ue_config.py — UE 5.3 流送 / GC / 渲染 / 打包配置离线脱敏采集脚本
特点：
  - 仅依赖 Python 3 标准库，无第三方包，完全离线运行；
  - 自动解析项目 Config/DefaultEngine.ini 与 Config/DefaultGame.ini（支持 UE 的 + / - / ! 前缀语法）；
  - 输出严格脱敏（不打印绝对路径与项目真实名），直接生成 protocol/metric_codes.md 定义的 C 组与 R 组代号串。

用法：
  python scripts/collect_ue_config.py --project "<UE项目根目录>"
  python scripts/collect_ue_config.py --engine-ini "<路径/DefaultEngine.ini>"
"""

from __future__ import annotations

import argparse
import json
import os
import re
import sys
from pathlib import Path
from typing import Dict, List, Optional, Tuple


# UE 5.3 默认参考值（源自 UE 5.3 CoreSettings.cpp / RendererDefaults）
UE53_STREAMING_DEFAULTS: Dict[str, str] = {
    "AsyncLoadingThreadEnabled": "0",
    "EventDrivenLoaderEnabled": "0",
    "LevelStreamingActorsUpdateTimeLimit": "5.0",
    "LevelStreamingComponentsRegistrationGranularity": "10",
    "LevelStreamingComponentsUnregistrationGranularity": "5",
    "LevelStreamingUnregisterComponentsTimeLimit": "1.0",
    "MaxLevelRequestsAtOnceWhileInMatch": "0",
    "ForceGCAfterLevelStreamedOut": "0",
    "BlockOnSlowStreaming": "Default",
}


def normalize_bool(val: str) -> str:
    low = val.strip().lower()
    if low in ("true", "1", "yes", "on"):
        return "1"
    if low in ("false", "0", "no", "off"):
        return "0"
    return val.strip()


def parse_ue_ini(path: Path) -> Dict[str, Dict[str, str]]:
    """解析 UE 风格 INI，后写覆盖前写，兼容 +Key=Val / !Key=ClearArray。"""
    data: Dict[str, Dict[str, str]] = {}
    if not path.is_file():
        return data

    current_section = ""
    text = path.read_text(encoding="utf-8-sig", errors="ignore")
    for raw_line in text.splitlines():
        line = raw_line.strip()
        if not line or line.startswith(";") or line.startswith("#") or line.startswith("//"):
            continue
        if line.startswith("[") and "]" in line:
            current_section = line[1 : line.index("]")].strip()
            data.setdefault(current_section, {})
            continue
        if "=" not in line:
            continue
        key_part, val_part = line.split("=", 1)
        key = key_part.strip()
        # 去掉 UE 数组操作前缀
        if key and key[0] in ("+", "-", ".", "!"):
            key = key[1:].strip()
        # 去掉行尾 ; 注释（简单安全处理）
        val = val_part.split(";", 1)[0].strip()
        data.setdefault(current_section, {})[key] = val
    return data


def lookup_any(
    ini: Dict[str, Dict[str, str]],
    candidates: List[Tuple[str, str]],
    default_val: str = "Default",
    as_bool: bool = False,
) -> Tuple[str, str]:
    """按优先级依次查找 (Section, Key)，返回 (值, 来源标记)。"""
    for section, key in candidates:
        sec_map = ini.get(section)
        if not sec_map:
            continue
        # 不区分大小写匹配 Key
        for k, v in sec_map.items():
            if k.lower() == key.lower():
                out = normalize_bool(v) if as_bool else v
                return out, "Set"
    return default_val, "Def"


def detect_engine_version(project_dir: Optional[Path]) -> str:
    if not project_dir or not project_dir.is_dir():
        return "N/A"
    uprojects = list(project_dir.glob("*.uproject"))
    if not uprojects:
        return "N/A"
    try:
        obj = json.loads(uprojects[0].read_text(encoding="utf-8-sig", errors="ignore"))
        assoc = str(obj.get("EngineAssociation", "N/A"))
        # 若为自定义源码 GUID，不泄露完整 GUID
        if len(assoc) > 16 and "-" in assoc:
            return "SourceBuild"
        return assoc
    except Exception:
        return "N/A"


def fmt_val(val: str, src: str) -> str:
    return val if src == "Set" else f"Def({val})"


def main() -> int:
    parser = argparse.ArgumentParser(description="UE 5.3 配置离线脱敏采集工具")
    parser.add_argument("--project", type=str, default="", help="UE 项目根目录（包含 Config/）")
    parser.add_argument("--engine-ini", type=str, default="", help="直接指定 DefaultEngine.ini 路径")
    parser.add_argument("--game-ini", type=str, default="", help="直接指定 DefaultGame.ini 路径")
    args = parser.parse_args()

    project_dir = Path(args.project) if args.project else None
    engine_ini_path = (
        Path(args.engine_ini)
        if args.engine_ini
        else (project_dir / "Config" / "DefaultEngine.ini" if project_dir else Path("Config/DefaultEngine.ini"))
    )
    game_ini_path = (
        Path(args.game_ini)
        if args.game_ini
        else (project_dir / "Config" / "DefaultGame.ini" if project_dir else Path("Config/DefaultGame.ini"))
    )

    if not engine_ini_path.is_file():
        print(f"[ERROR] 未找到 DefaultEngine.ini（请传入 --project 或 --engine-ini）", file=sys.stderr)
        return 1

    eng = parse_ue_ini(engine_ini_path)
    game = parse_ue_ini(game_ini_path)
    eng_ver = detect_engine_version(project_dir)

    # C 组：流送与 GC（ConsoleVariables 优先级高于 Settings 段）
    cv = "ConsoleVariables"
    ss = "/Script/Engine.StreamingSettings"
    gc = "/Script/Engine.GarbageCollectionSettings"
    rs = "/Script/Engine.RendererSettings"
    wt = "/Script/WindowsTargetPlatform.WindowsTargetSettings"
    pk = "/Script/UnrealEd.ProjectPackagingSettings"

    c_alt = lookup_any(eng, [(cv, "s.AsyncLoadingThreadEnabled"), (ss, "s.AsyncLoadingThreadEnabled"), (ss, "AsyncLoadingThreadEnabled")], "0", as_bool=True)
    c_edl = lookup_any(eng, [(cv, "s.EventDrivenLoaderEnabled"), (ss, "s.EventDrivenLoaderEnabled"), (ss, "EventDrivenLoaderEnabled")], "0", as_bool=True)
    c_tl = lookup_any(eng, [(cv, "s.LevelStreamingActorsUpdateTimeLimit"), (ss, "s.LevelStreamingActorsUpdateTimeLimit"), (ss, "LevelStreamingActorsUpdateTimeLimit")], "5.0")
    c_rg = lookup_any(eng, [(cv, "s.LevelStreamingComponentsRegistrationGranularity"), (ss, "s.LevelStreamingComponentsRegistrationGranularity"), (ss, "LevelStreamingComponentsRegistrationGranularity")], "10")
    c_ug = lookup_any(eng, [(cv, "s.LevelStreamingComponentsUnregistrationGranularity"), (ss, "s.LevelStreamingComponentsUnregistrationGranularity"), (ss, "LevelStreamingComponentsUnregistrationGranularity")], "5")
    c_utl = lookup_any(eng, [(cv, "s.UnregisterComponentsTimeLimit"), (ss, "s.UnregisterComponentsTimeLimit"), (ss, "LevelStreamingUnregisterComponentsTimeLimit")], "1.0")
    c_mreq = lookup_any(eng, [(cv, "s.MaxLevelRequestsAtOnceWhileInMatch"), (ss, "s.MaxLevelRequestsAtOnceWhileInMatch"), (ss, "MaxLevelRequestsAtOnceWhileInMatch")], "0")
    c_fgc = lookup_any(eng, [(cv, "s.ForceGCAfterLevelStreamedOut"), (ss, "s.ForceGCAfterLevelStreamedOut"), (ss, "ForceGCAfterLevelStreamedOut")], "0", as_bool=True)
    c_bslow = lookup_any(eng, [(cv, "wp.Runtime.BlockOnSlowStreaming")], "Default", as_bool=True)

    # R 组：渲染与打包开关
    r_rhi = lookup_any(eng, [(wt, "DefaultGraphicsRHI"), (cv, "r.RHICmdBypass")], "DefaultRHI")
    rhi_short = r_rhi[0]
    if "D3D12" in rhi_short.upper() or "DX12" in rhi_short.upper():
        rhi_short = "DX12"
    elif "D3D11" in rhi_short.upper() or "DX11" in rhi_short.upper():
        rhi_short = "DX11"
    elif "VULKAN" in rhi_short.upper():
        rhi_short = "VK"

    r_nan = lookup_any(eng, [(cv, "r.Nanite"), (rs, "r.Nanite.ProjectEnabled"), (rs, "r.Nanite")], "1", as_bool=True)
    r_vsm = lookup_any(eng, [(cv, "r.Shadow.Virtual.Enable"), (rs, "r.Shadow.Virtual.Enable")], "1", as_bool=True)
    r_lum_gi = lookup_any(eng, [(rs, "r.DynamicGlobalIlluminationMethod"), (cv, "r.Lumen.DiffuseIndirect.Allow")], "1")
    if r_lum_gi[0] in ("1", "True", "true"):
        r_lum = ("1", r_lum_gi[1])
    elif r_lum_gi[0] in ("0", "False", "false"):
        r_lum = ("0", r_lum_gi[1])
    else:
        r_lum = r_lum_gi
    r_hwrt = lookup_any(eng, [(cv, "r.Lumen.HardwareRayTracing"), (rs, "r.Lumen.HardwareRayTracing"), (rs, "r.RayTracing")], "0", as_bool=True)
    r_pso = lookup_any(eng, [(cv, "r.PSOPrecaching"), (rs, "r.PSOPrecaching")], "0", as_bool=True)
    r_mdf = lookup_any(eng, [(rs, "r.GenerateMeshDistanceFields"), (cv, "r.GenerateMeshDistanceFields")], "0", as_bool=True)

    # IoStore（检查 DefaultGame.ini 与 DefaultEngine.ini）
    io_store = lookup_any(game, [(pk, "bUseIoStore")], "Default", as_bool=True)
    if io_store[1] == "Def":
        io_store = lookup_any(eng, [(pk, "bUseIoStore")], "Default", as_bool=True)

    # GC 附加诊断开关
    gc_cluster = lookup_any(eng, [(gc, "gc.CreateGCClusters")], "1", as_bool=True)
    gc_flush = lookup_any(eng, [(gc, "gc.FlushStreamingOnGC")], "0", as_bool=True)

    print(f"=== UE Config Summary (Desensitized | Engine={eng_ver}) ===")
    print(f"[Streaming] ALT={fmt_val(*c_alt)} | EDL={fmt_val(*c_edl)} | TimeLimit={fmt_val(*c_tl)}ms")
    print(
        f"[Streaming] RegGran={fmt_val(*c_rg)} | UnregGran={fmt_val(*c_ug)} | "
        f"UnregTimeLimit={fmt_val(*c_utl)}ms | MaxReqInMatch={fmt_val(*c_mreq)}"
    )
    print(
        f"[Streaming/GC] ForceGCAfterStreamOut={fmt_val(*c_fgc)} | BlockOnSlowStreaming={fmt_val(*c_bslow)} | "
        f"GCClusters={fmt_val(*gc_cluster)} | FlushOnGC={fmt_val(*gc_flush)}"
    )
    print(
        f"[Render] RHI={rhi_short} | Nanite={fmt_val(*r_nan)} | VSM={fmt_val(*r_vsm)} | "
        f"Lumen={fmt_val(*r_lum)} | HWRT={fmt_val(*r_hwrt)} | MDF={fmt_val(*r_mdf)} | PSOPrecache={fmt_val(*r_pso)}"
    )
    print(f"[Packaging] bUseIoStore={fmt_val(*io_store)}")
    print("")
    print("--- Paste-ready Protocol Lines ---")
    print(
        f"C:ALT={c_alt[0]};EDL={c_edl[0]};TL={c_tl[0]};RG={c_rg[0]};UG={c_ug[0]};"
        f"UTL={c_utl[0]};MREQ={c_mreq[0]};FGC={c_fgc[0]};BSLOW={c_bslow[0]}"
    )
    print(
        f"R_CFG:RHI={rhi_short};FEAT={r_nan[0]}/{r_vsm[0]}/{r_lum[0]}/{r_hwrt[0]}/{r_pso[0]};"
        f"MDF={r_mdf[0]};IO={io_store[0]}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
