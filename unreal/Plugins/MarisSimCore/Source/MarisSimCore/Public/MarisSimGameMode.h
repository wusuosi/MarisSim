#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "MarisSimGameMode.generated.h"

UCLASS()
class MARISSIMCORE_API AMarisSimGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AMarisSimGameMode();
	virtual void StartPlay() override;
};
