# UE 5.3 大场景 BIM + World Partition 管线全貌与核心症结基线

> 环境基准：UE 5.3 + DX12/SM6（参考硬件 RTX 3090 24GB）；典型大型精装建筑压测模型约 21.8 万对象 / 源 4,773.7 万实例累计面 / 40,220 唯一几何。

---

## 一、宏观双轨架构

- **实景外壳轨**：OSGB 重建 SSE + 顶层聚合生成 3D Tiles，由 Cesium for Unreal 加载（场景 5 个 `Cesium3DTileset`，`SSE=16`，`LoadingDescendantLimit=2`，`MaximumCachedBytes=1024MB`/个）。
- **BIM 模型轨**：自研离线预处理（Python + Blender `bpy`）→ 自研 UE C++ 导入插件 → 独立 Cook 与 **ContentBundle IoStore（`.utoc/.ucas` + 描述 `.pak`）** → 运行时注入 **World Partition（WP）** 动态流送。

---

## 二、BIM 离线预处理 8 阶段全貌（实测基线）

当前离线预处理脚本（Blender 5.x `bpy` 离线执行，含几何公共库、前置分型、楼层种子提取与回归测试）将 Revit FBX 转为可实例化、可 WP 分区的中间产物 FBX，实测完整流程约 **2,667 s**（含回读自检共 **3,024 s ≈ 50.4 分钟**）：

| 阶段 | 核心处理逻辑 | 实测耗时（约 21.8W 对象） |
|---|---|---|
| **1. 导入 FBX** | 自动识别 ASCII/二进制 FBX，`use_custom_props=True` 收集 MESH 对象 | 571.7 s (21.4%) |
| **2. 拓扑清理** | 两级清理：先未清理原始几何按容差（`0.01 cm` + 拓扑/材质硬约束）一级聚类，再每组代表执行 `remove_doubles` + `dissolve_degenerate` + `1°` 共面 dissolve + 三角化（唯一几何面数 1,562W → 1,084W，**-30.6%**） | 830.0 s (31.1%) |
| **3. E2 分量拆分** | `--split-boxcomponents`（E2a 拆全盒组合体）+ `--split-nonbox`（E2b 拆非盒重复分量，剩余为残留构件）；采用一次数组缓存+切片构造 | 784.2 s (29.4%) |
| **4. 局部化** | 顶点减去 AABB 中心并写回对象变换；Box 模板额外烘焙棱方向旋转使其轴对齐，重挂仅需标准 TRS 不产生剪切 | 14.3 s (0.5%) |
| **5. 去重与重挂** | 三分支：`Box`（24 旋转规范化、**不写尺寸，已实现跨尺寸 `UnitBox` 非均匀缩放归一化**）、`Prism`（等截面棱柱，默认按名称白名单、`--prism-all` 全量）、`非 Box`（归一化顶点多重集量化 + 27 邻域跨桶合并 + 容差聚类）；材质签名为硬约束 | 52.9 s (2.0%) |
| **6. 楼层回填** | 读取楼层种子 JSON 匹配对象名回填楼层属性（*注意：换新模型须先生成匹配种子，否则回填率为 0*） | 0.2 s |
| **7. 孤立对象合批** | 当前仅 `group_size == 1` 的孤立对象按类别合批（已支持可选 `--batch-cell-size` XY 空间分区，但默认 `0` 未启用）；合并体烘焙世界顶点，可选写 `_member_map` | 307.3 s (11.5%) |
| **8. 导出与自检** | 导出中间 FBX（466.3 MB，唯一 MeshDB 压至 **3,554**，累计面压至 **2,783W [-41.7%]**）；回读自检核对位置/尺寸/UV | 导出 45.1 s；自检 357.3 s |

---

## 三、UE 导入、打包与运行时架构

1. **UE 导入与 WP 布局**：
   - 1 唯一几何产出 1 `UStaticMesh` + 1 持久化宿主 Actor；组件均为 `RF_Transient`，网格路径存 `FString` 以解耦主包与 CB 包；
   - UE 侧 `BimInstanceBuilder` 当前按 `Category + Fingerprint + SlotSignature` 二次去重，并对纯盒做 `±0.5 UnitBox` 收敛；
   - WP 主网格 `MainGrid`：`CellSize=8486`，`LoadingRange=10000`，7 层（顶层 `AlwaysLoaded`）；导入侧已有 `-SplitCellSize` 代码在库但尚未用于正式新包。
