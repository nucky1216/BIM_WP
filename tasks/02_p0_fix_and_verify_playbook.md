# 任务 02：P0 级卡顿根治改造单与回归验证剧本

> **基于任务 01 实测回执（`CTRL2_B_Chunked.utrace` + `ImportBim` + Cook 日志）制定**。
> 本轮目标：直接消灭 **12.5 秒同步 `LoadObject/FlushAsyncLoading`**、**75~86 ms `CreateAllInstanceBodies`** 及 **纯漫游期 300~1,052 ms GPU/RT 卡顿**，将 6W~21W 构件加载与漫游最慢帧压至流畅区间。

---

## 一、第一轮回执核心破案结论（先统一认知）

1. **纠正一项推断**：`FloatingGameMode_C` 继承 `AGameModeBase`，而 UE 5.3 中 `AGameModeBase::StartPlay() -> AGameStateBase::HandleBeginPlay()` **会调用 `NotifyMatchStarted()` 将 `bMatchStarted` 置 `true`**（见 `GameModeBase.cpp:195` & `GameStateBase.cpp:226`）。因此 `FlushAsyncLoading` **并非** `bMatchStarted` 引起。
2. **已锁定的 4 大真实瓶颈（按致命度排序）**：
   - **【核弹 1 — 12.5s 同步加载阻塞】**：`BimPersistentModelActor.cpp:893` 在 `BeginPlay -> RebuildMeshComponents` 中同步调用 `LoadObject<UStaticMesh>` **8,955 次**，直接引发 **8,956 次 `FlushAsyncLoading`（累计 12,515.9 ms，单帧最高 1,075.21 ms）**；且 ContentBundle 未开 IoStore（`bUseIoStore=False`，传统压缩 `.pak` 含 95,511 个零散文件），叠加 `AsyncLoadingThread=0`、`EDL=0`，每次跨 Cell 靠近都会同步锁死主线程。
   - **【核弹 2 — 75~86 ms 物理体尖峰 + 破坏静态渲染】**：所有 20.5 万个 BIM ISM 均为 **`Mobility = Movable`** + **`CollisionEnabled = QueryOnly`（无 Simple Collision，走 Complex TriMesh）** + **`AffectNav = true`**；但业务刚需确认**无角色物理阻挡，仅需鼠标点选拾取**。UE 5.3 中 `Movable` 的 ISM 在 `CreateAllInstanceBodies()` 里会退化为逐实例 `InitBody()`，且彻底破坏静态阴影缓存。
   - **【核弹 3 — 纯漫游期（`t ≥ 10s`）1,043~1,052 ms GPU/RT 巨帧】**：固定视角虽能跑 129 FPS，但移动视角时出现 `ShadowDepths = 1,035 ms` / `Postprocessing = 1,039 ms` / `RT: WaitForTasks = 1,046 ms` 及 `CreateCommittedResource = 261 ms`。根因叠加：① 1,506 万面非 Nanite BIM 全部为 `Movable` 且 `CastShadow=true` 走传统 CSM（无法缓存阴影）；② 31,808 个唯一 Mesh 全开 `GenerateMeshDistanceFields=True` + `AffectDF=true` 挤爆显存/资源池；③ 移动视角时 `Cesium::updateView` 同步上传瓦片资源与 BIM 显存争抢导致 DX12 Stall / VRAM 分页。
   - **【核弹 4 — WP 空间分区与流送参数失衡】**：导入侧 `-MaxInstancesPerActor=10000` 为下标顺序切分（无空间分桶），合并体 MaxSpan 达 `99,076`（`11.68x CellSize`）落入高层/常驻；`L0` 单 Cell 塞了 `579~815` 个 ISM / `1,366~5,045` 个 Actor；且 `CellSize=8486`、`LoadingRange=10000` 过紧、`RegGranularity=10` 过粗。

---

## 二、P0 级必改清单（按序执行，改完即可见效）

### P0-1：彻底消除 `BimPersistentModelActor.cpp:893` 的 `BeginPlay` 同步 `LoadObject<UStaticMesh>`
- **首选根治方案（强烈推荐）**：
  - 在编辑器导入/生成 ContentBundle 地图阶段，直接把 `UInstancedStaticMeshComponent`（及其 `StaticMesh` 硬引用、`PerInstanceSMData`、`PerInstanceSMCustomData`）序列化烘焙进 WP Cell `.umap` 中；
  - **移除运行时 `BeginPlay -> RebuildMeshComponents` 的同步 `LoadObject<UStaticMesh>`**。静态网格作为 Cell 依赖将由 UE 异步加载线程提前拉齐，彻底把 `LoadObject` 8,955 次与 `FlushAsyncLoading` 12.5 秒压为 **0**。
