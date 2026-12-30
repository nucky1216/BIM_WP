// BimCpuRayPickerSubsystem.h (v2)
// UE 5.3 零 Chaos 物理碰撞 BIM ISM/SM 高速 CPU 射线点选拾取参考实现
// v2 升级重点：
//   1. 修复射线起点位于空心大合并体世界 AABB 内部时误返回 Distance=0 遮挡后方所有构件的 Bug；
//   2. 新增三级精确拾取：
//      - ISM 实例：本地精确 OBB 求交（自动跳过 CustomData[0] 隐藏实例）；
//      - 合并体 SM（优先，100% 兼容 Nanite）：支持 RegisterMergedSubBounds 注册子构件 AABB 列表，精准命中并返回 SubElementIndex；
//      - 普通单实例 SM（回退精检）：若静态网格开启了 CPU 顶点/索引可读（bAllowCPUAccess），自动执行 Möller–Trumbore 射线-三角形精检，未命中实体面则继续穿透检测后方构件！

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "UObject/ObjectKey.h"
#include "BimCpuRayPickerSubsystem.generated.h"

class APlayerController;
class UInstancedStaticMeshComponent;
class UStaticMeshComponent;

USTRUCT(BlueprintType)
struct FBimRayPickResult
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "BIM|Pick")
	bool bHit = false;

	UPROPERTY(BlueprintReadOnly, Category = "BIM|Pick")
	TWeakObjectPtr<UStaticMeshComponent> HitComponent = nullptr;

	/**
	 * 命中子元素下标：
	 * - 命中 UInstancedStaticMeshComponent 时为实例下标（InstanceIndex）；
	 * - 命中已注册 SubBounds 的合并体 SM 时为子构件下标（SubElementIndex）；
	 * - 普通单实例 StaticMeshComponent 为 INDEX_NONE。
	 */
	UPROPERTY(BlueprintReadOnly, Category = "BIM|Pick")
	int32 InstanceIndex = INDEX_NONE;

	/** true 表示本次命中经过了精确三角形求交或子构件 OBB/AABB 求交；false 表示回退到组件外包围盒近似 */
	UPROPERTY(BlueprintReadOnly, Category = "BIM|Pick")
	bool bExactHit = false;

	UPROPERTY(BlueprintReadOnly, Category = "BIM|Pick")
	FVector HitLocation = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "BIM|Pick")
	FVector HitNormal = FVector::UpVector;

	UPROPERTY(BlueprintReadOnly, Category = "BIM|Pick")
	double Distance = 0.0;
};

/**
 * 轻量级 BIM CPU 射线拾取子系统（无 Tick、零宿主耦合、兼容 World Partition 动态流送与 Nanite）
 * 注意：若需跨模块导出，请在类声明前补充项目模块导出宏（如 YOURMODULE_API）。
 */
UCLASS()
class UBimCpuRayPickerSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void Deinitialize() override;

	/** 注册一个 BIM 组件（支持 ISM 与普通 SM；配合 WP 流送在激活时注册） */
	UFUNCTION(BlueprintCallable, Category = "BIM|Pick")
	void RegisterBimComponent(UStaticMeshComponent* Component);

	/**
	 * 为合并体（Merged StaticMeshComponent）注册组件本地空间的子构件包围盒列表。
	 * 强烈推荐用于 P1 合并体与 Nanite 网格：既彻底消除空心大包围盒 Distance=0 遮挡，又能返回精确子构件下标。
	 */
	void RegisterMergedSubBounds(UStaticMeshComponent* Component, TArray<FBox>&& LocalSubBounds);

	/** 反注册 BIM 组件（配合 WP 流送在 Cell 卸载/EndPlay 时调用） */
	UFUNCTION(BlueprintCallable, Category = "BIM|Pick")
	void UnregisterBimComponent(UStaticMeshComponent* Component);

	/** 批量注册 Actor 下的所有 StaticMesh / ISM 组件 */
	UFUNCTION(BlueprintCallable, Category = "BIM|Pick")
	void RegisterBimActor(AActor* BimActor);

	/** 批量反注册 Actor 下的所有 StaticMesh / ISM 组件 */
	UFUNCTION(BlueprintCallable, Category = "BIM|Pick")
	void UnregisterBimActor(AActor* BimActor);

	/**
	 * 鼠标屏幕位置直接点选 BIM 构件（直接替代 GetHitResultUnderCursor）
	 * @param MaxDistance              射线最大拾取距离（cm），默认 1000m (100000 cm)
	 * @param HiddenCustomDataIndex    存显隐标记的 CustomData 下标（项目 CustomData[0] 为显隐）；传 -1 表示不检查
	 * @param HiddenFlagValue          代表“隐藏”的数值（例如 0.0f 或 1.0f，按实际材质约定传入）
	 * @param bEnableTriangleRefine    对无 SubBounds 且可读 CPU 缓冲的单实例 SM 开启 Möller–Trumbore 三角面精检
	 */
	UFUNCTION(BlueprintCallable, Category = "BIM|Pick")
	FBimRayPickResult PickBimUnderCursor(
		const APlayerController* PlayerController,
		double MaxDistance = 100000.0,
		int32 HiddenCustomDataIndex = 0,
		float HiddenFlagValue = 0.0f,
		bool bEnableTriangleRefine = true) const;

	/** 世界空间任意射线拾取（组件 AABB 粗筛 -> 子构件/实例 OBB 或三角面精检） */
	UFUNCTION(BlueprintCallable, Category = "BIM|Pick")
	FBimRayPickResult PickBimByRay(
		const FVector& RayOrigin,
		const FVector& RayDirection,
		double MaxDistance = 100000.0,
		int32 HiddenCustomDataIndex = 0,
		float HiddenFlagValue = 0.0f,
		bool bEnableTriangleRefine = true) const;

	UFUNCTION(BlueprintPure, Category = "BIM|Pick")
	int32 GetRegisteredComponentCount() const { return RegisteredEntries.Num(); }

private:
	struct FRegisteredEntry
	{
		TWeakObjectPtr<UStaticMeshComponent> Component;
		TWeakObjectPtr<UInstancedStaticMeshComponent> ISMComponent;
		FBox LocalMeshBox = FBox(ForceInit);
		/** 可选：合并体内部子构件的本地空间包围盒（用于替代巨型空心合并体 AABB） */
		TArray<FBox> LocalSubBounds;
		bool bIsISM = false;
	};

	/** 安全检测普通 SM 是否具备 CPU 可读缓冲并执行 Möller–Trumbore 射线-三角形精检 */
	static bool RaycastStaticMeshTrianglesLocal(
		const UStaticMeshComponent* Comp,
		const FVector& LocalStart,
		const FVector& LocalEnd,
		double MaxAllowedHitTime,
		double& OutHitTime,
		FVector& OutLocalHitLoc,
		FVector& OutLocalHitNormal);

	/** 以组件 ObjectKey 为键，O(1) 增删，天然适配 WP Cell 频繁加载/卸载 */
	TMap<FObjectKey, FRegisteredEntry> RegisteredEntries;
};
