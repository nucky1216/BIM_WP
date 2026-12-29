#!/usr/bin/env python3
"""
parse_streaming_log.py — UE 5.3 流送日志 & CSV 慢帧离线脱敏统计脚本
特点：
  - 仅依赖 Python 3 标准库，完全离线运行；
  - 自动解析 UE Log 中的 FlushAsyncLoading 触发源、WP Cell 加载/卸载频次（识别乒乓抖动）、
    TimeLimitExceeded、SlowStreaming、GC 耗时等关键告警；
  - 可选解析 Unreal Insights / CsvProfile 导出的 CSV，自动剔除开局前 N 帧，统计漫游期
    Avg / P50 / P95 / P99 / Max 与 Top 10 慢帧；
  - 严格脱敏：剥离所有绝对盘符与敏感目录，仅保留引擎日志类别、Cell 短名及统计数值。

用法：
  python scripts/parse_streaming_log.py --log "<Saved/Logs/xxx.log>"
  python scripts/parse_streaming_log.py --log "<xxx.log>" --csv "<profile.csv>" --skip-frames 300
"""

from __future__ import annotations

import argparse
import csv
import math
import re
import sys
from collections import Counter
from pathlib import Path
from typing import Dict, List, Optional, Tuple


# 常见脱敏正则：盘符路径 & /Game/... 长路径仅保留末尾短名
RE_WIN_PATH = re.compile(r"[A-Za-z]:\\[^\s'\",)\]]+")
RE_UE_PKG = re.compile(r"/[A-Za-z0-9_]+(?:/[A-Za-z0-9_\-\.]+){2,}")

# 关键日志特征
RE_FLUSH = re.compile(r"(FlushAsyncLoading|is flushing async loading|FlushLevelStreaming)", re.IGNORECASE)
RE_TIMELIMIT = re.compile(r"(TimeLimit|took\s+[\d\.]+\s*ms|exceeded.*time)", re.IGNORECASE)
RE_GC = re.compile(r"LogGarbage:.*?([\d\.]+)\s*ms", re.IGNORECASE)
RE_WP_CELL_STATE = re.compile(
    r"(WorldPartitionLevelStreaming_[A-Za-z0-9_]+).*?(Loaded|Unloaded|MakingVisible|MakingInvisible|Activated|Deactivated)",
    re.IGNORECASE,
)


def desensitize(line: str) -> str:
    """脱敏单行日志：去除本地绝对路径，将长 UE 路径缩短为末尾对象名。"""
    s = RE_WIN_PATH.sub(lambda m: f"<Path>/{Path(m.group(0)).name}", line)
    s = RE_UE_PKG.sub(lambda m: f"<Pkg>/{m.group(0).rsplit('/', 1)[-1]}", s)
    return s.strip()


def percentile(sorted_vals: List[float], p: float) -> float:
    if not sorted_vals:
        return 0.0
    idx = (len(sorted_vals) - 1) * (p / 100.0)
    lo = math.floor(idx)
    hi = math.ceil(idx)
    if lo == hi:
        return sorted_vals[lo]
    return sorted_vals[lo] + (sorted_vals[hi] - sorted_vals[lo]) * (idx - lo)


