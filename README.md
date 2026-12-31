# BIM_WP — UE 5.3 大场景 BIM + World Partition 性能优化笔记与工具集

本仓库整理了 UE 5.3 环境下，大规模 BIM 模型通过 **ISM + ContentBundle IoStore + World Partition** 与 **Cesium for Unreal** 融合加载的工程优化方案、参考代码及离线统计脚本。

## 目录结构

```text
BIM_WP/
├── README.md                                     # 仓库说明
├── docs/
│   └── PROJECT_OVERVIEW_AND_BOTTLENECKS.md       # 管线架构基线与性能瓶颈分析笔记
├── tasks/
│   ├── 04_p1_offline_recook_battle_plan.md       # 离线切块合批 + Opaque 材质 + Nanite 重 Cook 优化方案
│   ├── 05_preprocess_geometry_profile_request.md # 预处理几何分布与面数画像本地统计清单
│   └── 06_task04_fix_review.md                   # [当前主任务] Task 04 比例修复、Shader 治理与全量验收指导
├── scripts/
│   ├── collect_ue_config.py                      # UE 5.3 流送 / GC / 渲染配置检查脚本
│   ├── parse_streaming_log.py                    # UE 日志流送告警与 CSV 慢帧统计脚本
│   └── profile_bim_fbx_bpy.py                    # Blender (bpy) FBX 几何与实例化分布统计脚本
└── patches/
    ├── BimCpuRayPickerSubsystem.h                # 零物理碰撞 CPU 射线拾取子系统参考实现（头文件）
    ├── BimCpuRayPickerSubsystem.cpp              # 零物理碰撞 CPU 射线拾取子系统参考实现（源码）
    ├── ue53_p0_engine_config.ini                 # IoStore 与流送分帧推荐配置
    ├── ue53_p1_nanite_vsm_config.ini             # Nanite 流送池 / VSM / Cesium 并发限流参考配置
    └── ue53_streaming_ab_test.ini                # 流送分帧运行时控制台 A/B 测试命令
```

## 快速使用

1. **预处理几何统计（只读分析）**：参考 `tasks/05_preprocess_geometry_profile_request.md`，或使用 Blender 运行 `scripts/profile_bim_fbx_bpy.py` 统计 FBX 模型的面数 Top Category、纯盒碎片占比与实例复用直方图。
2. **资产与渲染优化实施**：参考 `tasks/04_p1_offline_recook_battle_plan.md` 与 `patches/ue53_p1_nanite_vsm_config.ini`，推进预处理空间切块、纯 Opaque 材质切换、不透明静态网格 Nanite 重 Cook 及 Cesium 并发限流。
3. **比例异常修复与全量验收**：参考 `tasks/06_task04_fix_review.md`，完成 `NormalizeMesh` 位置/法线/切线修复、默认关闭非 Box 仿射归一、主包母材质 Shader 合并重打，以及复用预处理产物重导重 Cook 后的完整性能与功能验收。
