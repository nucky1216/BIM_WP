# 优化方案 04（整合 05 几何画像终极版）：堵死二次打碎 + 定向减面 + 空间切块合批 + 纯 Opaque Nanite 重 Cook

> **方案升级说明**：在原 P1 重 Cook 方案基础上，整合了「分析清单 05 几何画像」实测发现的 3 个高 ROI 核心杠杆（堵死 UE 侧 `3,554 → 12,038` 二次打碎、长尾合批门槛放宽至 `group_size <= 8`、物理尺寸驱动通用 QEM 定向减面砍 1,000+ 万面），同时跳过已证实收益为 0 的属性清洗、纯盒重复优化与精装圆柱替换，力争 **1 次预处理 + 1 次重 Cook 一步到位**。
> **基线说明**：见 [`../docs/PROJECT_OVERVIEW_AND_BOTTLENECKS.md`](../docs/PROJECT_OVERVIEW_AND_BOTTLENECKS.md)。

---

## 一、实施边界（兼容性检查项）

1. **保持持久化 BIM Actor 的 `UPROPERTY` 布局不变**（防止 UE 5.3 无版本属性序列化与旧资源包错位；新增运行期状态或合并体子包围盒元数据存放于普通 C++ 成员、独立 `UWorldSubsystem` 或独立 Sidecar 数据资产）。
2. **保持 `RF_Transient` 组件 + `FString` 路径解耦机制**，避免主包 Cook 引入 BIM 硬引用。
3. **保留原有两套母材质**（`Translucent` 与 `Masked`）兼容既有资源包；新导出不透明资产切至新 `Opaque` 母材质。

---

## 二、分步技术实施方案

### 步骤 1：离线预处理升级（Python + Blender `bpy` —— 定向减面 + 切碎巨模 + 长尾合批）
1. **通用物理尺寸驱动 QEM 定向减面（不写死类别名，预计全楼再砍 1,000+ 万面）**：
   - 在 `clean_mesh_data`（`1°` 拓扑清理）之后，针对代表网格追加两条通用自动减面规则（保护外观大轮廓、直击高密刺客）：
     - **规则 A（小体积高密设备：自动命中喷头/摄像头/筒灯等）**：若网格 `max_dim < 0.5m` 且 `tris > 300`，执行保边 QEM Collapse（Blender `DECIMATE` `COLLAPSE`，保持法线与轮廓边界）压至目标 **`200 ~ 300` 面**（仅动极少数小模板即可按实例数放大砍掉 ~750 万面）；
     - **规则 B（单件超高面巨模：自动命中 168W 面安检台、25.9W 面风口、10W 面栏杆）**：若单体 `tris > 50,000`（排除超大跨度楼板/外墙）先执行 `3°` Planar Dissolve，若仍 `> 50,000` 再执行 QEM Collapse 压至 **`≤ 30,000 ~ 50,000` 面**。
2. **空间分区切块 + 单合并体面数硬上限 + 楼层种子补齐**：
   - 跑预处理前先对该模型执行 `extract_floor_seeds.py` 生成匹配楼层种子（修复此前楼层回填 `0 / 224,893` 问题）；
   - 开启 `--batch-cell-size=4200`（`≤ 0.5 * CellSize(8486)`，叠加楼层 Z 分桶）；
   - 新增单合并体三角面上限 `--max-merged-tris=120000`（建议 `10W ~ 15W` 面）：超限时按成员质心沿最大跨度轴递归二分切块，确保**彻底消灭单 VB 167 ms 巨无霸且 `MaxSpan < CellSize`**。
3. **长尾合批门槛从 `group_size == 1` 放宽至 `group_size <= 8`**：
   - 05 画像实测：`[2~4]`（2,107 Mesh）+ `[5~10]`（594 Mesh）占了预处理唯一 Mesh 总数的 **76%**；
   - 将合批门槛放宽至 `--merge-max-group-size=8`（按「空间桶 + 材质类型」合批，不透明与透明严格隔离），直接把预处理出口唯一 Mesh 从 `3,554` 压缩至 **`≤ 600 ~ 900`**！
