#include "MarisUnderwaterCamera.h"
#include "Water/WaterRuntime.h"
#include "Water/LabCamera.h"
#include "MarisWaterSubsystem.h"
#include "MarisSimSubsystem.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "AcousticWaterEnvironment.h"
#include "MarisRuntimeLoader.h"
#include "MarisSimCoreModule.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Dom/JsonObject.h"
#include "Math/PerspectiveMatrix.h"
#include "TextureResource.h"

bool UMarisUnderwaterCamera::ValidateWaterView(UWorld* World, const FJsonObject& Config)
{
	if (!Config.HasField(TEXT("maris_water_view"))) return true;
	bool Requested = false;
	if (!Config.TryGetBoolField(TEXT("maris_water_view"), Requested)) return false;
	if (!Requested) return true;
	const auto* Medium = World ? World->GetSubsystem<UMarisWaterSubsystem>() : nullptr;
	bool Layers = false, Lab = false, Post = true;
	Config.TryGetBoolField(TEXT("water_layers"), Layers);
	Config.TryGetBoolField(TEXT("lab_camera"), Lab);
	Config.TryGetBoolField(TEXT("enable_water_postprocess"), Post);
	return Medium && Medium->IsLab() && !Layers && !Lab && Post;
}

void UMarisUnderwaterCamera::InitFromJson(
	const FString& InAgentId,
	const FString& InSensorId,
	const TSharedPtr<FJsonObject>& Config,
	MarisIpcServerHandle IpcServer)
{
	Super::InitFromJson(InAgentId, InSensorId, Config, IpcServer);

	if (Config.IsValid())
	{
		if (!ValidateWaterView(GetWorld(), *Config))
		{
			UE_LOG(LogMarisSim, Error, TEXT("Invalid maris_water_view camera %s"), *SensorId);
			return;
		}
		int32 V = 0;
		if (Config->TryGetNumberField(TEXT("width"), V)) Width = FMath::Clamp(V, 64, 2048);
		if (Config->TryGetNumberField(TEXT("height"), V)) Height = FMath::Clamp(V, 64, 2048);
		double F = 0.0;
		if (Config->TryGetNumberField(TEXT("fov_deg"), F)) FovDeg = FMath::Clamp(static_cast<float>(F), 20.0f, 150.0f);
	}

	if (!SceneCapture)
	{
		SceneCapture = NewObject<USceneCaptureComponent2D>(this, *FString::Printf(TEXT("Capture_%s"), *SensorId));
		SceneCapture->SetupAttachment(this);
		SceneCapture->RegisterComponent();
	}

	// A per-sensor diagnostic switch; the default retains the existing water effect.
	bool bWaterLayers = false;
	bool bLabCamera = false;
	bool bEnableWaterPostprocess = true;
	double FixedEv100 = 0.6;
	if (Config.IsValid())
	{
		Config->TryGetBoolField(TEXT("water_layers"), bWaterLayers);
		Config->TryGetBoolField(TEXT("lab_camera"), bLabCamera);
		Config->TryGetBoolField(TEXT("maris_water_view"), bMarisWaterView);
		Config->TryGetBoolField(TEXT("enable_water_postprocess"), bEnableWaterPostprocess);
		if (bMarisWaterView) FixedEv100 = 4.5;
		double RequestedEv;
		if (Config->TryGetNumberField(TEXT("fixed_ev100"), RequestedEv) && FMath::IsFinite(RequestedEv))
		{
			FixedEv100 = FMath::Clamp(RequestedEv, -16.0, 20.0);
		}

		// Optional pinhole intrinsics in the output image. OpenCV pixel centres
		// are at integer coordinates and clip space has positive Y upwards.
		const TArray<TSharedPtr<FJsonValue>>* Intrinsics = nullptr;
		if (Config->TryGetArrayField(TEXT("intrinsics_px"), Intrinsics))
		{
			double K[4] = {};
			bool bValid = Intrinsics->Num() == 4;
			for (int32 I = 0; bValid && I < 4; ++I)
			{
				bValid = (*Intrinsics)[I].IsValid() && (*Intrinsics)[I]->TryGetNumber(K[I]) && FMath::IsFinite(K[I]);
			}
			if (bValid && K[0] > 0 && K[1] > 0)
			{
				Calibration = FVector4f(float(K[0]),float(K[1]),float(K[2]),float(K[3]));
				const double HalfX = FMath::Atan(Width * 0.5 / K[0]);
				const double HalfY = FMath::Atan(Height * 0.5 / K[1]);
				const double NearCm = GNearClippingPlane;
				FMatrix Projection = FReversedZPerspectiveMatrix(HalfX, HalfY, 1.0, 1.0, NearCm, NearCm);
				Projection.M[2][0] = 2.0 * (K[2] + 0.5) / Width - 1.0;
				Projection.M[2][1] = 1.0 - 2.0 * (K[3] + 0.5) / Height;
				SceneCapture->CustomProjectionMatrix = Projection;
				SceneCapture->bUseCustomProjectionMatrix = true;
				FovDeg = static_cast<float>(FMath::RadiansToDegrees(2.0 * HalfX));
			}
			else
			{
				UE_LOG(LogTemp, Warning, TEXT("Maris camera %s: invalid intrinsics_px, using fov_deg"), *SensorId);
			}
		}
	}
	// The lab profile is fitted to the native final-colour path only. Never
	// stack it on the RGB-D transport or apply the pool bounds in another map.
	if (bLabCamera)
	{
		UWorld* World = GetWorld();
		if (!bWaterLayers && bEnableWaterPostprocess && World && World->GetOutermost()
			&& World->GetOutermost()->GetName().StartsWith(TEXT("/MarisEnv_Tu160Sim2Real/Maps/"))
			&& FMath::IsNearlyEqual(FixedEv100, 4.5, 1.e-5))
		{
			LabCamera = MakeShared<MarisWater::LabCamera>();
		}
		else
		{
			UE_LOG(LogTemp, Warning, TEXT("Maris camera %s: lab_camera requires the lab, EV 4.5 and native LDR"), *SensorId);
		}
	}
	if (bMarisWaterView)
	{
		WaterLayout = MakeShared<FJsonObject>();
		WaterLayout->SetStringField(TEXT("layout"), TEXT("maris_water_view_bgra8_v1"));
		WaterLayout->SetNumberField(TEXT("width"), Width);
		WaterLayout->SetNumberField(TEXT("height"), Height);
		WaterLayout->SetNumberField(TEXT("ev100"), FixedEv100);
	}
	if (bWaterLayers || bMarisWaterView || !bEnableWaterPostprocess)
	{
		SceneCapture->ComponentTags.AddUnique(TEXT("MarisSkipWaterPostprocess"));
	}

	RenderTarget = NewObject<UTextureRenderTarget2D>(this, *FString::Printf(TEXT("RT_%s"), *SensorId));
	RenderTarget->SRGB = false;
	RenderTarget->CompressionSettings = TC_VectorDisplacementmap;
	RenderTarget->RenderTargetFormat = RTF_RGBA8;
	RenderTarget->InitCustomFormat(Width, Height, PF_FloatRGBA, false);
	RenderTarget->UpdateResourceImmediate(true);

	SceneCapture->ProjectionType = ECameraProjectionMode::Perspective;
	SceneCapture->CompositeMode = SCCM_Overwrite;
	SceneCapture->CaptureSource = SCS_FinalColorLDR;
	SceneCapture->FOVAngle = FovDeg;
	// CaptureToShm explicitly captures once per simulation step.
	SceneCapture->bCaptureEveryFrame = false;
	SceneCapture->bCaptureOnMovement = false;
	SceneCapture->bAlwaysPersistRenderingState = true;
	SceneCapture->ShowFlags.SetPostProcessing(true);
	SceneCapture->ShowFlags.SetTonemapper(true);
	SceneCapture->ShowFlags.SetEyeAdaptation(true);
	if (AActor* Owner = GetOwner())
	{
		SceneCapture->HiddenActors.AddUnique(Owner);
	}
	// Linear-HDR water pipeline: histogram eye-adaptation machinery with a locked EV100 so
	// adaptation cannot fully cancel the Beer-Lambert extinction applied before tonemapping,
	// while staying compatible with SCS_FinalColorLDR scene captures (AEM_Manual physical-
	// camera exposure is undefined without a camera component).
	SceneCapture->PostProcessSettings.bOverride_AutoExposureMethod = true;
	SceneCapture->PostProcessSettings.AutoExposureMethod = AEM_Histogram;
	SceneCapture->PostProcessSettings.bOverride_AutoExposureBias = true;
	SceneCapture->PostProcessSettings.AutoExposureBias = 0.0f;
	SceneCapture->PostProcessSettings.bOverride_AutoExposureMinBrightness = true;
	SceneCapture->PostProcessSettings.bOverride_AutoExposureMaxBrightness = true;
	// Lock EV100 (min==max) calibrated to standard UE5 10-lux open-air sunlight + SkyAtmosphere
	// so eye adaptation cannot cancel pre-tonemap Beer-Lambert extinction across clarity presets.
	SceneCapture->PostProcessSettings.AutoExposureMinBrightness = static_cast<float>(FixedEv100);
	SceneCapture->PostProcessSettings.AutoExposureMaxBrightness = static_cast<float>(FixedEv100);
	SceneCapture->TextureTarget = RenderTarget;
	if (bWaterLayers)
	{
		Optics = MakeShared<MarisWater::Optics>();
		WaterLayout = MakeShared<FJsonObject>();
		WaterLayout->SetStringField(TEXT("layout"), TEXT("rgb_reference_z_silt_gas_v1"));
		WaterLayout->SetNumberField(TEXT("height"), Height);
		WaterLayout->SetNumberField(TEXT("width"), Width);
		WaterLayout->SetNumberField(TEXT("ev100"), FixedEv100);
		Exposure = FMath::Exp2(-float(FixedEv100));
		SceneCapture->CaptureSource = SCS_SceneColorSceneDepth;
		SceneCapture->ShowFlags.SetFog(false);
		SceneCapture->ShowFlags.SetVolumetricFog(false);
	}

	// Re-apply world water environment so Beer-Lambert PP material binds to this new capture
	if (UWorld* World = GetWorld())
	{
		for (TActorIterator<AAcousticWaterEnvironment> It(World); It; ++It)
		{
			if (Optics && It->MarineSnowISM) SceneCapture->HideComponent(It->MarineSnowISM);
			It->OpticalWarmupTicksRemaining = FMath::Max(It->OpticalWarmupTicksRemaining, 4);
			It->ApplyEnvironmentToWorld(World->GetTimeSeconds());
		}
	}

	if (Optics)
	{
		const uint32 Layers[4] = {9u, uint32(Height), uint32(Width), 1u};
		RegisterShmSlot(IpcServer, MARIS_DTYPE_F32, 3, Layers);
		return;
	}
	const uint32 Shape[4] = {
		static_cast<uint32>(Height),
		static_cast<uint32>(Width),
		4u,
		1u
	};
	if (RegisterShmSlot(IpcServer, MARIS_DTYPE_U8, 3, Shape) && bMarisWaterView)
		GetWorld()->GetSubsystem<UMarisWaterSubsystem>()->StartLabCapture();
}

