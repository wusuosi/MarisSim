#include "MarisMainMenuSceneActor.h"
#include "Components/PointLightComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/ConstructorHelpers.h"

AMarisMainMenuSceneActor::AMarisMainMenuSceneActor()
{
	PrimaryActorTick.bCanEverTick = true;

	SceneRoot = CreateDefaultSubobject<USceneComponent>(TEXT("SceneRoot"));
	SetRootComponent(SceneRoot);

	RovPivot = CreateDefaultSubobject<USceneComponent>(TEXT("RovPivot"));
	RovPivot->SetupAttachment(SceneRoot);
	RovPivot->SetRelativeLocation(RovBaseLocationCm);
	RovPivot->SetRelativeRotation(FRotator(-4.0f, -142.0f, 0.0f));
}

void AMarisMainMenuSceneActor::BeginPlay()
{
	Super::BeginPlay();
	BuildDiorama();
}

UStaticMeshComponent* AMarisMainMenuSceneActor::SpawnShape(
	const FName& Name,
	USceneComponent* Parent,
	const TCHAR* ShapeAssetPath,
	const FVector& RelLocCm,
	const FRotator& RelRot,
	const FVector& Scale3D,
	const FLinearColor& Color,
	float Roughness,
	float Metallic)
{
	UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, ShapeAssetPath);
	if (!Mesh || !Parent)
	{
		return nullptr;
	}
	UStaticMeshComponent* Comp = NewObject<UStaticMeshComponent>(this, Name);
	Comp->SetupAttachment(Parent);
	Comp->SetStaticMesh(Mesh);
	Comp->SetRelativeLocation(RelLocCm);
	Comp->SetRelativeRotation(RelRot);
	Comp->SetRelativeScale3D(Scale3D);
	Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Comp->RegisterComponent();

	UMaterial* BaseMat = LoadObject<UMaterial>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	if (BaseMat)
	{
		UMaterialInstanceDynamic* DynMat = UMaterialInstanceDynamic::Create(BaseMat, Comp);
		DynMat->SetVectorParameterValue(TEXT("Color"), Color);
		Comp->SetMaterial(0, DynMat);
	}
	(void)Roughness;
	(void)Metallic;
	return Comp;
}

