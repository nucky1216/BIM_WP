# UE 5.3 大场景 BIM + World Partition 管线基线与瓶颈分析

> 环境基准：UE 5.3 + DX12/SM6，压测硬件参考 RTX 3090 24GB，典型大型测试建筑体量约 21 万构件。

## 1. 管线架构概览

- **实景外壳**：OSGB 重建 SSE + 顶层聚合生成 3D Tiles，由 Cesium for Unreal 加载（场景 5 个 `Cesium3DTileset`，`SSE=16`，`LoadingDescendantLimit=2`，`MaximumCachedBytes=1024MB`/个）。
- **BIM 模型 5 阶段处理链路**：
  1. **S1 模型输入**：Revit FBX（世界坐标，Z 竖直；典型体量 6W~22W 构件 / 1.2W~3.2W 唯一几何）。
  2. **S2 离线预处理（Python + Blender `bpy`）**：盒型归一化聚类 + 非盒并查集容差聚类；孤立单件按类别合并（支持 `--batch-cell-size` 空间分区）；产出含属性元数据的单 FBX。
  3. **S3 UE 导入与 WP 布局（C++ 导入插件）**：1 唯一几何产出 1 `UStaticMesh` + 1 持久承载 Actor；运行期组件设为 `RF_Transient`、网格路径存 `FString` 以解耦主包与 ContentBundle；WP 主网格 `CellSize=8486`，`LoadingRange=10000`。
  4. **S4 独立 Cook 与 IoStore 打包**：主包跳过 ContentBundle；CB 包独立 Cook 为 `.utoc/.ucas`（约 550MB / 12,082 packages）+ 轻量描述符 `.pak`。
  5. **S5 运行时挂载与交互**：挂载 `.pak` 自动并挂 `.utoc` → 注入 WP → 异步逐帧重建子系统 + 零物理碰撞 CPU 射线拾取子系统。

## 2. 业务约束与兼容性边界

- **静态坐标安全**：采用标准 UE 世界坐标，无运行时动态 `CesiumGeoreference` 原点改写或 Rebase，`Mobility = Static` 无冲突。
- **材质与显隐机制**：`CustomData[0]` 材质内无节点读取（ISM 显隐靠缩零、SM 靠 `SetVisibility`）；`CustomData[1..3]` 经 `PerInstanceCustomData3Vector` 乘 BaseColor；当前全员使用 `Masked` 或旧 `Translucent` 母材质，玻璃半透明尚无独立材质。
- **兼容性边界**：
  1. 既有持久化 BIM Actor 不可增删或调整 `UPROPERTY` 布局（UE 5.3 `UnversionedPropertySerialization` 按槽位反序列化，需保障旧包兼容；新运行期状态走普通 C++ 成员或独立子系统）；
  2. 保留 `RF_Transient` 组件 + `FString` 路径解耦设计；
  3. CB 包保留原有两套母材质兼容历史资源包。

## 3. 已完成优化阶段与残余核心瓶颈

- **已完成优化（P0）**：
  - 消除 `BeginPlay` 同步 `LoadObject<UStaticMesh>`（同步阻塞从 12.6 秒 / 单次 `FlushAsyncLoading` 1,075 ms 降至 BIM 入口 0 次 / 8.0 ms）；
  - 消除 20W+ `Movable` Complex 物理体构建（`CreateAllInstanceBodies` 从 86.5 ms 降至 0 ms，改由 CPU 射线拾取 0.7~1.7 ms 承接）；
  - 开启 IoStore 与流送分帧（远推近贴脸测试已达 **115.1 FPS / Max 31.0 ms**）。
- **当前 4 大残余核心瓶颈（需从离线资产、材质与重 Cook 根治）**：
  1. **挂载期 `950~1,055 ms` 尖峰**：真凶为 **4~5 个 920 万面巨型合并体 VB**（仅 4~5 次 `InitRHI` 合计 `669~720 ms`，单巨型 VB 高达 `167 ms`），运行时异步限流无法降低单个巨型资源的初始化峰值。
  2. **原地旋转 `89~111 ms`（`72~77 FPS`）CPU 任务风暴**：GPU 仅 `11.3 ms`，但 9,112 个碎片非 Nanite 组件引发近 500 个渲染 ForegroundTasks + 12 个 `ParallelFor (91.7 ms)`，叠加 5 个 Cesium Tileset 并发贴图解码/`CreateRHITexture2D` 争抢 CPU 核心与 RHI 锁。
  3. **无用 `Masked` 材质 + 未开 Nanite 锁死 VSM**：显隐不走 `OpacityMask` 却背着 `Masked` PrePass 与阴影开销；在 920 万面非 Nanite + `Masked` 下开启 VSM 会导致 PrePass 飙至 `109.7 ms`、Shadow 飙至 `207.4 ms`。
  4. **显存膨胀（550MB 包 → ~7+ GB 显存增量）+ WP 分桶失衡 + 合并体拾取精度尾项**：12,038 独立非 Nanite Mesh Buffer 对齐与巨型 VB 导致显存偏高；`MaxSpan=99,076`、`LoadingRange=10000` 过紧；合并体尚未注册子构件 `SubBounds`。
