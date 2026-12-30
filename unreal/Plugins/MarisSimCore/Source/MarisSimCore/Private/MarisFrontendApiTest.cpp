#include "CoreMinimal.h"
#include "AcousticWaterEnvironment.h"
#include "Engine/Engine.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "MarisHudTypes.h"
#include "MarisIpcGameInstanceSubsystem.h"
#include "MarisSimSubsystem.h"
#include "Misc/AutomationTest.h"
#include "Tests/AutomationCommon.h"

#if WITH_AUTOMATION_TESTS

namespace
{
UWorld* FindActiveGameWorld()
{
	if (!GEngine)
	{
		return nullptr;
	}
	for (const FWorldContext& Ctx : GEngine->GetWorldContexts())
	{
		if (Ctx.World() && Ctx.World()->IsGameWorld())
		{
			return Ctx.World();
		}
	}
	return nullptr;
}
} // namespace

DEFINE_LATENT_AUTOMATION_COMMAND_ONE_PARAMETER(FMarisSetupAutonomousCommand, FAutomationTestBase*, Test);
bool FMarisSetupAutonomousCommand::Update()
{
	UWorld* World = FindActiveGameWorld();
	Test->TestNotNull(TEXT("Game world active"), World);
	if (!World)
	{
		return true;
	}

	UMarisSimSubsystem* Sim = World->GetSubsystem<UMarisSimSubsystem>();
	Test->TestNotNull(TEXT("UMarisSimSubsystem present"), Sim);
	if (!Sim)
	{
		return true;
	}

	UMarisIpcGameInstanceSubsystem* GI = World->GetGameInstance() ? World->GetGameInstance()->GetSubsystem<UMarisIpcGameInstanceSubsystem>() : nullptr;
	Test->TestNotNull(TEXT("UMarisIpcGameInstanceSubsystem present"), GI);
	if (GI)
	{
		const TArray<FMarisLevelInfo> Levels = GI->DiscoverLevels();
		const bool bFoundPool = Levels.ContainsByPredicate([](const FMarisLevelInfo& Info)
		{
			return Info.UeMapPath.Contains(TEXT("CalibrationPool"));
		});
		Test->TestTrue(TEXT("DiscoverLevels includes CalibrationPool"), bFoundPool);
	}

	// Test Req 3 direct ApplyClarityPreset sync on AAcousticWaterEnvironment
	if (TActorIterator<AAcousticWaterEnvironment> It(World); It)
	{
		It->ApplyClarityPreset(EAcousticWaterClarityPreset::SiltStorm);
		Test->TestTrue(TEXT("SiltStorm clarity turbidity > 0.015"), It->ComputeAcousticTurbidity() > 0.015f);
	}

	Sim->SetAutonomousMode(true);
	Test->TestTrue(TEXT("EnsureAutonomousVehicle succeeded"), Sim->EnsureAutonomousVehicle(TEXT("rov0"), FVector(-4.2, 0.0, -2.5), 0.0f));
	const float Turb = Sim->SetLocalWaterClarity(TEXT("TurbidEstuary"));
	Test->TestTrue(TEXT("TurbidEstuary turbidity positive"), Turb > 0.005f);
	Test->TestTrue(TEXT("SetLocalLights succeeded"), Sim->SetLocalLights(true, 12000.0f, 42.0f, TEXT("rov0")));
	Test->TestTrue(TEXT("SetLocalThrusters succeeded"), Sim->SetLocalThrusters({0.45, 0.45, 0.45, 0.45, 0.0, 0.0, 0.0, 0.0}, TEXT("rov0")));
	return true;
}

