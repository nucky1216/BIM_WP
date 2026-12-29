# BIM_WP — UE 5.3 大场景异步双 Agent 性能诊断与优化协作库

本仓库采用**单向拉取 + 脱敏回传（Human-in-the-Loop）**协作模式，用于外网分析 Agent 与内网研发环境 Agent 之间高效同步诊断剧本、离线采集脚本、协议规范与代码/配置补丁。

## 仓库目录结构

```text
BIM_WP/
├── README.md                              # 总控入口与协作闭环说明
├── protocol/
│   └── metric_codes.md                    # 统一指标代号字典、脱敏红线与双模式极简回执模板
├── tasks/
│   ├── 01_stutter_diag_playbook.md        # [已完成] 任务 01：卡顿数据采集剧本
│   └── 02_p0_fix_and_verify_playbook.md   # [当前活跃] 任务 02：P0 级根治改造单与回归验证剧本
├── scripts/
│   ├── collect_ue_config.py               # 离线脚本（零依赖）：提取 UE 5.3 流送/GC/渲染/打包配置
│   └── parse_streaming_log.py             # 离线脚本（零依赖）：解析 UE Log / CSV 慢帧与 FlushAsyncLoading
└── patches/
    ├── BimCpuRayPickerSubsystem.h         # UE 5.3 零 Chaos 碰撞 BIM CPU 射线拾取子系统（头文件）
    ├── BimCpuRayPickerSubsystem.cpp       # UE 5.3 零 Chaos 碰撞 BIM CPU 射线拾取子系统（实现）
    ├── ue53_p0_engine_config.ini          # P0 级推荐配置（IoStore + 流送分帧 + 渲染/Cesium 调优项）
    └── ue53_streaming_ab_test.ini         # 流送分帧 A/B 控制台快速测试命令
```

## 当前任务（任务 02）内网 Agent 一句话启动指令

在内网执行 `git pull` 后，直接对内网 Agent 发送：

> 请阅读 `tasks/02_p0_fix_and_verify_playbook.md`，结合 `patches/BimCpuRayPickerSubsystem.*` 与 `patches/ue53_p0_engine_config.ini` 按 P0-1 到 P0-4 逐项实施改造与验证（重点消除 `BimPersistentModelActor.cpp:893` 的 `BeginPlay` 同步 `LoadObject`、修正 ISM 为 `Static + NoCollision + AffectNav=false` 并接入 CPU 拾取、启用 IoStore 与流送分帧、排查 `t>=10s` 纯漫游 1 秒 GPU 尖峰），完成后严格按文末「P0 回归验证紧凑回执模板」一屏输出脱敏结果。

## 协作闭环与安全原则

1. **外网 → 内网**：推送自包含改造任务单、零依赖离线脚本及可落地的参考代码/配置补丁。
2. **内网本地执行**：`git pull` 后由内网 Agent 一次跑完改造与回归对比，把多轮往返压为 1 轮。
3. **人工审核回传**：回执严格脱敏（仅含性能数值、引擎原生 CVar/Scope 名与抽象统计），经人工审阅后通过单张截屏或紧凑文本回传。
