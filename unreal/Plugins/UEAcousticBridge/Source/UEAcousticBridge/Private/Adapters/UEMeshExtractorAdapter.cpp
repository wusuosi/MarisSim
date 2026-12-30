#include "Adapters/UEMeshExtractorAdapter.h"
#include "AcousticPhysicalMaterial.h"
#include "AcousticCatalog.h"
#include "Adapters/UEAcousticCoords.h"
#include "Adapters/UEDynamicSyncAdapter.h"
#include "UEAcousticBridgeModule.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Engine/Texture2D.h"
#include "EngineUtils.h"
#include "Landscape.h"
#include "LandscapeProxy.h"
#include "Materials/MaterialInterface.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "Rendering/PositionVertexBuffer.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "StaticMeshResources.h"

namespace
{
// CPU source data is available in editor builds; never reinterpret compressed GPU mips.
	uint32 UploadAcousticTexture(const FAcousticCoreAPI& Api, AcousticSceneHandle Scene,
		UTexture2D* Texture, int32 MaxSize, uint32 Id)
	{
		if (!Texture || !Api.upsert_texture || !IsInGameThread() || MaxSize < 1) return 0;
        int32 W = 0, H = 0;
        bool bBGRA = true;
        TArray64<uint8> Source;
#if WITH_EDITORONLY_DATA
        if (Texture->Source.IsValid())
        {
            if (Texture->Source.GetFormat() != TSF_BGRA8)
            {
                UE_LOG(LogTemp, Warning, TEXT("Unsupported acoustic texture source format: %s"), *Texture->GetName());
                return 0;
            }
            W = Texture->Source.GetSizeX(); H = Texture->Source.GetSizeY();
            if (!Texture->Source.GetMipData(Source, 0)) return 0;
        }
        else
#endif
        {
            FTexturePlatformData* Data = Texture->GetPlatformData();
            if (!Data || Data->Mips.Num() == 0) return 0;
            if (Data->PixelFormat != PF_R8G8B8A8 && Data->PixelFormat != PF_B8G8R8A8)
            {
                UE_LOG(LogTemp, Warning, TEXT("Unsupported acoustic texture platform format: %s"), *Texture->GetName());
                return 0;
            }
            bBGRA = Data->PixelFormat == PF_B8G8R8A8;
            FTexture2DMipMap& Mip = Data->Mips[0];
            W = Mip.SizeX; H = Mip.SizeY;
            const int64 Bytes = int64(W) * H * sizeof(FColor);
            if (W < 1 || H < 1 || Mip.BulkData.GetBulkDataSize() != Bytes) return 0;
            const void* Pixels = Mip.BulkData.LockReadOnly();
            if (Pixels) { Source.SetNumUninitialized(Bytes); FMemory::Memcpy(Source.GetData(), Pixels, Bytes); }
            Mip.BulkData.Unlock();
        }
        if (W < 1 || H < 1 || Source.Num() != int64(W) * H * sizeof(FColor)) return 0;
        MaxSize = FMath::Min(MaxSize, 1024);
		const double Scale = FMath::Min(1.0, double(MaxSize) / FMath::Max(W, H));
		const int32 DW = FMath::Max(1, FMath::FloorToInt(W * Scale));
		const int32 DH = FMath::Max(1, FMath::FloorToInt(H * Scale));
		TArray64<uint8> RGBA;
		RGBA.SetNumUninitialized(int64(DW) * DH * sizeof(FColor));
		for (int32 Y = 0; Y < DH; ++Y) for (int32 X = 0; X < DW; ++X)
		{
			const double SX = FMath::Clamp((X + 0.5) * W / DW - 0.5, 0.0, double(W - 1));
			const double SY = FMath::Clamp((Y + 0.5) * H / DH - 0.5, 0.0, double(H - 1));
			const int32 X0 = FMath::FloorToInt(SX), Y0 = FMath::FloorToInt(SY);
			const int32 X1 = FMath::Min(X0 + 1, W - 1), Y1 = FMath::Min(Y0 + 1, H - 1);
			constexpr int32 Channels = sizeof(FColor);
			for (int32 C = 0; C < Channels; ++C)
			{
				const int32 SC = bBGRA ? (C == 0 ? 2 : C == 2 ? 0 : C) : C; // BGRA source -> RGBA upload
				auto At = [&](int32 PX, int32 PY) { return double(Source[(int64(PY) * W + PX) * Channels + SC]); };
				RGBA[(int64(Y) * DW + X) * Channels + C] = uint8(FMath::RoundToInt(FMath::Lerp(
					FMath::Lerp(At(X0,Y0), At(X1,Y0), SX-X0), FMath::Lerp(At(X0,Y1), At(X1,Y1), SX-X0), SY-Y0)));
			}
		}
		return Api.upsert_texture(Scene, Id, DW, DH, 0, RGBA.GetData()) == 0 ? Id : 0;
	}

	UTexture2D* FindVisualTexture(UMaterialInterface* Material, const TCHAR* Slot)
	{
		if (!Material) return nullptr;
		TArray<FMaterialParameterInfo> Infos;
		TArray<FGuid> Guids;
		Material->GetAllTextureParameterInfo(Infos, Guids);
		for (const FMaterialParameterInfo& Info : Infos)
		{
			if (!Info.Name.ToString().Contains(Slot)) continue;
			UTexture* Texture = nullptr;
			if (Material->GetTextureParameterValue(Info, Texture))
				if (UTexture2D* Result = Cast<UTexture2D>(Texture)) return Result;
		}
		return nullptr;
	}

