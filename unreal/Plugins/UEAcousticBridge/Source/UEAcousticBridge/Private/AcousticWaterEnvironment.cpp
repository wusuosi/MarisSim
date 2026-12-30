#include "AcousticWaterEnvironment.h"
#include "AcousticWorldSubsystem.h"
#include "UEAcousticBridgeModule.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/LightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Light.h"
#include "Engine/ExponentialHeightFog.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "UObject/UObjectIterator.h"
#include "GameFramework/Pawn.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "acoustic_c_api.h"

AAcousticWaterEnvironment::AAcousticWaterEnvironment()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;

	USceneComponent* Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetRootComponent(Root);

	MarineSnowISM = CreateDefaultSubobject<UInstancedStaticMeshComponent>(TEXT("MarineSnowISM"));
	MarineSnowISM->SetupAttachment(Root);
	MarineSnowISM->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	MarineSnowISM->SetCastShadow(false);
	MarineSnowISM->ComponentTags.AddUnique(TEXT("AcousticIgnore"));
	Tags.AddUnique(TEXT("AcousticIgnore"));

	ApplyClarityPreset(EAcousticWaterClarityPreset::CoastalHarbor);
}

void AAcousticWaterEnvironment::BeginPlay()
{
	Super::BeginPlay();
	ApplyEnvironmentToWorld(0.0);
}

void AAcousticWaterEnvironment::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	const double TimeSec = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	if (bDrivePostProcessVolume && (BoundCaptureCount == 0 || OpticalWarmupTicksRemaining > 0))
	{
		if (OpticalWarmupTicksRemaining > 0)
		{
			--OpticalWarmupTicksRemaining;
		}
		ApplyOpticalParameters();
	}
	if (bEnableMarineSnow)
	{
		UpdateMarineSnow(TimeSec);
	}
	if (bEnableDynamicWaveSurface)
	{
		ApplyEnvironmentToWorld(TimeSec);
	}
}

