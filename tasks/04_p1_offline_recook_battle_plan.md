# 任务 04（决战单）：离线切块合批 + 纯 Opaque 材质 + Nanite 重 Cook + Cesium 限流

> **核心结论**：P1 首轮仅改运行时代码已验证到达上限——挂载期 950 ms 的根因是 **4~5 个 920 万面巨型合并体 VB（单 VB `InitRHI` 167 ms）**，旋转期 111 ms 的根因是 **9,112 碎片非 Nanite 组件 + Cesium 并发上传引发的 CPU 任务风暴**，且未开 Nanite + 全员 `Masked` 材质锁死了 VSM 红利。
>
> **本轮必须从「预处理 + 材质 + 导入 + 重 Cook IoStore」源头动刀**，产出新版 `F03` IoStore ContentBundle 并完成全量回归验收。
> **基线参考**：[`../docs/PROJECT_OVERVIEW_AND_BOTTLENECKS.md`](../docs/PROJECT_OVERVIEW_AND_BOTTLENECKS.md)

---

## 必须死守的 3 条硬约束（改造红线）

1. **严禁修改 `ABimPersistentModelActor` 的任何 `UPROPERTY` 声明与顺序**（防旧 `.pak` 无版本反序列化崩溃；任何新增运行时状态或元数据一律放普通 C++ 成员、独立 Subsystem 或独立 Sidecar 数据资产）。
2. **保持 `RF_Transient` 组件 + `FString` 网格路径解耦方案**，确保主包 Cook 不被污染。
3. **CB 包保留原有两套母材质**（`M_RuntimePBR` 与 `M_RuntimePBR_Masked`）以兼容历史旧包；新导出资产按不透明/透明分流指向新材质。

---

## T4-1：离线预处理升级（Python + Blender `bpy` —— 砍碎 920 万面巨无霸 + 压降碎片）

1. **启用并强化空间分区切块（消灭 167 ms 单巨型 VB 与 `MaxSpan=99,076`）**：
   - 开启已有 `--batch-cell-size`，推荐设为 **`4000 ~ 4200` cm**（即 `≤ 0.5 * CellSize(8486)`，高层建筑叠加 `FloorKey` Z 轴分桶）；
   - **新增单合并体三角面硬上限参数**（如 `--max-merged-tris=120000`，建议 `10W ~ 15W` 面）：若同一空间桶内同类别合并后三角面超限，按成员质心沿最大跨度轴递归二分切块，确保**绝不再产生数百万面的巨型单体 VB**，且每个合并体 `MaxSpan < CellSize`。
2. **放宽长尾合并阈值（把 9,112 组件 / 12,038 唯一 Mesh 砍掉一个数量级）**：
   - 将合并门槛从 `group_size == 1` 放宽至 **`group_size <= 4`**（或按配置参数 `--merge-max-group-size=4`）：在**同一空间桶 + 同一材质类别（不透明与透明严格隔离）**下合并极低复用长尾小构件，目标将 `F03` 注册组件总数从 `9,112` 压降至 **`≤ 1,500 ~ 2,000`**，唯一 Mesh 总数同步大幅压缩。
3. **半透明玻璃独立拆分**：
   - 在预处理聚类与合并阶段，检测 Revit 原始材质透明度（如 Alpha < 0.95 或玻璃/幕墙透明材质白名单），将其标记为独立透明桶（如 `MaterialBucket=Translucent`），绝不与不透明墙/柱/窗框混入同一合并体或同一材质槽。
4. **合并体子构件包围盒透传（服务 PickerV2 精准点选，不破坏旧 Schema）**：
   - 合并体生成时保留 `member_map` 内每个子构件在合并体局部空间的 `FBox`（Min/Max），随预处理或导入流程导出为独立轻量索引（例如每个 CB 一份独立 JSON/二进制 Sidecar 或独立 `UDataAsset`，**不改动 `ABimPersistentModelActor` 的 `UPROPERTY`**），供运行时喂给 `UBimCpuRayPickerSubsystem::RegisterMergedSubBounds()`。

---

## T4-2：材质纯 Opaque 化 + 导入侧 `-SplitCellSize` + 不透明静态 BIM 开启 Nanite