	enum EAcousticPresetMat : uint32
	{
		MAT_CONCRETE = 0,
		MAT_STEEL    = 1,
		MAT_WATER    = 2,
		MAT_ROCK     = 3,
		MAT_SAND     = 4,
		MAT_MUD      = 5,
		MAT_RUBBER   = 6,
		MAT_WOOD     = 7,
		MAT_KELP     = 8,
		MAT_FISH     = 9,
		MAT_GLASS    = 10
	};

	bool ContainsKeyword(const FString& Haystack, const TCHAR* Needle)
	{
		return Haystack.Contains(Needle, ESearchCase::IgnoreCase);
	}

	uint32 MatchMaterialByName(const FString& Name)
	{
		// Prefer the most specific catalog key (e.g. steel_plate before steel).
		uint32 Best = AcousticCatalog::Count;
		int32 Length = 0;
		for (uint32 Id = 0; Id < AcousticCatalog::Count; ++Id)
		{
			if (Id == MAT_KELP || Id == MAT_FISH) continue;
			const FString Key(UTF8_TO_TCHAR(AcousticCatalog::Names[Id]));
			if (Key.Len() > Length && Name.Contains(Key, ESearchCase::IgnoreCase))
			{
				Best = Id;
				Length = Key.Len();
			}
		}
		if (Best < AcousticCatalog::Count) return Best;
		if (ContainsKeyword(Name, TEXT("glass"))) return MAT_GLASS;
		if (ContainsKeyword(Name, TEXT("water")) || ContainsKeyword(Name, TEXT("ocean")) || ContainsKeyword(Name, TEXT("surface")))
		{
			return MAT_WATER;
		}
		if (ContainsKeyword(Name, TEXT("fish")) || ContainsKeyword(Name, TEXT("shark")) || ContainsKeyword(Name, TEXT("bladder")))
		{
			return MAT_FISH;
		}
		if (ContainsKeyword(Name, TEXT("kelp")) || ContainsKeyword(Name, TEXT("seaweed")) ||
			ContainsKeyword(Name, TEXT("net")) || ContainsKeyword(Name, TEXT("algae")))
		{
			return MAT_KELP;
		}
		if (ContainsKeyword(Name, TEXT("wood")) || ContainsKeyword(Name, TEXT("timber")) ||
			ContainsKeyword(Name, TEXT("plank")) || ContainsKeyword(Name, TEXT("wreck")))
		{
			return MAT_WOOD;
		}
		if (ContainsKeyword(Name, TEXT("steel")) || ContainsKeyword(Name, TEXT("metal")) ||
			ContainsKeyword(Name, TEXT("pipe")) || ContainsKeyword(Name, TEXT("iron")) ||
			ContainsKeyword(Name, TEXT("hull")) || ContainsKeyword(Name, TEXT("ship")))
		{
			return MAT_STEEL;
		}
		if (ContainsKeyword(Name, TEXT("concrete")) || ContainsKeyword(Name, TEXT("pool")) ||
			ContainsKeyword(Name, TEXT("wall")) || ContainsKeyword(Name, TEXT("tank")) ||
			ContainsKeyword(Name, TEXT("pier")) || ContainsKeyword(Name, TEXT("dock")))
		{
			return MAT_CONCRETE;
		}
		if (ContainsKeyword(Name, TEXT("rock")) || ContainsKeyword(Name, TEXT("cave")) ||
			ContainsKeyword(Name, TEXT("stone")) || ContainsKeyword(Name, TEXT("coral")) ||
			ContainsKeyword(Name, TEXT("cliff")))
		{
			return MAT_ROCK;
		}
		if (ContainsKeyword(Name, TEXT("mud")) || ContainsKeyword(Name, TEXT("silt")) ||
			ContainsKeyword(Name, TEXT("clay")))
		{
			return MAT_MUD;
		}
		if (ContainsKeyword(Name, TEXT("rubber")) || ContainsKeyword(Name, TEXT("absorber")))
		{
			return MAT_RUBBER;
		}
		if (ContainsKeyword(Name, TEXT("sand")) || ContainsKeyword(Name, TEXT("seabed")) ||
			ContainsKeyword(Name, TEXT("ground")) || ContainsKeyword(Name, TEXT("floor")))
		{
			return MAT_SAND;
		}
		return MAT_CONCRETE;
	}