4. **半透明玻璃拆分 + 合并体 `SubBounds` 透传 + 可选跳过回读自检**：
   - 识别真实半透明玻璃构件归入独立透明桶，不与不透明结构混入同一合并体；
   - 保留合并体子构件在合并体局部空间的 `FBox`（Min/Max）供独立 Sidecar 导出，喂给 `UBimCpuRayPickerSubsystem::RegisterMergedSubBounds()`；
   - 批量迭代测试时可增加 `--skip-verify` 参数跳过 357s 二次读 FBX 自检（回归定版时开启）。

### 步骤 2：堵死 UE 导入侧 `3,554 → 12,038` 二次打碎 + 纯 `Opaque` + 不透明 Nanite
1. **核心修复：UE 导入侧优先复用预处理共享 MeshDB（消灭 3.4 倍碎片反弹！）**：
   - 核查 `BimInstanceBuilder` 将 3,554 个预处理 MeshDB 重新打碎成 12,038 个 `UStaticMesh` 的原因（`Category + Fingerprint + SlotSignature` 二次分桶与 1~5mm 缩放浮点残差）；
   - 改为**优先以 FBX 共享的 Mesh DataBlock 名称/身份作为主去重键**（同一 MeshDB 直接复用同一个 `UStaticMesh`，仅在此基础上叠加 `ClassifyPrimitive` 的 `UnitBox` 收敛），配合步骤 1 的 `group_size <= 8` 合批，将最终进 UE 的唯一 `UStaticMesh` 与注册组件数从 **`12,038 / 9,112` 直接压降到 `≤ 1,000 ~ 1,500`（狂降 85%+）**！
2. **新增纯 `Opaque` 主材质**：
   - 鉴于显隐走代码缩零与 `SetVisibility`、材质不读 `OpacityMask`，新增 BlendMode = `Opaque` 的主材质（保留 `PerInstanceCustomData3Vector` 乘 BaseColor）；不透明构件全部使用 `Opaque` 材质，真玻璃使用独立 `Translucent` 材质；原有两套旧母材质保持不动兼容历史包。
3. **启用导入侧 `-SplitCellSize=4200` + 开启 `PlaceSmallActorsUsingLocation` 免移 Origin 根治跨轴常驻**：
   - 对多实例 ISM 启用 `-SplitCellSize=4200`，单 ISM 实例上限压降至 `2500 ~ 3000`；
   - **核心配置（免挪 Origin、免重 Cook 主关卡）**：在 `DefaultEngine.ini`（`[ConsoleVariables]`）或 CB 关卡 `WorldPartitionRuntimeSpatialHash` 属性中开启 **`wp.Runtime.RuntimeSpatialHashPlaceSmallActorsUsingLocation=1`**（`PlaceSmallActorsUsingLocation = Enabled`）。经 UE 5.3 源码 `RuntimeSpatialHashGridHelper.cpp:173` 核实，开启后所有 2D 包围盒面积 `<= CellSize²` 的 Actor 均按 `Bounds.GetCenter()` 强制落 `L0` 单格，彻底免疫压 `X=Origin.X` / `Y=Origin.Y` 十字轴与压格线被踢进顶层常驻；同时检查残余单件超边长网格（如 `11,610 cm` 零件），若其 2D 面积 `<= 8486²` 即可自动落 `L0` 无需拆几何（仅面积也超 `CellArea` 时才切块）；
   - **底图边界核查**：确认主底图 `WorldBounds` 完整覆盖当前与未来动态挂载范围（防 `InjectExternalStreamingObjectGrid` 的层数截断与超界 `Clamp(0, GridSize)`）；
   - 主图 WP `MainGrid` 的 `LoadingRange` 从 `10000` 放宽至 `18000 ~ 24000`（`~2.5x CellSize`，确保按中心点落 `L0` 的边界构件有充足加载缓冲）。
   - *（注：若后续大版本窗口允许主关卡与全部 CB 同步重 Cook，可额外统一关闭 `wp.Runtime.RuntimeSpatialHashUseAlignedGridLevels=0`；严禁仅单边修改 `UseAlignedGridLevels`。）*