1. **新增纯 `Opaque` 主材质（消除无用的 `Masked` PrePass 与阴影开销）**：
   - 既然 `CustomData[0]` 显隐由代码走 ISM 缩零 / SM `SetVisibility`、材质不读 `OpacityMask`，请在 CB 材质目录下新增 **`M_RuntimePBR_Opaque`**（BlendMode = `Opaque`，保持 `PerInstanceCustomData3Vector` 乘 BaseColor 逻辑完全一致）；
   - 保留旧 `M_RuntimePBR`（`Translucent`）与 `M_RuntimePBR_Masked`（`Masked`）不动兼容旧包；
   - 新导入包中：所有不透明 BIM 网格分配 `M_RuntimePBR_Opaque`，仅 T4-1 拆出的真玻璃构件分配 `M_RuntimePBR`（`Translucent`）。
2. **启用导入侧 `-SplitCellSize` 空间分桶 & 收紧单 ISM 实例上限**：
   - 导入 `Main700` 新产物时开启 **`-SplitCellSize=4200`**（与预处理空间桶对齐），单 ISM 实例上限从 `10000` 压降至 **`2500 ~ 3000`**，确保 12.8 万嵌板全部落入 `L0/L1` 局部 Cell，彻底清空 `L5/L6` 高层巨型常驻块；
   - 同步将主图 WP `MainGrid` 的 `LoadingRange` 从 `10000` 放宽至 **`18000 ~ 24000`**（`~2.5x CellSize`），减少镜头微移频繁跨越 Cell 边界。
3. **对不透明静态 BIM 网格全面开启 UE 5.3 Nanite（核心关键：压低 Fallback VB！）**：
   - 在 `ImportBim` 构建 `UStaticMesh` 前，对所有使用 `M_RuntimePBR_Opaque` 的不透明静态网格设置如下经过 UE 5.3 源码核实的 `FMeshNaniteSettings`（`EngineTypes.h:2814`）：
     ```cpp
     StaticMesh->NaniteSettings.bEnabled = true;
     StaticMesh->NaniteSettings.KeepPercentTriangles = 1.0f;            // Nanite 主几何保持 100% 施工精度
     StaticMesh->NaniteSettings.TargetMinimumResidencyInKB = 0;         // 仅常驻最小单页，完全走 Nanite 流送池
     StaticMesh->NaniteSettings.FallbackTarget = ENaniteFallbackTarget::PercentTriangles;
     StaticMesh->NaniteSettings.FallbackPercentTriangles = 0.01f;       // [极关键] 仅留 1% 极小 Fallback，彻底消灭 InitRHI 与显存双重存储！
     ```
   - 所有 `Translucent` 玻璃网格显式保持 `StaticMesh->NaniteSettings.bEnabled = false`。

---

## T4-3：重 Cook IoStore + 显存 MDF 验证 + 静态 Opaque Nanite 下 VSM A/B 对比

1. **重新 Cook 并打新版 `F03` IoStore ContentBundle**：
   - 确认 `DefaultGame.ini` 中 `bUseIoStore=True`，并确保不残留会污染主包的临时 `DirectoriesToAlwaysCook`；
   - 合入 [`../patches/ue53_p1_nanite_vsm_config.ini`](../patches/ue53_p1_nanite_vsm_config.ini) 中的 Nanite 流送页池配置（`r.Nanite.Streaming.StreamingPoolSize=1024`，`r.Nanite.Streaming.MaxPendingPages=128`）。
2. **两项必须单因子 A/B 实测的关键对照**：
   - **对照 A（静态 Opaque Nanite 下的 VSM 开关）**：
     - 跑一遍 `r.Shadow.Virtual.Enable=0`（传统 ShadowMaps）；
     - 同一新包同脚本跑一遍 `r.Shadow.Virtual.Enable=1` + `r.Shadow.Virtual.MaxPhysicalPages=4096`（验证去掉 Masked 与非 Nanite 巨模后，VSM 的 `PrePass` / `ShadowDepths` 表现）。
   - **对照 B（全局 MDF 显存开销评估，视 Cook 耗时条件选做）**：
     - 若开启 Nanite + `FallbackPercentTriangles=0.01f` 后，VRAM 增量依然 `> 3.5 GB`，再做一次 `r.GenerateMeshDistanceFields=False` 重 Cook 对比，定位剩余显存大头（顺手抓一份 `stat Nanite` / `stat RHI` 显存分类）。

---

## T4-4：运行时收尾调平（异步限流回调 + Cesium CPU 风暴治理 + 合并体 SubBounds）

