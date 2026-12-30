#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Pawn.h"
#include "MarisInteractivePawn.generated.h"

class UCameraComponent;
class USphereComponent;
class USpotLightComponent;
class UMarisFrontendSubsystem;

/**
 * Lightweight interactive underwater explorer pawn for standalone Style A gameplay mode.
 */
UCLASS()
class MARISSIMFRONTEND_API AMarisInteractivePawn : public APawn
{
	GENERATED_BODY()

public:
	AMarisInteractivePawn();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaTime) override;

	void SetFrontendSubsystem(UMarisFrontendSubsystem* InSubsystem);
	void SetLedEnabled(bool bEnable);
	bool IsLedEnabled() const { return bLedsEnabled; }
	void SetSpawnTransform(const FVector& LocationCm, const FRotator& Rotation);
	void ResetToSpawn();

	float GetDepthMeters() const;
	float GetHeadingDegrees() const;
	float GetSpeedMps() const { return CurrentSpeedMps; }

private:
	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USphereComponent> CollisionSphere = nullptr;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UCameraComponent> Camera = nullptr;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USpotLightComponent> LeftLed = nullptr;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USpotLightComponent> RightLed = nullptr;

	TWeakObjectPtr<UMarisFrontendSubsystem> FrontendSubsystem;
	FVector SpawnLocationCm = FVector(-420.0, 0.0, -250.0);
	FRotator SpawnRotation = FRotator::ZeroRotator;
	FVector VelocityCm = FVector::ZeroVector;
	float CurrentSpeedMps = 0.0f;
	bool bLedsEnabled = true;
};