4. **对所有不透明静态 BIM 开启 UE 5.3 Nanite（核心：1% Fallback 防显存双重存储）**：
   - 构建 `UStaticMesh` 前对不透明静态网格配置（参考 UE 5.3 `EngineTypes.h:2814`）：
     ```cpp
     StaticMesh->NaniteSettings.bEnabled = true;
     StaticMesh->NaniteSettings.KeepPercentTriangles = 1.0f;            // 保持主几何 100% 精度
     StaticMesh->NaniteSettings.TargetMinimumResidencyInKB = 0;         // 仅常驻最小单页，完全走流送池
     StaticMesh->NaniteSettings.FallbackTarget = ENaniteFallbackTarget::PercentTriangles;
     StaticMesh->NaniteSettings.FallbackPercentTriangles = 0.01f;       // 关键：仅留 1% 极小 Fallback，消除 InitRHI 与显存双重存储
     ```
   - `Translucent` 玻璃网格显式保持 `StaticMesh->NaniteSettings.bEnabled = false`。

### 步骤 3：重 Cook IoStore + 静态 Opaque Nanite 下 VSM / MDF 单因子基准对比
1. 使用 `bUseIoStore=True` 重 Cook 打包新版 ContentBundle（不污染主包 `DirectoriesToAlwaysCook`），合入 [`../patches/ue53_p1_nanite_vsm_config.ini`](../patches/ue53_p1_nanite_vsm_config.ini)（`r.Nanite.Streaming.StreamingPoolSize=1024`，`MaxPendingPages=128`）。
2. **单因子对照测试**：
   - **对照 A（VSM 开关）**：新包同脚本对比 `r.Shadow.Virtual.Enable=0` 与 `r.Shadow.Virtual.Enable=1`（`MaxPhysicalPages=4096`）的 PrePass / ShadowDepths 表现；
   - **对照 B（全局 MDF 显存评估）**：若开启 Nanite + 1% Fallback + 唯一 Mesh 砍 90% 后，显存增量仍 `> 3.5 GB`，再对比关闭 `r.GenerateMeshDistanceFields=False` 重 Cook 后的显存变化。

### 步骤 4：运行时回调与 Cesium CPU 风暴压制
1. **恢复异步重建子系统平滑限流**：巨型 VB 切碎并开 Nanite 后，将过严的 `2/1` 限流回调为 **`MaxInFlightLoads=16` / `MaxDispatchPerFrame=8` / `RebuildBudgetMs=2.0`**，目标总挂载时间回落至 `≤ 15~25s` 且无长单帧。
2. **压制旋转视角 Cesium 并发抢核**：
   - 5 个 `Cesium3DTileset` 的 `MaximumSimultaneousTileLoads` 从 `4` 压至 **`2`**（总并发 20 → 10），保持 `LoadingDescendantLimit=2` 与 `MaximumCachedBytes=1024MB`；
   - 检查实装版本 `ACesium3DTileset` 是否提供主线程加载时间片限制参数（如 `MainThreadLoadingTimeLimit`），如有建议设 `1.5 ~ 2.0 ms`。
3. **合并体 `SubBounds` 接入 PickerV2**：重建合并体 SM 时从独立 Sidecar 读取 `TArray<FBox>` 注册至 `RegisterMergedSubBounds`，验证合并体点击 `bExactHit=1`。

---

## 三、本地回归基准验收记录表

**预期验收目标**：唯一 Mesh `< 1,200`、注册组件 `< 1,500`、挂载期 `Max < 80 ms`、原地旋转 `Max < 30 ms / Avg > 100 FPS`、远推近 `Max < 25 ms / Avg > 110 FPS`、显存增量 `< 3.5 GB`。

```text
[Task04 终极版基准验收记录 | UE=5.3]
1.配置项: 定向减面(小件/巨模)=___ | 预处理切块(Cell/MaxTris/MergeGrp<=)=___ | 堵死UE二次打碎=___
  玻璃拆分=___ | Opaque材质=___ | Nanite(Enabled/Fallback%)=___ | -SplitCellSize=___ | PlaceSmallByLoc=___ | LoadingRange=___ | CesiumSimulLoads=___ | SubBounds=___
2.资产瘦身对比 (旧包 -> 终极新包):
  实例累计面: 2783W -> ___W | Packages: 12082 -> ___ | ucas体积: 549.5MB -> ___MB
  唯一Mesh: 12038 -> ___ | 注册Comp: 9112 -> ___ | 单Mesh最大面数: ___W | MaxSpan: 99076 -> ___ | 高层常驻Actor: ___ -> ___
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
