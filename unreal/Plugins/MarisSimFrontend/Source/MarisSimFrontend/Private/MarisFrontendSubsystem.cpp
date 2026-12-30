#include "MarisFrontendSubsystem.h"
#include "MarisInteractivePawn.h"
#include "MarisSimFrontendModule.h"
#include "UI/SMarisLevelSelectWidget.h"
#include "UI/SMarisMainMenuWidget.h"
#include "UI/SMarisMissionHUDWidget.h"
#include "UI/SMarisPauseMenuWidget.h"

#include "Camera/CameraActor.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "UObject/UObjectGlobals.h"

bool UMarisFrontendSubsystem::IsHeadlessOrBypassed()
{
	if (IsRunningCommandlet())
	{
		return true;
	}
	FString Sid;
	if (FParse::Value(FCommandLine::Get(), TEXT("MarisSession="), Sid) && !Sid.IsEmpty())
	{
		return true;
	}
	if (FParse::Param(FCommandLine::Get(), TEXT("MarisNoFrontend")))
	{
		return true;
	}
	return false;
}

void UMarisFrontendSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);

	if (IsHeadlessOrBypassed())
	{
		UE_LOG(LogMarisFrontend, Log, TEXT("MarisSimFrontend bypassed (headless / -MarisSession mode)."));
		return;
	}

	RefreshLevels();
	PostLoadMapHandle = FCoreUObjectDelegates::PostLoadMapWithWorld.AddUObject(
		this, &UMarisFrontendSubsystem::OnPostLoadMap);

	if (UGameInstance* GI = GetGameInstance())
	{
		if (UWorld* CurrentWorld = GI->GetWorld())
		{
			OnPostLoadMap(CurrentWorld);
		}
	}
}

void UMarisFrontendSubsystem::Deinitialize()
{
	if (PostLoadMapHandle.IsValid())
	{
		FCoreUObjectDelegates::PostLoadMapWithWorld.Remove(PostLoadMapHandle);
		PostLoadMapHandle.Reset();
	}
	ClearAllViewportWidgets();
	MainMenuWidget.Reset();
	LevelSelectWidget.Reset();
	MissionHUDWidget.Reset();
	PauseMenuWidget.Reset();
	Levels.Reset();
	Super::Deinitialize();
}

void UMarisFrontendSubsystem::RefreshLevels()
{
	Levels = FMarisLevelRegistry::DiscoverLevels();
	SelectedLevelIndex = 0;
	for (int32 i = 0; i < Levels.Num(); ++i)
	{
		if (Levels[i].bIsPlayable)
		{
			SelectedLevelIndex = i;
			break;
		}
	}
}

void UMarisFrontendSubsystem::ClearAllViewportWidgets()
{
	if (GEngine && GEngine->GameViewport)
	{
		if (ActiveRootWidget.IsValid())
		{
			GEngine->GameViewport->RemoveViewportWidgetContent(ActiveRootWidget.ToSharedRef());
		}
		if (ActivePauseWidget.IsValid())
		{
			GEngine->GameViewport->RemoveViewportWidgetContent(ActivePauseWidget.ToSharedRef());
		}
	}
	ActiveRootWidget.Reset();
	ActivePauseWidget.Reset();
}

void UMarisFrontendSubsystem::SetRootWidget(const TSharedPtr<SWidget>& Widget, int32 ZOrder)
{
	if (!GEngine || !GEngine->GameViewport)
	{
		return;
	}
	ClearAllViewportWidgets();
	if (Widget.IsValid())
	{
		ActiveRootWidget = Widget;
		GEngine->GameViewport->AddViewportWidgetContent(Widget.ToSharedRef(), ZOrder);
	}
}

void UMarisFrontendSubsystem::ApplyInputModeForUI()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	if (APlayerController* PC = UGameplayStatics::GetPlayerController(World, 0))
	{
		PC->bShowMouseCursor = true;
		FInputModeUIOnly Mode;
		if (ActiveRootWidget.IsValid())
		{
			Mode.SetWidgetToFocus(ActiveRootWidget);
		}
		Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
		PC->SetInputMode(Mode);
	}
}

void UMarisFrontendSubsystem::ApplyInputModeForMission()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	if (APlayerController* PC = UGameplayStatics::GetPlayerController(World, 0))
	{
		PC->bShowMouseCursor = true;
		FInputModeGameAndUI Mode;
		Mode.SetHideCursorDuringCapture(false);
		Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
		PC->SetInputMode(Mode);
	}
}

