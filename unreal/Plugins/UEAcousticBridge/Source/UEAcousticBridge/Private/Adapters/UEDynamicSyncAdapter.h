#pragma once

#include "CoreMinimal.h"
#include "AcousticCoreLoader.h"
#include "Adapters/UEMeshExtractorAdapter.h"

class FUEDynamicSyncAdapter
{
public:
	static void SyncMovedInstances(
		const FAcousticCoreAPI& Api,
		AcousticSceneHandle Scene,
		TArray<FSyncedInstanceRecord>& Records);

	static void SyncDeformableMeshes(
		const FAcousticCoreAPI& Api,
		AcousticSceneHandle Scene,
		TArray<FSyncedDeformableRecord>& Records);

	static void SyncVolumeClouds(
		const FAcousticCoreAPI& Api,
		AcousticSceneHandle Scene,
		TArray<FSyncedCloudRecord>& Records);
};
