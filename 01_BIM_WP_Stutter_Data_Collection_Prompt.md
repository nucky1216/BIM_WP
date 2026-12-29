# UE 5.3 大场景 BIM（ISM + World Partition + ContentBundle）卡顿数据采集指令

> **给内网 Agent 的执行说明**：
> 当前现象为 **UE 5.3** 中加载 6W+ / 21W+ 构件的 BIM 模型（通过 ContentBundle Pak 动态挂载并接入 World Partition，盒型物体经预处理聚类由 ISM 承载）时，**镜头靠近逐步加载过程中明显卡顿，固定视角不变后帧率恢复良好，但稍微移动视角又会出现卡顿**。
>
> 请你基于当前工程代码、BIM 预处理与导入脚本、`DefaultEngine.ini`、已有的分析文档及 Unreal Insights / CSV / Log 数据，按以下 4 组清单精准采集数据，并**严格按照文末「紧凑输出模板」汇总结果**。
>
> **输出纪律**：
> 1. 仅输出实测数据与代码/配置核实值，**禁止长篇解释与重复题目**；
> 2. 采用紧凑表格和 `Key=Value` 格式，方便一屏阅读或截屏回传；
> 3. 当前缺少实测数据的项统一填 `N/A`，严禁推测或编造。

---

## 一、漫游阶段慢帧精确拆解（剔除开局首帧 / 刚挂载首帧）

重点区分「开局/挂载一次性长阻塞」与「漫游靠近/移动视角时反复触发的高频卡顿」：

1. **1.1 漫游移动期 Top 10 慢帧**（排除开局前 5 秒及刚挂载 ContentBundle 的首帧）：
   - 列出每帧的 `FrameTime (ms)`、`GameThread (ms)`、`RenderThread (ms)`、`GPU (ms)`；
   - 列出该帧内耗时 Top 3~5 的 CPU / GPU Scope（重点关注：`AddToWorld`、`IncrementalUpdateComponents`、`CreateAllInstanceBodies`、`ClearAllInstanceBodies`、`FlushAsyncLoading`、`CreateRenderState_Concurrent`、`FNavigationSystem::UpdateComponentData`、`CollectGarbage/GC`、`ShadowDepths / VirtualShadowMap`、`Lumen`、`PSO / Shader`）。
2. **1.2 `FlushAsyncLoading`（此前测得 1,075 ms）的精确调用来源**：
   - 给出其精确调用栈（Callstack）或对应 `LogStreaming` 日志原文（确认是由 `UWorldPartitionLevelStreamingDynamic::RequestLevel` 中的 `ShouldBeAlwaysLoaded()` 触发，还是 `BlockTillLevelStreamingCompleted`、还是业务代码同步 `LoadSynchronous` / `FlushAsyncLoading` 触发）。
3. **1.3 视角行为对照实验（如有条件跑两段 10 秒短测试，无条件则填 `N/A`）**：
   - **测试 A（原地不动仅 360° 旋转视角）**：`Avg FPS`、`P99 (ms)`、`Max Frame (ms)` 及最慢帧主耗时 Scope；
   - **测试 B（从远处匀速推近至建筑贴脸）**：`Avg FPS`、`P99 (ms)`、`Max Frame (ms)` 及最慢帧主耗时 Scope。

---

## 二、World Partition 网格布局与 ContentBundle 流送状态

1. **2.1 WP Runtime Grid 配置**：
   - 列出所有 Runtime Grid 的 `Name`、`CellSize`、`LoadingRange`、`Priority`、`bBlockOnSlowStreaming`；
   - 确认 **Streaming Source** 类型：是默认 `PlayerController` 球形距离驱动，还是自定义了带视锥/Sector/多源的 Streaming Source？
2. **2.2 Cell 与 Actor 空间分布统计**（以 `CurtainWall` 6.2W 和 `F03` 21.8W 分块后为例）：
   - 各层级（`L0 ~ L6` 及 `AlwaysLoaded`）分别包含：**Cell 数量**、**Actor 数量**、**实例总数**；
   - 导入侧分块后：**单个 Cell 内最多包含多少个 ISM Component / 多少个总实例**？
   - 导入侧分块后：**单个 ISM Actor 的最大 AABB 跨度（Max Span）** 以及 **最大跨度 / `CellSize` 比值**（核查导入侧 ISM 是否做了空间分桶，还是仅按列表顺序切分）。
3. **2.3 `bMatchStarted` 与动态挂载时机**：
   - 动态挂载 ContentBundle Pak 并触发 WP 流送时，`GetWorld()->bMatchStarted` 的实时值是 `true` 还是 `false`？
   - 项目 `GameMode` 基类是 `AGameModeBase` 还是 `AGameMode`？是否开启了 `bDelayedStart` 或延迟调用 `StartMatch()`？
4. **2.4 ContentBundle 打包格式与资产规模**：
   - 是否启用 **IoStore（ZenLoader: `.utoc` + `.ucas`）**，还是传统单 `.pak`？
   - 单个 F03 ContentBundle 包内大约包含多少个 `.uasset` / OFPA External Actor 文件？

---

## 三、BIM 预处理产出构成 & ISM 组件属性快照

1. **3.1 资产与构件总账**（以 `CurtainWall` 和 `F03` 分块后为例）：
   - 总构件数；
   - 进 ISM 的实例总数 & 占比；
   - ISM Actor 总数、ISM Component 总数；
   - 单 ISM Component 实例数分布：`Min / Avg / P95 / Max`；
   - 合并体（Merged StaticMesh）Actor 数；
   - 未聚类且未合并的独立 `StaticMeshActor` 数；
   - 唯一 `UStaticMesh` 资产总数。
