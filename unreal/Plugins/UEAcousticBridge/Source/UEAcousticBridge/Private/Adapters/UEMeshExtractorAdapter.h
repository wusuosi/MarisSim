#pragma once

#include "CoreMinimal.h"
#include "AcousticCoreLoader.h"
#include "AcousticWorldSubsystem.h"

class AActor;
class UAcousticPhysicalMaterial;
class UPrimitiveComponent;
class UWorld;
class UMaterialInterface;

/**
 * @brief UE-version-isolated adapter for extracting StaticMesh, InstancedStaticMesh,
 * SkeletalMesh, Landscape (with per-cell PhysicalMaterial), and tagged bubble clouds
 * plus 4-tier acoustic material resolution (Tag > UAcousticPhysicalMaterial > Name > Fallback).
 */
class FUEMeshExtractorAdapter
{
public:
	static bool RegisterDefaultMaterials(const FAcousticCoreAPI& Api, AcousticSceneHandle Scene);

	static uint32 RegisterOrLookupPhysicalMaterial(
		const FAcousticCoreAPI& Api,
		AcousticSceneHandle Scene,
		FAcousticMaterialRegistry& Registry,
		const UAcousticPhysicalMaterial* PhysMat, UMaterialInterface* VisualMaterial = nullptr);

	static bool ExtractAndUploadWorld(
		UWorld* World,
		const FAcousticCoreAPI& Api,
		AcousticSceneHandle Scene,
		AActor* IgnoreOwner,
		FAcousticMaterialRegistry& Registry,
		TArray<FSyncedInstanceRecord>& OutDynamicRecords,
		TArray<FSyncedDeformableRecord>& OutDeformableRecords,
		TArray<FSyncedCloudRecord>& OutCloudRecords,
		uint32& InOutNextId,
		bool bIncludeNoCollisionStaticMeshes = false);

	static uint32 ResolveAcousticMaterialId(
		const UPrimitiveComponent* Comp,
		int32 MaterialSlotIndex,
		const FAcousticCoreAPI* Api = nullptr,
		AcousticSceneHandle Scene = nullptr,
		FAcousticMaterialRegistry* Registry = nullptr);

	static uint32 ResolveSemanticId(const AActor* Owner, const UPrimitiveComponent* Comp);
	static bool ShouldIgnoreComponent(
		const UPrimitiveComponent* Comp,
		const AActor* IgnoreOwner,
		bool bIncludeNoCollisionStaticMeshes = false);
};