	bool ExtractStaticMeshBuffers(
		const UStaticMesh* StaticMesh,
		const UPrimitiveComponent* Comp,
		const FAcousticCoreAPI& Api,
		AcousticSceneHandle Scene,
		FAcousticMaterialRegistry& Registry,
		TArray<float>& OutVertices,
		TArray<float>& OutUV0, TArray<float>& OutNormals, TArray<float>& OutTangents,
		TArray<uint32>& OutIndices,
		TArray<uint32>& OutTriMaterials)
	{
		if (!StaticMesh || !StaticMesh->GetRenderData())
		{
			return false;
		}
		const FStaticMeshRenderData* RenderData = StaticMesh->GetRenderData();
		if (RenderData->LODResources.Num() == 0)
		{
			return false;
		}

		const FStaticMeshLODResources& LOD = RenderData->LODResources[0];
		const FPositionVertexBuffer& PosVB = LOD.VertexBuffers.PositionVertexBuffer;
		const uint32 NumVerts = PosVB.GetNumVertices();
		if (NumVerts == 0)
		{
			return false;
		}

		OutVertices.SetNumUninitialized(NumVerts * 3);
		for (uint32 i = 0; i < NumVerts; ++i)
		{
			UEAcousticCoords::PositionCmToAcousticM(PosVB.VertexPosition(i), &OutVertices[i * 3]);
		}

        const auto& VB = LOD.VertexBuffers.StaticMeshVertexBuffer;
        if (VB.GetNumVertices() == NumVerts)
        {
            for (uint32 i = 0; i < NumVerts; ++i)
            {
                if (VB.GetNumTexCoords() > 0)
                {
                    const auto UV = VB.GetVertexUV(i, 0);
                    OutUV0.Add(UV.X); OutUV0.Add(UV.Y);
                }
                const auto N = VB.VertexTangentZ(i);
                const auto T = VB.VertexTangentX(i);
                OutNormals.Add(N.X); OutNormals.Add(-N.Y); OutNormals.Add(N.Z);
                OutTangents.Add(T.X); OutTangents.Add(-T.Y); OutTangents.Add(T.Z);
                // UE stores the tangent basis sign in TangentZ.W. Reflection det=-1.
                OutTangents.Add(N.W < 0.0f ? 1.0f : -1.0f);
            }
        }

		const FIndexArrayView IndexView = LOD.IndexBuffer.GetArrayView();
		const uint32 TotalIndices = static_cast<uint32>(IndexView.Num());
		if (TotalIndices < 3)
		{
			return false;
		}

		OutIndices.Reserve(TotalIndices);
		OutTriMaterials.Reserve(TotalIndices / 3);

		for (const FStaticMeshSection& Section : LOD.Sections)
		{
			const uint32 MatId = FUEMeshExtractorAdapter::ResolveAcousticMaterialId(Comp, Section.MaterialIndex, &Api, Scene, &Registry);
			for (uint32 t = 0; t < Section.NumTriangles; ++t)
			{
				const uint32 BaseIdx = Section.FirstIndex + t * 3;
				if (BaseIdx + 2 >= TotalIndices)
				{
					break;
				}
				const uint32 i0 = IndexView[BaseIdx + 0];
				const uint32 i1 = IndexView[BaseIdx + 1];
				const uint32 i2 = IndexView[BaseIdx + 2];
				if (i0 >= NumVerts || i1 >= NumVerts || i2 >= NumVerts)
				{
					continue;
				}
				// Swap (i1, i2) to preserve outward normals across LH -> RH coordinate flip
				OutIndices.Add(i0);
				OutIndices.Add(i2);
				OutIndices.Add(i1);
				OutTriMaterials.Add(MatId);
			}
		}
		return OutTriMaterials.Num() > 0;
	}

	bool ExtractSkeletalMeshBuffers(
		USkeletalMeshComponent* SkelComp,
		const FAcousticCoreAPI& Api,
		AcousticSceneHandle Scene,
		FAcousticMaterialRegistry& Registry,
		TArray<float>& OutVertices,
		TArray<uint32>& OutIndices,
		TArray<uint32>& OutTriMaterials)
	{
		if (!SkelComp)
		{
			return false;
		}
		const FSkeletalMeshRenderData* RenderData = SkelComp->GetSkeletalMeshRenderData();
		if (!RenderData || RenderData->LODRenderData.Num() == 0)
		{
			return false;
		}

		const FSkeletalMeshLODRenderData& LODData = RenderData->LODRenderData[0];
		const uint32 NumVerts = LODData.StaticVertexBuffers.PositionVertexBuffer.GetNumVertices();
		if (NumVerts == 0)
		{
			return false;
		}

		TArray<FVector3f> SkinnedPos;
		TArray<FMatrix44f> CachedRefToLocals;
		if (const FSkinWeightVertexBuffer* SkinWeights = SkelComp->GetSkinWeightBuffer(0))
		{
			USkinnedMeshComponent::ComputeSkinnedPositions(SkelComp, SkinnedPos, CachedRefToLocals, LODData, *SkinWeights);
		}

		OutVertices.SetNumUninitialized(NumVerts * 3);
		if (static_cast<uint32>(SkinnedPos.Num()) == NumVerts)
		{
			for (uint32 i = 0; i < NumVerts; ++i)
			{
				UEAcousticCoords::PositionCmToAcousticM(SkinnedPos[i], &OutVertices[i * 3]);
			}
		}
		else
		{
			const FPositionVertexBuffer& PosVB = LODData.StaticVertexBuffers.PositionVertexBuffer;
			for (uint32 i = 0; i < NumVerts; ++i)
			{
				UEAcousticCoords::PositionCmToAcousticM(PosVB.VertexPosition(i), &OutVertices[i * 3]);
			}
		}

		TArray<uint32> RawIndices;
		LODData.MultiSizeIndexContainer.GetIndexBuffer(RawIndices);
		const uint32 TotalIndices = static_cast<uint32>(RawIndices.Num());
		if (TotalIndices < 3)
		{
			return false;
		}

		OutIndices.Reserve(TotalIndices);
		OutTriMaterials.Reserve(TotalIndices / 3);
		for (const FSkelMeshRenderSection& Section : LODData.RenderSections)
		{
			const uint32 MatId = FUEMeshExtractorAdapter::ResolveAcousticMaterialId(SkelComp, Section.MaterialIndex, &Api, Scene, &Registry);
			for (uint32 t = 0; t < Section.NumTriangles; ++t)
			{
				const uint32 BaseIdx = Section.BaseIndex + t * 3;
				if (BaseIdx + 2 >= TotalIndices)
				{
					break;
				}
				const uint32 i0 = RawIndices[BaseIdx + 0];
				const uint32 i1 = RawIndices[BaseIdx + 1];
				const uint32 i2 = RawIndices[BaseIdx + 2];
				if (i0 >= NumVerts || i1 >= NumVerts || i2 >= NumVerts)
				{
					continue;
				}
				OutIndices.Add(i0);
				OutIndices.Add(i2);
				OutIndices.Add(i1);
				OutTriMaterials.Add(MatId);
			}
		}
		return OutTriMaterials.Num() > 0;
	}
}