- **备选过渡方案（仅当现有管线短期无法直接序列化 ISM 组件时）**：
  - 资产引用改用 `TSoftObjectPtr<UStaticMesh>`；
  - `BeginPlay` 严禁同步 `LoadObject`，改为向一个全局 `UWorldSubsystem` 注册异步请求，使用 `UAssetManager::GetStreamableManager().RequestAsyncLoad(...)` 批量异步加载，并在 Subsystem 中按每帧预算（`≤ 2.0 ms/帧`）分帧挂载网格，绝不触发 `FlushAsyncLoading()`。

### P0-2：修正 ISM 4 大致命属性 + 接入零 Chaos 碰撞 CPU 射线拾取
1. **修改导入/生成侧 ISM（及合并体 `UStaticMeshComponent`）默认属性**：
   - `Mobility`：`EComponentMobility::Movable` → **`EComponentMobility::Static`**
   - `CollisionEnabled`：`ECollisionEnabled::QueryOnly` → **`ECollisionEnabled::NoCollision`**
   - `SetCanEverAffectNavigation(false)`（或 `bCanEverAffectNavigation = false`）
   - 分级剥离阴影与距离场：
     - 重复细小构件 / 大量「系统嵌板」：`bCastShadow = false`（仅大跨度主体结构/外墙保留投影）
     - 所有 BIM ISM / 细部构件：**`bAffectDistanceFieldLighting = false`**、**`bVisibleInRayTracing = false`**
     - 按构件尺寸写入 `InstanceStartCullDistance` / `InstanceEndCullDistance`（如最长边 < 0.3m 设为 `3000/4000` cm，< 1m 设为 `8000/10000` cm）
2. **替换鼠标点选拾取（替代 `GetHitResultUnderCursor -> FindInstanceByHit`）**：
   - 参考本仓库 [`../patches/BimCpuRayPickerSubsystem.h`](../patches/BimCpuRayPickerSubsystem.h) 与 [`../patches/BimCpuRayPickerSubsystem.cpp`](../patches/BimCpuRayPickerSubsystem.cpp)；
   - 各 `ABimPersistentModelActor` 在 `BeginPlay` / `EndPlay`（或组件 `OnRegister` / `OnUnregister`）向 `UBimCpuRayPickerSubsystem` 注册/反注册其 ISM/SM 组件；
   - 蓝图点击事件改为调用 `BimCpuRayPickerSubsystem->PickBimUnderCursor(PlayerController, ...)`，在 CPU 端通过「组件世界 AABB 粗筛 → 实例本地 OBB 精确求交（自动跳过 `CustomData[0]` 隐藏实例）」微秒级返回命中的 `Component` 与 `InstanceIndex`，完全脱离 Chaos 物理系统！

### P0-3：启用 IoStore + 合入 UE 5.3 流送配置补丁
- 参考 [`../patches/ue53_p0_engine_config.ini`](../patches/ue53_p0_engine_config.ini)：
  1. `DefaultGame.ini`（打包设置）启用 **`bUseIoStore=True`**，重新打包 ContentBundle（生成 `.utoc/.ucas` 替代 95,511 散文件的传统 `.pak`）；
  2. `DefaultEngine.ini` 合入流送分帧配置（`s.AsyncLoadingThreadEnabled=1`、`s.EventDrivenLoaderEnabled=1`、`s.LevelStreamingComponentsRegistrationGranularity=1`、`s.LevelStreamingComponentsUnregistrationGranularity=1`、`s.LevelStreamingActorsUpdateTimeLimit=2.0`、`s.MaxLevelRequestsAtOnceWhileInMatch=2`）。