DEFINE_LATENT_AUTOMATION_COMMAND_ONE_PARAMETER(FMarisVerifyLfAndSwitchHfCommand, FAutomationTestBase*, Test);
bool FMarisVerifyLfAndSwitchHfCommand::Update()
{
	UWorld* World = FindActiveGameWorld();
	UMarisSimSubsystem* Sim = World ? World->GetSubsystem<UMarisSimSubsystem>() : nullptr;
	if (!Sim)
	{
		Test->AddError(TEXT("Missing UMarisSimSubsystem during LF verification"));
		return true;
	}

	FMarisHudTelemetry Tel;
	Test->TestTrue(TEXT("GetHudTelemetry succeeded"), Sim->GetHudTelemetry(Tel, TEXT("rov0")));
	Test->TestTrue(TEXT("Telemetry SimStepIndex > 0"), Tel.SimStepIndex > 0);
	Test->TestTrue(TEXT("Telemetry DepthM > 0.5"), Tel.DepthM > 0.5f);
	Test->TestTrue(TEXT("Telemetry HeadingDeg in [0, 360)"), Tel.HeadingDeg >= 0.0f && Tel.HeadingDeg < 360.0f);
	Test->TestTrue(TEXT("Telemetry bLightsEnabled true"), Tel.bLightsEnabled);
	Test->TestEqual(TEXT("Telemetry WaterClarityName"), Tel.WaterClarityName, FString(TEXT("TurbidEstuary")));
	Test->TestEqual(TEXT("Telemetry WaterClarityPreset"), Tel.WaterClarityPreset, EAcousticWaterClarityPreset::TurbidEstuary);

	FMarisSonarFrameView Frame;
	Test->TestTrue(TEXT("GetLatestSonarFrame valid in LF"), Sim->GetLatestSonarFrame(Frame, TEXT("rov0")));
	Test->TestEqual(TEXT("LF RangeBins"), Frame.RangeBins, 512);
	Test->TestEqual(TEXT("LF AzimuthBins"), Frame.AzimuthBins, 512);
	Test->TestEqual(TEXT("LF Mode"), Frame.Mode, FString(TEXT("LF")));
	Test->TestEqual(TEXT("LF PolarIntensity count"), Frame.PolarIntensity.Num(), 512 * 512);

	uint8 Peak = 0;
	for (uint8 V : Frame.PolarIntensity)
	{
		if (V > Peak)
		{
			Peak = V;
		}
	}
	Test->TestTrue(TEXT("LF sonar contains non-zero echoes"), Peak > 0);

	UTexture2D* PreviewTex = Sim->GetSonarPreviewTexture(384, 224, TEXT("rov0"));
	Test->TestNotNull(TEXT("GetSonarPreviewTexture returns non-null UTexture2D"), PreviewTex);
	if (PreviewTex)
	{
		Test->TestEqual(TEXT("PreviewTex SizeX"), PreviewTex->GetSizeX(), 384);
		Test->TestEqual(TEXT("PreviewTex SizeY"), PreviewTex->GetSizeY(), 224);
	}

	Test->TestTrue(TEXT("SwitchLocalSonarMode to HF succeeded"), Sim->SwitchLocalSonarMode(TEXT("HF"), 10.0f, TEXT("rov0")));
	return true;
}

DEFINE_LATENT_AUTOMATION_COMMAND_ONE_PARAMETER(FMarisVerifyHfCommand, FAutomationTestBase*, Test);
bool FMarisVerifyHfCommand::Update()
{
	UWorld* World = FindActiveGameWorld();
	UMarisSimSubsystem* Sim = World ? World->GetSubsystem<UMarisSimSubsystem>() : nullptr;
	if (!Sim)
	{
		Test->AddError(TEXT("Missing UMarisSimSubsystem during HF verification"));
		return true;
	}

	FMarisSonarFrameView Frame;
	Test->TestTrue(TEXT("GetLatestSonarFrame valid after HF switch"), Sim->GetLatestSonarFrame(Frame, TEXT("rov0")));
	Test->TestEqual(TEXT("HF Mode"), Frame.Mode, FString(TEXT("HF")));
	Test->TestTrue(TEXT("HF RangeMaxM == 10"), FMath::IsNearlyEqual(Frame.RangeMaxM, 10.0f, 0.05f));

	FMarisHudTelemetry Tel;
	Test->TestTrue(TEXT("GetHudTelemetry succeeded after HF switch"), Sim->GetHudTelemetry(Tel, TEXT("rov0")));
	Test->TestEqual(TEXT("Telemetry ActiveSonarMode == HF"), Tel.ActiveSonarMode, FString(TEXT("HF")));

	Sim->SetLocalThrusters({}, TEXT("rov0"));
	Sim->SetAutonomousMode(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FMarisFrontendAutonomousApiTest,
	"MarisSimCore.FrontendBridge.AutonomousHudAndWater",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMarisFrontendAutonomousApiTest::RunTest(const FString& Parameters)
{
	AutomationOpenMap(TEXT("/UEAcousticBridge/Maps/CalibrationPool"));
	ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(0.25f));
	ADD_LATENT_AUTOMATION_COMMAND(FMarisSetupAutonomousCommand(this));
	ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(0.35f));
	ADD_LATENT_AUTOMATION_COMMAND(FMarisVerifyLfAndSwitchHfCommand(this));
	ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(0.25f));
	ADD_LATENT_AUTOMATION_COMMAND(FMarisVerifyHfCommand(this));
	return true;
}

#endif // WITH_AUTOMATION_TESTS