void UMarisUnderwaterCamera::CaptureToShm(
	MarisIpcServerHandle IpcServer,
	uint64 SeqId,
	uint64 SimTimeNs)
{
	if (bMarisWaterView) WaterSequence = ~SeqId;
	if (!SceneCapture || !RenderTarget || !ShmPtr || ShmSlotIdx < 0) return;
	FTextureRenderTargetResource* Res = RenderTarget->GameThread_GetRenderTargetResource();
	if (!Res) return;

	FMarisWaterRequest Request;
	if (bMarisWaterView)
	{
		auto* Medium = GetWorld()->GetSubsystem<UMarisWaterSubsystem>();
		if (!Medium || !Medium->IsVisible() || !Medium->IsControlledBySession()) return;
		const auto Field = Medium->GetField();
		if (!Field->frame.matches(double(SimTimeNs)*1.e-9, Field->tick)) return;
		Request = MakeShared<FMarisWaterCapture, ESPMode::ThreadSafe>();
		Request->Target = Res;
		Request->Step = Field->frame.tick;
		TGuardValue<FMarisWaterRequest> Guard(Medium->RequestedCapture, Request);
		SceneCapture->CaptureScene();
	}
	else
	{
		SceneCapture->CaptureScene();
	}
	FReadSurfaceDataFlags Flags(RCM_UNorm, CubeFace_MAX);
	Flags.SetLinearToGamma(false);
	auto CameraLens = [this]()
	{
		const float Focal = .5f*Width/FMath::Tan(FMath::DegreesToRadians(.5f*FovDeg));
		const auto K = SceneCapture->bUseCustomProjectionMatrix ? Calibration :
			FVector4f(Focal,Focal,.5f*(Width-1),.5f*(Height-1));
		return MarisWater::Lens{MarisWater::transform(SceneCapture->GetComponentTransform()),
			Width,Height,K.X,K.Y,K.Z,K.W,Exposure};
	};
	if (Optics)
	{
		const auto* Sim = GetWorld()->GetSubsystem<UMarisSimSubsystem>();
		const auto* Field = Sim ? Sim->GetWaterField() : nullptr;
		if (!Field || ShmByteSize!=uint64(Width)*Height*9*sizeof(float)) return;
		WaterPixels.Reset();
		if (!Res->ReadFloat16Pixels(WaterPixels, FReadSurfaceDataFlags(RCM_MinMax, CubeFace_MAX))
			|| WaterPixels.Num()!=Width*Height) return;
		const auto Lens = CameraLens();
		WaterLayout->SetNumberField(TEXT("fx"), Lens.fx);
		WaterLayout->SetNumberField(TEXT("fy"), Lens.fy);
		WaterLayout->SetNumberField(TEXT("cx"), Lens.cx);
		WaterLayout->SetNumberField(TEXT("cy"), Lens.cy);
		Optics->render(*Field,Lens,static_cast<float*>(ShmPtr),[this](int I){
			const auto& Pixel = WaterPixels[I];
			float D = Pixel.A.GetFloat()*.01f;
			if (!FMath::IsFinite(D) || D<=0) D=655.f;
			return MarisWater::Sample{{Pixel.R.GetFloat(),Pixel.G.GetFloat(),Pixel.B.GetFloat()},D};
		},MarisWater::Workers{});
		if (FMarisRuntimeLoader::Get().Api().ipc_server_commit_slot(IpcServer, ShmSlotIdx, SeqId, SimTimeNs)==0)
			WaterSequence = SeqId;
		return;
	}
	ScratchPixels.Reset();
	if (Res->ReadPixels(ScratchPixels, Flags) && ScratchPixels.Num() == Width * Height)
	{
		// ReadPixels is blocking. A missing pass must never certify a dry or stale frame.
		if (Request && !Request->bSubmitted.Load()) return;
		const uint64 ExpectedBytes = static_cast<uint64>(ScratchPixels.Num()) * sizeof(FColor);
		if (ExpectedBytes == ShmByteSize)
		{
			if (LabCamera && ScratchPixels.Num()==Width*Height)
			{
				LabCamera->render(CameraLens(), float(double(SimTimeNs)*1.e-9),
					[this](int I){
						const auto& P = ScratchPixels[I];
						return MarisWater::V{float(P.R), float(P.G), float(P.B)};
					},
					[this](int I, uint8 R, uint8 G, uint8 B){
						auto& P = ScratchPixels[I];
						P.R=R; P.G=G; P.B=B;
					}, MarisWater::Workers{});
			}
			FMemory::Memcpy(ShmPtr, ScratchPixels.GetData(), ExpectedBytes);
			if (FMarisRuntimeLoader::Get().Api().ipc_server_commit_slot(IpcServer, ShmSlotIdx, SeqId, SimTimeNs) == 0 && Request)
			{
				WaterLayout->SetNumberField(TEXT("water_tick"), Request->Step);
				WaterSequence = SeqId;
			}
		}
	}
}

bool UMarisUnderwaterCamera::ApplyRuntimeConfig(const TSharedPtr<FJsonObject>& Config)
{
	if (!Config.IsValid() || !SceneCapture)
	{
		return false;
	}
	double F = 0.0;
	if (Config->TryGetNumberField(TEXT("fov_deg"), F))
	{
		FovDeg = FMath::Clamp(static_cast<float>(F), 20.0f, 150.0f);
		SceneCapture->bUseCustomProjectionMatrix = false;
		SceneCapture->FOVAngle = FovDeg;
		return true;
	}
	return false;
}
