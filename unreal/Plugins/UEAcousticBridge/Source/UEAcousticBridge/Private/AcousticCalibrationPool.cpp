#include "AcousticCalibrationPool.h"
#include "AcousticPhysicalMaterial.h"
#include "AcousticWaterEnvironment.h"
#include "AcousticWorldSubsystem.h"
#include "UEAcousticBridgeModule.h"
#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/ExponentialHeightFog.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Engine/Texture2D.h"
#include "EngineUtils.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"

namespace
{
// Linear RGBA8 CPU-readable data; the extractor consumes mip zero directly.
UTexture2D* MakePoolTexture(bool bNormal, bool bRust)
{
	constexpr int32 Size = 64;
	UTexture2D* Texture = UTexture2D::CreateTransient(Size, Size, PF_R8G8B8A8);
	if (!Texture) return nullptr;
	Texture->SRGB = false;
	Texture->NeverStream = true;
	Texture->Filter = TF_Bilinear;
	FTexture2DMipMap& Mip = Texture->GetPlatformData()->Mips[0];
	uint8* Pixels = static_cast<uint8*>(Mip.BulkData.Lock(LOCK_READ_WRITE));
	FRandomStream Random(bRust ? 47 : 23);
	for (int32 Y = 0; Y < Size; ++Y)
	{
		for (int32 X = 0; X < Size; ++X)
		{
			const float Noise = Random.FRand();
			const float Patch = 0.5f + 0.5f * FMath::Sin(X * 0.31f) * FMath::Cos(Y * 0.23f);
			const FVector Normal = FVector((Noise - 0.5f) * 0.35f, (Patch - 0.5f) * 0.35f, 1.0f).GetSafeNormal();
			const uint8 Value = static_cast<uint8>(255.0f * (bRust ? 0.3f + 0.6f * Patch : 0.6f + 0.35f * Noise));
			const int32 I = (Y * Size + X) * 4;
			Pixels[I] = bNormal ? static_cast<uint8>((Normal.X * 0.5f + 0.5f) * 255) : Value;
			Pixels[I+1] = bNormal ? static_cast<uint8>((Normal.Y * 0.5f + 0.5f) * 255) : Value;
			Pixels[I+2] = bNormal ? static_cast<uint8>((Normal.Z * 0.5f + 0.5f) * 255) : Value;
			Pixels[I+3] = 255;
		}
	}
	Mip.BulkData.Unlock();
	Texture->UpdateResource();
	return Texture;
}
}

AAcousticCalibrationPool::AAcousticCalibrationPool()
{
	PrimaryActorTick.bCanEverTick = false;

	PoolRoot = CreateDefaultSubobject<USceneComponent>(TEXT("PoolRoot"));
	SetRootComponent(PoolRoot);

	FrontLight = CreateDefaultSubobject<UPointLightComponent>(TEXT("FrontPoolLight"));
	FrontLight->SetupAttachment(PoolRoot);
	FrontLight->SetRelativeLocation(FVector(-250.0, 0.0, -100.0));
	FrontLight->SetIntensity(1.2f);
	FrontLight->SetAttenuationRadius(2200.0f);
	FrontLight->SetLightColor(FLinearColor(0.75f, 0.92f, 1.0f));
	FrontLight->bUseInverseSquaredFalloff = false;

	BackLight = CreateDefaultSubobject<UPointLightComponent>(TEXT("BackPoolLight"));
	BackLight->SetupAttachment(PoolRoot);
	BackLight->SetRelativeLocation(FVector(350.0, 0.0, -100.0));
	BackLight->SetIntensity(1.1f);
	BackLight->SetAttenuationRadius(2200.0f);
	BackLight->SetLightColor(FLinearColor(0.80f, 0.95f, 1.0f));
	BackLight->bUseInverseSquaredFalloff = false;
}

void AAcousticCalibrationPool::BeginPlay()
{
	Super::BeginPlay();
	BuildPoolGeometry();
}