1. **`UBimRebuildSubsystem` 恢复健康平滑限流**：
   - 切碎 920 万面巨型 VB 并开 Nanite 后，不再需要拖慢总加载到 60s 的 `2/1` 严苛限流；请设为平滑档位 **`MaxInFlightLoads=16` / `MaxDispatchPerFrame=8` / `RebuildBudgetMs=2.0`**，验收总挂载完成时间回落至 `≤ 20~30s` 且无长单帧。
2. **压制 `f3899` 的 Cesium 旋转视角 CPU 任务风暴**：
   - 将 5 个 `Cesium3DTileset` 的 `MaximumSimultaneousTileLoads` 从 `4` 压至 **`2`**（5 个总并发从 20 降至 10），保持 `LoadingDescendantLimit=2` 与 `MaximumCachedBytes=1024MB`；
   - `// [CHECK]` 核查实装版本 CesiumForUnreal 的 `ACesium3DTileset` 是否提供主线程瓦片上传限流参数（如 `MainThreadLoadingTimeLimit` 或类似并发控制属性）；若有，设为 `1.5 ~ 2.0 ms`，防止旋转视角瞬间 `CreateRHITexture2D` + `loadPrimitive` 与渲染 `ParallelFor` 抢爆 CPU 核。
3. **合并体 `SubBounds` 接入 PickerV2（不改 Actor UPROPERTY）**：
   - `UBimRebuildSubsystem` 在完成合并体 SM 重建时，从 T4-1 的独立 Sidecar/元数据读取子构件 `TArray<FBox>` 并调用 `PickerSubsystem->RegisterMergedSubBounds(SMComp, MoveTemp(SubBounds))`，验证合并体点选 `bExactHit=1` 且返回精确子构件 ID。

---

## T4-5：Task 04 决战验收紧凑回执模板（一屏输出，严格脱敏）

**验收目标红线**：挂载期 `Max < 80 ms`（原 950 ms）、测试 A 原地旋转 `Max < 30 ms / Avg > 100 FPS`（原 111.5 ms / 77 FPS）、测试 B 推近 `Max < 25 ms / Avg > 110 FPS`、VRAM 增量 `< 3.5 GB`（原 7.76 GB）。

```text
[BIM_WP Task04 决战回执 | Model=F03_V2 | UE=5.3]
1.实施状态: 预处理切块(Cell/MaxTris/MergeGrp<=)=___ | 玻璃拆材质=___ | Opaque材质=___
  Nanite(Enabled/Fallback%)=___ | -SplitCellSize=___ | LoadingRange=___ | CesiumSimulLoads=___ | SubBounds=___
2.资产瘦身对比 (旧Main700 -> 新F03_V2):
  Packages: 12082 -> ___ | ucas体积: 549.5MB -> ___MB | 唯一Mesh: 12038 -> ___
  注册Comp: 9112 -> ___ | 最大单Mesh面数: ~920W合 -> 单Max ___W | MaxSpan: 99076 -> ___ | L5/L6常驻Actor: ___ -> ___
3.核心性能对比 [P1旧包 -> 新包(Nanite+VSM=0) / 新包(Nanite+VSM=1)]:
  总加载完成耗时: ~30s -> ___s / ___s
  挂载期(t<10s): Max 950ms -> ___ / ___ms | P99 210ms -> ___ / ___ms | InitRHI 550ms -> ___ / ___ms
  纯漫游(t>=10s): AvgFPS 90.8 -> ___ / ___ | Frame_Max 111.5ms -> ___ / ___ms | RT_Max 89.8ms -> ___ / ___ms
  测试A(原地旋转10s): Max 111.5 -> ___ / ___ms | P99 37.9 -> ___ / ___ms | AvgFPS 77.0 -> ___ / ___
  测试B(远推近10s): Max 31.0 -> ___ / ___ms | P99 17.5 -> ___ / ___ms | AvgFPS 115.1 -> ___ / ___
  GPU Max(PrePass/Base/Shadow/LumenRefl): 15.3/13.9/44.3/18.3 -> ___/___/___/___ (VSM=1: ___/___/___/___)
4.显存与拾取验收:
  VRAM峰值(增量): 10900(7761)MB -> ___(___)MB [MDF=___] | stat Nanite流送池占用=___MB
  PickerV2: 注册Comp=___ | 单次耗时=___ms | 合并体SubBounds精确命中(bExactHit=1)=___ | 中心穿透正常=___
5.残余Top1慢帧拆解(若有>30ms帧): Frame=___(GT=___/RT=___/GPU=___) | TopScopes=___
```
