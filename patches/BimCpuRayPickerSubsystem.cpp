// BimCpuRayPickerSubsystem.cpp (v2)
// UE 5.3 零 Chaos 物理碰撞 BIM ISM/SM 高速 CPU 射线点选拾取参考实现

#include "BimCpuRayPickerSubsystem.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/Actor.h"
#include "GameFramework/PlayerController.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "RawIndexBuffer.h"
#include "Rendering/PositionVertexBuffer.h"
#include "StaticMeshResources.h"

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

	FRegisteredEntry& Entry = RegisteredEntries.FindOrAdd(FObjectKey(Component));
	Entry.Component = Component;
	Entry.ISMComponent = Cast<UInstancedStaticMeshComponent>(Component);
	Entry.bIsISM = Entry.ISMComponent.IsValid();
	Entry.LocalMeshBox = Mesh->GetBoundingBox();
}

void UBimCpuRayPickerSubsystem::RegisterMergedSubBounds(UStaticMeshComponent* Component, TArray<FBox>&& LocalSubBounds)
{
	if (!IsValid(Component))
	{
		return;
	}

	RegisterBimComponent(Component);
	if (FRegisteredEntry* Entry = RegisteredEntries.Find(FObjectKey(Component)))
	{
		Entry->LocalSubBounds = MoveTemp(LocalSubBounds);
	}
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

bool UBimCpuRayPickerSubsystem::RaycastStaticMeshTrianglesLocal(
	const UStaticMeshComponent* Comp,
	const FVector& LocalStart,
	const FVector& LocalEnd,
	double MaxAllowedHitTime,
	double& OutHitTime,
	FVector& OutLocalHitLoc,
	FVector& OutLocalHitNormal)
{
	if (!Comp)
	{
		return false;
	}

	const UStaticMesh* Mesh = Comp->GetStaticMesh();
	if (!Mesh || !Mesh->GetRenderData() || Mesh->GetRenderData()->LODResources.Num() == 0)
	{
		return false;
	}

	const FStaticMeshLODResources& LOD = Mesh->GetRenderData()->LODResources[0];
	const FPositionVertexBuffer& PosBuffer = LOD.VertexBuffers.PositionVertexBuffer;

	// 安全检查：Packaged 下仅当网格保留了 CPU 访问缓冲时才允许读取，避免空指针或崩溃
	if (!PosBuffer.GetAllowCPUAccess() || PosBuffer.GetAllocatedSize() == 0 || PosBuffer.GetNumVertices() == 0)
	{
		return false;
	}

	const FIndexArrayView IndexView = LOD.IndexBuffer.GetArrayView();
	const int32 NumIndices = IndexView.Num();
	if (NumIndices < 3)
	{
		return false;
	}

	const FVector RayDir = LocalEnd - LocalStart;
	const uint32 NumVerts = PosBuffer.GetNumVertices();
	constexpr double Epsilon = 1e-7;

	bool bHitAny = false;
	double BestT = MaxAllowedHitTime;
	FVector BestNormal = FVector::UpVector;

	// Möller–Trumbore 双面射线-三角形精确求交
	for (int32 i = 0; i + 2 < NumIndices; i += 3)
	{
		const uint32 I0 = IndexView[i];
		const uint32 I1 = IndexView[i + 1];
		const uint32 I2 = IndexView[i + 2];
		if (I0 >= NumVerts || I1 >= NumVerts || I2 >= NumVerts)
		{
			continue;
		}

		const FVector V0(PosBuffer.VertexPosition(I0));
		const FVector V1(PosBuffer.VertexPosition(I1));
		const FVector V2(PosBuffer.VertexPosition(I2));

		const FVector Edge1 = V1 - V0;
		const FVector Edge2 = V2 - V0;
		const FVector H = FVector::CrossProduct(RayDir, Edge2);
		const double Det = FVector::DotProduct(Edge1, H);
		if (FMath::Abs(Det) < Epsilon)
		{
			continue;
		}

		const double InvDet = 1.0 / Det;
		const FVector S = LocalStart - V0;
		const double U = InvDet * FVector::DotProduct(S, H);
		if (U < 0.0 || U > 1.0)
		{
			continue;
		}

		const FVector Q = FVector::CrossProduct(S, Edge1);
		const double V = InvDet * FVector::DotProduct(RayDir, Q);
		if (V < 0.0 || U + V > 1.0)
		{
			continue;
		}

		const double T = InvDet * FVector::DotProduct(Edge2, Q);
		// 严格要求 T > Epsilon，避免命中摄像机原点极近处的自相交
		if (T > Epsilon && T < BestT)
		{
			BestT = T;
			BestNormal = FVector::CrossProduct(Edge1, Edge2).GetSafeNormal();
			if (FVector::DotProduct(BestNormal, RayDir) > 0.0)
			{
				BestNormal = -BestNormal;
			}
			bHitAny = true;
		}
	}

	if (bHitAny)
	{
		OutHitTime = BestT;
		OutLocalHitLoc = LocalStart + RayDir * BestT;
		OutLocalHitNormal = BestNormal;
	}
	return bHitAny;
}

FBimRayPickResult UBimCpuRayPickerSubsystem::PickBimUnderCursor(
	const APlayerController* PlayerController,
	double MaxDistance,
	int32 HiddenCustomDataIndex,
	float HiddenFlagValue,
	bool bEnableTriangleRefine) const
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

	return PickBimByRay(WorldOrigin, WorldDirection, MaxDistance, HiddenCustomDataIndex, HiddenFlagValue, bEnableTriangleRefine);
}

