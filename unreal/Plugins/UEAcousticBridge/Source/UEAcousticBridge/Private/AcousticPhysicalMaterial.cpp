#include "AcousticPhysicalMaterial.h"
#include "AcousticCatalog.h"

UAcousticPhysicalMaterial::UAcousticPhysicalMaterial()
{
	ApplyPreset(EAcousticMaterialPreset::Concrete);
}

void UAcousticPhysicalMaterial::ApplyPreset(EAcousticMaterialPreset InPreset)
{
	Preset = InPreset;
	switch (InPreset)
	{
	case EAcousticMaterialPreset::Concrete:
		LongitudinalSpeedMps = 4000.0f;
		AcousticImpedance = 9.0e6f; SpecularWeight = 0.40f; DiffuseWeight = 0.60f;
		RoughnessRmsM = 0.015f; CorrLengthM = 0.05f; TransmissionLoss = 0.0f;
		bIsWaterAirInterface = false; SemanticId = 100;
		break;
	case EAcousticMaterialPreset::Steel:
		LongitudinalSpeedMps = 5900.0f;
		AcousticImpedance = 4.5e7f; SpecularWeight = 0.85f; DiffuseWeight = 0.15f;
		RoughnessRmsM = 0.002f; CorrLengthM = 0.02f; TransmissionLoss = 0.0f;
		bIsWaterAirInterface = false; SemanticId = 101;
		break;
	case EAcousticMaterialPreset::WaterAirInterface:
		LongitudinalSpeedMps = 343.0f;
		AcousticImpedance = 400.0f; SpecularWeight = 0.95f; DiffuseWeight = 0.05f;
		RoughnessRmsM = 0.004f; CorrLengthM = 0.08f; TransmissionLoss = 0.0f;
		bIsWaterAirInterface = true; SemanticId = 200;
		break;
	case EAcousticMaterialPreset::Rock:
		LongitudinalSpeedMps = 5000.0f;
		AcousticImpedance = 1.4e7f; SpecularWeight = 0.20f; DiffuseWeight = 0.80f;
		RoughnessRmsM = 0.045f; CorrLengthM = 0.12f; TransmissionLoss = 0.0f;
		bIsWaterAirInterface = false; SemanticId = 103;
		break;
	case EAcousticMaterialPreset::Sand:
		LongitudinalSpeedMps = 1750.0f;
		AcousticImpedance = 3.6e6f; SpecularWeight = 0.10f; DiffuseWeight = 0.90f;
		RoughnessRmsM = 0.025f; CorrLengthM = 0.06f; TransmissionLoss = 0.0f;
		bIsWaterAirInterface = false; SemanticId = 50;
		break;
	case EAcousticMaterialPreset::Mud:
		LongitudinalSpeedMps = 1520.0f;
		AcousticImpedance = 1.9e6f; SpecularWeight = 0.05f; DiffuseWeight = 0.95f;
		RoughnessRmsM = 0.008f; CorrLengthM = 0.05f; TransmissionLoss = 0.0f;
		bIsWaterAirInterface = false; SemanticId = 51;
		break;
	case EAcousticMaterialPreset::Rubber:
		LongitudinalSpeedMps = 1550.0f;
		AcousticImpedance = 1.7e6f; SpecularWeight = 0.05f; DiffuseWeight = 0.15f;
		RoughnessRmsM = 0.005f; CorrLengthM = 0.05f; TransmissionLoss = 0.80f;
		bIsWaterAirInterface = false; SemanticId = 106;
		break;
	case EAcousticMaterialPreset::Wood:
		LongitudinalSpeedMps = 3500.0f;
		AcousticImpedance = 2.5e6f; SpecularWeight = 0.25f; DiffuseWeight = 0.75f;
		RoughnessRmsM = 0.020f; CorrLengthM = 0.06f; TransmissionLoss = 0.05f;
		bIsWaterAirInterface = false; SemanticId = 107;
		break;
	case EAcousticMaterialPreset::KelpOrNet:
		LongitudinalSpeedMps = 1500.0f;
		AcousticImpedance = 1.65e6f; SpecularWeight = 0.05f; DiffuseWeight = 0.35f;
		RoughnessRmsM = 0.030f; CorrLengthM = 0.04f; TransmissionLoss = 0.65f;
		bIsWaterAirInterface = false; SemanticId = 108;
		break;
	case EAcousticMaterialPreset::FishSwimBladder:
		LongitudinalSpeedMps = 343.0f;
		AcousticImpedance = 400.0f; SpecularWeight = 0.35f; DiffuseWeight = 0.65f;
		RoughnessRmsM = 0.006f; CorrLengthM = 0.02f; TransmissionLoss = 0.0f;
		bIsWaterAirInterface = true; SemanticId = 109;
		break;
	case EAcousticMaterialPreset::Glass:
		LongitudinalSpeedMps = 5500.0f;
		AcousticImpedance = 1.3e7f; SpecularWeight = 0.85f; DiffuseWeight = 0.15f;
		RoughnessRmsM = 0.0005f; CorrLengthM = 0.02f; TransmissionLoss = 0.0f;
		bIsWaterAirInterface = false; SemanticId = 110;
		break;
	case EAcousticMaterialPreset::Custom:
	default:
		break;
	}
}

