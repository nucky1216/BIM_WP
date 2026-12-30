# BIM_WP — UE 5.3 大场景异步双 Agent 性能诊断与优化协作库

本仓库采用**单向拉取 + 脱敏回传（Human-in-the-Loop）**协作模式，用于外网分析 Agent 与内网研发环境 Agent 之间高效同步诊断剧本、离线采集脚本、协议规范与代码/配置补丁。

## 仓库目录结构

```text
BIM_WP/
├── README.md                                  # 总控入口与协作闭环说明
├── protocol/
│   └── metric_codes.md                        # 统一指标代号字典、脱敏红线与极简回执模板
├── tasks/
│   ├── 00_architecture_brief_request.md       # [已合并入任务03] 精简架构契约模板
│   ├── 01_stutter_diag_playbook.md            # [已完成] 任务 01：卡顿数据采集剧本
│   ├── 02_p0_fix_and_verify_playbook.md       # [已完成] 任务 02：P0 根治改造单（12.6s LoadObject / 86ms 物理体已清零）
│   └── 03_p1_architecture_and_nanite_playbook.md  # [当前活跃] 任务 03：管线框架全景梳理 + P1 终极攻坚
├── scripts/
│   ├── collect_ue_config.py                   # 离线脚本（零依赖）：提取 UE 5.3 流送/GC/渲染/打包配置
│   └── parse_streaming_log.py                 # 离线脚本（零依赖）：解析 UE Log / CSV 慢帧与 FlushAsyncLoading
└── patches/
    ├── BimCpuRayPickerSubsystem.h             # [v2] 零 Chaos 碰撞 CPU 射线拾取（已修 Distance=0 空心遮挡 + 三角面/SubBounds 精检）
    ├── BimCpuRayPickerSubsystem.cpp           # [v2] 同上实现文件
    ├── ue53_p0_engine_config.ini              # P0 级配置包（IoStore + 流送分帧）
    ├── ue53_p1_nanite_vsm_config.ini          # [新增] P1 级配置包（Nanite 池 + VSM + MDF/Cesium 显存控制）
    └── ue53_streaming_ab_test.ini             # 流送分帧 A/B 控制台快速测试命令
```

## 当前任务（任务 03）内网 Agent 一句话启动指令

在内网执行 `git pull` 后，直接对内网 Agent 发送：

> 请阅读 `tasks/03_p1_architecture_and_nanite_playbook.md`：
> 1. 先按「第一部分」梳理当前端到端管线流程、底层框架与核心实现（内网落盘完整文档，并在回复中按「回执 A」输出 ≤45 行脱敏浓缩架构卡）；
> 2. 随后结合 `patches/BimCpuRayPickerSubsystem.*`（v2）与 `patches/ue53_p1_nanite_vsm_config.ini`，按 P1-1 到 P1-4 推进 `UBimRebuildSubsystem` 异步并发限流、开启不透明 Nanite+VSM、启用 `-SplitCellSize` 空间分桶与长尾合批、升级 PickerV2，并在验证后按「回执 B」一屏输出回归对比。

## 协作闭环与安全原则

1. **外网 → 内网**：推送自包含任务单、零依赖离线脚本及可落地的参考代码/配置补丁。
2. **内网本地执行**：`git pull` 后由内网 Agent 一次跑完架构梳理、改造与回归对比。
3. **人工审核回传**：回执严格脱敏（仅含抽象架构描述、性能数值、引擎原生 CVar/Scope 名），经人工审阅后通过截屏或紧凑文本回传。