void AAcousticWaterEnvironment::ApplyClarityPreset(EAcousticWaterClarityPreset InPreset)
{
	ClarityPreset = InPreset;
	// Jerlov-calibrated optical presets in standard UE5 physical HDR radiance units
	// (calibrated against 10-lux outdoor DirectionalLight + SkyAtmosphere + Movable SkyLight).
	switch (InPreset)
	{
	case EAcousticWaterClarityPreset::PoolClear: // Jerlov I (clear sunlit tank / pool)
		TemperatureC = 20.0f; SalinityPsu = 0.5f; SeaState = 0.3f;
		OpticalVisibilityM = 28.0f; WaterScatterColor = FLinearColor(0.08f, 0.36f, 0.54f, 1.0f);
		ExtinctionRGB = FLinearColor(0.14f, 0.045f, 0.032f, 1.0f);
		BackscatterCoeffRGB = FLinearColor(0.065f, 0.028f, 0.020f, 1.0f);
		ForwardScatterStrength = 0.08f; VolumetricExtinctionScale = 0.30f; KdDownwelling = 0.07f;
		BackscatterVeilStrength = 0.05f; CausticsStrength = 0.25f;
		SuspendedSedimentMgL = 1.0f; MarineSnowDensity = 0.08f;
		break;
	case EAcousticWaterClarityPreset::OpenOcean: // Jerlov II
		TemperatureC = 14.0f; SalinityPsu = 35.0f; SeaState = 2.0f;
		OpticalVisibilityM = 18.0f; WaterScatterColor = FLinearColor(0.05f, 0.24f, 0.46f, 1.0f);
		ExtinctionRGB = FLinearColor(0.22f, 0.070f, 0.042f, 1.0f);
		BackscatterCoeffRGB = FLinearColor(0.095f, 0.038f, 0.025f, 1.0f);
		ForwardScatterStrength = 0.16f; VolumetricExtinctionScale = 0.45f; KdDownwelling = 0.10f;
		BackscatterVeilStrength = 0.10f; CausticsStrength = 0.18f;
		SuspendedSedimentMgL = 3.5f; MarineSnowDensity = 0.20f;
		break;
	case EAcousticWaterClarityPreset::CoastalHarbor: // Jerlov 3C
		TemperatureC = 15.0f; SalinityPsu = 33.0f; SeaState = 2.2f;
		OpticalVisibilityM = 8.5f; WaterScatterColor = FLinearColor(0.10f, 0.36f, 0.34f, 1.0f);
		ExtinctionRGB = FLinearColor(0.24f, 0.11f, 0.12f, 1.0f);
		BackscatterCoeffRGB = FLinearColor(0.11f, 0.055f, 0.050f, 1.0f);
		ForwardScatterStrength = 0.32f; VolumetricExtinctionScale = 0.85f; KdDownwelling = 0.16f;
		BackscatterVeilStrength = 0.22f; CausticsStrength = 0.08f;
		SuspendedSedimentMgL = 14.0f; MarineSnowDensity = 0.45f;
		break;
	case EAcousticWaterClarityPreset::TurbidEstuary: // Jerlov 7C
		TemperatureC = 18.0f; SalinityPsu = 18.0f; SeaState = 2.8f;
		OpticalVisibilityM = 3.0f; WaterScatterColor = FLinearColor(0.24f, 0.42f, 0.24f, 1.0f);
		ExtinctionRGB = FLinearColor(0.68f, 0.42f, 0.46f, 1.0f);
		BackscatterCoeffRGB = FLinearColor(0.28f, 0.18f, 0.17f, 1.0f);
		ForwardScatterStrength = 0.62f; VolumetricExtinctionScale = 1.50f; KdDownwelling = 0.32f;
		BackscatterVeilStrength = 0.38f; CausticsStrength = 0.02f;
		SuspendedSedimentMgL = 65.0f; MarineSnowDensity = 0.75f;
		break;
	case EAcousticWaterClarityPreset::SiltStorm: // Jerlov 9C
		TemperatureC = 16.0f; SalinityPsu = 32.0f; SeaState = 4.5f;
		OpticalVisibilityM = 1.1f; WaterScatterColor = FLinearColor(0.48f, 0.38f, 0.21f, 1.0f);
		ExtinctionRGB = FLinearColor(1.25f, 1.05f, 1.08f, 1.0f);
		BackscatterCoeffRGB = FLinearColor(0.46f, 0.38f, 0.35f, 1.0f);
		ForwardScatterStrength = 0.95f; VolumetricExtinctionScale = 2.40f; KdDownwelling = 0.55f;
		BackscatterVeilStrength = 0.60f; CausticsStrength = 0.0f;
		SuspendedSedimentMgL = 260.0f; MarineSnowDensity = 1.0f;
		break;
	case EAcousticWaterClarityPreset::Custom:
	default:
		break;
	}

	if (UWorld* World = GetWorld(); World && World->IsGameWorld())
	{
		ApplyEnvironmentToWorld(World->GetTimeSeconds());
	}
}

float AAcousticWaterEnvironment::ComputeAcousticTurbidity() const
{
	if (AcousticTurbidityOverride >= 0.0f)
	{
		return AcousticTurbidityOverride;
	}
	return FMath::Clamp(
		0.00045f + 0.00055f * FMath::Pow(FMath::Max(0.0f, SuspendedSedimentMgL), 0.65f),
		0.0002f,
		0.05f);
}

float AAcousticWaterEnvironment::ComputeOpticalFogDensity() const
{
	return FMath::Clamp(0.28f / FMath::Max(0.5f, OpticalVisibilityM), 0.002f, 0.65f);
}

