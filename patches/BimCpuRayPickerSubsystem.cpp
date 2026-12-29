// BimCpuRayPickerSubsystem.cpp
// UE 5.3 零 Chaos 物理碰撞 BIM ISM/SM 高速 CPU 射线点选拾取参考实现

#include "BimCpuRayPickerSubsystem.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/Actor.h"
#include "GameFramework/PlayerController.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

void UBimCpuRayPickerSubsystem::Deinitialize()
{
	RegisteredEntries.Reset();
	Super::Deinitialize();
}

void UBimCpuRayPickerSubsystem::RegisterBimComponent(UStaticMeshComponent* Component)
{
	if (!IsValid(Component))
	{
		return;
	}

	UStaticMesh* Mesh = Component->GetStaticMesh();
	if (!Mesh)
	{
		return;
	}

	FRegisteredEntry Entry;
	Entry.Component = Component;
	Entry.ISMComponent = Cast<UInstancedStaticMeshComponent>(Component);
	Entry.bIsISM = Entry.ISMComponent.IsValid();
	Entry.LocalMeshBox = Mesh->GetBoundingBox();
	Entry.WorldBounds = Component->Bounds.GetBox();

	RegisteredEntries.Add(FObjectKey(Component), MoveTemp(Entry));
}

void UBimCpuRayPickerSubsystem::UnregisterBimComponent(UStaticMeshComponent* Component)
{
	if (!Component)
	{
		return;
	}
	RegisteredEntries.Remove(FObjectKey(Component));
}

void UBimCpuRayPickerSubsystem::RegisterBimActor(AActor* BimActor)
{
	if (!IsValid(BimActor))
	{
		return;
	}

	TInlineComponentArray<UStaticMeshComponent*> MeshComponents(BimActor);
	for (UStaticMeshComponent* Comp : MeshComponents)
	{
		RegisterBimComponent(Comp);
	}
}

void UBimCpuRayPickerSubsystem::UnregisterBimActor(AActor* BimActor)
{
	if (!BimActor)
	{
		return;
	}

	TInlineComponentArray<UStaticMeshComponent*> MeshComponents(BimActor);
	for (UStaticMeshComponent* Comp : MeshComponents)
	{
		UnregisterBimComponent(Comp);
	}
}

FBimRayPickResult UBimCpuRayPickerSubsystem::PickBimUnderCursor(
	const APlayerController* PlayerController,
	double MaxDistance,
	int32 HiddenCustomDataIndex,
	float HiddenFlagValue) const
{
	FBimRayPickResult EmptyResult;
	if (!IsValid(PlayerController))
	{
		return EmptyResult;
	}

	FVector WorldOrigin = FVector::ZeroVector;
	FVector WorldDirection = FVector::ForwardVector;
	if (!PlayerController->DeprojectMousePositionToWorld(WorldOrigin, WorldDirection))
	{
		return EmptyResult;
	}

	return PickBimByRay(WorldOrigin, WorldDirection, MaxDistance, HiddenCustomDataIndex, HiddenFlagValue);
}

