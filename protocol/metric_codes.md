# 统一指标代号字典与脱敏回执协议 (Protocol v1)

本文档定义外网与内网 Agent 共同遵守的**脱敏红线**、**极简指标代号**及**双模式输出规范**，用于在单向网络环境下用最小回传体积传递最高信息密度。

---

## 一、安全与脱敏红线（强制执行）

所有输出回执**严禁**包含以下内容：
1. 公司名、项目真实代号、用户名、主机名、内网 IP/域名；
2. 本地磁盘盘符与完整绝对路径（如 `D:\Work\SecretProject\...`），统一简化为相对标识或匿名占位（如 `<Proj>/...`）；
3. 真实业务源码片段、真实建筑/资产敏感业务名称（仅使用泛化模型代号如 `F03`、`CurtainWall` 及 UE 原生类名/CVar/统计值）。

---

## 二、指标代号字典

### F 组 — 漫游慢帧与触发源（剔除开局前 5s 及挂载首帧）
| 代号 | 含义 | 示例格式 |
|---|---|---|
| `F_MAX` | 漫游移动期最慢单帧 (ms) | `278.3` |
| `F_P99` | 漫游移动期 P99 帧耗时 (ms) | `18.6` |
| `F_FPS` | 固定视角稳态平均 FPS | `122` |
| `F_ROT` | 测试 A（原地 360° 旋转）`Max/P99` (ms) | `14.2/9.1` |
| `F_MOV` | 测试 B（远→近推近贴脸）`Max/P99` (ms) | `278.3/35.6` |
| `F_TOP` | 漫游慢帧 Top 耗时 Scope (ms) | `Bodies:75,AddToWorld:140,VSM:12` |
| `F_FLUSH` | `FlushAsyncLoading` 最大耗时 (ms) 及触发源 | `1075@AlwaysLoaded` / `0@None` |

> `F_FLUSH` 触发源枚举：`AlwaysLoaded`（WP 顶层常驻 Cell 触发）、`BlockTillCompleted`（关卡切换/开局阻塞）、`SyncLoad`（业务同步加载 `LoadSynchronous`）、`Other`、`None`。

### W 组 — World Partition 与 ContentBundle
| 代号 | 含义 | 示例格式 |
|---|---|---|
| `W_CELL` | 主 Runtime Grid 的 `CellSize` | `8500` |
| `W_RANGE` | 主 Runtime Grid 的 `LoadingRange` | `25600` |
| `W_SRC` | Streaming Source 类型 | `Sphere` / `Frustum` / `Custom` |
| `W_MATCH` | 动态挂载/漫游期 `World->bMatchStarted` | `1` / `0` |
| `W_GM` | GameMode 基类与延迟开局状态 | `GameModeBase` / `GameMode(Delayed=1)` |
| `W_IO` | ContentBundle 是否启用 IoStore (`.utoc/.ucas`) | `1` / `0` |
| `W_FILES` | 单 ContentBundle 内 `.uasset` / ExternalActor 数 | `1850` |
| `W_AL` | `AlwaysLoaded`（含顶层如 `L6_X0_Y0`）的 `Actor数/实例数` | `194/128685` |
| `W_SPAN` | 导入侧 ISM 最大 AABB 跨度及 `Span/CellSize` | `99076(11.7x)` |
| `W_CMAX` | 单 Cell 内最大 `ISM组件数/总实例数` | `14/45000` |

### I 组 — BIM 构成与 ISM 组件属性
| 代号 | 含义 | 示例格式 |
|---|---|---|
| `I_SUM` | `总构件/ISM实例(占比%)/合并体Actor/独立SM_Actor/唯一Mesh` | `218505/180000(82%)/420/1200/850` |
| `I_CNT` | `ISM_Actor数/ISM_Comp数/单Comp实例(Min-Avg-P95-Max)` | `180/180/12-1000-4500-10000` |
| `I_CLS` | 组件类型 | `ISM` / `HISM` |
| `I_MOB` | `Mobility` | `Static` / `Stationary` / `Movable` |
| `I_COL` | `CollisionEnabled` | `NoCol` / `Query` / `QueryPhys` |
| `I_CTF` | `BodySetup->CollisionTraceFlag` | `Default` / `Simple` / `ComplexAsSimple` |
| `I_NAV` | `bCanEverAffectNavigation` | `1` / `0` |
| `I_RFLAG` | `CastShadow/AffectDF/VisibleInRT` | `1/1/0` |
| `I_CD` | `NumCustomDataFloats` | `4` |
| `I_CULL` | `InstanceStart/EndCullDistance` | `0/0` 或 `5000/15000` |
| `I_REQ` | 业务碰撞刚需 | `Block`（需行走阻挡） / `PickOnly`（仅点选拾取） |

