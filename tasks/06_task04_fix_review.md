# 修复与优化指导 06：Task 04 比例异常根治、Shader 治理与全量性能验收

> **背景**：Task 04 已完成预处理（实例面数 `-29.4%`、产物几何 `2,325`）、导入（唯一 Mesh `2,328`、Nanite `2,156`）与 IoStore 打包（`.utoc/.ucas/.pak` 共 `182.7 MB`），但受「非 Box 仿射归一比例异常」与「旧主包缺少新材质 Shader」两项问题阻塞，尚未开展最终性能验收。
> 本文档给出对照 UE 5.3 源码核实后的精确修复方案、执行步骤与标准本地验收记录格式。

---

## 一、核心技术裁决（基于 UE 5.3 源码核实）

### 1. 比例异常根因与精确修复公式（含法线/切线补漏）
- **引擎变换顺序**：UE 5.3 `FTransform::TransformPosition`（`TransformNonVectorized.h:1414`）语义为 `Rotation.RotateVector(Scale3D * V) + Translation`，即**先缩放、再旋转**，因此 `Scale` 必须定义在**旋转后的局部坐标系**中。
- **错误根因**：原 `NormalizeMesh` 的 None 分支按 `w = R · ((v - c) / s)` 计算，但实例还原按 `v = Rᵀ · (s ⊙ w) + c` 执行；当 `R` 含换轴旋转且 `s` 非均匀时，`R` 与 `diag(s)` 不可交换，必然导致错轴拉伸（如长 100 的细杆绕 Z 转 90° 后 `s = (1, 100, 2)`，旧顺序算出 `w = (0, 100, 0)`，还原得到 `(10000, 0, 0)`，放大 100 倍）。
- **明确否决项**：不可采用「Scale 取旋转前坐标系」。
- **正确修复公式**：
  1. **位置**（`NormalizeMesh` 的 None 分支仅改此顺序）：
     ```cpp
     // 先旋转到规范坐标系，再按旋转后 AABB 尺度 s 归一化
     const FVector RotPos = Rotation.TransformVector(SrcPositions[SrcID] - Centroid);
     const FVector LocalPos = RotPos / Scale;
     ```
     `Comp.Scale`（旋转后 AABB 尺寸）、`Instance.Transform` 与 Box 分支保持不变。
  2. **法线与切线同步修正（防止弧面构件明暗异常）**：
     位置线性变换为 `A = diag(1/s) · R`，按逆转置法则：
     - 法线变换：`n' = (Scale * Rotation.TransformVector(n)).GetSafeNormal()`
     - 切线变换：`t' = (Rotation.TransformVector(t) / Scale).GetSafeNormal()`
     *(注：Box 分支法线沿轴向故不受对角缩放影响，非 Box 弧面如风口、栏杆、喷头必须同步修正法线与切线。)*

### 2. 收敛「非 Box 通用仿射缩放归一」策略（默认关闭）
- **数据结论**：预处理出口 FBX 含 `2,325` 唯一几何，UE 导入后为 `2,328` 唯一 Mesh——从 `12,038 → 2,328` 的压缩收益 **100% 来自 `SourceMeshKey`**；非 Box 通用仿射归一未带来额外唯一 Mesh 压缩，反而引入错轴与组内误共用首成员模板风险。
- **决策**：
  1. 仍合入上述正确的位置/法线/切线公式保证底层正确性，但将**非 Box 通用仿射归一置于开关后默认关闭**；
  2. 默认路径下，非 Box 构件仅做质心平移（`R = I, Scale = (1,1,1)`）并叠加 FBX 节点变换（预处理阶段已将非均匀缩放写回节点变换）；
  3. **未来若重新启用跨 MeshDB 仿射归一，必须满足两条门禁**：
     - 归一化基准尺度使用 **100 cm**（`Scale = Ext / 100.0`，而非归一到 `1 cm`），避免触碰 UE 5.3 建网格焊点阈值 `UE_THRESH_POINTS_ARE_SAME = 0.00002`（`UnrealMathUtility.h:199` / `MeshBuild.h`）误焊细长构件微细结构；
     - 合并前校验归一化后几何哈希/包围盒一致，并通过逐顶点往返误差检查（`< 1e-3 cm`），不通过则自动回退拆分。

