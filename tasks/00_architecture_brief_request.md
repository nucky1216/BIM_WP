# 任务 00（前置）：总体管线与架构契约摘要采集（1 屏脱敏版）

> **执行目的**：在动手实施 [`02_p0_fix_and_verify_playbook.md`](./02_p0_fix_and_verify_playbook.md) 的 P0-1（消除 `BeginPlay` 同步 `LoadObject`）、P0-2（改 `Mobility=Static` + 零碰撞 CPU 拾取）及后续 P1 空间分桶改造之前，先用 **1 屏脱敏摘要**对齐你们的总体架构与业务约束，防止优化误伤现有功能（例如显隐、改色、点选、Cesium 动态原点偏移等）。
>
> **脱敏与精简红线**：
> 1. 严禁粘贴业务源码、公司/项目真实代号、本地绝对路径与敏感资产名；
> 2. 只描述抽象管线、阶段产出物、设计原因与业务边界；
> 3. 总输出严格控制在 **≤ 30 行（一屏可截完）**，未知项填 `N/A`。

---

## 需回答的 5 个关键架构契约

1. **端到端 4 阶段数据流**：
   - `原始 BIM 输入格式` → `预处理工具（语言/核心算法/产出物与 manifest 格式）` → `UE 导入工具（Commandlet 还是 Editor 工具？产出哪些 UAsset/Actor/Level）` → `Cook & ContentBundle 打包方式` → `运行时动态挂载/卸载入口`。
2. **`ABimPersistentModelActor` 设计动机与生命周期（核心！）**：
   - 为什么运行时要在 `BeginPlay -> RebuildMeshComponents` 中同步 `LoadObject<UStaticMesh>`，而不是在导入/Cook 阶段直接把 `UInstancedStaticMeshComponent` 与 `StaticMesh` 序列化进 WP Cell？
   - 该 Actor 还承担了哪些不可丢弃的职责（例如构件 ID 映射表、显隐/着色控制、按需重建、跨包复用网格）？
3. **运行时交互业务全清单（防优化误伤）**：
   - 除已知的「鼠标点选查 ID、单构件显隐（`CustomData[0]`）、RGB 着色（`CustomData[1..3]`）」外，是否还有：**剖切（Clip/Box）、三维量测（点/面精准贴合）、动态移动/旋转构件、与 Cesium 倾斜摄影压平/挖洞联动**？
4. **ContentBundle 动态挂载 & Cesium 坐标对齐机制（核心！）**：
   - 运行时挂载 Pak 后通过哪条链路注入 WP（如 `FContentBundleClient` / `UWorldPartitionSubsystem`）？
   - BIM 坐标如何与 Cesium 地球大坐标对齐？**运行时是否会动态修改 Cesium Georeference 原点（Origin Shift / Rebase）？**（*直接决定 BIM ISM 改为 `Mobility=Static` 是否存在限制*）
   - 卸载 ContentBundle Pak 的链路是什么？
5. **工具链自主可控边界**：
   - 预处理工具（生成 `Main700` / `_merged_` / manifest）与 UE 导入侧是否均完全自主可控，能否直接扩展「空间网格分桶 + 合并体按 CellSize 硬切 + 长尾合批 + Nanite 标记」？

---

## 期望输出模板（直接填空，严格 ≤ 30 行）

```text
[BIM_WP 架构契约摘要 | UE=5.3 | 已脱敏]
1.端到端管线:
  输入=___ -> 预处理(语言=___, 产出=___) -> UE导入(形态=___, 产出=___)
  -> 打包(方式=___) -> 运行时挂载(API/链路=___) / 卸载(链路=___)
2.ABimPersistentModelActor 生命周期与动机:
  为什么BeginPlay里Rebuild+LoadObject: ___
  为何未离线序列化ISM+Mesh: ___
  承载的业务状态/映射表: ___
  能否改为离线序列化ISM或异步加载(有何约束): ___
3.运行时交互全清单 (是/否 + 简述依赖):
  点选查ID=是(___) | 显隐=是(CustomData[0]: 0=___,1=___) | 着色=是(CustomData[1..3])
  剖切=___ | 三维精确量测=___ | 动态移动构件=___ | 与Cesium压平联动=___ | 其他=___
4.坐标与Cesium联动:
  对齐方式=___ | 运行时是否会动态改Georeference Origin/OriginShift=___
  BIM是否挂载在CesiumGeoreference下或独立世界坐标=___
  若ISM改为Mobility=Static是否有已知冲突=___
5.工具链可控边界:
  预处理工具可控=___(语言=___) | UE导入工具可控=___(语言=___)
  是否支持离线改造(空间分桶/合并体切块/长尾合批/开Nanite/开IoStore)=___
  历史遗留硬约束(不可改的部分)=___
```