void AAcousticWaterEnvironment::ApplyOpticalParameters()
{
	UWorld* World = GetWorld();

	if (bDriveSceneHeightFog)
	{
		AExponentialHeightFog* FogActor = TargetHeightFog.Get();
		if (!FogActor && World)
		{
			if (TActorIterator<AExponentialHeightFog> It(World); It)
			{
				FogActor = *It;
				TargetHeightFog = FogActor;
			}
			else
			{
				// Generic fallback: levels without a height fog still get the volumetric
				// scattering channel (LED cones / marine-snow illumination).
				FActorSpawnParameters FSP;
				FSP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
				FogActor = World->SpawnActor<AExponentialHeightFog>(
					AExponentialHeightFog::StaticClass(), FTransform::Identity, FSP);
				TargetHeightFog = FogActor;
				UE_LOG(LogTemp, Display, TEXT("MarisWater: spawned fallback ExponentialHeightFog for volumetric scattering."));
			}
		}
		if (FogActor)
		{
			if (UExponentialHeightFogComponent* FogComp = FogActor->GetComponent())
			{
				if (bEnableVolumetricFog)
				{
					// Pure volumetric scattering channel: distant height-fog extinction is
					// suppressed to avoid double attenuation with the Beer-Lambert PP.
					FogComp->SetFogDensity(0.0002f);
					FogComp->SetFogHeightFalloff(0.0001f);
					FogComp->SetStartDistance(0.0f);
					FogComp->SetFogInscatteringColor(WaterScatterColor * 0.02f);
					FogComp->SetFogMaxOpacity(0.05f);

					FogComp->SetVolumetricFog(true);
					// Strong forward scattering (Henyey-Greenstein g) rises with turbidity
					const float TurbidityT = FMath::Clamp(SuspendedSedimentMgL / 260.0f, 0.0f, 1.0f);
					FogComp->SetVolumetricFogScatteringDistribution(FMath::Lerp(0.65f, 0.85f, TurbidityT));
					// Bright water albedo tinted by the scatter hue (single-scattering albedo ~0.9)
					FLinearColor Albedo = WaterScatterColor.GetClamped();
					const float MaxC = FMath::Max3(Albedo.R, Albedo.G, Albedo.B);
					if (MaxC > 1e-4f)
					{
						Albedo *= (0.92f / MaxC);
					}
					FogComp->SetVolumetricFogAlbedo(Albedo.ToFColor(false));
					FogComp->SetVolumetricFogEmissive(FLinearColor::Black);
					FogComp->SetVolumetricFogExtinctionScale(VolumetricExtinctionScale);
					FogComp->SetVolumetricFogDistance(FMath::Max(400.0f, OpticalVisibilityM * 250.0f));
					FogComp->SetVolumetricFogStartDistance(0.0f);
				}
				else
				{
					const float Density = ComputeOpticalFogDensity();
					FogComp->SetFogDensity(FMath::Min(Density * 0.15f, 0.04f));
					FogComp->SetFogHeightFalloff(0.001f);
					FogComp->SetStartDistance(0.0f);
					FogComp->SetFogInscatteringColor(WaterScatterColor * 0.02f);
					FogComp->SetFogMaxOpacity(0.85f);
					FogComp->SetVolumetricFog(false);
				}
			}
		}
	}

	if (bDrivePostProcessVolume && World)
	{
		APostProcessVolume* PPV = TargetPostProcessVolume.Get();
		if (!PPV)
		{
			for (TActorIterator<APostProcessVolume> It(World); It; ++It)
			{
				if (It->ActorHasTag(TEXT("AcousticWaterPPV")))
				{
					PPV = *It;
					break;
				}
			}
		}
		if (!PPV)
		{
			const FTransform IdentityXf = FTransform::Identity;
			PPV = World->SpawnActorDeferred<APostProcessVolume>(APostProcessVolume::StaticClass(), IdentityXf, this, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
			if (PPV)
			{
				PPV->bUnbound = true;
				PPV->bEnabled = true;
				PPV->Priority = 1000.0f;
				PPV->BlendWeight = 1.0f;
				PPV->Tags.AddUnique(TEXT("AcousticWaterPPV"));
				PPV->FinishSpawning(IdentityXf);
			}
		}

		if (!UnderwaterPPMid)
		{
			if (UMaterialInterface* PPMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/UEAcousticBridge/Materials/M_UnderwaterBeerLambertPP.M_UnderwaterBeerLambertPP")))
			{
				UnderwaterPPMid = UMaterialInstanceDynamic::Create(PPMat, this);
			}
		}

		if (UnderwaterPPMid)
		{
			UnderwaterPPMid->SetVectorParameterValue(TEXT("ExtinctionRGB"), ExtinctionRGB);
			UnderwaterPPMid->SetVectorParameterValue(TEXT("BackscatterCoeffRGB"), BackscatterCoeffRGB);
			UnderwaterPPMid->SetVectorParameterValue(TEXT("ScatterColor"), WaterScatterColor);
			UnderwaterPPMid->SetScalarParameterValue(TEXT("ForwardScatterStrength"), ForwardScatterStrength);
			UnderwaterPPMid->SetScalarParameterValue(TEXT("KdDownwelling"), KdDownwelling);
			UnderwaterPPMid->SetScalarParameterValue(TEXT("WaterSurfaceZCm"), WaterSurfaceZCm);
			UnderwaterPPMid->SetScalarParameterValue(TEXT("ChromaticAberrationStrength"), ChromaticAberrationStrength);
			UnderwaterPPMid->SetScalarParameterValue(TEXT("VignetteStrength"), VignetteStrength);
			UnderwaterPPMid->SetScalarParameterValue(TEXT("SensorNoiseStrength"), SensorNoiseStrength);
			UnderwaterPPMid->SetScalarParameterValue(TEXT("BackscatterVeil"), BackscatterVeilStrength);
			UnderwaterPPMid->SetScalarParameterValue(TEXT("CausticsStrength"), CausticsStrength);
			UnderwaterPPMid->SetScalarParameterValue(TEXT("MaxEffectDistM"), 80.0f);
			UnderwaterPPMid->SetScalarParameterValue(TEXT("UnderwaterBlend"), 1.0f);

			auto EnsureBlendable = [&](FWeightedBlendables& WBList)
			{
				for (FWeightedBlendable& WB : WBList.Array)
				{
					if (WB.Object == UnderwaterPPMid)
					{
						WB.Weight = 1.0f;
						return;
					}
				}
				WBList.Array.Add(FWeightedBlendable(1.0f, UnderwaterPPMid));
			};

			auto RemoveBlendable = [&](FWeightedBlendables& WBList)
			{
				WBList.Array.RemoveAll([&](const FWeightedBlendable& WB)
				{
					return WB.Object == UnderwaterPPMid;
				});
			};

			int32 ConfiguredCameras = 0;
			for (TActorIterator<AActor> ActorIt(World); ActorIt; ++ActorIt)
			{
				TArray<USceneCaptureComponent2D*> CaptureComps;
				ActorIt->GetComponents<USceneCaptureComponent2D>(CaptureComps);
				for (USceneCaptureComponent2D* Cap : CaptureComps)
				{
					if (Cap && Cap->CaptureSource == SCS_FinalColorLDR)
					{
						if (Cap->ComponentHasTag(TEXT("MarisSkipWaterPostprocess")))
						{
							RemoveBlendable(Cap->PostProcessSettings.WeightedBlendables);
						}
						else
						{
							EnsureBlendable(Cap->PostProcessSettings.WeightedBlendables);
						}
						// The water medium owns the hue: drop foreign grade blendables.
						for (int32 bi = Cap->PostProcessSettings.WeightedBlendables.Array.Num() - 1; bi >= 0; --bi)
						{
							UObject* bo = Cap->PostProcessSettings.WeightedBlendables.Array[bi].Object;
							if (bo && bo != UnderwaterPPMid)
							{
								Cap->PostProcessSettings.WeightedBlendables.Array.RemoveAt(bi);
							}
						}
						Cap->PostProcessBlendWeight = 1.0f;
						Cap->PostProcessSettings.bOverride_VignetteIntensity = true;
						Cap->PostProcessSettings.VignetteIntensity = 0.0f;
						// Neutralize stylized baked grades: the water medium owns the hue.
						Cap->PostProcessSettings.bOverride_ColorGain = true;
						Cap->PostProcessSettings.ColorGain = FVector4(1.0f, 1.0f, 1.0f, 1.0f);
						Cap->PostProcessSettings.bOverride_ColorOffset = true;
						Cap->PostProcessSettings.ColorOffset = FVector4(0.0f, 0.0f, 0.0f, 0.0f);
						Cap->PostProcessSettings.bOverride_ColorSaturation = true;
						Cap->PostProcessSettings.ColorSaturation = FVector4(1.0f, 1.0f, 1.0f, 1.0f);
						Cap->PostProcessSettings.bOverride_ColorContrast = true;
						Cap->PostProcessSettings.ColorContrast = FVector4(1.0f, 1.0f, 1.0f, 1.0f);
						Cap->PostProcessSettings.bOverride_ColorGamma = true;
						Cap->PostProcessSettings.ColorGamma = FVector4(1.0f, 1.0f, 1.0f, 1.0f);
						Cap->PostProcessSettings.bOverride_WhiteTemp = true;
						Cap->PostProcessSettings.WhiteTemp = 6500.0f;
						Cap->PostProcessSettings.bOverride_WhiteTint = true;
						Cap->PostProcessSettings.WhiteTint = 0.0f;
						Cap->PostProcessSettings.bOverride_ColorGradingIntensity = true;
						Cap->PostProcessSettings.ColorGradingIntensity = 0.0f;
						Cap->PostProcessSettings.bOverride_ColorGradingLUT = true;
						Cap->PostProcessSettings.ColorGradingLUT = nullptr;
						{
							FLinearColor dbgExt(0, 0, 0, 0);
							UnderwaterPPMid->GetVectorParameterValue(TEXT("ExtinctionRGB"), dbgExt);
							FLinearColor dbgBs(0, 0, 0, 0);
							UnderwaterPPMid->GetVectorParameterValue(TEXT("BackscatterCoeffRGB"), dbgBs);
							FLinearColor dbgSc(0, 0, 0, 0);
							UnderwaterPPMid->GetVectorParameterValue(TEXT("ScatterColor"), dbgSc);
							FString bl;
							for (const FWeightedBlendable& WB : Cap->PostProcessSettings.WeightedBlendables.Array)
							{
								bl += FString::Printf(TEXT("[%s w=%.2f] "), WB.Object ? *WB.Object->GetName() : TEXT("null"), WB.Weight);
							}
							UE_LOG(LogTemp, Display, TEXT("MarisDbg: cap=%s mid=%s ext=(%.3f,%.3f,%.3f) bs=(%.3f,%.3f,%.3f) sc=(%.1f,%.1f,%.1f) blendables=%s"),
								*Cap->GetName(), *UnderwaterPPMid->GetName(), dbgExt.R, dbgExt.G, dbgExt.B, dbgBs.R, dbgBs.G, dbgBs.B, dbgSc.R, dbgSc.G, dbgSc.B, *bl);
						}
						++ConfiguredCameras;
					}
				}
			}
			BoundCaptureCount = ConfiguredCameras;

			if (PPV)
			{
				TargetPostProcessVolume = PPV;
				PPV->bUnbound = true;
				PPV->bEnabled = true;
				PPV->Priority = 1000.0f;
				PPV->BlendWeight = 1.0f;
				PPV->Settings.bOverride_VignetteIntensity = true;
				PPV->Settings.VignetteIntensity = 0.0f;
				PPV->Settings.bOverride_ColorGain = true;
				PPV->Settings.ColorGain = FVector4(1.0f, 1.0f, 1.0f, 1.0f);
				PPV->Settings.bOverride_ColorOffset = true;
				PPV->Settings.ColorOffset = FVector4(0.0f, 0.0f, 0.0f, 0.0f);
				PPV->Settings.bOverride_ColorSaturation = true;
				PPV->Settings.ColorSaturation = FVector4(1.0f, 1.0f, 1.0f, 1.0f);
				PPV->Settings.bOverride_ColorContrast = true;
				PPV->Settings.ColorContrast = FVector4(1.0f, 1.0f, 1.0f, 1.0f);
				PPV->Settings.bOverride_ColorGamma = true;
				PPV->Settings.ColorGamma = FVector4(1.0f, 1.0f, 1.0f, 1.0f);
				PPV->Settings.bOverride_WhiteTemp = true;
				PPV->Settings.WhiteTemp = 6500.0f;
				PPV->Settings.bOverride_WhiteTint = true;
				PPV->Settings.WhiteTint = 0.0f;
				PPV->Settings.bOverride_ColorGradingIntensity = true;
				PPV->Settings.ColorGradingIntensity = 0.0f;
				PPV->Settings.bOverride_ColorGradingLUT = true;
				PPV->Settings.ColorGradingLUT = nullptr;
				for (int32 bi = PPV->Settings.WeightedBlendables.Array.Num() - 1; bi >= 0; --bi)
				{
					UObject* bo = PPV->Settings.WeightedBlendables.Array[bi].Object;
					if (bo && bo != UnderwaterPPMid)
					{
						PPV->Settings.WeightedBlendables.Array.RemoveAt(bi);
					}
				}
				if (ConfiguredCameras == 0)
				{
					EnsureBlendable(PPV->Settings.WeightedBlendables);
				}
				else
				{
					RemoveBlendable(PPV->Settings.WeightedBlendables);
				}
			}

			UE_LOG(LogUEAcousticBridge, Log,
				TEXT("Applied BeerLambertPP (LDR SceneCaptures=%d, PPV=%s) [Ext=(%.2f,%.2f,%.2f), Scatter=(%.2f,%.2f,%.2f)]."),
				ConfiguredCameras,
				(ConfiguredCameras == 0 && PPV) ? TEXT("Active") : TEXT("BypassedForCaptures"),
				ExtinctionRGB.R, ExtinctionRGB.G, ExtinctionRGB.B,
				WaterScatterColor.R, WaterScatterColor.G, WaterScatterColor.B);
		}
	}

	if (bEnableMarineSnow && World)
	{
		UpdateMarineSnow(World->GetTimeSeconds());
	}

	// Optional optical surface binding: any level's water plane tagged "AcousticWater"
	// can reuse the generic Snell's-window / TIR material without per-map logic.
	if (!SurfaceMaterialOverride)
	{
		SurfaceMaterialOverride = LoadObject<UMaterialInterface>(nullptr,
			TEXT("/UEAcousticBridge/Materials/M_UnderwaterSurface.M_UnderwaterSurface"));
	}
	if (SurfaceMaterialOverride && World)
	{
		// Bind the generic optical surface and keep its distance-transfer params in lockstep
		// with the current clarity preset (MID per component, created once).
		auto SyncSurfaceMaterial = [&](UStaticMeshComponent* MC)
		{
			MC->SetCastShadow(false);
			MC->bAffectDistanceFieldLighting = false;
			MC->bAffectDynamicIndirectLighting = false;
			UMaterialInstanceDynamic* MID = Cast<UMaterialInstanceDynamic>(MC->GetMaterial(0));
			if (!MID || MID->Parent != SurfaceMaterialOverride)
			{
				MID = UMaterialInstanceDynamic::Create(SurfaceMaterialOverride, MC);
				MC->SetMaterial(0, MID);
			}
			if (MID)
			{
				MID->SetVectorParameterValue(TEXT("SurfExtRGB"), ExtinctionRGB);
				MID->SetVectorParameterValue(TEXT("SurfBsRGB"), BackscatterCoeffRGB);
				MID->SetVectorParameterValue(TEXT("SurfBinfRGB"), WaterScatterColor);
				MID->SetScalarParameterValue(TEXT("SnellBrightness"), 1.65f);
				MID->SetVectorParameterValue(TEXT("DeepTint"), FLinearColor(0.015f, 0.085f, 0.135f, 1.0f));
			}
		};
		bool bFoundTagged = false;
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (!It->ActorHasTag(TEXT("AcousticWater")))
			{
				continue;
			}
			bFoundTagged = true;
			TArray<UStaticMeshComponent*> MeshComps;
			It->GetComponents<UStaticMeshComponent>(MeshComps);
			for (UStaticMeshComponent* MC : MeshComps)
			{
				if (MC)
				{
					SyncSurfaceMaterial(MC);
					MC->TranslucencySortPriority = 100;
				}
			}
		}
		// Only spawn a fallback optical surface in Game worlds that lack an AcousticWater plane.
		if (!bFoundTagged && !OpticalSurfaceActor && World->IsGameWorld())
		{
			FActorSpawnParameters SP;
			SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			AStaticMeshActor* Plane = World->SpawnActor<AStaticMeshActor>(
				AStaticMeshActor::StaticClass(),
				FTransform(FRotator::ZeroRotator, FVector(0.0f, 0.0f, WaterSurfaceZCm + 80.0f), FVector(400.0f, 400.0f, 1.0f)),
				SP);
			if (Plane)
			{
				UStaticMeshComponent* MC = Plane->GetStaticMeshComponent();
				if (MC)
				{
					UStaticMesh* PlaneMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane"));
					if (PlaneMesh)
					{
						MC->SetStaticMesh(PlaneMesh);
					}
					SyncSurfaceMaterial(MC);
					MC->SetCollisionEnabled(ECollisionEnabled::NoCollision);
					MC->SetCastShadow(false);
					MC->TranslucencySortPriority = 100;
					UE_LOG(LogTemp, Display, TEXT("MarisWater: optical surface spawned, mesh=%d taggedActor=%d"),
						PlaneMesh ? 1 : 0, bFoundTagged ? 1 : 0);
				}
				Plane->Tags.Add(TEXT("AcousticWater"));
				Plane->Tags.Add(TEXT("AcousticIgnore"));
				OpticalSurfaceActor = Plane;
			}
		}
	}
}

void AAcousticWaterEnvironment::UpdateMarineSnow(double SimTimeSec)
{
	if (!MarineSnowISM)
	{
		return;
	}
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	if (!MarineSnowISM->GetStaticMesh())
	{
		if (UStaticMesh* SphereMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere")))
		{
			MarineSnowISM->SetStaticMesh(SphereMesh);
		}
	}
	if (!MarineSnowMid)
	{
		UMaterialInterface* ParticleMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/UEAcousticBridge/Materials/M_UnderwaterParticle.M_UnderwaterParticle"));
		if (!ParticleMat)
		{
			ParticleMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
		}
		if (ParticleMat)
		{
			MarineSnowMid = UMaterialInstanceDynamic::Create(ParticleMat, this);
			MarineSnowISM->SetMaterial(0, MarineSnowMid);
		}
	}
	if (MarineSnowMid)
	{
		// Bright floc albedo: particles stay dark in shadow and ignite inside light shafts
		const FLinearColor FlocColor(0.62f, 0.66f, 0.63f, 1.0f);
		MarineSnowMid->SetVectorParameterValue(TEXT("ParticleColor"), FlocColor);
		MarineSnowMid->SetVectorParameterValue(TEXT("Color"), FlocColor);
		MarineSnowMid->SetScalarParameterValue(TEXT("Opacity"), FMath::Clamp(0.20f + 0.30f * MarineSnowDensity, 0.08f, 0.50f));
	}

	const int32 ActiveCount = FMath::Clamp(FMath::RoundToInt(180.0f * FMath::Clamp(MarineSnowDensity, 0.0f, 1.0f)), 0, 180);
	FVector FocusCenterCm(0.0, 0.0, -260.0);
	if (TActorIterator<APawn> PawnIt(World); PawnIt)
	{
		FocusCenterCm = PawnIt->GetActorLocation() + PawnIt->GetActorForwardVector() * 260.0;
	}

	MarineSnowISM->ClearInstances();
	if (ActiveCount <= 0)
	{
		MarineSnowISM->SetVisibility(false);
		return;
	}
	MarineSnowISM->SetVisibility(true);

	TArray<FTransform> Transforms;
	Transforms.Reserve(ActiveCount);
	for (int32 i = 0; i < ActiveCount; ++i)
	{
		const uint32 H1 = HashCombine(static_cast<uint32>(i), 0x9E3779B9u);
		const uint32 H2 = HashCombine(H1, 0x85EBCA6Bu);
		const uint32 H3 = HashCombine(H2, 0xC2B2AE35u);
		const float U = static_cast<float>(H1 & 0xFFFFu) / 65535.0f;
		const float V = static_cast<float>(H2 & 0xFFFFu) / 65535.0f;
		const float W = static_cast<float>(H3 & 0xFFFFu) / 65535.0f;

		const double DriftX = FMath::Sin(SimTimeSec * 0.45 + i * 0.7) * 18.0;
		const double DriftY = FMath::Cos(SimTimeSec * 0.35 + i * 1.1) * 18.0;
		const double SinkZ = FMath::Fmod(SimTimeSec * (12.0 + 18.0 * U) + W * 460.0, 460.0);

		const FVector LocCm(
			FocusCenterCm.X + (U - 0.5) * 650.0 + DriftX,
			FocusCenterCm.Y + (V - 0.5) * 650.0 + DriftY,
			FocusCenterCm.Z + 230.0 - SinkZ);
		// Multi-scale size distribution: fine suspended dust + a few larger flocs
		const float SizeU = ((H3 >> 16) & 0xFFFFu) / 65535.0f;
		const float Scale = ((i % 5) == 0)
			? (0.026f + 0.024f * SizeU)   // ~2.6-5 cm floc aggregates (20%)
			: (0.006f + 0.008f * SizeU);  // ~0.6-1.4 cm fine dust (80%)
		Transforms.Add(FTransform(FRotator::ZeroRotator, LocCm, FVector(Scale)));
	}
	MarineSnowISM->AddInstances(Transforms, /*bShouldReturnIndices=*/false, /*bWorldSpace=*/true);
}

bool AAcousticWaterEnvironment::ApplyEnvironmentToWorld(double SimTimeSec)
{
	ApplyOpticalParameters();

	UWorld* World = GetWorld();
	if (!World)
	{
		return false;
	}
	// Generic spectral calibration: strongly tinted fixtures baked into level assets would
	// double-tint the medium (fluorescent-green foreground). Converge saturated fixture
	// colours toward neutral (idempotent: neutral lights are left alone), preserving
	// max-channel intensity; the water model owns the hue. Runs each apply because level
	// light rigs may spawn after the water environment.
	for (TObjectIterator<ULightComponent> It; It; ++It)
	{
		ULightComponent* LC = *It;
		if (!LC || LC->GetWorld() != World || !LC->IsRegistered())
		{
			continue;
		}
		const FLinearColor C = LC->GetLightColor();
		const float Mx = FMath::Max3(C.R, C.G, C.B);
		const float Mn = FMath::Min3(C.R, C.G, C.B);
		if (Mx > 1e-3f && Mx / FMath::Max(Mn, 1e-3f) > 1.15f)
		{
			LC->SetLightColor(FMath::Lerp(C, FLinearColor(Mx, Mx, Mx, 1.0f), 0.9f));
		}
	}
	UAcousticWorldSubsystem* Sub = World->GetSubsystem<UAcousticWorldSubsystem>();
	if (!Sub)
	{
		return false;
	}

	TArray<float> Depths;
	TArray<float> Speeds;
	if (SSPProfile.Num() >= 2)
	{
		Depths.Reserve(SSPProfile.Num());
		Speeds.Reserve(SSPProfile.Num());
		for (const FAcousticSSPSample& S : SSPProfile)
		{
			Depths.Add(S.DepthM);
			Speeds.Add(S.SoundSpeedMps);
		}
	}

	AcousticSSPProfile Ssp{};
	Ssp.depths_m = (Depths.Num() >= 2) ? Depths.GetData() : nullptr;
	Ssp.sound_speeds_mps = (Speeds.Num() >= 2) ? Speeds.GetData() : nullptr;
	Ssp.num_samples = (Depths.Num() >= 2) ? static_cast<uint32>(Depths.Num()) : 0u;
	Ssp.temperature_c = TemperatureC;
	Ssp.salinity_psu = SalinityPsu;
	Ssp.turbidity_backscatter = ComputeAcousticTurbidity();
	Ssp.sea_state = SeaState;

	AcousticWaterSurfaceDesc Water{};
	Water.enabled = bEnableDynamicWaveSurface ? 1u : 0u;
	Water.mean_z_m = WaterSurfaceZCm * 0.01f;
	Water.hf_world_origin_xy[0] = -0.5f * FMath::Max(10.0f, static_cast<float>(WaveDomainExtentM.X));
	Water.hf_world_origin_xy[1] = -0.5f * FMath::Max(10.0f, static_cast<float>(WaveDomainExtentM.Y));
	Water.hf_world_extent_xy[0] = FMath::Max(10.0f, static_cast<float>(WaveDomainExtentM.X));
	Water.hf_world_extent_xy[1] = FMath::Max(10.0f, static_cast<float>(WaveDomainExtentM.Y));
	Water.wave_amplitude_m = WaveAmplitudeM;
	Water.wave_wind_speed_mps = WaveWindSpeedMps;
	Water.sim_time_sec = SimTimeSec;

	return Sub->SetEnvironment(Ssp, &Water);
}

#if WITH_EDITOR
void AAcousticWaterEnvironment::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);
	const FName PropName = PropertyChangedEvent.Property ? PropertyChangedEvent.Property->GetFName() : NAME_None;
	if (PropName == GET_MEMBER_NAME_CHECKED(AAcousticWaterEnvironment, ClarityPreset) &&
		ClarityPreset != EAcousticWaterClarityPreset::Custom)
	{
		ApplyClarityPreset(ClarityPreset);
	}
	ApplyOpticalParameters();
}
#endif