def analyze_log(log_path: Path) -> None:
    if not log_path.is_file():
        print(f"[WARN] 未找到日志文件", file=sys.stderr)
        return

    flush_sources: Counter[str] = Counter()
    flush_samples: List[str] = []
    gc_times: List[float] = []
    timelimit_hits = 0
    slow_streaming_hits = 0
    cell_events: Counter[str] = Counter()
    cell_toggles: Counter[str] = Counter()

    with log_path.open("r", encoding="utf-8-sig", errors="ignore") as f:
        for raw in f:
            line = raw.strip()
            if not line:
                continue

            if RE_FLUSH.search(line):
                clean = desensitize(line)
                if "WorldPartitionLevelStreamingDynamic::RequestLevel" in line:
                    flush_sources["WP_RequestLevel(AlwaysLoaded/Block)"] += 1
                elif "ULevelStreaming::RequestLevel" in line:
                    flush_sources["LevelStreaming_RequestLevel"] += 1
                elif "BlockTillLevelStreamingCompleted" in line:
                    flush_sources["BlockTillLevelStreamingCompleted"] += 1
                elif "FlushLevelStreaming" in line:
                    flush_sources["FlushLevelStreaming"] += 1
                else:
                    flush_sources["Other_Flush"] += 1
                if len(flush_samples) < 5:
                    flush_samples.append(clean[:180])

            if "BlockOnSlowStreaming" in line or "SlowStreaming" in line:
                slow_streaming_hits += 1

            if ("LogStreaming" in line or "AddToWorld" in line) and RE_TIMELIMIT.search(line):
                timelimit_hits += 1

            m_gc = RE_GC.search(line)
            if m_gc:
                try:
                    gc_times.append(float(m_gc.group(1)))
                except ValueError:
                    pass

            m_cell = RE_WP_CELL_STATE.search(line)
            if m_cell:
                cell_name = m_cell.group(1)
                state = m_cell.group(2)
                cell_events[state] += 1
                cell_toggles[cell_name] += 1

    print("=== UE Log Streaming Analysis (Desensitized) ===")
    total_flush = sum(flush_sources.values())
    print(f"[FlushAsyncLoading] TotalHits={total_flush} | Breakdown={dict(flush_sources)}")
    for idx, sample in enumerate(flush_samples, 1):
        print(f"  Sample#{idx}: {sample}")

    print(f"[StreamingWarnings] TimeLimitHits={timelimit_hits} | SlowStreamingHits={slow_streaming_hits}")
    if gc_times:
        gc_sorted = sorted(gc_times)
        print(
            f"[GC] Count={len(gc_times)} | Avg={sum(gc_times)/len(gc_times):.1f}ms | "
            f"P95={percentile(gc_sorted, 95):.1f}ms | Max={gc_sorted[-1]:.1f}ms"
        )
    else:
        print("[GC] Count=0 (No LogGarbage ms entries)")

    if cell_toggles:
        top_thrash = [(k, v) for k, v in cell_toggles.most_common(5) if v >= 4]
        print(f"[WP_CellEvents] States={dict(cell_events)} | HighChurnCells(>=4)={top_thrash}")
    else:
        print("[WP_CellEvents] No verbose cell state transitions in log")
    print("")


def find_col(headers: List[str], patterns: List[str]) -> Optional[int]:
    lower = [h.strip().lower() for h in headers]
    for pat in patterns:
        pat_l = pat.lower()
        for i, h in enumerate(lower):
            if h == pat_l or h.endswith("/" + pat_l) or pat_l in h:
                return i
    return None


def to_float(val: str) -> Optional[float]:
    try:
        v = float(val.strip())
        if math.isnan(v) or math.isinf(v):
            return None
        return v
    except Exception:
        return None