### C 组 — UE 5.3 流送与 GC 生效配置
| 代号 | 对应 CVar / 配置项 | UE 5.3 默认值 |
|---|---|---|
| `C_ALT` | `s.AsyncLoadingThreadEnabled` | `0` |
| `C_EDL` | `s.EventDrivenLoaderEnabled` | `0` |
| `C_TL` | `s.LevelStreamingActorsUpdateTimeLimit` | `5.0` |
| `C_RG` | `s.LevelStreamingComponentsRegistrationGranularity` | `10` |
| `C_UG` | `s.LevelStreamingComponentsUnregistrationGranularity` | `5` |
| `C_UTL` | `s.UnregisterComponentsTimeLimit` | `1.0` |
| `C_MREQ` | `s.MaxLevelRequestsAtOnceWhileInMatch` | `0` |
| `C_FGC` | `s.ForceGCAfterLevelStreamedOut` | `0` |
| `C_BSLOW` | `wp.Runtime.BlockOnSlowStreaming` | `1`（视网格配置） |

### R 组 — 渲染管线与 GPU 快照
| 代号 | 含义 | 示例格式 |
|---|---|---|
| `R_RHI` | 图形接口 | `DX12` / `DX11` / `VK` |
| `R_FEAT` | `Nanite/VSM/Lumen/HWRT/PSOPrecache` | `0/1/1/0/1` |
| `R_DC` | DrawCalls（移动卡顿 vs 静止） | `3200v1800` |
| `R_TRI` | Triangles 万面（移动卡顿 vs 静止） | `450Wv210W` |
| `R_GPU` | `VSM_ms/Lumen_ms/BasePass_ms`（卡顿 vs 静止） | `6.5/4.2/3.1v1.2/2.0/2.4` |

### B 组 — 分支对照实验（按决策树触发执行）
| 代号 | 实验内容 | 填值格式 |
|---|---|---|
| `B1_NOCOL` | 临时关闭 BIM ISM 碰撞后的推近 `Max/P99` (ms) | `24.5/9.2` 或 `N/A` |
| `B2_GRAN1` | 应用 `patches/ue53_streaming_ab_test.ini` 后的推近 `Max/P99` (ms) | `42.0/11.5` 或 `N/A` |
| `B3_NOVSM` | `r.Shadow.Virtual.Enable 0` 后原地旋转 `Max/P99` (ms) | `11.0/8.5` 或 `N/A` |
| `B4_NOLUM` | `r.Lumen.DiffuseIndirect.Allow 0` 后原地旋转 `Max/P99` (ms) | `12.5/8.8` 或 `N/A` |

---

## 三、双模式输出格式规范

每次任务完成后，内网 Agent 必须同时输出以下两种格式（总输出控制在 **1 屏以内**）：

### 模式 A：一屏紧凑摘要卡（适合单张截屏回传，严格 ≤ 30 行）
```text
[BIM_WP回执 v1 | Model=F03 | UE=5.3]
1.慢帧(剔除首帧): Max= / P99= / SteadyFPS= | Rot(A)= / Move(B)=
  Flush= | TopScopes=
  Top5慢帧(Frame|GT|RT|GPU|Top1): #1(...) #2(...) #3(...) #4(...) #5(...)
2.WP&Pak: Cell= / Range= / Src= / Match= / GM= / IoStore= / Files=
  AlwaysLoaded(Act/Inst)= | ISM_MaxSpan= | CellMax(Comp/Inst)=
  层级分布: L0(...) L1(...) ... AL(...)
3.BIM&ISM: Sum= | Cnt=
  Attr: Cls= Mob= Col= CTF= Nav= RFlag= CD= Cull= Req=
4.Ini&GPU: C(ALT/EDL/TL/RG/UG/UTL/MREQ/FGC/BSLOW)=
  R(RHI|Nan/VSM/Lum/HWRT/PSO)= | GPU(DC/Tri/VSM/Lum)=
5.分支实验: B1_NOCOL= | B2_GRAN1= | B3_NOVSM= | B4_NOLUM=
```

### 模式 B：紧凑代号串（适合手打/纯文本回传，固定 5 行，无多余空格）
```text
F:MAX=;P99=;FPS=;ROT=;MOV=;TOP=;FLUSH=
W:CELL=;RANGE=;SRC=;MATCH=;GM=;IO=;FILES=;AL=;SPAN=;CMAX=
I:SUM=;CNT=;CLS=;MOB=;COL=;CTF=;NAV=;RFLAG=;CD=;CULL=;REQ=
C:ALT=;EDL=;TL=;RG=;UG=;UTL=;MREQ=;FGC=;BSLOW=
R:RHI=;FEAT=;DC=;TRI=;GPU=|B:B1=;B2=;B3=;B4=
```