bool FUEMeshExtractorAdapter::RegisterDefaultMaterials(const FAcousticCoreAPI& Api, AcousticSceneHandle Scene)
{
	AcousticMaterialDesc Mats[FAcousticMaterialRegistry::BuiltInCount]{};
	AcousticCatalog::Populate(Mats);
	// Two older geometry presets outside the 15+1 material library.
	Mats[8] = { MAT_KELP, 1.65e6f, {0.05f}, {0.35f}, 0.030f, 0.04f, {0.65f}, ACOUSTIC_MAT_FLAG_NONE };
	Mats[9] = { MAT_FISH, 400.0f,  {0.35f}, {0.65f}, 0.006f, 0.02f, {0.00f}, ACOUSTIC_MAT_FLAG_WATER_AIR_INTERFACE };
	Mats[8].longitudinal_speed_mps = 1500.f;
	Mats[9].longitudinal_speed_mps = 343.f;
	return Api.register_materials(Scene, Mats, UE_ARRAY_COUNT(Mats)) == 0;
}

uint32 FUEMeshExtractorAdapter::RegisterOrLookupPhysicalMaterial(
	const FAcousticCoreAPI& Api,
	AcousticSceneHandle Scene,
	FAcousticMaterialRegistry& Registry,
	const UAcousticPhysicalMaterial* PhysMat, UMaterialInterface* VisualMaterial)
{
	if (!PhysMat)
	{
		return MAT_CONCRETE;
	}
	const auto VisualKey = TPair<TWeakObjectPtr<const UAcousticPhysicalMaterial>, TWeakObjectPtr<UMaterialInterface>>(PhysMat, VisualMaterial);
	if (VisualMaterial)
	{
		if (const uint32* Found = Registry.VisualMatIds.Find(VisualKey)) return *Found;
	}
	if (!VisualMaterial) if (const uint32* Found = Registry.CustomMatIds.Find(PhysMat))
	{
		return *Found;
	}
	if (!Api.IsValid() || !Scene || !Api.register_materials)
	{
		return MAT_CONCRETE;
	}
	const uint32 AssignedId = Registry.NextCustomMatId++;
	AcousticMaterialDesc Desc = PhysMat->ToAcousticMaterialDesc(AssignedId);
	UTexture2D* Maps[] = {PhysMat->AcousticNormalMap, PhysMat->AcousticRoughnessMap, PhysMat->AcousticImpedanceMap};
	const TCHAR* Slots[] = {TEXT("Normal"), TEXT("Roughness"), TEXT("Height")};
	uint32* Ids[] = {&Desc.normal_tex_id, &Desc.roughness_tex_id, &Desc.impedance_tex_id};
	constexpr uint32 TextureSlots = UE_ARRAY_COUNT(Maps);
	for (uint32 I = 0; I < TextureSlots; ++I)
	{
		if (!Maps[I] && PhysMat->bAutoExtractFromVisualPBR) Maps[I] = FindVisualTexture(VisualMaterial, Slots[I]);
		*Ids[I] = UploadAcousticTexture(Api, Scene, Maps[I], PhysMat->AcousticTextureMaxSize, AssignedId * TextureSlots + I);
	}
	if (Api.register_materials(Scene, &Desc, 1) == 0)
	{
		if (VisualMaterial) Registry.VisualMatIds.Add(VisualKey, AssignedId);
		else Registry.CustomMatIds.Add(PhysMat, AssignedId);
		return AssignedId;
	}
	UE_LOG(LogUEAcousticBridge, Error, TEXT("Material registration failed for %s, using concrete fallback"), *PhysMat->GetPathName());
	return MAT_CONCRETE;
}