AcousticMaterialDesc UAcousticPhysicalMaterial::ToAcousticMaterialDesc(uint32 AssignedMaterialId) const
{
	AcousticMaterialDesc Slots[AcousticCatalog::Count]{};
	AcousticCatalog::Populate(Slots);
	if (!CatalogKey.IsNone())
	{
		for (uint32 Id = 0; Id < AcousticCatalog::Count; ++Id)
		{
			if (Id != 8 && Id != 9 && CatalogKey == FName(UTF8_TO_TCHAR(AcousticCatalog::Names[Id])))
			{
				Slots[Id].material_id = AssignedMaterialId;
				return Slots[Id];
			}
		}
		UE_LOG(LogTemp, Warning, TEXT("Unknown acoustic catalog key %s. Using preset."), *CatalogKey.ToString());
	}
	AcousticMaterialDesc Desc{};
	// Existing assets keep local PBR overrides and acquire the preset's shear mode.
	switch (Preset)
	{
	case EAcousticMaterialPreset::Concrete: Desc.structure = Slots[0].structure; break;
	case EAcousticMaterialPreset::Steel: Desc.structure = Slots[1].structure; break;
	case EAcousticMaterialPreset::Rock: Desc.structure = Slots[3].structure; break;
	case EAcousticMaterialPreset::Rubber: Desc.structure = Slots[6].structure; break;
	case EAcousticMaterialPreset::Wood: Desc.structure = Slots[7].structure; break;
	case EAcousticMaterialPreset::Glass: Desc.structure = Slots[10].structure; break;
	default: break;
	}
	Desc.material_id = AssignedMaterialId;
	Desc.longitudinal_speed_mps = FMath::Max(1.0f, LongitudinalSpeedMps);
	Desc.acoustic_impedance = FMath::Max(10.0f, AcousticImpedance);
	Desc.specular_weight = FMath::Clamp(SpecularWeight, 0.0f, 1.0f);
	Desc.diffuse_weight = FMath::Clamp(DiffuseWeight, 0.0f, 1.0f);
	Desc.roughness_rms_m = FMath::Max(0.0001f, RoughnessRmsM);
	Desc.corr_length_m = FMath::Max(0.001f, CorrLengthM);
	Desc.transmission_loss = FMath::Clamp(TransmissionLoss, 0.0f, 1.0f);
	Desc.flags = bIsWaterAirInterface ? ACOUSTIC_MAT_FLAG_WATER_AIR_INTERFACE : ACOUSTIC_MAT_FLAG_NONE;
	return Desc;
}

#if WITH_EDITOR
void UAcousticPhysicalMaterial::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);
	const FName PropName = PropertyChangedEvent.Property ? PropertyChangedEvent.Property->GetFName() : NAME_None;
	if (PropName == GET_MEMBER_NAME_CHECKED(UAcousticPhysicalMaterial, Preset) &&
		Preset != EAcousticMaterialPreset::Custom)
	{
		ApplyPreset(Preset);
	}
}
#endif
