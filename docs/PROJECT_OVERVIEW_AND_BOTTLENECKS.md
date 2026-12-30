# 项目技术全貌与核心症结基线（截至 P0 完成 / P1 首轮实测）

> 本文档为外网与内网双 Agent 共同对齐的项目基线，全部数据均源自实测 `.utrace`、Cook 日志与源码核查（UE 5.3 + DX12/SM6，压测参考硬件 RTX 3090 24GB）。

## 1. 宏观架构与 BIM 5 阶段管线

- **实景外壳轨**：OSGB 重建 SSE + 顶层聚合生成 3D Tiles，由 Cesium for Unreal 加载（当前场景 5 个 `Cesium3DTileset`，`SSE=16`，`LoadingDescendantLimit=2`，`MaximumCachedBytes=1024MB`/个）。
- **BIM 模型轨**：
  1. **S1 输入**：Revit FBX（世界坐标 `ft/30.48cm`，Z 竖直；典型体量 `F03` 218,505 构件 / `Main700` 212,130 构件 / `CurtainWall` 62,020 构件）。
  2. **S2 离线预处理（Python + Blender `bpy`，100% 可控）**：`E2/E2s` 盒型聚类 + 非盒并查集容差聚类；当前仅 `group_size==1` 孤立件按类别合并（支持 `--batch-cell-size` 按 AABB 分区，但此前实测包未启用）；产出单 FBX（附 `Category / FloorKey / batch_key / member_map`）。
  3. **S3 UE 导入与 WP（C++ `ImportBim` 插件，100% 可控）**：1 唯一几何 → 1 `UStaticMesh` + 1 `ABimPersistentModelActor`；组件为 `RF_Transient`，网格路径存 `FString` 以解耦主包与 CB 包；WP `MainGrid`（`CellSize=8486`，`LoadingRange=10000`，7 层含 `L6_X0_Y0 AlwaysLoaded`）；库内已有 `-SplitCellSize` 代码但尚未产出新包。
  4. **S4 Cook & IoStore 打包**：主包 `SkipContentBundleCook`；CB 包独立 Cook 为 `CB.utoc/.ucas`（549.5MB，12,082 packages）+ `4.2MB` 描述 `.pak`。
  5. **S5 运行时挂载与交互**：`MountPak` 自动并挂 `.utoc` → `FContentBundleClient` 注入 WP → `UBimRebuildSubsystem` 异步重建 + 保活 → `UBimCpuRayPickerSubsystem`（v2）零碰撞拾取。

## 2. 业务契约与 3 条硬约束

- **坐标安全**：普通 UE 世界坐标，无动态 `CesiumGeoreference` 原点改写 / OriginShift / Rebase，`Mobility=Static` 零冲突。
- **材质与显隐真相**：`CustomData[0]` 材质无节点读取（实际靠 ISM 缩零伪隐藏 / SM `SetVisibility`），`CustomData[1..3]` 经 `PerInstanceCustomData3Vector` 乘 BaseColor；当前全员套用 `M_RuntimePBR_Masked`（`Masked`）或旧 `M_RuntimePBR`（`Translucent`），玻璃半透明尚无独立材质。
- **交互范围**：点选、显隐、着色、动态位移（爆炸 Offset 归零 / 整包平移，无补间动画）；无行走物理阻挡、无剖切、无量测、无压平挖洞。
- **不可动硬约束**：
  1. 严禁增删或改序 `ABimPersistentModelActor` 的 `UPROPERTY`（防 UE 5.3 `UnversionedPropertySerialization` 破坏旧 `.pak` 反序列化）；
  2. 保持 `RF_Transient` 组件 + `FString` 路径解耦机制；
  3. CB 包保留原有两套母材质向下兼容旧包。

## 3. P0 已解决成果 vs 当前 4 大残余症结

- **已根治（P0）**：BIM 同步 `LoadObject`（`12,652 ms → 0`）、`FlushAsyncLoading`（`1,075 ms → 8.0 ms`）、`CreateAllInstanceBodies`（`86.5 ms → 0`）；测试 B（远推近 10s）已达 **115.1 FPS / Max 31.0 ms**。
- **当前 4 大残余症结（均需动刀离线资产、材质与重 Cook）**：
  1. **挂载期 `950~1,055 ms` 尖峰**：真凶是 **4~5 个 920 万面巨型合并体 VB**（仅 4~5 次 `InitRHI` 合计 `669~720 ms`，单巨型 VB 达 `167 ms`），运行时限流无法消除单峰。
  2. **旋转期 `89~111 ms`（`72~77 FPS`）CPU 任务风暴**：`f3899` GPU 仅 `11.3 ms`，但 9,112 碎片非 Nanite 组件引发 494 个渲染 ForegroundTasks + 12 个 `ParallelFor (91.7 ms)`，叠加 5 个 Cesium Tileset 并发贴图解码/`CreateRHITexture2D` 抢爆 CPU 核与 RHI 锁。
  3. **无用 `Masked` 材质 + 未开 Nanite 锁死 VSM**：显隐不走 `OpacityMask` 却背着 `Masked` 开销；在 920 万面非 Nanite + `Masked` 下强开 VSM 导致 PrePass 飙至 `109.7 ms`、Shadow 飙至 `207.4 ms`。
  4. **显存异常膨胀（550MB 包 → ~7.0~7.8GB 显存增量）+ WP 失衡 + 合并体拾取精度尾项**：12,038 独立非 Nanite Mesh Buffer 对齐 + 巨型 VB + 全局 MDF；`MaxSpan=99,076`、`LoadingRange=10000` 过紧；合并体尚未注册 `PickerV2::RegisterMergedSubBounds`。
