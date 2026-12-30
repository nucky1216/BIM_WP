# 优化方案 04：离线切块合批 + 纯 Opaque 材质 + Nanite 重 Cook 与 Cesium 限流

> **目标**：针对实测定位的 4 大残余瓶颈（920 万面巨型合并体 VB、9,112 碎片组件与 Cesium 并发 CPU 风暴、无用 `Masked` 材质、7+ GB 显存增量），从「预处理 + 材质 + 导入 + 重 Cook IoStore」源头治理，使加载期与漫游旋转期全面达标。
> **基线说明**：见 [`../docs/PROJECT_OVERVIEW_AND_BOTTLENECKS.md`](../docs/PROJECT_OVERVIEW_AND_BOTTLENECKS.md)。

---

## 一、实施边界（兼容性检查项）

1. **保持持久化 BIM Actor 的 `UPROPERTY` 布局不变**（防止 UE 5.3 无版本属性序列化与旧资源包错位；新增运行期状态或元数据存放于普通 C++ 成员、独立 `UWorldSubsystem` 或独立 Sidecar 数据资产）。
2. **保持 `RF_Transient` 组件 + `FString` 路径解耦机制**，避免主包 Cook 引入 BIM 硬引用。
3. **保留原有两套母材质**（`Translucent` 与 `Masked`）以兼容既有资源包；新导出资产按不透明/透明分流指向新材质。

---

## 二、分步技术实施方案

### 步骤 1：离线预处理升级（Python + Blender `bpy` —— 切碎巨型合并体 + 长尾合批）
1. **空间分区切块 + 单合并体面数硬上限**：
   - 启用 `--batch-cell-size`（推荐 `4000 ~ 4200` cm，即 `≤ 0.5 * CellSize(8486)`，高层建筑结合楼层 Z 分桶）；
   - 新增单合并体三角面上限参数（如 `--max-merged-tris=120000`，建议 `10W ~ 15W` 面）：单桶内合并超限时按质心沿最大跨度轴递归二分切块，确保不再产出数百万面的巨型单体 VB，且所有合并体 `MaxSpan < CellSize`。
2. **放宽长尾合并阈值（压降组件与 Mesh 碎片）**：
   - 将合并门槛从 `group_size == 1` 放宽至 `group_size <= 4`（按「空间桶 + 材质类型」合批，不透明与透明严格隔离），目标将总注册组件数从 `9,112` 压降至 `≤ 1,500 ~ 2,000`，唯一 Mesh 总数同步大幅收敛。
3. **半透明玻璃独立分流**：
   - 预处理阶段识别真实半透明材质（如 Alpha < 0.95 或玻璃材质规则），归入独立透明桶，不与不透明结构混入同一合并体。
4. **合并体子构件包围盒透传（用于零碰撞精检）**：
   - 合并体保留各子构件在合并体局部空间的 `FBox`（Min/Max），随预处理/导入导出为独立轻量元数据（不修改持久化 Actor 的 `UPROPERTY`），供运行时注册至 `UBimCpuRayPickerSubsystem::RegisterMergedSubBounds()`。

### 步骤 2：纯 Opaque 主材质 + 导入空间分桶 + 不透明静态网格开启 Nanite
1. **新增纯 `Opaque` 主材质**：
   - 鉴于显隐走代码缩零与 `SetVisibility`、材质不读 `OpacityMask`，新增 BlendMode 为 `Opaque` 的主材质（保留 `PerInstanceCustomData3Vector` 乘 BaseColor 逻辑）；不透明构件全部指向该 `Opaque` 材质，真玻璃构件指向独立 `Translucent` 材质。
2. **启用导入侧 `-SplitCellSize` 空间分桶与网格参数调整**：
   - 开启 `-SplitCellSize=4200`（与预处理空间桶对齐），单 ISM 实例上限压降至 `2500 ~ 3000`，消除高层常驻巨块；
   - 主图 WP `MainGrid` 的 `LoadingRange` 从 `10000` 放宽至 `18000 ~ 24000`（`~2.5x CellSize`），减少镜头微移跨越 Cell 边界。
3. **不透明静态 BIM 开启 UE 5.3 Nanite（核心：压低 Fallback VB）**：
   - 在导入构建 `UStaticMesh` 前，对所有不透明静态网格配置如下 `FMeshNaniteSettings`（参考 UE 5.3 `EngineTypes.h:2814`）：
     ```cpp
     StaticMesh->NaniteSettings.bEnabled = true;
     StaticMesh->NaniteSettings.KeepPercentTriangles = 1.0f;            // 保持主几何 100% 精度
     StaticMesh->NaniteSettings.TargetMinimumResidencyInKB = 0;         // 仅常驻最小单页，完全走流送池
     StaticMesh->NaniteSettings.FallbackTarget = ENaniteFallbackTarget::PercentTriangles;
     StaticMesh->NaniteSettings.FallbackPercentTriangles = 0.01f;       // 关键：仅留 1% 极小 Fallback，消除 InitRHI 与显存双重存储
     ```
   - 所有 `Translucent` 玻璃网格显式保持 `StaticMesh->NaniteSettings.bEnabled = false`。