2. **Cook 与 IoStore 打包**：
   - 主包跳过 ContentBundle；CB 包独立 Cook 为 IoStore（`.utoc/.ucas` 约 550MB / 12,082 packages）+ 轻量描述符 `.pak`（仅描述符 + AssetRegistry）。
3. **运行时子系统与业务约束**：
   - **挂载与流送**：挂载 `.pak` 自动并挂 `.utoc` → `FContentBundleClient` / `InjectExternalStreamingObject` 注入 WP → 异步逐帧重建子系统（`LoadPackageAsync` + 逐帧预算 + 网格保活）+ 零物理碰撞 CPU 射线拾取子系统（v2 已修复空心大包围盒 `Distance=0` 穿透）；
   - **坐标与 Static 安全**：标准 UE 世界坐标，无运行时动态 `CesiumGeoreference` 原点改写或 Rebase，`Mobility = Static` 零冲突；
   - **材质与显隐机制**：`CustomData[0]` 材质内无节点读取（ISM 显隐靠缩零、SM 靠 `SetVisibility`）；`CustomData[1..3]` 经 `PerInstanceCustomData3Vector` 乘 BaseColor；当前全员使用 `Masked` 或旧 `Translucent` 母材质，玻璃半透明尚无独立材质；
   - **3 条不可动兼容性边界**：
     1. 持久化 BIM Actor 严禁增删或改序 `UPROPERTY`（UE 5.3 `UnversionedPropertySerialization` 按槽位读，防止旧包反序列化错位）；
     2. 保留 `RF_Transient` 组件 + `FString` 路径解耦方案；
     3. CB 包保留原有两套母材质向下兼容旧包。

---

## 四、几何画像实测结论（已排除的低 ROI 项 vs 新发现的高 ROI 金矿）

### 已实测排除的低 ROI 优化（无需投入）
- **跨尺寸纯盒归一化**：预处理与 UE 导入侧均已完整落地（源模型 60.5% 纯盒 / 9,603 种尺寸已收敛至极少模板，单 12 面盒模板复用 144,319 对象）。
- **顶点属性清洗**：源模型与产物均无冗余属性（材质槽 0、UV 固定 1 层、无 VertexColor），清洗收益为 0。
- **直圆柱专用替换与微碎件过滤**：精装建筑模型中直圆柱仅占 `0.26%` 构件 / `1.35%` 面数，微碎件（`<2cm` 或 `<1cm³`）仅占 `0.28%`，收益极微（纯机电管综模型可另议）。

### 已完成的 P0 阶段成果（GameThread 同步阻塞已全面清零）
- BIM `BeginPlay` 同步 `LoadObject<UStaticMesh>`（12,652 ms → 0）、`FlushAsyncLoading`（1,075 ms → 8.0 ms）、`CreateAllInstanceBodies`（86.5 ms → 0）均已彻底消除；
- 远推近贴脸流送测试已达 **115.1 FPS / Max 31.0 ms**。

---

## 五、当前 6 大核心症结（全部指向离线资产、导入衔接与材质重 Cook）

1. **症结 1 — UE 导入侧将预处理 `3,554` 唯一 Mesh 重新打碎 3.4 倍回 `12,038`（最大隐蔽漏洞！）**：
   - 预处理产物已将唯一几何从 40,220 压缩至 **3,554**（其中仅 12 个 `>500` 模板承载 87.5% 实例）；
   - 但 UE 侧未直接信任复用 FBX 已共享的 Mesh DataBlock 标识，而是按 `Category + Fingerprint + SlotSignature` 二次去重（叠加 `1~5 mm` 缩放浮点残差与跨 Category 拆分），导致最终包体又膨胀回 **12,038 个唯一 `UStaticMesh` / 9,112 个注册组件**。
2. **症结 2 — 长尾弱复用 Mesh 占 76% 造成严重碎片化**：
   - 预处理产物 3,554 个唯一 Mesh 中，`[2~4]` 实例占 **2,107 个（59.3%）**、`[5~10]` 实例占 **594 个（16.7%）**；
   - 因合批门槛卡死在 `group_size == 1`，导致 2,701 个仅 2~10 个实例的弱复用家族被迫各自生成独立 Mesh、Actor 与 ISM 组件。
