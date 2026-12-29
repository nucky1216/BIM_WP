# BIM_WP — UE 5.3 大场景异步双 Agent 性能诊断与优化协作库

本仓库采用**单向拉取 + 脱敏回传（Human-in-the-Loop）**协作模式，用于外网分析 Agent 与内网研发环境 Agent 之间高效同步诊断剧本、离线采集脚本、协议规范与调优配置补丁。

## 仓库目录结构

```text
BIM_WP/
├── README.md                              # 总控入口与协作闭环说明
├── protocol/
│   └── metric_codes.md                    # 统一指标代号字典、脱敏红线与双模式极简回执模板
├── tasks/
│   └── 01_stutter_diag_playbook.md        # 当前任务：带 IF/ELSE 决策树的卡顿诊断剧本
├── scripts/
│   ├── collect_ue_config.py               # 离线脚本（零依赖）：提取 UE 5.3 流送/GC/渲染/打包配置
│   └── parse_streaming_log.py             # 离线脚本（零依赖）：解析 UE Log / CSV 慢帧与 FlushAsyncLoading
└── patches/
    └── ue53_streaming_ab_test.ini         # UE 5.3 流送分帧 A/B 对照调优配置 & 控制台命令
```

## 内网 Agent 一句话启动指令

在内网执行 `git pull` 后，直接对内网 Agent 发送：

> 请阅读 `tasks/01_stutter_diag_playbook.md` 与 `protocol/metric_codes.md`，优先运行 `scripts/` 下的离线脚本并按剧本中的 IF/ELSE 决策树完成排查与必要对照实验，最终严格按「一屏摘要卡 + 单行代号串」双模式输出脱敏回执。

## 协作闭环与安全原则

1. **外网 → 内网**：推送自包含诊断剧本（含分支实验）、零依赖离线脚本及配置/代码参考补丁。
2. **内网本地执行**：`git pull` 后由内网 Agent 一次跑完数据采集与分支验证，把多轮往返压为 1 轮。
3. **人工审核回传**：回执严格脱敏（**仅含性能数值、引擎原生 CVar/Scope 名与抽象统计**，不含项目代号、本地绝对路径、业务源码与敏感资产名），经人工审阅后通过单张截屏或单行代号串回传。