### 步骤 3：重 Cook IoStore + VSM / MDF 单因子基准对比
1. 使用 `bUseIoStore=True` 重新 Cook 并打包新版 ContentBundle（确保不污染主包 `DirectoriesToAlwaysCook`），并在配置中合入 [`../patches/ue53_p1_nanite_vsm_config.ini`](../patches/ue53_p1_nanite_vsm_config.ini)（`r.Nanite.Streaming.StreamingPoolSize=1024`，`MaxPendingPages=128`）。
2. **单因子对照测试**：
   - **对照 A（静态 Opaque Nanite 下 VSM 开关）**：同脚本对比 `r.Shadow.Virtual.Enable=0` 与 `r.Shadow.Virtual.Enable=1`（`MaxPhysicalPages=4096`）的 PrePass / ShadowDepths 表现；
   - **对照 B（全局 MDF 显存评估）**：若开启 Nanite + 1% Fallback 后显存增量仍 `> 3.5 GB`，再对比关闭 `r.GenerateMeshDistanceFields=False` 重 Cook 后的 `stat RHI` / `stat Nanite` 显存变化。

### 步骤 4：运行时参数回调与 Cesium 并发限流
1. **恢复异步重建子系统平滑限流**：切碎巨型 VB 并开 Nanite 后，将过严的 `2/1` 限流回调为平滑档（`MaxInFlightLoads=16` / `MaxDispatchPerFrame=8` / `RebuildBudgetMs=2.0`），兼顾总加载速度（目标 `≤ 20~30s`）与帧平稳性。
2. **压制旋转视角 Cesium CPU/RHI 任务争抢**：
   - 5 个 `Cesium3DTileset` 的 `MaximumSimultaneousTileLoads` 从 `4` 压至 `2`（总并发 20 → 10），保持 `LoadingDescendantLimit=2` 与 `MaximumCachedBytes=1024MB`；
   - 检查实装版本 `ACesium3DTileset` 是否提供主线程瓦片加载时间片参数（如 `MainThreadLoadingTimeLimit`），如有建议设为 `1.5 ~ 2.0 ms`。
3. **合并体子包围盒接入拾取子系统**：重建合并体 SM 时，从独立 Sidecar 读取 `TArray<FBox>` 注册至 `RegisterMergedSubBounds`，验证合并体点击 `bExactHit=1`。

---

## 三、本地回归基准验收记录表

**预期验收目标**：挂载期 `Max < 80 ms`、原地旋转 `Max < 30 ms / Avg > 100 FPS`、远推近 `Max < 25 ms / Avg > 110 FPS`、显存增量 `< 3.5 GB`。

```text
[Task04 基准验收记录 | UE=5.3]
1.配置项: 预处理切块(Cell/MaxTris/MergeGrp<=)=___ | 玻璃拆分=___ | Opaque材质=___
  Nanite(Enabled/Fallback%)=___ | -SplitCellSize=___ | LoadingRange=___ | CesiumSimulLoads=___ | SubBounds=___
2.资产规模变化 (优化前 -> 优化后):
  Packages: 12082 -> ___ | ucas体积: 549.5MB -> ___MB | 唯一Mesh: 12038 -> ___
  注册Comp: 9112 -> ___ | 单Mesh最大面数: ___W | MaxSpan: 99076 -> ___ | 高层常驻Actor: ___ -> ___
3.帧耗时对比 [旧包 -> 新包(Nanite+VSM=0) / 新包(Nanite+VSM=1)]:
  总加载完成耗时: ~30s -> ___s / ___s
  挂载期(t<10s): Max 950ms -> ___ / ___ms | P99 210ms -> ___ / ___ms | InitRHI 550ms -> ___ / ___ms
  纯漫游(t>=10s): AvgFPS 90.8 -> ___ / ___ | Frame_Max 111.5ms -> ___ / ___ms | RT_Max 89.8ms -> ___ / ___ms
  测试A(原地旋转10s): Max 111.5 -> ___ / ___ms | P99 37.9 -> ___ / ___ms | AvgFPS 77.0 -> ___ / ___
  测试B(远推近10s): Max 31.0 -> ___ / ___ms | P99 17.5 -> ___ / ___ms | AvgFPS 115.1 -> ___ / ___
  GPU Max(PrePass/Base/Shadow/LumenRefl): 15.3/13.9/44.3/18.3 -> ___/___/___/___ (VSM=1: ___/___/___/___)
4.显存与拾取:
  VRAM峰值(增量): 10900(7761)MB -> ___(___)MB [MDF=___] | Nanite流送池占用=___MB
  PickerV2: 注册Comp=___ | 单次耗时=___ms | 合并体SubBounds精确命中(bExactHit=1)=___ | 中心穿透=___
5.残余Top1慢帧(若有>30ms): Frame=___(GT=___/RT=___/GPU=___) | TopScopes=___
```