UStaticMeshComponent* AAcousticCalibrationPool::AddShapeComponent(
	const FName& CompName,
	UStaticMesh* Mesh,
	const FVector& RelLocationCm,
	const FRotator& RelRotation,
	const FVector& Scale3D,
	const FLinearColor& VisualColor,
	EAcousticMaterialPreset Preset,
	int32 SemanticOverride)
{
	if (!Mesh)
	{
		return nullptr;
	}

	UStaticMeshComponent* Comp = NewObject<UStaticMeshComponent>(this, CompName);
	if (!Comp)
	{
		return nullptr;
	}

	Comp->SetStaticMesh(Mesh);
	Comp->SetupAttachment(PoolRoot);
	Comp->SetRelativeLocation(RelLocationCm);
	Comp->SetRelativeRotation(RelRotation);
	Comp->SetRelativeScale3D(Scale3D);
	Comp->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	Comp->SetCollisionProfileName(TEXT("BlockAll"));

	if (UMaterialInterface* BaseMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial")))
	{
		if (UMaterialInstanceDynamic* DynMat = UMaterialInstanceDynamic::Create(BaseMat, this))
		{
			DynMat->SetVectorParameterValue(TEXT("Color"), VisualColor);
			DynMat->SetVectorParameterValue(TEXT("BaseColor"), VisualColor);
			Comp->SetMaterial(0, DynMat);
		}
	}

	UAcousticPhysicalMaterial* PhysMat = NewObject<UAcousticPhysicalMaterial>(this);
	if (PhysMat)
	{
		PhysMat->ApplyPreset(Preset);
		if (SemanticOverride > 0)
		{
			PhysMat->SemanticId = SemanticOverride;
		}
		OwnedMaterials.Add(PhysMat);
		Comp->SetPhysMaterialOverride(PhysMat);
	}

	Comp->RegisterComponent();
	PoolMeshes.Add(Comp);
	return Comp;
}

void AAcousticCalibrationPool::BuildPoolGeometry()
{
	if (bPoolBuilt)
	{
		return;
	}
	bPoolBuilt = true;

	UStaticMesh* CubeMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	UStaticMesh* CylMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	UStaticMesh* SphereMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere"));

	if (PoolPreset == EAcousticCalibrationPoolPreset::LabGlassTank6x3)
	{
		// Clear internal volume: 600 x 300 x 200 cm, waterline at local Z=0.
		const auto Shape = [&](const FName Name, UStaticMesh* Mesh, FVector Position, FVector Scale,
			FLinearColor Color, EAcousticMaterialPreset Preset, FRotator Rotation = FRotator::ZeroRotator)
		{
			return AddShapeComponent(Name, Mesh, Position, Rotation, Scale, Color, Preset);
		};
		const FLinearColor GlassColor(0.62f, 0.85f, 0.88f);
		for (int32 Sign : {-1, 1})
		{
			Shape(*FString::Printf(TEXT("GlassEnd%d"), Sign), CubeMesh, FVector(Sign * 301, 0, -100), FVector(0.02, 3.04, 2), GlassColor, EAcousticMaterialPreset::Glass);
			Shape(*FString::Printf(TEXT("GlassSide%d"), Sign), CubeMesh, FVector(0, Sign * 151, -100), FVector(6, 0.02, 2), GlassColor, EAcousticMaterialPreset::Glass);
		}
		Shape(TEXT("LabFloor"), CubeMesh, FVector(0, 0, -205), FVector(6.04, 3.04, 0.1), FLinearColor(0.2f, 0.2f, 0.2f), EAcousticMaterialPreset::Concrete);
		const auto TextureSurface = [&](bool bRust)
		{
			UAcousticPhysicalMaterial* Material = OwnedMaterials.Last();
			Material->bAutoExtractFromVisualPBR = false;
			Material->AcousticNormalMap = MakePoolTexture(true, bRust);
			Material->AcousticRoughnessMap = MakePoolTexture(false, bRust);
			if (bRust) Material->AcousticImpedanceMap = MakePoolTexture(false, true);
		};
		// 1 m tiles, 4 mm recessed joints; top surface is exactly Z=-200 cm.
		for (int32 X = 0; X < 6; ++X)
		for (int32 Y = 0; Y < 3; ++Y)
		{
			if (Shape(*FString::Printf(TEXT("RubberTile%d_%d"), X, Y), CubeMesh,
				FVector(-250 + X * 100, -100 + Y * 100, -201), FVector(0.996, 0.996, 0.02),
				FLinearColor(0.015f, 0.018f, 0.02f), EAcousticMaterialPreset::Rubber)) TextureSurface(false);
		}
		if (Shape(TEXT("RoughConcreteBlock"), CubeMesh, FVector(80, -90, -175), FVector(0.5, 0.5, 0.5), FLinearColor(0.4f, 0.42f, 0.4f), EAcousticMaterialPreset::Concrete))
		{
			TextureSurface(false);
			// Rough control relative to the centrally maintained concrete preset.
			OwnedMaterials.Last()->RoughnessRmsM *= 2.0f;
		}
		if (Shape(TEXT("RustedSteelPipe"), CylMesh, FVector(80, 0, -180), FVector(0.4, 0.4, 1.2), FLinearColor(0.42f, 0.16f, 0.05f), EAcousticMaterialPreset::Steel, FRotator(90, 0, 0))) TextureSurface(true);
		if (Shape(TEXT("SmoothSteelSphere"), SphereMesh, FVector(80, 90, -175), FVector(0.5), FLinearColor(0.7f, 0.73f, 0.76f), EAcousticMaterialPreset::Steel))
		{
			OwnedMaterials.Last()->bAutoExtractFromVisualPBR = false;
			OwnedMaterials.Last()->RoughnessRmsM *= 0.05f;
		}
		FrontLight->SetRelativeLocation(FVector(-200, 0, -50));
		BackLight->SetRelativeLocation(FVector(200, 0, -50));
	}
	else
	{
	// 1) Tank concrete basin + indoor ceiling baffle (blocks external sun glare so underwater fog/colors read accurately)
	AddShapeComponent(TEXT("TankFloor"),     CubeMesh, FVector(0.0, 0.0, -520.0),    FRotator::ZeroRotator, FVector(16.0, 12.0, 0.4), FLinearColor(0.38f, 0.42f, 0.45f), EAcousticMaterialPreset::Concrete);
	AddShapeComponent(TEXT("TankCeiling"),   CubeMesh, FVector(0.0, 0.0,  120.0),    FRotator::ZeroRotator, FVector(16.8, 12.8, 0.4), FLinearColor(0.10f, 0.14f, 0.18f), EAcousticMaterialPreset::Concrete);
	AddShapeComponent(TEXT("WallBackPosX"),  CubeMesh, FVector(820.0, 0.0, -200.0),  FRotator::ZeroRotator, FVector(0.4, 12.8, 6.0),  FLinearColor(0.45f, 0.50f, 0.54f), EAcousticMaterialPreset::Concrete);
	AddShapeComponent(TEXT("WallFrontNegX"), CubeMesh, FVector(-820.0, 0.0, -200.0), FRotator::ZeroRotator, FVector(0.4, 12.8, 6.0),  FLinearColor(0.45f, 0.50f, 0.54f), EAcousticMaterialPreset::Concrete);
	AddShapeComponent(TEXT("WallRightPosY"), CubeMesh, FVector(0.0, 620.0, -200.0),  FRotator::ZeroRotator, FVector(16.0, 0.4, 6.0),  FLinearColor(0.45f, 0.50f, 0.54f), EAcousticMaterialPreset::Concrete);
	AddShapeComponent(TEXT("WallLeftNegY"),  CubeMesh, FVector(0.0, -620.0, -200.0), FRotator::ZeroRotator, FVector(16.0, 0.4, 6.0),  FLinearColor(0.45f, 0.50f, 0.54f), EAcousticMaterialPreset::Concrete);

	// 2) Six Material Comparison Swatches along X = +6.2m, Y in [-4.25m .. +4.25m], Z = -3.6m
	struct FSwatchSpec
	{
		const TCHAR* Name;
		double YCm;
		FLinearColor Color;
		EAcousticMaterialPreset Preset;
	};
	const FSwatchSpec Swatches[6] = {
		{ TEXT("SwatchSteel"),    -425.0, FLinearColor(0.75f, 0.85f, 0.95f), EAcousticMaterialPreset::Steel    },
		{ TEXT("SwatchRock"),     -255.0, FLinearColor(0.46f, 0.40f, 0.34f), EAcousticMaterialPreset::Rock     },
		{ TEXT("SwatchConcrete"),  -85.0, FLinearColor(0.62f, 0.65f, 0.68f), EAcousticMaterialPreset::Concrete },
		{ TEXT("SwatchSand"),       85.0, FLinearColor(0.84f, 0.72f, 0.42f), EAcousticMaterialPreset::Sand     },
		{ TEXT("SwatchWood"),      255.0, FLinearColor(0.52f, 0.28f, 0.12f), EAcousticMaterialPreset::Wood     },
		{ TEXT("SwatchRubber"),    425.0, FLinearColor(0.08f, 0.09f, 0.11f), EAcousticMaterialPreset::Rubber   },
	};
	for (const FSwatchSpec& S : Swatches)
	{
		AddShapeComponent(S.Name, CubeMesh, FVector(620.0, S.YCm, -360.0), FRotator::ZeroRotator, FVector(0.45, 1.30, 2.0), S.Color, S.Preset);
	}

	// 3) Canonical Geometric Sonar Calibration Targets
	// 3a) Vertical Steel Cylinder Pipe (casts long shadow across floor & back wall)
	AddShapeComponent(TEXT("TargetVertPipe"), CylMesh, FVector(320.0, -200.0, -350.0), FRotator::ZeroRotator, FVector(0.55, 0.55, 3.0), FLinearColor(0.92f, 0.42f, 0.10f), EAcousticMaterialPreset::Steel);

	// 3b) Floating Calibration Sphere (bright specular return + circular shadow)
	AddShapeComponent(TEXT("TargetSphere"), SphereMesh, FVector(320.0, 0.0, -280.0), FRotator::ZeroRotator, FVector(0.90, 0.90, 0.90), FLinearColor(0.95f, 0.82f, 0.15f), EAcousticMaterialPreset::Steel);

	// 3c) 90-deg Steel Dihedral Corner Reflector opening toward -X, vertex near (364, 210, -400) cm
	AddShapeComponent(TEXT("TargetDihedralA"), CubeMesh, FVector(332.0, 178.0, -400.0), FRotator(0.0f, -45.0f, 0.0f), FVector(0.12, 0.90, 2.0), FLinearColor(0.12f, 0.86f, 0.86f), EAcousticMaterialPreset::Steel);
	AddShapeComponent(TEXT("TargetDihedralB"), CubeMesh, FVector(332.0, 242.0, -400.0), FRotator(0.0f,  45.0f, 0.0f), FVector(0.12, 0.90, 2.0), FLinearColor(0.12f, 0.86f, 0.86f), EAcousticMaterialPreset::Steel);

	// 3d) Horizontal Seabed Steel Pipeline along Y axis resting on Z=-5.0m floor
	AddShapeComponent(TEXT("TargetSeabedPipeline"), CylMesh, FVector(120.0, 0.0, -478.0), FRotator(0.0f, 0.0f, 90.0f), FVector(0.44, 0.44, 6.0), FLinearColor(0.86f, 0.24f, 0.56f), EAcousticMaterialPreset::Steel);

	}

	// 4) Ensure ExponentialHeightFog and AAcousticWaterEnvironment exist & synchronize world
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	AExponentialHeightFog* FogActor = nullptr;
	if (TActorIterator<AExponentialHeightFog> FogIt(World); FogIt)
	{
		FogActor = *FogIt;
	}
	if (!FogActor)
	{
		FActorSpawnParameters FogSpawn;
		FogSpawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		FogActor = World->SpawnActor<AExponentialHeightFog>(FVector::ZeroVector, FRotator::ZeroRotator, FogSpawn);
	}

	AAcousticWaterEnvironment* WaterEnv = nullptr;
	if (TActorIterator<AAcousticWaterEnvironment> EnvIt(World); EnvIt)
	{
		WaterEnv = *EnvIt;
	}
	if (!WaterEnv)
	{
		FActorSpawnParameters EnvSpawn;
		EnvSpawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		WaterEnv = World->SpawnActor<AAcousticWaterEnvironment>(FVector::ZeroVector, FRotator::ZeroRotator, EnvSpawn);
	}

	if (WaterEnv)
	{
		WaterEnv->TargetHeightFog = FogActor;
		WaterEnv->WaterSurfaceZCm = static_cast<float>(GetActorLocation().Z);
		WaterEnv->ApplyClarityPreset(EAcousticWaterClarityPreset::PoolClear);
		WaterEnv->ApplyEnvironmentToWorld(World->GetTimeSeconds());
		LinkedWaterEnv = WaterEnv;
	}

	if (UAcousticWorldSubsystem* Sub = World->GetSubsystem<UAcousticWorldSubsystem>())
	{
		Sub->SyncWorldGeometryIfNeeded(nullptr, true);
		Sub->ApplyWorldWaterEnvironmentIfPresent();
	}

	UE_LOG(LogUEAcousticBridge, Log,
		TEXT("AAcousticCalibrationPool built preset %d (%d meshes) at (%.1f, %.1f, %.1f) cm"),
		static_cast<int32>(PoolPreset), PoolMeshes.Num(), GetActorLocation().X, GetActorLocation().Y, GetActorLocation().Z);
}
