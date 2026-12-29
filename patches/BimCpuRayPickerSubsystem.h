// BimCpuRayPickerSubsystem.h
// UE 5.3 零 Chaos 物理碰撞 BIM ISM/SM 高速 CPU 射线点选拾取参考实现
// 用途：完全替代 GetHitResultUnderCursor -> FindInstanceByHit，
//       允许所有 20W+ BIM ISM 关闭物理碰撞 (NoCollision) 且不建 Complex TriMesh 物理体，
//       彻底消灭 CreateAllInstanceBodies (75~86ms) 主线程加载卡顿。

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

	/** 若命中 UInstancedStaticMeshComponent 则为有效实例下标，普通 StaticMeshComponent 为 INDEX_NONE */
	UPROPERTY(BlueprintReadOnly, Category = "BIM|Pick")
	int32 InstanceIndex = INDEX_NONE;

	UPROPERTY(BlueprintReadOnly, Category = "BIM|Pick")
	FVector HitLocation = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "BIM|Pick")
	FVector HitNormal = FVector::UpVector;

	UPROPERTY(BlueprintReadOnly, Category = "BIM|Pick")
	double Distance = 0.0;
};

/**
 * 轻量级 BIM CPU 射线拾取子系统（无 Tick、零宿主耦合、兼容 World Partition 动态流送加载与卸载）
 *
 * 接入步骤：
 * 1. 将所有纯展示 BIM ISM/SM 的 CollisionEnabled 设为 NoCollision、Mobility 设为 Static、CanEverAffectNavigation 设为 false；
 * 2. 在 ABimPersistentModelActor::BeginPlay / EndPlay（或组件注册/反注册时）调用 RegisterBimComponent / UnregisterBimComponent；
 * 3. 将原蓝图 GetHitResultUnderCursor -> FindInstanceByHit 替换为本 Subsystem 的 PickBimUnderCursor。
 */
UCLASS()
class UBimCpuRayPickerSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void Deinitialize() override;

	/** 注册一个 BIM 组件（支持 ISM 与普通 SM；配合 WP 流送在加载激活时注册） */
	UFUNCTION(BlueprintCallable, Category = "BIM|Pick")
	void RegisterBimComponent(UStaticMeshComponent* Component);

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
	 * @param HiddenCustomDataIndex    存显隐标记的 CustomData 下标（贵项目 CustomData[0] 为显隐）；传 -1 表示不检查
	 * @param HiddenFlagValue          代表“隐藏”的数值（例如 0.0f 代表隐藏、1.0f 代表显示，按实际材质约定传入）
	 */
	UFUNCTION(BlueprintCallable, Category = "BIM|Pick")
	FBimRayPickResult PickBimUnderCursor(
		const APlayerController* PlayerController,
		double MaxDistance = 100000.0,
		int32 HiddenCustomDataIndex = 0,
		float HiddenFlagValue = 0.0f) const;

	/** 世界空间任意射线拾取（两级加速：组件世界 AABB 粗筛 -> 实例本地 OBB 精确求交） */
	UFUNCTION(BlueprintCallable, Category = "BIM|Pick")
	FBimRayPickResult PickBimByRay(
		const FVector& RayOrigin,
		const FVector& RayDirection,
		double MaxDistance = 100000.0,
		int32 HiddenCustomDataIndex = 0,
		float HiddenFlagValue = 0.0f) const;

	UFUNCTION(BlueprintPure, Category = "BIM|Pick")
	int32 GetRegisteredComponentCount() const { return RegisteredEntries.Num(); }

private:
	struct FRegisteredEntry
	{
		TWeakObjectPtr<UStaticMeshComponent> Component;
		TWeakObjectPtr<UInstancedStaticMeshComponent> ISMComponent;
		FBox WorldBounds = FBox(ForceInit);
		FBox LocalMeshBox = FBox(ForceInit);
		bool bIsISM = false;
	};

	/** 以组件 ObjectKey 为键，O(1) 增删，天然适配 WP Cell 频繁加载/卸载 */
	TMap<FObjectKey, FRegisteredEntry> RegisteredEntries;
};
