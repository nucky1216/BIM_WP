# 任务 03：当前管线与底层框架全景梳理 + P1 终极性能攻坚（Nanite / 空间分桶 / 异步限流）

> **背景**：P0 回归已取得重大突破——BIM 同步 `LoadObject`（12,652 ms → 0）、`FlushAsyncLoading`（1,075 ms → 8.0 ms）、`CreateAllInstanceBodies`（86.5 ms → 0）全部彻底消除；测试 B（远推近贴脸）已达 **115.1 FPS / Max 30.98 ms**。
>
> **本轮双目标**：
> 1. **架构沉淀（必做）**：梳理一份当前端到端管线流程、底层框架与核心实现文档（内网保留完整版，同时输出脱敏浓缩摘要回传外网对齐）；
> 2. **P1 终极收官**：彻底打穿剩余 3 个瓶颈——挂载期 `InitRHI 550ms + CreateCommittedResource 232ms`（950 ms 尖峰）、原地旋转 `RT WaitUntilTasksComplete 66.9ms / GPU PrePass 40~679ms`（111.5 ms）、VRAM 增量 7.76 GB，以及 CPU 拾取空心大包围盒 `Distance=0` 遮挡问题。

---

## 第一部分：当前管线流程、底层框架与核心实现梳理（前置执行）

请你基于当前代码库、预处理工具、导入 Commandlet/工具、Cook/打包脚本与运行时 C++/蓝图逻辑，梳理一份**《BIM + World Partition + ContentBundle 端到端技术架构文档》**（可落盘于内网工程文档目录供团队沉淀），并额外在回复中输出一份 **严格脱敏的浓缩架构卡（≤ 45 行，不含公司名/绝对路径/业务源码片段）**，必须覆盖以下 5 个板块：

1. **端到端 5 阶段全链路数据流（含输入/处理/产物 Schema）**：
   - `Stage 1 原始模型输入`（格式/体量/坐标系）
   - `Stage 2 离线预处理工具`（语言/聚类规则/盒型匹配算法/合并体生成规则/输出中间文件与 manifest 结构）
   - `Stage 3 UE 资产导入与 WP 布局`（Commandlet 还是 Editor 工具？如何生成 Mesh、ISM/SM、Actor、WP Cell；已有 `-SplitCellSize` 代码当前实现逻辑是什么）
   - `Stage 4 Cook 与 ContentBundle IoStore 打包`（主包与 CB 包分离边界、`.utoc/.ucas` + 小 `.pak` 描述符/AssetRegistry 机制）
   - `Stage 5 运行时动态挂载、流送与卸载`（挂载 API 链路、`FContentBundleClient` 注入 WP、卸载回收链路）
2. **核心类与子系统职责拓扑**：
   - 简述各核心类的职责与交互关系：`ABimPersistentModelActor`、`UBimRebuildSubsystem`、`UBimCpuRayPickerSubsystem`、ContentBundle 管理类、Cesium 联动/坐标对齐类。
3. **关键核心实现机制（直接决定 P1 改造边界）**：
   - **`ABimPersistentModelActor` 重建机制**：为何旧包存在无版本属性 Schema？当前 `UBimRebuildSubsystem` 的异步 `LoadPackageAsync` 队列、每帧预算控制与保活是如何实现的？
   - **材质与 `CustomData[0..3]` 显隐/着色机制**：主材质的 BlendMode（`Opaque` 还是 `Masked`？）、`CustomData[0]` 显隐是用 `OpacityMask`、WPO 偏移还是材质裁剪实现的？半透明玻璃幕墙是否已拆分独立材质？
   - **Cesium 坐标对齐与动态原点**：BIM 坐标如何对齐 Cesium？运行时是否会动态修改 `CesiumGeoreference` 原点（Origin Shift / Rebase）？
   - **运行时交互全清单**：除点选查 ID、显隐、RGB 着色外，是否有剖切、精确量测、构件动态位移、与倾斜摄影压平/挖洞联动？
4. **已知硬约束 / 历史包袱**：
   - 哪些机制必须向下兼容（如兼容已发布的旧 `.pak`）？预处理工具与导入工具是否均 100% 自主可控？

---

## 第二部分：P1 终极性能攻坚任务清单