2. **3.2 生成的 ISM 组件默认属性（请直接核对导入工具 C++/Python 代码或 UAsset 实际属性）**：
   - 组件类型：`UInstancedStaticMeshComponent` 还是 `UHierarchicalInstancedStaticMeshComponent`？
   - `Mobility`：`Static` / `Stationary` / `Movable`？
   - `CollisionEnabled`（`QueryAndPhysics` / `QueryOnly` / `NoCollision`）及 `BodySetup->CollisionTraceFlag`（**重点核查是否开启 `CTF_UseComplexAsSimple` 复杂碰撞**！）；
   - `bCanEverAffectNavigation`（`true` / `false`）；
   - `bCastShadow`、`bAffectDistanceFieldLighting`、`bVisibleInRayTracing`；
   - `NumCustomDataFloats` 数值及存储内容；
   - `InstanceStartCullDistance` / `InstanceEndCullDistance` 是否配置。
3. **3.3 业务碰撞刚需确认**：
   - 这些 BIM 构件运行时是需要**真实物理阻挡（角色行走/防穿墙）**，还是只需要**鼠标射线点选拾取构件 ID**？

---

## 四、`DefaultEngine.ini` 流送与渲染实际生效配置

1. **4.1 流送与 GC 开关**（列出 `DefaultEngine.ini` 配置值，未显式配置请标注 `Default`）：
   - `s.AsyncLoadingThreadEnabled`
   - `s.EventDrivenLoaderEnabled`
   - `s.LevelStreamingActorsUpdateTimeLimit`
   - `s.LevelStreamingComponentsRegistrationGranularity`
   - `s.LevelStreamingComponentsUnregistrationGranularity`
   - `s.UnregisterComponentsTimeLimit`
   - `s.MaxLevelRequestsAtOnceWhileInMatch`
   - `s.ForceGCAfterLevelStreamedOut`
   - `wp.Runtime.BlockOnSlowStreaming`
2. **4.2 渲染管线开关**：
   - RHI（DX12 / DX11 / Vulkan）
   - BIM 静态网格是否启用 **Nanite**（`bSupportNanite`）
   - `r.Shadow.Virtual.Enable`（VSM 是否开启）
   - Lumen 是否开启、是否启用硬件光追（`r.Lumen.HardwareRayTracing`）
   - `r.PSOPrecaching` 是否开启
3. **4.3 GPU 瞬时快照（如有 `stat gpu` / Insights 数据）**：
   - 移动靠近卡顿帧 vs 固定视角稳定帧：`DrawCalls`、`Triangles`、`VirtualShadowMap (ms)`、`Lumen (ms)`、`BasePass (ms)`、显存占用。

---

## 五、期望输出格式（紧凑模板，直接按此填空）

```markdown
# BIM_WP 性能诊断数据回执

## 1. 漫游慢帧拆解（排除开局/首帧）
- FlushAsyncLoading (1075ms) 触发点: `<函数/调用栈/LogStreaming 原文>`
- 测试A(原地360°旋转): AvgFPS= / P99= ms / Max= ms / TopScope=
- 测试B(远处推近贴脸): AvgFPS= / P99= ms / Max= ms / TopScope=

| # | Frame(ms) | GT(ms) | RT(ms) | GPU(ms) | Top 3 Scopes (ms) |
|---|-----------|--------|--------|---------|-------------------|
| 1 | | | | | |
...

## 2. WP 网格 & ContentBundle
- Grid: Name= / CellSize= / LoadingRange= / BlockOnSlowStreaming= / StreamingSource=
- MatchStarted: bMatchStarted= / GameModeBaseClass= / bDelayedStart=
- Pak格式: IoStore(utoc/ucas)= / ExternalActor文件数= / Asset总数=
- 导入侧ISM最大AABB跨度: MaxSpan= / Span÷CellSize= / 单Cell最大ISM组件数= / 单Cell最大实例数=

| 模型 | 层级(L0..L6/AlwaysLoaded) | Cell数 | Actor数 | 实例总数 |
|------|---------------------------|--------|---------|----------|
| F03  | | | | |

## 3. 构件构成 & ISM 属性
- 构成(F03): 总构件= / ISM实例= (%) / ISM_Actor= / ISM_Comp= / 单Comp实例(Min/Avg/P95/Max)= / 合并体Actor= / 独立SM_Actor= / 唯一Mesh=
- 构成(CurtainWall): 总构件= / ISM实例= (%) / ISM_Actor= / ISM_Comp= / 单Comp实例(Min/Avg/P95/Max)= / 合并体Actor= / 独立SM_Actor= / 唯一Mesh=
- ISM属性: Class= / Mobility= / CollisionEnabled= / CollisionTraceFlag= / AffectNav= / CastShadow= / AffectDF= / VisibleInRT= / CustomDataFloats= / CullDist=
- 业务刚需: 物理阻挡= / 仅点选拾取=

## 4. 流送与渲染配置
- Streaming: AsyncLoadingThread= / EDL= / ActorsUpdateTimeLimit= / RegGranularity= / UnregGranularity= / UnregTimeLimit= / MaxReqInMatch= / ForceGCAfterStreamOut= / BlockOnSlowStreaming=
- Render: RHI= / Nanite= / VSM= / Lumen= / HWRT= / PSOPrecaching=
- GPU对比(移动卡顿 vs 静止): DrawCalls= vs / Tris= vs / VSM= ms vs ms / Lumen= ms vs ms
```
