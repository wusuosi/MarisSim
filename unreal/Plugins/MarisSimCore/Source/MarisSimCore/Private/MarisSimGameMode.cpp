#include "MarisSimGameMode.h"
#include "MarisSimSubsystem.h"
#include "Engine/World.h"

AMarisSimGameMode::AMarisSimGameMode()
{
	DefaultPawnClass = nullptr;
}

void AMarisSimGameMode::StartPlay()
{
	Super::StartPlay();
	if (UWorld* World = GetWorld())
	{
		World->GetSubsystem<UMarisSimSubsystem>();
	}
}