### P1-1：给 `UBimRebuildSubsystem` 增加 `LoadPackageAsync` 并发在途限流（打平挂载期 950 ms 尖峰）
- **问题定位**：P0 虽限制了 GameThread 每帧挂载重建预算，但若短时间发出了上千个 `LoadPackageAsync`，后台集中反序列化完成后的 `UStaticMesh::PostLoad() -> InitResources()` 会在单帧把大量 `FStaticMeshVertexBuffer::InitRHI`（550 ms）与 `CreateCommittedResource`（232 ms）砸进 RenderThread，导致 GT 死等 RT 950 ms。
- **改造要求**：
  1. 在 `UBimRebuildSubsystem` 中引入待加载队列 + 在途并发门控（推荐通过 `TAutoConsoleVariable` 暴露，便于运行时调优）：
     - `bim.Rebuild.MaxInFlightLoads`（默认 `12`，限制同时处于 `LoadPackageAsync` 在途状态的包数量）
     - `bim.Rebuild.MaxDispatchPerFrame`（默认 `6`，限制单帧最多新派发的异步加载请求数）
     - `bim.Rebuild.RebuildBudgetMs`（默认 `2.0`，保持现有每帧重建时间预算）
  2. 仅当在途请求回调完成并递减 `InFlightCount` 后，下一帧再补发新请求，彻底打平 RenderThread 资源创建尖峰。

### P1-2：开启不透明静态 BIM 的 Nanite + VSM（一箭四雕：打穿 InitRHI、7.76 GB VRAM、RT 67 ms、PrePass 40~679 ms）
- **先查明 `f3899` 的 `RT WaitUntilTasksComplete 66.9 ms`**：在 P0 的 `.utrace` 中展开 `f3899` 的 Worker Threads，确认这 66.9 ms 究竟是在等 `Visibility/InitViews`、`ParallelMeshDrawCommandPass` 还是其他任务（填入回执）。
- **开启 Nanite 实施方案**：
  1. 导入侧将所有**不透明（Opaque / Masked）静态 BIM Mesh** 的 `NaniteSettings.bEnabled = true`（半透明玻璃幕墙保持非 Nanite 分流）；
  2. **确认 `CustomData[0]` 显隐与 Nanite 兼容**：
     - UE 5.3 Nanite 原生支持 `PerInstanceCustomData` 节点（`[1..3]` RGB 着色直接可用）；
     - 若 `[0]` 显隐当前走 `OpacityMask`（`Masked`），UE 5.3 Nanite 支持 Masked，但为了极致性能，更建议隐藏实例时同步将对应实例 Scale 置 `0`（显示时还原），使全部不透明 BIM 走纯 `Opaque` Nanite 极速路径；
  3. 配合 [`../patches/ue53_p1_nanite_vsm_config.ini`](../patches/ue53_p1_nanite_vsm_config.ini) 开启 `r.Shadow.Virtual.Enable=1`（静态 Nanite + VSM）、配置 `r.Nanite.Streaming.StreamingPoolSize=1024`，并做一次 A/B 对比：**关闭全局 `r.GenerateMeshDistanceFields=False`** 观察 7.76 GB 显存增量能直接砍掉多少。

### P1-3：启用库内 `-SplitCellSize` 空间分桶 + 合并体切块 + 长尾单实例合批
- **目标**：把当前注册的 **9,112 个组件**压降到 **`≤ 1,000`**，把 **12,082 个唯一 Mesh** 压降一个数量级，彻底消除跨度 `99,076` 的巨型合并体：
  1. 启用导入侧已在库中的 `-SplitCellSize` 空间分桶（建议桶边长 `≤ 0.5 * CellSize`，约 `4000~4200` cm，高层建筑按楼层/Z 分桶），单 ISM 实例上限控制在 **`2,000 ~ 3,000`**；
  2. 预处理侧对合并体（如 `_merged_`）按相同空间桶切块，保证 **所有 Actor 的 `MaxSpan < CellSize`**，清空 `L5/L6 AlwaysLoaded`；
  3. 将同空间桶内仅 `1~5` 个实例的数千个长尾单实例 SM/小 ISM，按「空间桶 + 同材质」静态合并为块级 Merged Mesh（并保留子构件 AABB 元数据供 CPU 拾取精检）；
  4. 将 WP Grid `LoadingRange` 从 `10000` 放宽至 `18000 ~ 25000`（`2x ~ 3x CellSize`），减少微移跨边界抖动。