FBimRayPickResult UBimCpuRayPickerSubsystem::PickBimByRay(
	const FVector& RayOrigin,
	const FVector& RayDirection,
	double MaxDistance,
	int32 HiddenCustomDataIndex,
	float HiddenFlagValue) const
{
	TRACE_CPUPROFILER_EVENT_SCOPE(UBimCpuRayPickerSubsystem::PickBimByRay);

	FBimRayPickResult BestHit;
	if (RegisteredEntries.Num() == 0 || MaxDistance <= 0.0)
	{
		return BestHit;
	}

	const FVector SafeDir = RayDirection.GetSafeNormal();
	if (SafeDir.IsNearlyZero())
	{
		return BestHit;
	}

	const FVector RayEnd = RayOrigin + SafeDir * MaxDistance;
	const FVector RayDelta = RayEnd - RayOrigin;
	const FVector InvRayDelta = RayDelta.Reciprocal();

	double BestHitTime = 1.0 + UE_KINDA_SMALL_NUMBER;

	// 第一级粗筛：用组件世界 AABB 淘汰 99%+ 无关组件
	struct FCandidate
	{
		const FRegisteredEntry* Entry;
		double MinEntryTime;
	};
	TArray<FCandidate> Candidates;
	Candidates.Reserve(32);

	for (const TPair<FObjectKey, FRegisteredEntry>& Pair : RegisteredEntries)
	{
		const FRegisteredEntry& Entry = Pair.Value;
		const UStaticMeshComponent* Comp = Entry.Component.Get();
		if (!Comp || !Comp->IsVisible() || !Comp->IsRegistered())
		{
			continue;
		}

		// 若组件在注册后发生过 Bounds 刷新，实时读取缓存 Bounds（O(1)）
		const FBox CompWorldBox = Comp->Bounds.GetBox();
		if (!CompWorldBox.IsValid)
		{
			continue;
		}

		if (!FMath::LineBoxIntersection(CompWorldBox, RayOrigin, RayEnd, RayDelta, InvRayDelta))
		{
			continue;
		}

		FVector BoxHitLoc, BoxHitNormal;
		float BoxHitTime = 0.0f;
		// 若射线起点在包围盒内部，EntryTime 记为 0 以便优先检测
		if (CompWorldBox.IsInsideOrOn(RayOrigin))
		{
			BoxHitTime = 0.0f;
		}
		else if (!FMath::LineExtentBoxIntersection(CompWorldBox, RayOrigin, RayEnd, FVector::ZeroVector, BoxHitLoc, BoxHitNormal, BoxHitTime))
		{
			continue;
		}

		Candidates.Add({ &Entry, static_cast<double>(BoxHitTime) });
	}

	// 按进入组件 AABB 的远近排序，支持提前剪枝（Early-Out）
	Candidates.Sort([](const FCandidate& A, const FCandidate& B)
	{
		return A.MinEntryTime < B.MinEntryTime;
	});

	// 第二级精检：将射线转换至实例本地空间，执行精确 OBB 求交
	for (const FCandidate& Cand : Candidates)
	{
		// 当前候选组件的最近点已远于已命中的最近实例，直接终止后续全部组件检测
		if (BestHit.bHit && Cand.MinEntryTime >= BestHitTime)
		{
			break;
		}

		const FRegisteredEntry& Entry = *Cand.Entry;
		UStaticMeshComponent* Comp = Entry.Component.Get();
		if (!Comp || !Entry.LocalMeshBox.IsValid)
		{
			continue;
		}

		const FTransform CompToWorld = Comp->GetComponentTransform();
		const FVector CompLocalStart = CompToWorld.InverseTransformPosition(RayOrigin);
		const FVector CompLocalEnd = CompToWorld.InverseTransformPosition(RayEnd);

		if (!Entry.bIsISM)
		{
			// 普通 StaticMeshComponent（单实例或合并体）
			FVector LocalHitLoc, LocalHitNormal;
			float HitTime = 0.0f;
			if (FMath::LineExtentBoxIntersection(Entry.LocalMeshBox, CompLocalStart, CompLocalEnd, FVector::ZeroVector, LocalHitLoc, LocalHitNormal, HitTime))
			{
				if (static_cast<double>(HitTime) < BestHitTime)
				{
					BestHitTime = static_cast<double>(HitTime);
					BestHit.bHit = true;
					BestHit.HitComponent = Comp;
					BestHit.InstanceIndex = INDEX_NONE;
					BestHit.HitLocation = CompToWorld.TransformPosition(LocalHitLoc);
					BestHit.HitNormal = CompToWorld.TransformVectorNoScale(LocalHitNormal).GetSafeNormal();
					BestHit.Distance = BestHitTime * MaxDistance;
				}
			}
			continue;
		}

		UInstancedStaticMeshComponent* ISM = Entry.ISMComponent.Get();
		if (!ISM)
		{
			continue;
		}

		const int32 NumInstances = ISM->PerInstanceSMData.Num();
		const int32 NumCustomFloats = ISM->NumCustomDataFloats;
		const bool bCheckHidden =
			(HiddenCustomDataIndex >= 0) &&
			(HiddenCustomDataIndex < NumCustomFloats) &&
			(ISM->PerInstanceSMCustomData.Num() >= NumInstances * NumCustomFloats);

		const TArray<FInstancedStaticMeshInstanceData>& InstanceData = ISM->PerInstanceSMData;
		const TArray<float>& CustomData = ISM->PerInstanceSMCustomData;

		for (int32 Idx = 0; Idx < NumInstances; ++Idx)
		{
			// 跳过通过 CustomData[0] 隐藏的 BIM 构件
			if (bCheckHidden)
			{
				const float FlagVal = CustomData[Idx * NumCustomFloats + HiddenCustomDataIndex];
				if (FMath::IsNearlyEqual(FlagVal, HiddenFlagValue, 0.01f))
				{
					continue;
				}
			}

			// 将射线从组件本地空间进一步逆变换到单实例本地空间（精确 OBB 检测）
			const FMatrix& InstMat = InstanceData[Idx].Transform;
			if (InstMat.Determinant() == 0.0)
			{
				continue;
			}
			const FMatrix InvInstMat = InstMat.Inverse();
			const FVector InstStart = InvInstMat.TransformPosition(CompLocalStart);
			const FVector InstEnd = InvInstMat.TransformPosition(CompLocalEnd);
			const FVector InstDelta = InstEnd - InstStart;

			// 快速拒绝：不与实例本地包围盒相交直接跳过
			if (!FMath::LineBoxIntersection(Entry.LocalMeshBox, InstStart, InstEnd, InstDelta, InstDelta.Reciprocal()))
			{
				continue;
			}

			FVector LocalHitLoc, LocalHitNormal;
			float HitTime = 0.0f;
			if (FMath::LineExtentBoxIntersection(Entry.LocalMeshBox, InstStart, InstEnd, FVector::ZeroVector, LocalHitLoc, LocalHitNormal, HitTime))
			{
				if (static_cast<double>(HitTime) < BestHitTime)
				{
					BestHitTime = static_cast<double>(HitTime);
					BestHit.bHit = true;
					BestHit.HitComponent = ISM;
					BestHit.InstanceIndex = Idx;
					const FVector CompHitLoc = InstMat.TransformPosition(LocalHitLoc);
					const FVector CompHitNormal = InstMat.TransformVector(LocalHitNormal).GetSafeNormal();
					BestHit.HitLocation = CompToWorld.TransformPosition(CompHitLoc);
					BestHit.HitNormal = CompToWorld.TransformVectorNoScale(CompHitNormal).GetSafeNormal();
					BestHit.Distance = BestHitTime * MaxDistance;
				}
			}
		}
	}

	return BestHit;
}