3. **症结 3 — 挂载期 `950~1,055 ms` 尖峰：4~5 个百万面巨型合并体 VB 打爆单帧 `InitRHI`**：
   - 未开启 `--batch-cell-size` 且无单合并体面数上限，12,842 个孤立件被焊成 157 个巨型合并体（累计 766~920 万面、`MaxSpan=99,076`）；仅 4~5 次 `InitRHI` 即耗时 `669~720 ms`（单巨型 VB 高达 167 ms）。
4. **症结 4 — 极少数高密设备/单体吃掉全楼 40%+ 三角面**：
   - 4 个小设备模板（2 个喷头模板 493.4W 面 + 2 个半球摄像头模板 213.1W 面 + 嵌入筒灯 128.6W 面）加上单件 **168.1 万面**安检台、25.9 万面/件风口、318.5 万面栏杆扶手，不足 4% 构件吃掉了全楼近一半面数；通用尺寸驱动 QEM 定向减面即可一刀砍掉 **1,000+ 万面**。
5. **症结 5 — 旋转期 `89~111 ms` CPU 任务风暴 + 无用 `Masked` 材质锁死 VSM**：
   - `f3899`（111.5 ms）GPU 仅 `11.3 ms`，真凶是 9,112 碎片非 Nanite 组件炸出 494 个渲染 ForegroundTasks + 12 个 `ParallelFor (91.7 ms)`，叠加 5 个 Cesium Tileset 并发贴图解码/`CreateRHITexture2D` 抢爆 CPU 核与 RHI 锁；
   - 显隐不走 `OpacityMask` 却全员背着 `Masked` 材质；在 920 万面非 Nanite + `Masked` 下强开 VSM 导致 PrePass 飙至 `109.7 ms`、Shadow 飙至 `207.4 ms`。
6. **症结 6 — 显存膨胀（~7.0~7.8 GB 增量）+ 室内 MEP 未分近景网格 + 离线耗时 50 分钟**：
   - 12,038 独立非 Nanite Mesh 对齐开销 + 巨型 VB + 全局 MDF 导致显存偏高；室内 MEP 末端占 57.4% 面数，多建筑大场景适合分流近景 WP Grid；Blender 单线程拓扑清理（830s）+ E2 拆分（784s）+ 两次读 FBX（929s）构成 50 分钟离线耗时瓶颈。
7. **症结 7 — WP 跨十字轴（`X=Origin.X` / `Y=Origin.Y`）与 CB 注入落顶层常驻机理（UE 5.3 源码实锤）**：
   - 在默认 `UseAlignedGridLevels=true` 下，所有非顶层 `GridSize` 为偶数（2 的幂），导致 `X=Origin.X` 和 `Y=Origin.Y` 两条无限延伸的十字轴线在每层都是格子分割缝；任何压线构件（哪怕 10cm 宽）都会因 `GetNumIntersectingCells >= 2` 被踢入源顶层，并经 `InjectExternalStreamingObjectGrid` 强制映射到目标顶层，由 `GetNonSpatiallyLoadedCells` 无条件激活常驻；
   - **免移 Origin 的 UE 5.3 原厂根治开关**：开启 `wp.Runtime.RuntimeSpatialHashPlaceSmallActorsUsingLocation=1`（`RuntimeSpatialHashGridHelper.cpp:173`），所有 2D 面积 `<= CellSize²` 的 Actor/Cluster（含长条形单件超边长但面积未超标的构件）直接按中心点 `Bounds.GetCenter()` 落 `L0` 单格，**无需挪动主关卡 Origin 或重 Cook 主关卡**；大版本统一重 Cook 时可叠加 `UseAlignedGridLevels=false`（`GridSize=2^k+1` 消除十字缝）；
   - **CB 注入底图防护**：`InjectExternalStreamingObjectGrid`（`WorldPartitionRuntimeSpatialHash.cpp:412-433`）存在层数 `Min` 截断与超界 `Clamp(0, GridSize)` 越界隐患，主底图 Cook 时需预先确保 `WorldBounds` 完整覆盖未来全部动态挂载作业区。
