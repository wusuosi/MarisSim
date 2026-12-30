#include "Adapters/UEDynamicSyncAdapter.h"
#include "Adapters/UEAcousticCoords.h"
#include "Components/SceneComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"

void FUEDynamicSyncAdapter::SyncMovedInstances(
	const FAcousticCoreAPI& Api,
	AcousticSceneHandle Scene,
	TArray<FSyncedInstanceRecord>& Records)
{
	if (!Api.IsValid() || !Scene || Records.Num() == 0)
	{
		return;
	}

	TArray<uint32> ChangedIds;
	TArray<float> ChangedTransforms;

	for (FSyncedInstanceRecord& Rec : Records)
	{
		if (!Rec.Component.IsValid())
		{
			continue;
		}
		const FTransform CurXf = Rec.Component->GetComponentTransform();
		if (!CurXf.Equals(Rec.LastWorldTransform, 0.1f))
		{
			Rec.LastWorldTransform = CurXf;
			ChangedIds.Add(Rec.InstanceId);
			const int32 Base = ChangedTransforms.AddUninitialized(16);
			UEAcousticCoords::TransformToAcousticRowMajor4x4(CurXf, &ChangedTransforms[Base]);
		}
	}

	if (ChangedIds.Num() > 0)
	{
		Api.update_instance_transforms(
			Scene,
			ChangedIds.GetData(),
			ChangedTransforms.GetData(),
			static_cast<uint32>(ChangedIds.Num()));
	}
}

void FUEDynamicSyncAdapter::SyncDeformableMeshes(
	const FAcousticCoreAPI& Api,
	AcousticSceneHandle Scene,
	TArray<FSyncedDeformableRecord>& Records)
{
	if (!Api.IsValid() || !Scene || !Api.update_deformable_vertices || Records.Num() == 0)
	{
		return;
	}

	TArray<uint32> ChangedIds;
	TArray<float> ChangedTransforms;
	TArray<FVector3f> SkinnedPos;
	TArray<FMatrix44f> CachedMatrices;
	TArray<float> VertsAc;

	for (FSyncedDeformableRecord& Rec : Records)
	{
		USkeletalMeshComponent* Skel = Rec.SkelComp.Get();
		if (!Skel || !Skel->IsVisible())
		{
			continue;
		}
		const FSkeletalMeshRenderData* RenderData = Skel->GetSkeletalMeshRenderData();
		if (!RenderData || RenderData->LODRenderData.Num() == 0)
		{
			continue;
		}
		const FSkeletalMeshLODRenderData& LODData = RenderData->LODRenderData[0];
		const FSkinWeightVertexBuffer* SkinWeights = Skel->GetSkinWeightBuffer(0);
		if (!SkinWeights)
		{
			continue;
		}

		SkinnedPos.Reset();
		CachedMatrices.Reset();
		USkinnedMeshComponent::ComputeSkinnedPositions(Skel, SkinnedPos, CachedMatrices, LODData, *SkinWeights);

		if (static_cast<uint32>(SkinnedPos.Num()) == Rec.ExpectedNumVerts && Rec.ExpectedNumVerts > 0)
		{
			VertsAc.SetNumUninitialized(SkinnedPos.Num() * 3);
			for (int32 i = 0; i < SkinnedPos.Num(); ++i)
			{
				UEAcousticCoords::PositionCmToAcousticM(SkinnedPos[i], &VertsAc[i * 3]);
			}
			Api.update_deformable_vertices(Scene, Rec.MeshId, VertsAc.GetData(), Rec.ExpectedNumVerts);
		}

		const FTransform CurXf = Skel->GetComponentTransform();
		if (!CurXf.Equals(Rec.LastWorldTransform, 0.1f))
		{
			Rec.LastWorldTransform = CurXf;
			ChangedIds.Add(Rec.InstanceId);
			const int32 Base = ChangedTransforms.AddUninitialized(16);
			UEAcousticCoords::TransformToAcousticRowMajor4x4(CurXf, &ChangedTransforms[Base]);
		}
	}

	if (ChangedIds.Num() > 0)
	{
		Api.update_instance_transforms(
			Scene,
			ChangedIds.GetData(),
			ChangedTransforms.GetData(),
			static_cast<uint32>(ChangedIds.Num()));
	}
}

void FUEDynamicSyncAdapter::SyncVolumeClouds(
	const FAcousticCoreAPI& Api,
	AcousticSceneHandle Scene,
	TArray<FSyncedCloudRecord>& Records)
{
	if (!Api.IsValid() || !Scene || !Api.update_volume_clouds || Records.Num() == 0)
	{
		return;
	}

	TArray<AcousticVolumeCloudDesc> Descs;
	TArray<float> SphereData;
	TArray<float> Densities;
	TArray<float> Attens;
	SphereData.Reserve(Records.Num() * 4);
	Densities.Reserve(Records.Num());
	Attens.Reserve(Records.Num());
	Descs.Reserve(Records.Num());

	for (const FSyncedCloudRecord& Rec : Records)
	{
		USceneComponent* Comp = Rec.Comp.Get();
		if (!Comp)
		{
			continue;
		}
		const int32 SBase = SphereData.AddUninitialized(4);
		UEAcousticCoords::PositionCmToAcousticM(Comp->Bounds.Origin, &SphereData[SBase]);
		SphereData[SBase + 3] = FMath::Max(0.25f, static_cast<float>(Comp->Bounds.SphereRadius) * UEAcousticCoords::kCmToM);
		const int32 ScalarIdx = Densities.Add(Rec.Density);
		Attens.Add(Rec.Attenuation);

		AcousticVolumeCloudDesc D{};
		D.cloud_id = Rec.CloudId;
		D.centers_xyz_radius = &SphereData[SBase];
		D.backscatter_density = &Densities[ScalarIdx];
		D.attenuation_coeff = &Attens[ScalarIdx];
		D.num_spheres = 1;
		Descs.Add(D);
	}

	if (Descs.Num() > 0)
	{
		Api.update_volume_clouds(Scene, Descs.GetData(), static_cast<uint32>(Descs.Num()));
	}
}
