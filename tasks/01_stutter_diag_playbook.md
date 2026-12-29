# 任务 01：UE 5.3 大场景 BIM（ISM + WP + ContentBundle）卡顿诊断剧本

> **目标**：彻底区分「开局/挂载一次性阻塞」与「漫游靠近及轻微移动视角时的反复卡顿」，通过**脚本自动采集 + 代码核实 + IF/ELSE 分支对照实验**，一轮闭环锁定真实根因。
> **规范要求**：严格遵循 [`../protocol/metric_codes.md`](../protocol/metric_codes.md) 的脱敏红线与「一屏摘要卡 + 单行代号串」双模式输出要求，**严禁输出长篇解释，未知项填 `N/A`**。

---

## 阶段 1：运行离线采集脚本（优先执行，零人工翻找）

仓库 `scripts/` 目录均为纯 Python 3 标准库脚本（无第三方依赖、不联网、自动脱敏）：

1. **提取 `DefaultEngine.ini` 及相关配置**（自动生成 `C` 组与 `R` 组代号串）：
   ```bash
   python scripts/collect_ue_config.py --project "<UE项目根目录>"
   ```
2. **解析 UE 运行日志（以及如有 Unreal Insights / CsvProfile 导出的 CSV）**：
   ```bash
   # 仅解析日志（提取 FlushAsyncLoading 源头、WP Cell 抖动、GC/TimeLimit 告警）
   python scripts/parse_streaming_log.py --log "<Saved/Logs/最新运行日志.log>"

   # 若有性能 CSV，一并跳过开局前 300 帧提取漫游期 Top 10 慢帧与 P99
   python scripts/parse_streaming_log.py --log "<最新日志.log>" --csv "<性能统计.csv>" --skip-frames 300
   ```

---

## 阶段 2：代码与统计数据核查（补全 W 组 & I 组）

请直接核对导入侧工具代码（C++/Python）、WP 导出统计报告及 `GameMode` 源码，提取以下关键字段：

1. **WP 网格与 `bMatchStarted`（W 组）**：
   - 主 Runtime Grid 的 `CellSize`、`LoadingRange`、`bBlockOnSlowStreaming`、Streaming Source 类型（球形默认 / 自定义视锥）；
   - `CurtainWall`（6.2W）与 `F03`（21.8W 分块后）各层级（`L0..L6` 及 `AlwaysLoaded`）的 `Cell数 / Actor数 / 实例总数`；
   - **重点核查导入侧 ISM 空间跨度**：单个 ISM Actor 的最大 AABB 跨度（`MaxSpan`）、`Span / CellSize` 比值，以及单个 Cell 内最大 `ISMComponent数 / 实例数`；
   - 动态挂载 ContentBundle 时 `GetWorld()->bMatchStarted` 是否为 `true`，以及项目 `GameMode` 基类（`AGameModeBase` vs `AGameMode`、`bDelayedStart`）；
   - ContentBundle 打包是否启用 **IoStore（`.utoc/.ucas`）**，单个包内文件总数。
2. **BIM 构成与 ISM 组件属性（I 组）**：
   - `F03` 与 `CurtainWall` 的构件总账：总构件 / ISM 实例与占比 / ISM Actor 与 Component 数 / 单 Component 实例分布（`Min-Avg-P95-Max`）/ 合并体 Actor 数 / 未合并独立 SM Actor 数 / 唯一 `UStaticMesh` 数；
   - ISM 默认属性：`ISM` vs `HISM`、`Mobility`、`CollisionEnabled`、**`BodySetup->CollisionTraceFlag`（严查是否开了 `UseComplexAsSimple`）**、`bCanEverAffectNavigation`、`bCastShadow / bAffectDistanceFieldLighting / bVisibleInRayTracing`、`NumCustomDataFloats`、`InstanceStart/EndCullDistance`；
   - 确认业务对 BIM 构件的碰撞刚需是 `Block`（角色行走物理阻挡）还是 `PickOnly`（仅鼠标点选查属性）。
3. **慢帧精确拆解（F 组）**：
   - 从已有 Insights/Trace 或 CSV 中，**排除开局前 5 秒及刚挂载首帧**，列出漫游靠近 + 微移视角阶段的 Top 5~10 慢帧（`Frame / GT / RT / GPU / Top Scopes`）；
   - 给出此前测得 `FlushAsyncLoading = 1,075 ms` 的**精确触发调用栈或 `LogStreaming` 原文**（确认是否由 `ShouldBeAlwaysLoaded()` 触发）。

---

## 阶段 3：IF / ELSE 分支对照实验（把多轮排查压缩为本轮一次性闭环）

> 如当前内网环境允许运行实机/PIE 测试，请根据阶段 1~2 的发现，自动触发命中的分支实验并将对照数据填入 `B` 组；如当前仅做静态代码与已有日志分析，将对应 `B` 组填 `N/A`。

```text
[分支判定流程]

├─ 实验基线（若可运行 20 秒测试）：
│   ├─ 测试 A：站在建筑中近景原地不动，仅 360° 缓慢旋转视角 10 秒 -> 记录 F_ROT (Max/P99)
│   └─ 测试 B：从远景（LoadingRange 外）匀速推近至贴脸 10 秒 -> 记录 F_MOV (Max/P99)
│
├─ IF (漫游慢帧中 CreateAllInstanceBodies / ClearAllInstanceBodies > 10 ms)
│     OR (ISM 的 CollisionEnabled != NoCollision):
│   └─ 执行 [分支 B1]：临时将 BIM ISM 碰撞设为 NoCollision（仅实验不提交），
│      重跑测试 B，记录 Max/P99 -> 填入 B1_NOCOL
│
├─ IF (C_RG > 1) OR (C_TL >= 5.0):
│   └─ 执行 [分支 B2]：按 patches/ue53_streaming_ab_test.ini 中的控制台命令临时收紧流送粒度
│      (RegGranularity=1, UnregGranularity=1, ActorsUpdateTimeLimit=2.0, MaxLevelRequestsAtOnceWhileInMatch=2)，
│      重跑测试 B，记录 Max/P99 -> 填入 B2_GRAN1
│
├─ IF (测试 A 原地旋转卡顿 F_ROT_MAX > 25 ms):
│   ├─ 执行 [分支 B3]：控制台执行 r.Shadow.Virtual.Enable 0，重跑测试 A -> 填入 B3_NOVSM
│   └─ 执行 [分支 B4]：恢复 VSM 后执行 r.Lumen.DiffuseIndirect.Allow 0，重跑测试 A -> 填入 B4_NOLUM
│
└─ IF (F_FLUSH > 50 ms) AND (W_AL 顶层 AlwaysLoaded 包含 BIM Actor):
    └─ 额外统计一行：顶层 AlwaysLoaded Cell 中 Actor 来源占比（ISM% / 合并体% / 其他%）
```

---

## 阶段 4：输出最终回执

请严格对照 [`../protocol/metric_codes.md`](../protocol/metric_codes.md) 第三节，**同时输出**：
1. **模式 A：一屏紧凑摘要卡**（严格 ≤ 30 行，重点呈现 `F03`；若 `CurtainWall` 关键数值有显著差异，补 1 行附注即可）；
2. **模式 B：5 行紧凑代号串**（无多余解释文字，方便直接手打或纯文本回传）。