void UMarisFrontendSubsystem::OnPostLoadMap(UWorld* LoadedWorld)
{
	if (IsHeadlessOrBypassed() || !LoadedWorld || !LoadedWorld->IsGameWorld())
	{
		return;
	}
	if (GetGameInstance() && LoadedWorld->GetGameInstance() != GetGameInstance())
	{
		return;
	}

	const FString PkgName = LoadedWorld->GetOutermost() ? LoadedWorld->GetOutermost()->GetName() : LoadedWorld->GetMapName();
	UE_LOG(LogMarisFrontend, Log, TEXT("OnPostLoadMap: %s"), *PkgName);

	bPauseMenuOpen = false;
	bEngineeringOverlayOpen = false;

	if (PkgName.Contains(TEXT("L_MainMenu")))
	{
		SetupMainMenuCamera(LoadedWorld);
		ShowMainMenu();
		return;
	}

	// Mission map loaded
	CurrentScreen = EMarisFrontendScreen::InMission;
	if (!bHasPendingMissionConfig)
	{
		ActiveLevelTitle = FPaths::GetBaseFilename(PkgName);
	}
	ApplyWaterPresetToWorld(LoadedWorld, ActiveWaterPreset);
	SetupMissionPawn(LoadedWorld);

	MissionHUDWidget = SNew(SMarisMissionHUDWidget).Subsystem(this);
	SetRootWidget(MissionHUDWidget, 50);
	ApplyInputModeForMission();
}

void UMarisFrontendSubsystem::SetupMainMenuCamera(UWorld* World)
{
	APlayerController* PC = UGameplayStatics::GetPlayerController(World, 0);
	if (!PC)
	{
		return;
	}
	if (TActorIterator<ACameraActor> It(World); It)
	{
		PC->SetViewTarget(*It);
		return;
	}
}

void UMarisFrontendSubsystem::SetupMissionPawn(UWorld* World)
{
	APlayerController* PC = UGameplayStatics::GetPlayerController(World, 0);
	if (!PC)
	{
		return;
	}

	if (APawn* ExistingPawn = PC->GetPawn())
	{
		if (AMarisInteractivePawn* Interactive = Cast<AMarisInteractivePawn>(ExistingPawn))
		{
			InteractivePawn = Interactive;
			Interactive->SetFrontendSubsystem(this);
			return;
		}
	}

	const FVector SpawnCm = PendingSpawnLocationM * 100.0f;
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AMarisInteractivePawn* Pawn = World->SpawnActor<AMarisInteractivePawn>(SpawnCm, PendingSpawnRotation, Params);
	if (Pawn)
	{
		Pawn->SetFrontendSubsystem(this);
		Pawn->SetSpawnTransform(SpawnCm, PendingSpawnRotation);
		PC->Possess(Pawn);
		InteractivePawn = Pawn;
	}
}

void UMarisFrontendSubsystem::ApplyWaterPresetToWorld(UWorld* World, EAcousticWaterClarityPreset Preset)
{
	if (!World)
	{
		return;
	}
	for (TActorIterator<AAcousticWaterEnvironment> It(World); It; ++It)
	{
		AAcousticWaterEnvironment* Env = *It;
		if (Env)
		{
			Env->ClarityPreset = Preset;
			Env->ApplyEnvironmentToWorld(World->GetTimeSeconds());
		}
	}
}

void UMarisFrontendSubsystem::ShowMainMenu()
{
	CurrentScreen = EMarisFrontendScreen::MainMenu;
	MainMenuWidget = SNew(SMarisMainMenuWidget).Subsystem(this);
	SetRootWidget(MainMenuWidget, 100);
	ApplyInputModeForUI();
}

void UMarisFrontendSubsystem::ShowLevelSelect()
{
	RefreshLevels();
	CurrentScreen = EMarisFrontendScreen::LevelSelect;
	LevelSelectWidget = SNew(SMarisLevelSelectWidget).Subsystem(this);
	SetRootWidget(LevelSelectWidget, 100);
	ApplyInputModeForUI();
}

void UMarisFrontendSubsystem::StartQuickMission()
{
	if (Levels.Num() == 0)
	{
		RefreshLevels();
	}
	for (int32 i = 0; i < Levels.Num(); ++i)
	{
		if (Levels[i].bIsPlayable)
		{
			LaunchLevel(i, SelectedVehicle, Levels[i].DefaultWaterClarity);
			return;
		}
	}
	ShowLevelSelect();
}