### 3. Shader 缺失根因与主包重打方案
- **根因（UE 5.3 `ShaderCodeLibrary.cpp:2706-2730`）**：`OnPakFileMounted` 仅向**已经打开的**命名 Shader 库补挂新块；单独 Cook 的 CB 生成了新的命名 Shader 库，挂载 `.pak/.utoc` 时不会自动打开，导致 `uncooked shader map` 与 `Missing shader resource`。
- **方案 A（推荐）**：
  - 将 `M_RuntimePBR_Opaque` 与 `M_RuntimePBR_Translucent` 两套母材质移入主包常驻（**取消冗余的 `_Nanite` 变体母材质**，同一 `Opaque` 母材质原生支持 Nanite，可减少一套 Shader 排列）；
  - CB 资产仅引用主包母材质（或仅改动态参数、不改静态开关的材质实例）；
  - **本轮重打一次主包**（同步打包新母材质 Shader、最新 `DefaultEngine.ini` 开关与新插件二进制），此后动态发布的任意新 CB 均无需携带 Shader 库。
- **方案 B（备选）**：若材质必须留在 CB 内，挂载 Pak 后、注入 CB 前需显式调用 `FShaderCodeLibrary::OpenLibrary(LibName, MountDir)`（`ShaderCodeLibrary.h:217`）。

### 4. WP 跨轴常驻核验与子 Actor 数量（5,286）裁决
- **症结 7 开关状态订正**：`GetPartitionedActors` 仅在 `WITH_EDITOR` Cook 期执行（`RuntimeSpatialHashGridHelper.cpp:146-262`），`wp.Runtime.RuntimeSpatialHashPlaceSmallActorsUsingLocation=1` 已在本次 CB Cook 时写入流送数据，与主包新旧无关（实测镜头中部 `null = 2,345 / 5,286` 已印证距离卸载生效）。本轮直接核查顶层 Cell `L13_X0_Y0` 即可确认效果。
- **子 Actor 5,286 接受度**：在 `Static + NoCollision + Nanite` 管线下，5,286 个子 Actor 不再触发非 Nanite 绘制命令风暴，**本轮直接接受并先采真实性能数据**；若后续实测仍需压低组件数，利用 `PlaceSmallActorsUsingLocation` 的 2D 面积判据（`<= CellSize² ≈ 7,201 m²`），可将 `-SplitCellSize` 从 `4200` 上调至 **`6000 ~ 6800`**（保留跨格伸出余量，不要直接设为 `8486`），预计可减少约一半的分桶新增 Actor。

---

## 二、分步执行清单（跳过预处理，立省 ~57 分钟）

> **重要**：本次异常全部发生在 UE 侧，**无需重跑离线预处理**，直接复用已生成的预处理 FBX 与 Sidecar SubBounds JSON。

### Step 1：代码修复与单元测试
1. 修复 `BimInstanceBuilder` 中 `NormalizeMesh` None 分支的位置、法线、切线变换公式，并将「非 Box 通用仿射缩放归一」放入配置/CVar 开关且默认关闭；
2. 编写并运行自动化单元测试：
   - 构造含非均匀三轴长度的非 Box 测试网格（含斜面法线），枚举全部 **24 种规范化旋转**；
   - 断言新公式逐顶点往返位置误差 **`< 1e-3 cm`**、法线还原夹角/分量误差 **`< 1e-4`**；
   - 断言旧公式在相同非均匀换轴用例下必然失败（防止回归）；
3. 清理多余的 `_Nanite` 变体母材质，将 `M_RuntimePBR_Opaque` 与 `M_RuntimePBR_Translucent` 纳入主包常驻配置。

### Step 2：重打主包 + 复用预处理产物重导并重 Cook CB
1. 用当前最新 C++ 二进制、`DefaultEngine.ini`（含 `PlaceSmallActorsUsingLocation=1`、`LoadingRange=18000`、流送分帧与 Nanite/VSM 配置）及新常驻母材质，**重打一次主包**；
2. 复用现有预处理 FBX 与 Sidecar JSON，重新执行 BIM 导入、CB Cook 与 IoStore 打包（确认 IoStore 体积与包数正常，无多余 Shader 缺失警告）。

### Step 3：正确性门禁验收（全部通过后再进行性能采样）
1. **比例自动化回归**：遍历导入后的全部实例，比对「`UStaticMesh` 包围盒 × 实例 `Transform`」与源世界 AABB，确认最大偏差 **`≤ 1 mm`**；
2. **渲染视觉复核**：实机漫游查看此前异常的细长构件及风口、栏杆、喷头等弧面构件的几何比例、位置与法线光影完全正常；
3. **Shader 零报错核查**：运行日志中 0 条 `Missing shader resource` / `uncooked shader map`；
4. **WP 顶层常驻核查**：打印注入的顶层 Cell（如 `L13_X0_Y0`）内的全部 Actor 列表，验证预期：**仅剩 1 个门面根 Actor，0 个 BIM 子 Actor 落入顶层**。