bool FUEMeshExtractorAdapter::ShouldIgnoreComponent(
	const UPrimitiveComponent* Comp,
	const AActor* IgnoreOwner,
	bool bIncludeNoCollisionStaticMeshes)
{
	if (!Comp || !Comp->IsVisible())
	{
		return true;
	}
	const AActor* Owner = Comp->GetOwner();
	if (!Owner || Owner == IgnoreOwner)
	{
		return true;
	}
	if (Owner->ActorHasTag(TEXT("AcousticIgnore")) || Comp->ComponentHasTag(TEXT("AcousticIgnore")))
	{
		return true;
	}

	const FString ActorName = Owner->GetName();
	if (ContainsKeyword(ActorName, TEXT("SkySphere")) ||
		ContainsKeyword(ActorName, TEXT("SkyAtmosphere")) ||
		ContainsKeyword(ActorName, TEXT("ExponentialHeightFog")) ||
		ContainsKeyword(ActorName, TEXT("PostProcess")) ||
		ContainsKeyword(ActorName, TEXT("VolumetricCloud")))
	{
		return true;
	}

	const bool bForceInclude = bIncludeNoCollisionStaticMeshes ||
							   Owner->ActorHasTag(TEXT("AcousticForceInclude")) ||
							   Comp->ComponentHasTag(TEXT("AcousticForceInclude"));
	// Keep water/ocean surfaces or explicitly tagged props even if they have NoCollision
	const bool bIsWaterTagged = Owner->ActorHasTag(TEXT("AcousticWater")) ||
								ContainsKeyword(ActorName, TEXT("Water")) ||
								ContainsKeyword(ActorName, TEXT("Ocean"));
	if (!bForceInclude && !bIsWaterTagged && Comp->GetCollisionEnabled() == ECollisionEnabled::NoCollision)
	{
		return true;
	}
	return false;
}

uint32 FUEMeshExtractorAdapter::ResolveAcousticMaterialId(
	const UPrimitiveComponent* Comp,
	int32 MaterialSlotIndex,
	const FAcousticCoreAPI* Api,
	AcousticSceneHandle Scene,
	FAcousticMaterialRegistry* Registry)
{
	if (!Comp)
	{
		return MAT_CONCRETE;
	}
	const AActor* Owner = Comp->GetOwner();

	// Tier 1: Explicit Actor/Component Tag e.g. "AcousticMat:Steel"
	auto CheckTags = [](const TArray<FName>& Tags, uint32& OutMat) -> bool
	{
		for (const FName& Tag : Tags)
		{
			const FString S = Tag.ToString();
			if (S.StartsWith(TEXT("AcousticMat:"), ESearchCase::IgnoreCase))
			{
				OutMat = MatchMaterialByName(S.Mid(12));
				return true;
			}
			if (S.Equals(TEXT("AcousticWater"), ESearchCase::IgnoreCase))
			{
				OutMat = MAT_WATER;
				return true;
			}
		}
		return false;
	};

	uint32 TaggedMat = MAT_CONCRETE;
	if (CheckTags(Comp->ComponentTags, TaggedMat)) return TaggedMat;
	if (Owner && CheckTags(Owner->Tags, TaggedMat)) return TaggedMat;

	// Tier 1.5: Direct UPrimitiveComponent PhysMaterialOverride (works on Built-in BasicShapes without custom Materials)
	if (UPhysicalMaterial* OverridePhys = Comp->BodyInstance.GetPhysMaterialOverride())
	{
		if (const UAcousticPhysicalMaterial* AcousticPhys = Cast<UAcousticPhysicalMaterial>(OverridePhys))
		{
			if (Api && Scene && Registry)
			{
				return RegisterOrLookupPhysicalMaterial(*Api, Scene, *Registry, AcousticPhys, Comp->GetMaterial(MaterialSlotIndex));
			}
		}
		const uint32 PM = MatchMaterialByName(OverridePhys->GetName());
		if (PM != MAT_CONCRETE || ContainsKeyword(OverridePhys->GetName(), TEXT("concrete")))
		{
			return PM;
		}
	}

	// Tier 2: Direct UAcousticPhysicalMaterial asset on Material/PhysicalMaterial slot
	if (UMaterialInterface* Mat = Comp->GetMaterial(MaterialSlotIndex))
	{
		if (UPhysicalMaterial* PhysMat = Mat->GetPhysicalMaterial())
		{
			if (const UAcousticPhysicalMaterial* AcousticPhys = Cast<UAcousticPhysicalMaterial>(PhysMat))
			{
				if (Api && Scene && Registry)
				{
					return RegisterOrLookupPhysicalMaterial(*Api, Scene, *Registry, AcousticPhys, Comp->GetMaterial(MaterialSlotIndex));
				}
			}
			uint32 PM = MatchMaterialByName(PhysMat->GetName());
			if (PM != MAT_CONCRETE || ContainsKeyword(PhysMat->GetName(), TEXT("concrete")))
			{
				return PM;
			}
		}
		return MatchMaterialByName(Mat->GetName());
	}

	// Tier 3: Actor name fallback
	if (Owner)
	{
		return MatchMaterialByName(Owner->GetName());
	}
	return MAT_CONCRETE;
}

uint32 FUEMeshExtractorAdapter::ResolveSemanticId(const AActor* Owner, const UPrimitiveComponent* Comp)
{
	if (Owner)
	{
		for (const FName& Tag : Owner->Tags)
		{
			const FString S = Tag.ToString();
			if (S.StartsWith(TEXT("AcousticSem:"), ESearchCase::IgnoreCase))
			{
				return static_cast<uint32>(FCString::Atoi(*S.Mid(12)));
			}
		}
	}
	if (Comp)
	{
		if (const UAcousticPhysicalMaterial* OverrideAcoustic = Cast<UAcousticPhysicalMaterial>(Comp->BodyInstance.GetPhysMaterialOverride()))
		{
			return static_cast<uint32>(FMath::Max(1, OverrideAcoustic->SemanticId));
		}
		if (UMaterialInterface* Mat = Comp->GetMaterial(0))
		{
			if (const UAcousticPhysicalMaterial* AcousticPhys = Cast<UAcousticPhysicalMaterial>(Mat->GetPhysicalMaterial()))
			{
				return static_cast<uint32>(FMath::Max(1, AcousticPhys->SemanticId));
			}
		}
	}
	const uint32 MatId = ResolveAcousticMaterialId(Comp, 0);
	return 100u + MatId;
}