### P1-4：升级 `BimCpuRayPickerSubsystem` v2 + 收紧 Cesium 缓存上限
- 合入本仓库已更新的 [`../patches/BimCpuRayPickerSubsystem.h`](../patches/BimCpuRayPickerSubsystem.h) 与 [`../patches/BimCpuRayPickerSubsystem.cpp`](../patches/BimCpuRayPickerSubsystem.cpp)（v2 升级内容）：
  1. **彻底修复空心大包围盒 `Distance=0` 遮挡 Bug**：射线起点位于非 ISM 单实例大包围盒内部时，绝不直接以 AABB 返回 `Distance=0` 截断整条射线；
  2. **新增三级精检链路**：① 若为合并体并注册了 `RegisterMergedSubBounds` 子构件包围盒列表，直接精检子构件并返回 `SubElementIndex`（100% 兼容 Nanite）；② 若网格保留了 CPU 可读顶点/索引缓冲（`bAllowCPUAccess`），自动执行 **Möller–Trumbore 射线-三角形精检**，未命中实体面则穿透检测后方构件；③ ISM 保持本地精确 OBB 求交并支持跳过 `CustomData[0]` 隐藏实例与内部包裹判断。
- 将场景中 5 个 Cesium3DTileset 的 `MaximumCachedBytes` 从 `2560 MB`（总上限 12.8 GB）调低至 `512 ~ 1024 MB`，与 BIM 共享 24 GB VRAM 更健康。

---

## 第三部分：双回执紧凑输出模板（严格脱敏）

### 回执 A：当前管线与底层框架浓缩卡（≤ 45 行，内网另存完整版文档）
```text
[BIM_WP 管线与框架全景摘要 | UE=5.3 | 已脱敏]
1.端到端5阶段流:
  S1输入: 格式=___ / 坐标系=___ / 典型体量=___
  S2预处理: 语言=___ / 聚类算法=___ / 合并体规则=___ / 产物与manifest=___
  S3导入WP: 形态=___ / Actor与组件产出=___ / -SplitCellSize现有实现=___
  S4打包: Cook方式=___ / 主包与CB分离边界=___ / IoStore产物构成=___
  S5运行时: 挂载链路=___ / WP注入API=___ / 卸载回收链路=___
2.核心类与子系统拓扑:
  ABimPersistentModelActor: ___
  UBimRebuildSubsystem: ___ (当前并发/预算/保活策略=___)
  UBimCpuRayPickerSubsystem: ___
  ContentBundle/Cesium衔接类: ___
3.核心实现细节与约束:
  旧pak无版本schema原因与兼容约束: ___
  材质与CustomData[0..3]: BlendMode=___ / [0]显隐实现=___ / 玻璃半透明是否独立材质=___
  Cesium坐标对齐: 方式=___ / 运行时是否动态改Origin=___ / Static有无冲突=___
  运行时交互清单: 点选/显隐/着色外，剖切=___ / 量测=___ / 动态位移=___ / 压平挖洞=___
  工具链可控度: 预处理=___ / 导入侧=___ / 不可动硬约束=___
```

### 回执 B：P1 回归性能对比卡（待 P1 实施后一屏回传）
```text
[BIM_WP P1回归回执 | Model=F03 | UE=5.3]
1.P1实施项: 限流(InFlight/PerFrame)=___ | Nanite=___ | VSM=___ | MDF=___ | -SplitCellSize=___ | 长尾合并=___ | PickerV2=___
2.f3899 RT WaitUntilTasksComplete(66.9ms)原Trace定位: ___
3.核心指标对比 (P0 -> P1):
  资产规模: Packages(12082->___) / 注册Comp(9112->___) / 唯一Mesh(12038->___) / MaxSpan(99076->___)
  挂载期(t<10s): Max 950.2ms -> ___ms | P99 210.4ms -> ___ms | InitRHI 550ms -> ___ms
  纯漫游(t>=10s): AvgFPS 90.8 -> ___ | Frame_Max 111.5ms -> ___ms | RT_Max 79.9ms -> ___ms
  测试A(原地旋转10s): Max 111.5 -> ___ms / P99 37.9 -> ___ms / AvgFPS 77.0 -> ___
  测试B(远推近10s): Max 31.0 -> ___ms / P99 17.5 -> ___ms / AvgFPS 115.1 -> ___
  GPU Max: PrePass 40.6->___ | BasePass 13.9->___ | Shadow 21.9->___ | LumenRefl 18.3->___ms
  显存: VRAM峰值 10900MB(增量7761) -> ___MB(增量___MB)
4.PickerV2验证: 注册Comp=___ / 单次耗时=___ms / 中心空心大包围盒穿透修复=___ / 命中精度=___
```