void UMarisFrontendSubsystem::LaunchLevel(
	int32 LevelIndex,
	const FString& VehicleConfig,
	EAcousticWaterClarityPreset WaterPreset)
{
	if (!Levels.IsValidIndex(LevelIndex))
	{
		return;
	}
	const FMarisLevelEntry& Entry = Levels[LevelIndex];
	if (!Entry.bIsPlayable)
	{
		UE_LOG(LogMarisFrontend, Warning, TEXT("Level %s (%s) is not built yet."), *Entry.LevelId, *Entry.UeMapPath);
		return;
	}

	SelectedLevelIndex = LevelIndex;
	SelectedVehicle = VehicleConfig;
	ActiveWaterPreset = WaterPreset;
	ActiveLevelTitle = Entry.DisplayName;
	PendingSpawnLocationM = Entry.DefaultSpawnLocationM;
	PendingSpawnRotation = Entry.DefaultSpawnRotation;
	bHasPendingMissionConfig = true;

	ClearAllViewportWidgets();
	if (UWorld* World = GetWorld())
	{
		UGameplayStatics::OpenLevel(World, FName(*Entry.UeMapPath));
	}
}

void UMarisFrontendSubsystem::ReturnToMainMenu()
{
	bPauseMenuOpen = false;
	bHasPendingMissionConfig = false;
	ClearAllViewportWidgets();
	if (UWorld* World = GetWorld())
	{
		UGameplayStatics::OpenLevel(World, FName(TEXT("/MarisSimFrontend/Maps/L_MainMenu")));
	}
}

void UMarisFrontendSubsystem::ReturnToLevelSelect()
{
	if (CurrentScreen == EMarisFrontendScreen::InMission)
	{
		ReturnToMainMenu();
	}
	else
	{
		ShowLevelSelect();
	}
}

void UMarisFrontendSubsystem::RequestQuitGame()
{
	if (UWorld* World = GetWorld())
	{
		APlayerController* PC = UGameplayStatics::GetPlayerController(World, 0);
		UKismetSystemLibrary::QuitGame(World, PC, EQuitPreference::Quit, false);
	}
}

void UMarisFrontendSubsystem::TogglePauseMenu()
{
	SetPauseMenuOpen(!bPauseMenuOpen);
}

void UMarisFrontendSubsystem::SetPauseMenuOpen(bool bOpen)
{
	if (CurrentScreen != EMarisFrontendScreen::InMission || !GEngine || !GEngine->GameViewport)
	{
		return;
	}
	bPauseMenuOpen = bOpen;

	if (bPauseMenuOpen)
	{
		if (!PauseMenuWidget.IsValid())
		{
			PauseMenuWidget = SNew(SMarisPauseMenuWidget).Subsystem(this);
		}
		if (!ActivePauseWidget.IsValid())
		{
			ActivePauseWidget = PauseMenuWidget;
			GEngine->GameViewport->AddViewportWidgetContent(ActivePauseWidget.ToSharedRef(), 200);
		}
		if (APlayerController* PC = UGameplayStatics::GetPlayerController(GetWorld(), 0))
		{
			PC->bShowMouseCursor = true;
			FInputModeGameAndUI Mode;
			Mode.SetWidgetToFocus(PauseMenuWidget);
			Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
			PC->SetInputMode(Mode);
		}
	}
	else
	{
		if (ActivePauseWidget.IsValid())
		{
			GEngine->GameViewport->RemoveViewportWidgetContent(ActivePauseWidget.ToSharedRef());
			ActivePauseWidget.Reset();
		}
		ApplyInputModeForMission();
	}
}

void UMarisFrontendSubsystem::ToggleEngineeringOverlay()
{
	bEngineeringOverlayOpen = !bEngineeringOverlayOpen;
}

void UMarisFrontendSubsystem::SetRuntimeWaterClarity(EAcousticWaterClarityPreset Preset)
{
	ActiveWaterPreset = Preset;
	ApplyWaterPresetToWorld(GetWorld(), Preset);
}

void UMarisFrontendSubsystem::TogglePawnLed()
{
	if (InteractivePawn.IsValid())
	{
		InteractivePawn->SetLedEnabled(!InteractivePawn->IsLedEnabled());
	}
}

bool UMarisFrontendSubsystem::IsPawnLedEnabled() const
{
	return InteractivePawn.IsValid() ? InteractivePawn->IsLedEnabled() : false;
}

void UMarisFrontendSubsystem::ResetPawnPose()
{
	if (InteractivePawn.IsValid())
	{
		InteractivePawn->ResetToSpawn();
	}
}
