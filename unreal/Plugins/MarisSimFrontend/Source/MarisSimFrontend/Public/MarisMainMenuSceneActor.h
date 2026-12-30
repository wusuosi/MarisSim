#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "MarisMainMenuSceneActor.generated.h"

class UStaticMeshComponent;
class USceneComponent;
class USpotLightComponent;

/**
 * Procedural deep-sea diorama actor for L_MainMenu (seabed rocks, pipeline, and hovering BlueROV2 silhouette).
 */
UCLASS()
class MARISSIMFRONTEND_API AMarisMainMenuSceneActor : public AActor
{
	GENERATED_BODY()

public:
	AMarisMainMenuSceneActor();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaTime) override;

private:
	void BuildDiorama();
	UStaticMeshComponent* SpawnShape(
		const FName& Name,
		USceneComponent* Parent,
		const TCHAR* ShapeAssetPath,
		const FVector& RelLocCm,
		const FRotator& RelRot,
		const FVector& Scale3D,
		const FLinearColor& Color,
		float Roughness,
		float Metallic = 0.0f);

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USceneComponent> SceneRoot = nullptr;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USceneComponent> RovPivot = nullptr;

	FVector RovBaseLocationCm = FVector(380.0, 120.0, -340.0);
	bool bBuilt = false;
};