bool FUEMeshExtractorAdapter::ExtractAndUploadWorld(
	UWorld* World,
	const FAcousticCoreAPI& Api,
	AcousticSceneHandle Scene,
	AActor* IgnoreOwner,
	FAcousticMaterialRegistry& Registry,
	TArray<FSyncedInstanceRecord>& OutDynamicRecords,
	TArray<FSyncedDeformableRecord>& OutDeformableRecords,
	TArray<FSyncedCloudRecord>& OutCloudRecords,
	uint32& InOutNextId,
	bool bIncludeNoCollisionStaticMeshes)
{
	if (!World || !Api.IsValid() || !Scene)
	{
		return false;
	}

	OutDynamicRecords.Reset();
	OutDeformableRecords.Reset();
	OutCloudRecords.Reset();
	uint32 UploadedMeshes = 0;
	uint32 CloudIdCounter = 1;
	FBox WorldMeshBounds(ForceInit);
	TArray<FString> SampleLocs;

	for (TActorIterator<AActor> It(World); It; ++It)
	{
		AActor* Actor = *It;
		if (!Actor || Actor == IgnoreOwner)
		{
			continue;
		}

		// Handle StaticMesh & InstancedStaticMesh components
		TArray<UStaticMeshComponent*> StaticMeshComps;
		Actor->GetComponents<UStaticMeshComponent>(StaticMeshComps);
		for (UStaticMeshComponent* SMC : StaticMeshComps)
		{
			if (ShouldIgnoreComponent(SMC, IgnoreOwner, bIncludeNoCollisionStaticMeshes))
			{
				continue;
			}
			UStaticMesh* SM = SMC->GetStaticMesh();
			if (!SM)
			{
				continue;
			}

			TArray<float> Verts;
			TArray<uint32> Indices;
			TArray<uint32> TriMats;
			TArray<float> UV0, Normals, Tangents;
			if (!ExtractStaticMeshBuffers(SM, SMC, Api, Scene, Registry, Verts, UV0, Normals, Tangents, Indices, TriMats))
			{
				continue;
			}

			const uint32 SemId = ResolveSemanticId(Actor, SMC);

			if (UInstancedStaticMeshComponent* ISMC = Cast<UInstancedStaticMeshComponent>(SMC))
			{
				uint32 SharedMeshId = 0;
				bool bMeshUploaded = false;
				const int32 NumInst = ISMC->GetInstanceCount();
				for (int32 InstIdx = 0; InstIdx < NumInst; ++InstIdx)
				{
					FTransform WorldXf;
					if (!ISMC->GetInstanceTransform(InstIdx, WorldXf, true))
					{
						continue;
					}
					const uint32 InstId = InOutNextId++;
					if (!bMeshUploaded) SharedMeshId = InstId;

					AcousticMeshDesc Desc{};
					Desc.mesh_id = SharedMeshId;
                    Desc.uv0_xy = UV0.IsEmpty() ? nullptr : UV0.GetData();
                    Desc.normals_xyz = Normals.IsEmpty() ? nullptr : Normals.GetData();
                    Desc.tangents_xyzw = Tangents.IsEmpty() ? nullptr : Tangents.GetData();
					Desc.vertices_xyz = Verts.GetData();
					Desc.num_vertices = static_cast<uint32>(Verts.Num() / 3);
					Desc.indices_tri = Indices.GetData();
					Desc.num_triangles = static_cast<uint32>(Indices.Num() / 3);
					Desc.tri_material_ids = TriMats.GetData();
					Desc.semantic_id = SemId;
					Desc.instance_id = InstId;
					Desc.is_deformable = 0;

					if (!bMeshUploaded)
					{
						if (Api.upsert_mesh(Scene, &Desc) != 0) return false;
						bMeshUploaded = true;
					}
					// Reuse the default instance ID for the first valid instance.

					{
						float XfRow[16];
						UEAcousticCoords::TransformToAcousticRowMajor4x4(WorldXf, XfRow);
						if (Api.upsert_instance(Scene, InstId, SharedMeshId, SemId, XfRow) != 0) return false;
						++UploadedMeshes;
						WorldMeshBounds += WorldXf.GetLocation() * 0.01f;
					}
				}
			}
			else
			{
				const uint32 MeshId = InOutNextId++;
				const uint32 InstId = MeshId;

				AcousticMeshDesc Desc{};
				Desc.mesh_id = MeshId;
                Desc.uv0_xy = UV0.IsEmpty() ? nullptr : UV0.GetData();
                Desc.normals_xyz = Normals.IsEmpty() ? nullptr : Normals.GetData();
                Desc.tangents_xyzw = Tangents.IsEmpty() ? nullptr : Tangents.GetData();
				Desc.vertices_xyz = Verts.GetData();
				Desc.num_vertices = static_cast<uint32>(Verts.Num() / 3);
				Desc.indices_tri = Indices.GetData();
				Desc.num_triangles = static_cast<uint32>(Indices.Num() / 3);
				Desc.tri_material_ids = TriMats.GetData();
				Desc.semantic_id = SemId;
				Desc.instance_id = InstId;
				Desc.is_deformable = 0;

				if (Api.upsert_mesh(Scene, &Desc) == 0)
				{
					const FTransform WorldXf = SMC->GetComponentTransform();
					float XfRow[16];
					UEAcousticCoords::TransformToAcousticRowMajor4x4(WorldXf, XfRow);
					Api.update_instance_transforms(Scene, &InstId, XfRow, 1);
					++UploadedMeshes;
					const FVector LocM = WorldXf.GetLocation() * 0.01f;
					WorldMeshBounds += FVector(LocM.X, -LocM.Y, LocM.Z);
					if (SampleLocs.Num() < 20 && (Actor->GetName().Contains(TEXT("Pipe")) || Actor->GetName().Contains(TEXT("Ship")) || Actor->GetName().Contains(TEXT("Coral")) || Actor->GetName().Contains(TEXT("Barrel")) || Actor->GetName().Contains(TEXT("Rock")) || Actor->GetName().Contains(TEXT("Sub"))))
					{
						SampleLocs.Add(FString::Printf(TEXT("%s@(%.1f,%.1f,%.1f)"), *Actor->GetName(), LocM.X, -LocM.Y, LocM.Z));
					}

					if (SMC->Mobility == EComponentMobility::Movable)
					{
						FSyncedInstanceRecord Rec;
						Rec.Component = SMC;
						Rec.InstanceId = InstId;
						Rec.MeshId = MeshId;
						Rec.LastWorldTransform = WorldXf;
						OutDynamicRecords.Add(Rec);
					}
				}
			}
		}

		// Handle Landscape terrain via higher-resolution height & per-cell PhysicalMaterial sampling
		if (ALandscapeProxy* Landscape = Cast<ALandscapeProxy>(Actor))
		{
			const FBox Bounds = Landscape->GetComponentsBoundingBox(true);
			if (Bounds.IsValid)
			{
				const float StepCm = FMath::Max(75.0f, static_cast<float>(Bounds.GetSize().GetMax()) / 256.0f);
				const int32 Nx = FMath::Clamp(FMath::FloorToInt((Bounds.Max.X - Bounds.Min.X) / StepCm) + 1, 8, 256);
				const int32 Ny = FMath::Clamp(FMath::FloorToInt((Bounds.Max.Y - Bounds.Min.Y) / StepCm) + 1, 8, 256);

				TArray<float> Verts;
				Verts.Reserve(Nx * Ny * 3);
				TArray<uint8> Valid;
				Valid.Reserve(Nx * Ny);

				for (int32 ix = 0; ix < Nx; ++ix)
				{
					const double X = FMath::Lerp(Bounds.Min.X, Bounds.Max.X, static_cast<double>(ix) / (Nx - 1));
					for (int32 iy = 0; iy < Ny; ++iy)
					{
						const double Y = FMath::Lerp(Bounds.Min.Y, Bounds.Max.Y, static_cast<double>(iy) / (Ny - 1));
						TOptional<float> H = Landscape->GetHeightAtLocation(FVector(X, Y, Bounds.Max.Z));
						const float Z = H.IsSet() ? H.GetValue() : static_cast<float>(Bounds.Min.Z);
						Valid.Add(H.IsSet() ? 1 : 0);
						float PtM[3];
						UEAcousticCoords::PositionCmToAcousticM(FVector(X, Y, Z), PtM);
						Verts.Add(PtM[0]);
						Verts.Add(PtM[1]);
						Verts.Add(PtM[2]);
					}
				}

				TArray<uint32> Indices;
				TArray<uint32> TriMats;
				Indices.Reserve((Nx - 1) * (Ny - 1) * 6);
				TriMats.Reserve((Nx - 1) * (Ny - 1) * 2);
				for (int32 ix = 0; ix < Nx - 1; ++ix)
				{
					const double MidX = FMath::Lerp(Bounds.Min.X, Bounds.Max.X, (static_cast<double>(ix) + 0.5) / (Nx - 1));
					for (int32 iy = 0; iy < Ny - 1; ++iy)
					{
						const uint32 i0 = ix * Ny + iy;
						const uint32 i1 = (ix + 1) * Ny + iy;
						const uint32 i2 = (ix + 1) * Ny + (iy + 1);
						const uint32 i3 = ix * Ny + (iy + 1);
						if (!(Valid[i0] && Valid[i1] && Valid[i2] && Valid[i3]))
						{
							continue;
						}
						const double MidY = FMath::Lerp(Bounds.Min.Y, Bounds.Max.Y, (static_cast<double>(iy) + 0.5) / (Ny - 1));
						uint32 CellMat = MAT_SAND;
						if (UPhysicalMaterial* LPhys = Landscape->GetPhysicalMaterialAtLocation(FVector(MidX, MidY, Bounds.Max.Z)))
						{
							if (const UAcousticPhysicalMaterial* APhys = Cast<UAcousticPhysicalMaterial>(LPhys))
							{
								CellMat = RegisterOrLookupPhysicalMaterial(Api, Scene, Registry, APhys);
							}
							else
							{
								CellMat = MatchMaterialByName(LPhys->GetName());
							}
						}
						Indices.Add(i0); Indices.Add(i2); Indices.Add(i1);
						Indices.Add(i0); Indices.Add(i3); Indices.Add(i2);
						TriMats.Add(CellMat);
						TriMats.Add(CellMat);
					}
				}

				if (Indices.Num() >= 3)
				{
					const uint32 NumTris = static_cast<uint32>(Indices.Num() / 3);
					const uint32 MeshId = InOutNextId++;
					AcousticMeshDesc Desc{};
					Desc.mesh_id = MeshId;
					Desc.vertices_xyz = Verts.GetData();
					Desc.num_vertices = static_cast<uint32>(Verts.Num() / 3);
					Desc.indices_tri = Indices.GetData();
					Desc.num_triangles = NumTris;
					Desc.tri_material_ids = TriMats.GetData();
					Desc.semantic_id = 50u;
					Desc.instance_id = MeshId;
					Desc.is_deformable = 0;
					if (Api.upsert_mesh(Scene, &Desc) == 0)
					{
						++UploadedMeshes;
					}
				}
			}
		}

		// Handle SkeletalMesh components (deformable fish / diver / kelp actors)
		TArray<USkeletalMeshComponent*> SkelComps;
		Actor->GetComponents<USkeletalMeshComponent>(SkelComps);
		for (USkeletalMeshComponent* Skel : SkelComps)
		{
			if (!Skel || !Skel->IsVisible())
			{
				continue;
			}
			TArray<float> Verts;
			TArray<uint32> Indices;
			TArray<uint32> TriMats;
			if (!ExtractSkeletalMeshBuffers(Skel, Api, Scene, Registry, Verts, Indices, TriMats))
			{
				continue;
			}

			const uint32 MeshId = InOutNextId++;
			const uint32 InstId = MeshId;
			AcousticMeshDesc Desc{};
			Desc.mesh_id = MeshId;
			Desc.vertices_xyz = Verts.GetData();
			Desc.num_vertices = static_cast<uint32>(Verts.Num() / 3);
			Desc.indices_tri = Indices.GetData();
			Desc.num_triangles = static_cast<uint32>(Indices.Num() / 3);
			Desc.tri_material_ids = TriMats.GetData();
			Desc.semantic_id = ResolveSemanticId(Actor, Skel);
			Desc.instance_id = InstId;
			Desc.is_deformable = 1;

			if (Api.upsert_mesh(Scene, &Desc) == 0)
			{
				const FTransform WorldXf = Skel->GetComponentTransform();
				float XfRow[16];
				UEAcousticCoords::TransformToAcousticRowMajor4x4(WorldXf, XfRow);
				Api.update_instance_transforms(Scene, &InstId, XfRow, 1);
				++UploadedMeshes;

				FSyncedDeformableRecord DRec;
				DRec.SkelComp = Skel;
				DRec.MeshId = MeshId;
				DRec.InstanceId = InstId;
				DRec.ExpectedNumVerts = Desc.num_vertices;
				DRec.LastWorldTransform = WorldXf;
				OutDeformableRecords.Add(DRec);
			}
		}

		// Handle tagged Niagara/bubble/sediment volume clouds ("AcousticCloud" / "AcousticBubble")
		if (Actor->ActorHasTag(TEXT("AcousticCloud")) || Actor->ActorHasTag(TEXT("AcousticBubble")))
		{
			if (USceneComponent* RootComp = Actor->GetRootComponent())
			{
				FSyncedCloudRecord CRec;
				CRec.Comp = RootComp;
				CRec.CloudId = CloudIdCounter++;
				CRec.Density = 0.08f;
				CRec.Attenuation = 0.45f;
				OutCloudRecords.Add(CRec);
			}
		}
		else
		{
			TArray<USceneComponent*> TaggedComps;
			Actor->GetComponents<USceneComponent>(TaggedComps);
			for (USceneComponent* SC : TaggedComps)
			{
				if (SC && (SC->ComponentHasTag(TEXT("AcousticCloud")) || SC->ComponentHasTag(TEXT("AcousticBubble"))))
				{
					FSyncedCloudRecord CRec;
					CRec.Comp = SC;
					CRec.CloudId = CloudIdCounter++;
					CRec.Density = 0.08f;
					CRec.Attenuation = 0.45f;
					OutCloudRecords.Add(CRec);
				}
			}
		}
	}

	if (OutCloudRecords.Num() > 0)
	{
		FUEDynamicSyncAdapter::SyncVolumeClouds(Api, Scene, OutCloudRecords);
	}

	UE_LOG(LogUEAcousticBridge, Log,
		TEXT("Extracted and uploaded %u meshes (%d rigid dynamic, %d skeletal deformable, %d volume clouds) to OptiX acoustic scene. RHS Bounds(m)=[(%.1f,%.1f,%.1f)..(%.1f,%.1f,%.1f)] Samples=%s"),
		UploadedMeshes, OutDynamicRecords.Num(), OutDeformableRecords.Num(), OutCloudRecords.Num(),
		WorldMeshBounds.Min.X, WorldMeshBounds.Min.Y, WorldMeshBounds.Min.Z,
		WorldMeshBounds.Max.X, WorldMeshBounds.Max.Y, WorldMeshBounds.Max.Z,
		*FString::Join(SampleLocs, TEXT(", ")));
	return true;
}