### P0-4：定向核查纯漫游期 1 秒 GPU 巨帧（`f5422 ShadowDepths 1035ms` / `f11831 Postprocessing 1039ms`）
完成 P0-1 ~ P0-3 后，若 `t ≥ 10s` 纯漫游阶段仍存在 `> 50 ms` 的 GPU 尖峰，请同步核查以下 3 项并回传数值：
1. **RTX 3090 实时显存占用（Allocated VRAM vs 24GB 预算）**：确认尖峰帧是否触发 DX12 显存溢出分页（查 `stat RHI` / `stat Memory` / GPU Shared Memory）；
2. **Cesium3DTileset 参数快照**：记录场景中 Cesium 3D Tileset 的 `MaximumScreenSpaceError`、`MaximumSimultaneousTileLoads`、`LoadingDescendantLimit`、`MaximumCachedBytes`，并做一个 10 秒对照：**临时隐藏/暂停 Cesium 3D Tileset 后**，纯漫游期是否还会出现 300~1,000 ms 的 `RT: WaitForTasks` / `GPU` 尖峰？
3. **测试关闭 `r.GenerateMeshDistanceFields`（或在非必须 Lumen 场景下对比）**：核实 31,808 个唯一 BIM Mesh 的 MDF 显存与构建开销。

---

## 三、P1 级架构治本清单（P0 验证通过后进入，冲刺 20W~50W+ 构件稳定 120 FPS）

1. **导入侧全面改为「先空间分桶，桶内再聚类 + 长尾合批」**：
   - 先按与 WP `CellSize` 对齐的空间网格（桶边长 ≤ `0.5 * CellSize`）归桶，再按唯一几何聚类，单 ISM 上限压至 **`2,000 ~ 3,000`** 实例；
   - 合并体（如 `基本墙_merged`）同样按空间桶硬切，确保 **所有 Actor 的 `MaxSpan < CellSize`**，彻底清空顶层 `L5/L6 AlwaysLoaded` 中的海量 BIM Actor；
   - 同一空间桶内仅 1~5 个实例的长尾独立 `ABimPersistentModelActor` 按材质合批为块级 Merged StaticMesh，把 `L0` 单 Cell Actor 数从 `1,366~5,045` 压到 **`≤ 50`**，同时把唯一 Mesh 总数从 `31,808` 压降一个数量级！
2. **拉大 WP `LoadingRange` 缓冲**：在 `CellSize = 8486` 时，将 `LoadingRange` 从 `10000` 调整至 `18000 ~ 25600`（`2x ~ 3x CellSize`），减少镜头微移反复跨越 Cell 边界。
3. **开启不透明 BIM 静态网格的 Nanite + VSM 管线（结合 P0-2 `Static`）**：
   - 将导入侧 `ENaniteScope` 对不透明静态 BIM 网格开启 Nanite，配合 `r.Shadow.Virtual.Enable=1`（VSM 与静态 Nanite 协同渲染 1,500 万面效率远超传统 CSM）；半透明玻璃幕墙保持非 Nanite 分流。

---

## 四、P0 回归验证紧凑回执模板（一屏输出，严格脱敏）

完成 P0 改造并重抓 `F03`（`Main700`）trace 后，请严格按以下紧凑格式回传结果（未知项填 `N/A`）：

```text
[BIM_WP P0回归回执 | Model=F03 | UE=5.3]
1.实施状态: P0-1(去LoadObject)= | P0-2(Static/NoCol/Picker)= | P0-3(IoStore/Ini)= | P1(空间分桶/Nanite)=
2.全Trace同步阻塞对比:
  LoadObject次数/总耗时: 8955(12652ms) -> ___(___ms)
  FlushAsyncLoading次数/最大单次: 8956(1075ms) -> ___(___ms)
  CreateAllInstanceBodies最大单帧: 86.5ms -> ___ms
3.分阶段性能对比 (t<10s挂载加载期 vs t>=10s纯漫游期):
  挂载期(t<10s): Max=___ms / P99=___ms / TopScope=___
  纯漫游(t>=10s): AvgFPS=___ / GT_P99=___ms / Frame_Max=___ms / Top3(Frame|GT|RT|GPU|Scope)=___
  测试A(原地旋转10s): Max=___ms / P99=___ms | 测试B(远推近10s): Max=___ms / P99=___ms
4.1秒GPU尖峰核查(P0-4):
  VRAM峰值(MB)=___ / 共享内存溢出=___ | 隐藏Cesium对照Max=___ms
  Cesium配置: SSE=___ / MaxSimulLoads=___ / MaxCacheMB=___
5.CPU拾取验证: Picker注册Comp数=___ / 单次点选耗时=___ms / 命中精度=___
```