def analyze_csv(csv_path: Path, skip_frames: int, top_n: int) -> None:
    if not csv_path.is_file():
        print(f"[WARN] 未找到 CSV 文件", file=sys.stderr)
        return

    with csv_path.open("r", encoding="utf-8-sig", errors="ignore", newline="") as f:
        reader = csv.reader(f)
        try:
            headers = next(reader)
        except StopIteration:
            print("[WARN] CSV 为空", file=sys.stderr)
            return

        idx_frame = find_col(headers, ["FrameTime", "TotalFrameTime", "Frame"])
        idx_gt = find_col(headers, ["GameThreadTime", "GameThread"])
        idx_rt = find_col(headers, ["RenderThreadTime", "RenderThread"])
        idx_gpu = find_col(headers, ["GPUTime", "GPU"])

        if idx_frame is None:
            print(f"[WARN] 未在 CSV 表头中找到 FrameTime 列（前 8 列: {headers[:8]}）", file=sys.stderr)
            return

        # 自动关注的高价值子 Scope 列
        scope_keywords = [
            "AddToWorld",
            "FlushAsyncLoading",
            "CreateAllInstanceBodies",
            "ClearAllInstanceBodies",
            "IncrementalUpdateComponents",
            "CreateRenderState",
            "Navigation",
            "GC",
            "CollectGarbage",
            "VirtualShadowMap",
            "ShadowDepths",
            "Lumen",
            "BasePass",
            "PSO",
        ]
        scope_cols: List[Tuple[str, int]] = []
        for i, h in enumerate(headers):
            if i in (idx_frame, idx_gt, idx_rt, idx_gpu):
                continue
            hl = h.lower()
            if any(kw.lower() in hl for kw in scope_keywords):
                scope_cols.append((h.strip(), i))

        rows_data: List[Tuple[int, float, float, float, float, List[Tuple[str, float]]]] = []
        for row_idx, row in enumerate(reader):
            if row_idx < skip_frames:
                continue
            if idx_frame >= len(row):
                continue
            ft = to_float(row[idx_frame])
            if ft is None or ft <= 0:
                continue
            gt = to_float(row[idx_gt]) if (idx_gt is not None and idx_gt < len(row)) else -1.0
            rt = to_float(row[idx_rt]) if (idx_rt is not None and idx_rt < len(row)) else -1.0
            gpu = to_float(row[idx_gpu]) if (idx_gpu is not None and idx_gpu < len(row)) else -1.0

            scopes: List[Tuple[str, float]] = []
            for sname, scol in scope_cols:
                if scol < len(row):
                    sv = to_float(row[scol])
                    if sv is not None and sv > 0.5:
                        scopes.append((sname.rsplit("/", 1)[-1], sv))
            scopes.sort(key=lambda x: x[1], reverse=True)
            rows_data.append((row_idx, ft, gt if gt is not None else -1.0, rt if rt is not None else -1.0, gpu if gpu is not None else -1.0, scopes[:3]))

    if not rows_data:
        print(f"[WARN] 跳过前 {skip_frames} 帧后无有效帧数据", file=sys.stderr)
        return

    fts = sorted(r[1] for r in rows_data)
    avg_ft = sum(fts) / len(fts)
    avg_fps = 1000.0 / avg_ft if avg_ft > 0 else 0.0

    print(f"=== CSV Roaming Frame Stats (SkippedFirst={skip_frames}, ValidFrames={len(rows_data)}) ===")
    print(
        f"AvgFPS={avg_fps:.1f} | Avg={avg_ft:.2f}ms | P50={percentile(fts, 50):.2f}ms | "
        f"P95={percentile(fts, 95):.2f}ms | P99={percentile(fts, 99):.2f}ms | Max={fts[-1]:.2f}ms"
    )
    print("")
    print(f"| # | FrameIdx | Frame(ms) | GT(ms) | RT(ms) | GPU(ms) | Top 3 Scopes (ms) |")
    print(f"|---|----------|-----------|--------|--------|---------|-------------------|")
    top_rows = sorted(rows_data, key=lambda x: x[1], reverse=True)[:top_n]
    for rank, (fidx, ft, gt, rt, gpu, scopes) in enumerate(top_rows, 1):
        gt_s = f"{gt:.1f}" if gt >= 0 else "N/A"
        rt_s = f"{rt:.1f}" if rt >= 0 else "N/A"
        gpu_s = f"{gpu:.1f}" if gpu >= 0 else "N/A"
        sc_s = ", ".join(f"{n}:{v:.1f}" for n, v in scopes) if scopes else "N/A"
        print(f"| {rank} | {fidx} | {ft:.1f} | {gt_s} | {rt_s} | {gpu_s} | {sc_s} |")


def main() -> int:
    parser = argparse.ArgumentParser(description="UE 5.3 流送日志与 CSV 慢帧脱敏统计脚本")
    parser.add_argument("--log", type=str, default="", help="UE 运行日志路径 (.log)")
    parser.add_argument("--csv", type=str, default="", help="性能统计 CSV 路径 (可选)")
    parser.add_argument("--skip-frames", type=int, default=300, help="CSV 统计时跳过开局前 N 帧（默认 300）")
    parser.add_argument("--top", type=int, default=10, help="输出 Top N 慢帧（默认 10）")
    args = parser.parse_args()

    if not args.log and not args.csv:
        print("[ERROR] 请至少提供 --log 或 --csv 参数", file=sys.stderr)
        return 1

    if args.log:
        analyze_log(Path(args.log))
    if args.csv:
        analyze_csv(Path(args.csv), args.skip_frames, args.top)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