void AMarisMainMenuSceneActor::BuildDiorama()
{
	if (bBuilt)
	{
		return;
	}
	bBuilt = true;

	const TCHAR* CubePath = TEXT("/Engine/BasicShapes/Cube.Cube");
	const TCHAR* CylPath = TEXT("/Engine/BasicShapes/Cylinder.Cylinder");
	const TCHAR* SpherePath = TEXT("/Engine/BasicShapes/Sphere.Sphere");

	// Seabed plane
	SpawnShape(TEXT("SeabedFloor"), SceneRoot, CubePath,
		FVector(600.0, 0.0, -560.0), FRotator::ZeroRotator, FVector(45.0f, 45.0f, 0.5f),
		FLinearColor(0.035f, 0.075f, 0.095f, 1.0f), 0.9f);

	// Subsea steel pipeline & flanges across lower right foreground
	SpawnShape(TEXT("PipelineMain"), SceneRoot, CylPath,
		FVector(520.0, 140.0, -475.0), FRotator(90.0f, 22.0f, 0.0f), FVector(0.55f, 0.55f, 18.0f),
		FLinearColor(0.08f, 0.14f, 0.17f, 1.0f), 0.45f, 0.8f);
	SpawnShape(TEXT("PipelineFlange1"), SceneRoot, CylPath,
		FVector(430.0, 105.0, -475.0), FRotator(90.0f, 22.0f, 0.0f), FVector(0.78f, 0.78f, 0.25f),
		FLinearColor(0.11f, 0.18f, 0.22f, 1.0f), 0.35f, 0.85f);
	SpawnShape(TEXT("PipelineFlange2"), SceneRoot, CylPath,
		FVector(620.0, 182.0, -475.0), FRotator(90.0f, 22.0f, 0.0f), FVector(0.78f, 0.78f, 0.25f),
		FLinearColor(0.11f, 0.18f, 0.22f, 1.0f), 0.35f, 0.85f);

	// Seabed rocky silhouettes
	const FVector RockLocs[] = {
		FVector(780.0, -280.0, -500.0),
		FVector(920.0, 320.0, -480.0),
		FVector(500.0, -340.0, -520.0),
		FVector(1080.0, 40.0, -460.0),
		FVector(680.0, 440.0, -510.0)
	};
	const FVector RockScales[] = {
		FVector(3.8f, 2.9f, 2.2f),
		FVector(4.6f, 3.4f, 3.1f),
		FVector(2.8f, 2.2f, 1.6f),
		FVector(5.4f, 4.1f, 3.8f),
		FVector(3.2f, 3.0f, 2.1f)
	};
	for (int32 i = 0; i < UE_ARRAY_COUNT(RockLocs); ++i)
	{
		SpawnShape(*FString::Printf(TEXT("Rock_%d"), i), SceneRoot, SpherePath,
			RockLocs[i], FRotator(5.0f * i, 37.0f * i, 0.0f), RockScales[i],
			FLinearColor(0.028f, 0.055f, 0.072f, 1.0f), 0.85f);
	}

	// BlueROV2 silhouette built cleanly on RovPivot
	const FLinearColor RovYellow(0.78f, 0.65f, 0.08f, 1.0f);
	const FLinearColor RovFrame(0.05f, 0.06f, 0.07f, 1.0f);
	SpawnShape(TEXT("RovFrameBase"), RovPivot, CubePath,
		FVector(0.0, 0.0, 0.0), FRotator::ZeroRotator, FVector(0.52f, 0.38f, 0.24f), RovFrame, 0.5f);
	SpawnShape(TEXT("RovFloatLeft"), RovPivot, CubePath,
		FVector(0.0, -13.0, 12.0), FRotator::ZeroRotator, FVector(0.46f, 0.11f, 0.10f), RovYellow, 0.35f);
	SpawnShape(TEXT("RovFloatRight"), RovPivot, CubePath,
		FVector(0.0, 13.0, 12.0), FRotator::ZeroRotator, FVector(0.46f, 0.11f, 0.10f), RovYellow, 0.35f);
	SpawnShape(TEXT("RovEnclMain"), RovPivot, CylPath,
		FVector(2.0, 0.0, 3.0), FRotator(90.0f, 0.0f, 0.0f), FVector(0.11f, 0.11f, 0.34f), RovFrame, 0.3f);
	SpawnShape(TEXT("RovDome"), RovPivot, SpherePath,
		FVector(20.0, 0.0, 3.0), FRotator::ZeroRotator, FVector(0.11f, 0.11f, 0.11f),
		FLinearColor(0.08f, 0.22f, 0.28f, 1.0f), 0.1f);

	// Dual volumetric LED spotlights on the ROV silhouette
	for (int32 Side : { -1, 1 })
	{
		USpotLightComponent* Spot = NewObject<USpotLightComponent>(this, *FString::Printf(TEXT("RovLed_%d"), Side));
		Spot->SetupAttachment(RovPivot);
		Spot->SetRelativeLocation(FVector(28.0, Side * 13.0, -2.0));
		Spot->SetRelativeRotation(FRotator(-8.0f, 0.0f, 0.0f));
		Spot->SetIntensity(36000.0f);
		Spot->SetAttenuationRadius(1800.0f);
		Spot->SetOuterConeAngle(36.0f);
		Spot->SetInnerConeAngle(16.0f);
		Spot->SetLightColor(FLinearColor(0.65f, 0.96f, 1.0f));
		Spot->SetVolumetricScatteringIntensity(5.5f);
		Spot->RegisterComponent();
	}

	// Overhead cyan sun shaft spotlight casting deep-sea god rays
	USpotLightComponent* GodRay = NewObject<USpotLightComponent>(this, TEXT("DeepSeaGodRay"));
	GodRay->SetupAttachment(SceneRoot);
	GodRay->SetRelativeLocation(FVector(520.0, 100.0, 380.0));
	GodRay->SetRelativeRotation(FRotator(-80.0f, 0.0f, 0.0f));
	GodRay->SetIntensity(140000.0f);
	GodRay->SetAttenuationRadius(2400.0f);
	GodRay->SetOuterConeAngle(48.0f);
	GodRay->SetInnerConeAngle(18.0f);
	GodRay->SetLightColor(FLinearColor(0.18f, 0.82f, 0.95f));
	GodRay->SetVolumetricScatteringIntensity(7.5f);
	GodRay->RegisterComponent();
}

void AMarisMainMenuSceneActor::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!RovPivot || !GetWorld())
	{
		return;
	}
	const float T = static_cast<float>(GetWorld()->GetTimeSeconds());
	const float BobZ = FMath::Sin(T * 1.15f) * 8.0f;
	const float SwayY = FMath::Cos(T * 0.65f) * 5.0f;
	RovPivot->SetRelativeLocation(RovBaseLocationCm + FVector(0.0f, SwayY, BobZ));
	RovPivot->SetRelativeRotation(FRotator(-4.0f + FMath::Sin(T * 0.8f) * 1.8f, -142.0f + FMath::Sin(T * 0.45f) * 3.5f, FMath::Cos(T * 0.9f) * 1.4f));
}