FBimRayPickResult UBimCpuRayPickerSubsystem::PickBimByRay(
	const FVector& RayOrigin,
	const FVector& RayDirection,
	double MaxDistance,
	int32 HiddenCustomDataIndex,
	float HiddenFlagValue,
	bool bEnableTriangleRefine) const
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

		const FBox CompWorldBox = Comp->Bounds.GetBox();
		if (!CompWorldBox.IsValid)
		{
			continue;
		}

		if (!FMath::LineBoxIntersection(CompWorldBox, RayOrigin, RayEnd, RayDelta, InvRayDelta))
		{
			continue;
		}

		double EntryTime = 0.0;
		if (CompWorldBox.IsInsideOrOn(RayOrigin))
		{
			EntryTime = 0.0;
		}
		else
		{
			FVector BoxHitLoc, BoxHitNormal;
			float BoxHitTime = 0.0f;
			if (!FMath::LineExtentBoxIntersection(CompWorldBox, RayOrigin, RayEnd, FVector::ZeroVector, BoxHitLoc, BoxHitNormal, BoxHitTime))
			{
				continue;
			}
			EntryTime = static_cast<double>(BoxHitTime);
		}

		Candidates.Add({ &Entry, EntryTime });
	}

	// 按进入组件 AABB 的远近排序，支持提前剪枝（Early-Out）
	Candidates.Sort([](const FCandidate& A, const FCandidate& B)
	{
		return A.MinEntryTime < B.MinEntryTime;
	});

	// 第二级精检
	for (const FCandidate& Cand : Candidates)
	{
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

		// ---- 路径 A：普通 StaticMeshComponent（单实例 / 合并体）----
		if (!Entry.bIsISM)
		{
			// 优先级 1：已注册合并体子构件 SubBounds（100% 兼容 Nanite，彻底避免空心合并体遮挡）
			if (Entry.LocalSubBounds.Num() > 0)
			{
				const FVector LocalDelta = CompLocalEnd - CompLocalStart;
				const FVector InvLocalDelta = LocalDelta.Reciprocal();
				for (int32 SubIdx = 0; SubIdx < Entry.LocalSubBounds.Num(); ++SubIdx)
				{
					const FBox& SubBox = Entry.LocalSubBounds[SubIdx];
					if (!SubBox.IsValid || SubBox.IsInsideOrOn(CompLocalStart))
					{
						continue;
					}
					if (!FMath::LineBoxIntersection(SubBox, CompLocalStart, CompLocalEnd, LocalDelta, InvLocalDelta))
					{
						continue;
					}
					FVector LocalHitLoc, LocalHitNormal;
					float HitTime = 0.0f;
					if (FMath::LineExtentBoxIntersection(SubBox, CompLocalStart, CompLocalEnd, FVector::ZeroVector, LocalHitLoc, LocalHitNormal, HitTime))
					{
						if (HitTime > UE_KINDA_SMALL_NUMBER && static_cast<double>(HitTime) < BestHitTime)
						{
							BestHitTime = static_cast<double>(HitTime);
							BestHit.bHit = true;
							BestHit.bExactHit = true;
							BestHit.HitComponent = Comp;
							BestHit.InstanceIndex = SubIdx;
							BestHit.HitLocation = CompToWorld.TransformPosition(LocalHitLoc);
							BestHit.HitNormal = CompToWorld.TransformVectorNoScale(LocalHitNormal).GetSafeNormal();
							BestHit.Distance = BestHitTime * MaxDistance;
						}
					}
				}
				continue;
			}

			// 优先级 2：若网格保留了 CPU 顶点缓冲，执行 Möller–Trumbore 精确三角形求交（即使摄像机在大包围盒内部也能精准命中实体或穿透！）
			if (bEnableTriangleRefine)
			{
				double TriHitTime = BestHitTime;
				FVector LocalHitLoc, LocalHitNormal;
				if (RaycastStaticMeshTrianglesLocal(Comp, CompLocalStart, CompLocalEnd, BestHitTime, TriHitTime, LocalHitLoc, LocalHitNormal))
				{
					BestHitTime = TriHitTime;
					BestHit.bHit = true;
					BestHit.bExactHit = true;
					BestHit.HitComponent = Comp;
					BestHit.InstanceIndex = INDEX_NONE;
					BestHit.HitLocation = CompToWorld.TransformPosition(LocalHitLoc);
					BestHit.HitNormal = CompToWorld.TransformVectorNoScale(LocalHitNormal).GetSafeNormal();
					BestHit.Distance = BestHitTime * MaxDistance;
					continue;
				}
				// 若确定具备 CPU 缓冲但未击中任何三角形，说明射线穿过空心区域，直接穿透不回退 AABB！
				const UStaticMesh* Mesh = Comp->GetStaticMesh();
				if (Mesh && Mesh->GetRenderData() && Mesh->GetRenderData()->LODResources.Num() > 0)
				{
					const FPositionVertexBuffer& PosBuf = Mesh->GetRenderData()->LODResources[0].VertexBuffers.PositionVertexBuffer;
					if (PosBuf.GetAllowCPUAccess() && PosBuf.GetAllocatedSize() > 0)
					{
						continue;
					}
				}
			}

			// 优先级 3（安全兜底）：无 SubBounds 且无 CPU 三角面数据时回退到组件本地 AABB
			// [关键修复] 若摄像机起点位于空心大包围盒内部，严禁返回 HitTime=0 (Distance=0) 遮挡后方全部构件！
			if (Entry.LocalMeshBox.IsInsideOrOn(CompLocalStart))
			{
				continue;
			}

			FVector LocalHitLoc, LocalHitNormal;
			float HitTime = 0.0f;
			if (FMath::LineExtentBoxIntersection(Entry.LocalMeshBox, CompLocalStart, CompLocalEnd, FVector::ZeroVector, LocalHitLoc, LocalHitNormal, HitTime))
			{
				if (HitTime > UE_KINDA_SMALL_NUMBER && static_cast<double>(HitTime) < BestHitTime)
				{
					BestHitTime = static_cast<double>(HitTime);
					BestHit.bHit = true;
					BestHit.bExactHit = false;
					BestHit.HitComponent = Comp;
					BestHit.InstanceIndex = INDEX_NONE;
					BestHit.HitLocation = CompToWorld.TransformPosition(LocalHitLoc);
					BestHit.HitNormal = CompToWorld.TransformVectorNoScale(LocalHitNormal).GetSafeNormal();
					BestHit.Distance = BestHitTime * MaxDistance;
				}
			}
			continue;
		}

		// ---- 路径 B：UInstancedStaticMeshComponent（实例级精确 OBB 求交）----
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
			if (bCheckHidden)
			{
				const float FlagVal = CustomData[Idx * NumCustomFloats + HiddenCustomDataIndex];
				if (FMath::IsNearlyEqual(FlagVal, HiddenFlagValue, 0.01f))
				{
					continue;
				}
			}

			const FMatrix& InstMat = InstanceData[Idx].Transform;
			if (FMath::IsNearlyZero(InstMat.Determinant(), 1e-12))
			{
				continue;
			}
			const FMatrix InvInstMat = InstMat.Inverse();
			const FVector InstStart = InvInstMat.TransformPosition(CompLocalStart);
			const FVector InstEnd = InvInstMat.TransformPosition(CompLocalEnd);
			const FVector InstDelta = InstEnd - InstStart;

			// 若摄像机正好落入某个超大空心实例内部，避免返回 Distance=0 截断后方所有目标
			if (Entry.LocalMeshBox.IsInsideOrOn(InstStart))
			{
				continue;
			}

			if (!FMath::LineBoxIntersection(Entry.LocalMeshBox, InstStart, InstEnd, InstDelta, InstDelta.Reciprocal()))
			{
				continue;
			}

			FVector LocalHitLoc, LocalHitNormal;
			float HitTime = 0.0f;
			if (FMath::LineExtentBoxIntersection(Entry.LocalMeshBox, InstStart, InstEnd, FVector::ZeroVector, LocalHitLoc, LocalHitNormal, HitTime))
			{
				if (HitTime > UE_KINDA_SMALL_NUMBER && static_cast<double>(HitTime) < BestHitTime)
				{
					BestHitTime = static_cast<double>(HitTime);
					BestHit.bHit = true;
					BestHit.bExactHit = true;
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