### Step 4：全量性能、显存与拾取基线采集
1. 在相同自动化漫游轨道脚本下，采集两组完整 Trace/CSV 对比：
   - **组 A（Nanite + `VSM=0`）**：总加载耗时、挂载期 `t<10s`（Max / P99 / InitRHI）、纯漫游 `t>=10s`（AvgFPS / Frame_Max / GT_P99 / RT_Max）、测试 A 原地旋转 10s、测试 B 远推近 10s、GPU 各 Pass Max、VRAM 峰值与增量、`stat Nanite` 流送池占用；
   - **组 B（Nanite + `VSM=1`, `r.Shadow.Virtual.MaxPhysicalPages=4096`）**：同轨道对比以上指标；
2. **PickerV2 + 合并体 `SubBounds` 验收**：验证合并体注册数量、单次点选耗时、中心空心大包围盒穿透正常、合并体精确命中率（`bExactHit=1`）与子构件属性反查正确；确认 `Cesium` 并发上限 `2` 与 `LoadingRange=18000` 生效；
3. **残余慢帧拆解**：若存在 `> 30 ms` 的慢帧，列出 Top 3 慢帧的 `Frame / GT / RT / GPU` 及主要 Scope。

### Step 5：低优先级尾项（记录备忘，不阻塞本轮验收）
- 排查预处理楼层回填率仅 `1.2%`（2,648 / 225,596）的原因：优先核查 E2 拆分追加 `_k` 后缀是否导致楼层种子名称匹配失效；
- 离线预处理耗时（3,434 s）留待后续阶段优化。

---

## 三、标准本地验证记录格式（验收完成后按此紧凑模板汇总）

```text
[Task06 修复与全量验收记录 | UE=5.3]
1.比例修复与正确性门禁:
  24旋转单测(位置<1e-3cm/法线<1e-4/旧公式失败断言): PASS / FAIL (最大误差=___cm / ___)
  非Box仿射归一默认状态: OFF (开关名=___) | 导入唯一Mesh=___ | 子Actor数=___
  全量实例AABB比例回归(<=1mm): PASS / FAIL (超差数=___ / 最大偏差=___mm) | 视觉与弧面法线复核: PASS / FAIL
  Shader报错数(Missing/Uncooked): ___ | 主包母材质(Opaque/Translucent/去Nanite变体): ___
  WP顶层Cell(L13_X0_Y0)内容: 总Actor=___ (门面=___ / BIM子Actor=___) | 中部卸载率=___%
2.包体与资产规模:
  IoStore合计=___MB (.utoc=___KB / .ucas=___MB / .pak=___MB) | Nanite网格=___ / 半透明跳过=___
  SubBounds加载: 合并体数=___ / 子盒数=___
3.性能对比 [旧P1非Nanite -> 新包(Nanite+VSM=0) / 新包(Nanite+VSM=1)]:
  总加载完成耗时: ~30s -> ___s / ___s (bim.Rebuild=16/8/2.0)
  挂载期(t<10s): Max 950ms -> ___ / ___ms | P99 210ms -> ___ / ___ms | InitRHI 550ms -> ___ / ___ms
  纯漫游(t>=10s): AvgFPS 90.8 -> ___ / ___ | Frame_Max 111.5ms -> ___ / ___ms | GT_P99 20.2ms -> ___ / ___ms | RT_Max 89.8ms -> ___ / ___ms
  测试A(原地旋转10s): Max 111.5 -> ___ / ___ms | P99 37.9 -> ___ / ___ms | AvgFPS 77.0 -> ___ / ___
  测试B(远推近10s): Max 31.0 -> ___ / ___ms | P99 17.5 -> ___ / ___ms | AvgFPS 115.1 -> ___ / ___
  GPU Max(PrePass/Base/Shadow/LumenRefl): 15.3/13.9/44.3/18.3 -> ___/___/___/___ (VSM=1: ___/___/___/___)
4.显存与PickerV2验收:
  VRAM峰值(增量): 10900(7761)MB -> ___(___)MB [VSM=1: ___(___)MB] | Nanite流送池占用=___MB
  PickerV2: 注册Comp=___ | 单次耗时(中位/最大)=___/___ms | 合并体SubBounds精确命中(bExactHit=1)=___ | 中心穿透=PASS/FAIL
5.残余Top3慢帧(t>=10s, 若有>30ms):
  #1 Frame=___(GT=___/RT=___/GPU=___) | TopScopes=___
  #2 Frame=___(GT=___/RT=___/GPU=___) | TopScopes=___
  #3 Frame=___(GT=___/RT=___/GPU=___) | TopScopes=___
6.尾项备注:
  楼层回填1.2%初查=___ | 是否需将-SplitCellSize上调至6000~6800=___
```
