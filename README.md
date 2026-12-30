# BIM_WP — UE 5.3 大场景异步双 Agent 性能诊断与优化协作库

本仓库采用**单向拉取 + 脱敏回传（Human-in-the-Loop）**协作模式，用于外网分析 Agent 与内网研发环境 Agent 之间高效同步项目基线、诊断剧本、离线采集脚本、协议规范与代码/配置补丁。

## 仓库目录结构

```text
BIM_WP/
├── README.md                                     # 总控入口与协作闭环说明
├── docs/
│   └── PROJECT_OVERVIEW_AND_BOTTLENECKS.md       # 项目全貌、硬约束、P0 成果与 4 大残余症结基线
├── protocol/
│   └── metric_codes.md                           # 统一指标代号字典、脱敏红线与极简回执模板
├── tasks/
│   ├── 00_architecture_brief_request.md          # [已完成] 精简架构契约采集
│   ├── 01_stutter_diag_playbook.md               # [已完成] 任务 01：卡顿数据采集剧本
│   ├── 02_p0_fix_and_verify_playbook.md          # [已完成] 任务 02：P0 改造（同步加载与物理体已清零）
│   ├── 03_p1_architecture_and_nanite_playbook.md # [已完成] 任务 03：管线全景梳理 + 首轮运行时验证
│   ├── 04_p1_offline_recook_battle_plan.md       # [当前主任务] 任务 04：离线切块合批 + Opaque + Nanite 重 Cook 决战单
│   └── 05_preprocess_geometry_profile_request.md # [并行摸底] 任务 05：预处理源头几何画像（评估 UnitBox/圆柱/定向减面 ROI）
├── scripts/
│   ├── collect_ue_config.py                      # 离线脚本（零依赖）：提取 UE 5.3 流送/GC/渲染/打包配置
│   ├── parse_streaming_log.py                    # 离线脚本（零依赖）：解析 UE Log / CSV 慢帧与 FlushAsyncLoading
│   └── profile_bim_fbx_bpy.py                    # [新增] Blender(bpy) 离线 FBX 几何画像统计脚本（面数Top/复用直方图/纯盒占比）
└── patches/
    ├── BimCpuRayPickerSubsystem.h                # [v2 已合入] 零 Chaos 碰撞 CPU 射线拾取（含穿透修复与 SubBounds）
    ├── BimCpuRayPickerSubsystem.cpp              # [v2 已合入] 同上实现文件
    ├── ue53_p0_engine_config.ini                 # P0 配置包（IoStore + 流送分帧）
    ├── ue53_p1_nanite_vsm_config.ini             # [已更新] Task 04 决战配置（Nanite 池 + VSM + 平滑限流 + Cesium 防风暴）
    └── ue53_streaming_ab_test.ini                # 流送分帧 A/B 控制台快速测试命令
```

## 当前任务（任务 04 决战单 + 任务 05 并行摸底）内网 Agent 启动指令

在内网执行 `git pull` 后：

- **主任务（任务 04：离线切块合批 + Opaque + Nanite 重 Cook 决战单）**：
  > 请阅读 `docs/PROJECT_OVERVIEW_AND_BOTTLENECKS.md` 与 `tasks/04_p1_offline_recook_battle_plan.md`，严格遵守 3 条硬约束，按 T4-1 到 T4-4 完成预处理切块/长尾合批/玻璃拆材质、新增 `M_RuntimePBR_Opaque`、导入 `-SplitCellSize` + 不透明 Nanite（1% Fallback）重 Cook IoStore、以及 Cesium 并发限流与合并体 `SubBounds` 接入，最后按文末「Task 04 决战回执」一屏输出脱敏对比结果。
- **并行只读摸底（任务 05：预处理几何画像，2~5 分钟出图）**：
  > 请阅读 `tasks/05_preprocess_geometry_profile_request.md`，基于现有预处理源码/日志（或运行 `scripts/profile_bim_fbx_bpy.py`）统计 F03/Main700 的面数 Top Category、盒型是否跨尺寸 `UnitBox` 归一化、实例复用直方图与预处理耗时，按文末 ≤38 行紧凑模板输出脱敏画像。

## 协作闭环与安全原则

1. **外网 → 内网**：推送自包含任务单、零依赖离线脚本及可落地的参考代码/配置补丁。
2. **内网本地执行**：`git pull` 后由内网 Agent 一次跑完改造与回归对比。
3. **人工审核回传**：回执严格脱敏（仅含抽象架构描述、性能数值、引擎原生 CVar/Scope 名），经人工审阅后通过截屏或紧凑文本回传。
