#include "MarisOptiXFLSSonar.h"
#include "Water/WaterRuntime.h"
#include "Water/WaterPolar.h"
#include "MarisSimSubsystem.h"
#include "AcousticWorldSubsystem.h"
#include "AcousticMediumView.h"
#include "AcousticModeProfile.h"
#include "AcousticWaterEnvironment.h"
#include "MarisRuntimeLoader.h"
#include "MarisSimCoreModule.h"
#include "Components/PrimitiveComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "TextureResource.h"
#include <cstring>

namespace
{
// The core setter replaces the full struct. Reject partial records so a request
// to change a beam pattern cannot silently zero the rest of the receiver model.
bool ReadAcousticProfile(const FJsonObject& Json, AcousticAdvancedPhysicsConfig& Out)
{
	struct FFloatField
	{
		const TCHAR* Key;
		float AcousticAdvancedPhysicsConfig::* Member;
	};
	static constexpr FFloatField Fields[] = {
		{TEXT("kaiser_beta"), &AcousticAdvancedPhysicsConfig::kaiser_beta},
		{TEXT("elem_gain_mismatch_std"), &AcousticAdvancedPhysicsConfig::elem_gain_mismatch_std},
		{TEXT("elem_phase_mismatch_rad"), &AcousticAdvancedPhysicsConfig::elem_phase_mismatch_rad},
		{TEXT("phase_aberration_rad"), &AcousticAdvancedPhysicsConfig::phase_aberration_rad},
		{TEXT("range_sidelobe_level"), &AcousticAdvancedPhysicsConfig::range_sidelobe_level},
		{TEXT("pulse_length_m"), &AcousticAdvancedPhysicsConfig::pulse_length_m},
		{TEXT("fractional_bandwidth"), &AcousticAdvancedPhysicsConfig::fractional_bandwidth},
		{TEXT("elem_crosstalk_coeff"), &AcousticAdvancedPhysicsConfig::elem_crosstalk_coeff},
		{TEXT("range_ring_decay_m"), &AcousticAdvancedPhysicsConfig::range_ring_decay_m},
		{TEXT("range_ring_strength"), &AcousticAdvancedPhysicsConfig::range_ring_strength},
		{TEXT("elevation_sidelobe_strength"), &AcousticAdvancedPhysicsConfig::elevation_sidelobe_strength},
		{TEXT("ringdown_strength"), &AcousticAdvancedPhysicsConfig::ringdown_strength},
		{TEXT("boresight_seam_gain"), &AcousticAdvancedPhysicsConfig::boresight_seam_gain},
		{TEXT("boresight_seam_width_deg"), &AcousticAdvancedPhysicsConfig::boresight_seam_width_deg},
		{TEXT("gain_assist_window_m"), &AcousticAdvancedPhysicsConfig::gain_assist_window_m},
		{TEXT("gain_assist_strength"), &AcousticAdvancedPhysicsConfig::gain_assist_strength},
		{TEXT("ambient_noise_pressure"), &AcousticAdvancedPhysicsConfig::ambient_noise_pressure},
		{TEXT("noise_fir_tap"), &AcousticAdvancedPhysicsConfig::noise_fir_tap},
	};
	// Historical fixture JSON includes four unused ABI v2 slots. They are
	// optional and never enter a new profile. Still reject unknown fields.
	int32 Expected = UE_ARRAY_COUNT(Fields) + 1;
	for (const TCHAR* Key : {TEXT("wideband_sigma_m"), TEXT("anisotropic_scatter_strength"),
		TEXT("anisotropic_corr_scale_m"), TEXT("specular_glint_softcap")})
	{
		if (Json.HasTypedField<EJson::Number>(Key)) ++Expected;
	}
	double Bands = 0;
	if (Json.Values.Num() != Expected ||
		!Json.HasTypedField<EJson::Number>(TEXT("num_subbands")) ||
		!Json.TryGetNumberField(TEXT("num_subbands"), Bands) ||
		!(Bands == 1 || Bands == 3 || Bands == 5 || Bands == 7))
	{
		return false;
	}
	Out.struct_size = sizeof(Out);
	Out.num_subbands = static_cast<uint32>(Bands);
	for (const FFloatField& Field : Fields)
	{
		double Value = 0;
		if (!Json.HasTypedField<EJson::Number>(Field.Key) || !Json.TryGetNumberField(Field.Key, Value) ||
			!FMath::IsFinite(Value) || FMath::Abs(Value) > MAX_flt)
		{
			return false;
		}
		Out.*(Field.Member) = static_cast<float>(Value);
	}
	return Out.elem_crosstalk_coeff >= 0 && Out.elem_crosstalk_coeff <= 0.45f && Out.fractional_bandwidth >= 0;
}

// Shared by JSON construction, IPC updates and the Blueprint mode switch.
// The caller selects the preset first, then explicit target overrides win.
bool ReadModeSettings(const FJsonObject& Json, AcousticSonarConfig& Cfg,
	AcousticAdvancedPhysicsConfig& Profile, bool& bHasProfile)
{
	double MinM = Cfg.range_min_m, MaxM = Cfg.range_max_m;
	Json.TryGetNumberField(TEXT("range_min_m"), MinM);
	Json.TryGetNumberField(TEXT("range_max_m"), MaxM);
	if (!AcousticModeProfile::SetRange(Cfg, static_cast<float>(MinM), static_cast<float>(MaxM))) return false;
	auto ReadFloat = [&](const TCHAR* Key, float& Field)
	{
		double V = 0;
		if (Json.TryGetNumberField(Key, V)) Field = static_cast<float>(V);
	};
	auto ReadUInt = [&](const TCHAR* Key, uint32& Field)
	{
		int32 V = 0;
		if (Json.TryGetNumberField(Key, V) && V >= 0) Field = static_cast<uint32>(V);
	};
	ReadUInt(TEXT("rays_per_beam"), Cfg.rays_per_beam);
	ReadUInt(TEXT("max_bounces"), Cfg.max_bounces);
	ReadUInt(TEXT("num_elements"), Cfg.num_elements);
	Cfg.num_elements = FMath::Clamp<uint32>(Cfg.num_elements, 16u, 512u);
	// Only CUSTOM accepts FOV changes in the native ABI.
	if (Cfg.mode == ACOUSTIC_MODE_CUSTOM)
	{
		ReadFloat(TEXT("azimuth_fov_deg"), Cfg.azimuth_fov_deg);
		ReadFloat(TEXT("elevation_fov_deg"), Cfg.elevation_fov_deg);
		ReadFloat(TEXT("beam_width_deg"), Cfg.beam_width_deg);
	}
	ReadFloat(TEXT("element_pitch_m"), Cfg.element_pitch_m);
	ReadFloat(TEXT("pulse_length_m"), Cfg.pulse_length_m);
	ReadFloat(TEXT("gain_db"), Cfg.gain_db);
	// Explicit legacy frontends used the baseline platform noise unless specified.
	bHasProfile = Json.HasField(TEXT("advanced_physics"));
	if (bHasProfile) Cfg.self_noise_level = .35f;
	ReadFloat(TEXT("self_noise"), Cfg.self_noise_level);
	ReadFloat(TEXT("sidelobe_db"), Cfg.sidelobe_level_db);
	if (!(Cfg.self_noise_level >= 0.f && Cfg.self_noise_level <= 1.f)) return false;
	if (!bHasProfile) return true;
	const TSharedPtr<FJsonObject>* Settings = nullptr;
	return Json.TryGetObjectField(TEXT("advanced_physics"), Settings) && Settings &&
		Settings->IsValid() && ReadAcousticProfile(**Settings, Profile);
}
}

UMarisOptiXFLSSonar::UMarisOptiXFLSSonar()
{
	std::memset(&SonarCfg, 0, sizeof(SonarCfg));
	SonarCfg.struct_size = sizeof(AcousticSonarConfig);
	SonarCfg.api_version = ACOUSTIC_API_VERSION;
	SonarCfg.backend = ACOUSTIC_BACKEND_ELEMENT_HQ;
	AcousticModeProfile::Apply(SonarCfg, ACOUSTIC_MODE_M1200D_LF_1200KHZ, true);
	SonarCfg.tvg_spread_factor = 1.05f;
	SonarCfg.tvg_absorption_comp = 0.25f;
	SonarCfg.dynamic_range_db = 55.0f;
	SonarCfg.gamma = 1.0f;
	SonarCfg.adc_saturation_level = 0.35f;
	SonarCfg.cartesian_width = 512;
	SonarCfg.cartesian_height = 256;
	SonarCfg.output_mask = ACOUSTIC_OUT_POLAR_INTENSITY;
	SonarCfg.random_seed = 42;

	std::memset(&SspCfg, 0, sizeof(SspCfg));
	SspCfg.temperature_c = 15.0f;
	SspCfg.salinity_psu = 35.0f;
	SspCfg.turbidity_backscatter = 2.5e-3f;
	SspCfg.sea_state = 2.0f;
}

void UMarisOptiXFLSSonar::InitFromJson(
	const FString& InAgentId,
	const FString& InSensorId,
	const TSharedPtr<FJsonObject>& Config,
	MarisIpcServerHandle IpcServer)
{
	Super::InitFromJson(InAgentId, InSensorId, Config, IpcServer);

    // Opt-in fixtures own their scene, receiver and frame contract. Never enter
    // world geometry synchronization or the preset-profile installation below.
    bNativeFixtureRequested = Config.IsValid() && Config->HasField(TEXT("native_fixture_bundle"));
    if (bNativeFixtureRequested)
    {
        FString Path, Output, Error;
        Config->TryGetNumberField(TEXT("cuda_device"),CudaDeviceId);
        if (!Config->TryGetStringField(TEXT("native_fixture_bundle"),Path) ||
            !Config->TryGetStringField(TEXT("native_fixture_output_dir"),Output))
        {
            UE_LOG(LogMarisSim,Error,TEXT("Native fixture requires bundle and output directory"));
            return;
        }
        auto Fixture=MakeShared<FAcousticNativeFixture>();
        if (!Fixture->Load(Path,Output,CudaDeviceId,Error))
        {
            UE_LOG(LogMarisSim,Error,TEXT("Native fixture load failed: %s"),*Error);
            return;
        }
        NativeFixture=Fixture;
        SonarCfg=Fixture->Config();
        RangeBins=SonarCfg.num_range_bins; AzimuthBins=SonarCfg.num_beams;
        LatestPolarU8.SetNumZeroed(RangeBins*AzimuthBins);
        LocalBuffer.SetNumZeroed(RangeBins*AzimuthBins);
        const uint32 Shape[4]={1u,uint32(RangeBins),uint32(AzimuthBins),1u};
        if (IpcServer) RegisterShmSlot(IpcServer,MARIS_DTYPE_F32,3,Shape);
        return;
    }


	bReceiverV15 = true;
	if (Config.IsValid())
	{
		Config->TryGetBoolField(TEXT("water_layers"), bWaterLayers);
		Config->TryGetBoolField(TEXT("receiver_v15"), bReceiverV15);
	}
	bReceiverV15 = bReceiverV15 && !bWaterLayers;
	AcousticModeProfile::Apply(SonarCfg, ACOUSTIC_MODE_M1200D_LF_1200KHZ, bReceiverV15);
	AcousticAdvancedPhysicsConfig Profile{};
	bool bHasProfile = false;
	RangeBins = SonarCfg.num_range_bins;
	AzimuthBins = SonarCfg.num_beams;
	if (Config.IsValid())
	{
		FString ModeStr;
		if (Config->TryGetStringField(TEXT("mode"), ModeStr))
		{
			if (ModeStr.Equals(TEXT("HF"), ESearchCase::IgnoreCase) || ModeStr.Contains(TEXT("2100")))
			{
				AcousticModeProfile::Apply(SonarCfg, ACOUSTIC_MODE_M1200D_HF_2100KHZ, bReceiverV15);
			}
			else if (ModeStr.Equals(TEXT("CUSTOM"), ESearchCase::IgnoreCase))
			{
				SonarCfg.mode = ACOUSTIC_MODE_CUSTOM;
			}
		}

		auto TryInt = [&](const TCHAR* K, int32& Out) { int32 V = 0; if (Config->TryGetNumberField(K, V)) Out = V; };

		if (SonarCfg.mode == ACOUSTIC_MODE_CUSTOM && Config->HasField(TEXT("center_freq_hz")))
		{
			double Frequency = 0;
			if (!Config->TryGetNumberField(TEXT("center_freq_hz"), Frequency) ||
				!FMath::IsFinite(Frequency) || Frequency <= 0 || Frequency > MAX_flt)
			{
				UE_LOG(LogMarisSim, Error, TEXT("Invalid custom center_freq_hz for %s"), *InSensorId);
				return;
			}
			const float Hz = static_cast<float>(Frequency);
			if (Hz == 2100000.f)
				AcousticModeProfile::Apply(SonarCfg, ACOUSTIC_MODE_M1200D_HF_2100KHZ, bReceiverV15);
			else if (Hz != 1200000.f)
			{
				// Non-M1200d custom arrays use the native wavelength-based pitch.
				SonarCfg.element_pitch_m = 0.f;
				SonarCfg.receiver = nullptr;
				SonarCfg.self_noise_level = .35f;
				SonarCfg.gain_db = 3.f;
			}
			SonarCfg.mode = ACOUSTIC_MODE_CUSTOM;
			SonarCfg.center_freq_hz = Hz;
		}
		RangeBins = SonarCfg.num_range_bins;
		AzimuthBins = SonarCfg.num_beams;
		if (!ReadModeSettings(*Config, SonarCfg, Profile, bHasProfile))
		{
			UE_LOG(LogMarisSim, Error, TEXT("Invalid sonar settings for %s"), *InSensorId);
			return;
		}
		TryInt(TEXT("range_bins"), RangeBins);
		TryInt(TEXT("azimuth_bins"), AzimuthBins);
		TryInt(TEXT("cuda_device"), CudaDeviceId);
		FString BackendStr;
		if (Config->TryGetStringField(TEXT("backend"), BackendStr) &&
			!BackendStr.Equals(TEXT("ELEMENT_HQ"), ESearchCase::IgnoreCase))
		{
			UE_LOG(LogMarisSim, Error, TEXT("Acoustic ABI v2 requires ELEMENT_HQ"));
			return;
		}

		Config->TryGetBoolField(TEXT("output_gt"), bOutputGroundTruth);
		Config->TryGetBoolField(TEXT("output_decomp"), bOutputDecomp);
		Config->TryGetBoolField(TEXT("output_range_normal"), bOutputRangeNormal);
		Config->TryGetBoolField(TEXT("enable_thruster_self_noise"), bEnableThrusterSelfNoise);
	}

	if (bWaterLayers)
	{
		// WaterPolar is preview-only. Never mix it with exported truth planes.
		if (bOutputGroundTruth || bOutputRangeNormal || bOutputDecomp)
		{
			UE_LOG(LogMarisSim, Error, TEXT("water_layers is preview-only and incompatible with truth outputs"));
			return;
		}
		if (!ValidWaterGrid(SonarCfg))
		{
			UE_LOG(LogMarisSim, Error, TEXT("Unsupported water FLS grid for %s"), *SensorId);
			return;
		}
		WaterLayout = MakeShared<FJsonObject>();
		WaterLayout->SetBoolField(TEXT("preview_only"), true);
		WaterLayout->SetStringField(TEXT("layout"), TEXT("raw_native_then_wet_silt_gas_shadow_v1"));
	}
	RangeBins = FMath::Clamp(RangeBins, 32, 2048);
	AzimuthBins = FMath::Clamp(AzimuthBins, 32, 1024);
	SonarCfg.num_range_bins = static_cast<uint32>(RangeBins);
	SonarCfg.num_beams = static_cast<uint32>(AzimuthBins);
	if (!bHasProfile && SonarCfg.receiver)
	{
		Profile = AcousticModeProfile::Frontend(SonarCfg);
		bHasProfile = true;
	}
	BaseSelfNoiseLevel = SonarCfg.self_noise_level;

	SonarCfg.output_mask = ACOUSTIC_OUT_POLAR_INTENSITY |
		(bOutputGroundTruth ? ACOUSTIC_OUT_GT_SEMANTIC_INSTANCE : 0u) |
		(bOutputDecomp ? (ACOUSTIC_OUT_DECOMP_DIRECT | ACOUSTIC_OUT_DECOMP_MULTIPATH | ACOUSTIC_OUT_DECOMP_REVERB) : 0u) |
		(bOutputRangeNormal ? ACOUSTIC_OUT_GT_RANGE_NORMAL : 0u);

	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	UAcousticWorldSubsystem* Sub = World->GetSubsystem<UAcousticWorldSubsystem>();
	if (!Sub)
	{
		UE_LOG(LogMarisSim, Error, TEXT("UMarisOptiXFLSSonar: UAcousticWorldSubsystem missing."));
		return;
	}
	AcousticSubsystem = Sub;

	FString Err;
	if (!Sub->EnsureSceneInitialized(CudaDeviceId, Err))
	{
		UE_LOG(LogMarisSim, Error, TEXT("UMarisOptiXFLSSonar EnsureSceneInitialized failed: %s"), *Err);
		return;
	}

	Sub->SyncWorldGeometryIfNeeded(GetAttachmentRootActor());
	if (!Sub->ApplyWorldWaterEnvironmentIfPresent())
	{
		Sub->SetEnvironment(SspCfg, nullptr);
	}

	if (!AcousticModeProfile::Install(*Sub, SonarCfg, bHasProfile ? &Profile : nullptr,
		ReceiverHistory, SensorHandle, Err))
	{
		UE_LOG(LogMarisSim, Error, TEXT("UMarisOptiXFLSSonar CreateSensor failed: %s"), *Err);
		return;
	}
	if (bHasProfile)
	{
		UE_LOG(LogMarisSim, Log, TEXT("Applied acoustic profile to %s, frequency %.0f Hz, elevation parameter %.3f deg, sidelobe strength %.4f"),
			*InSensorId, SonarCfg.center_freq_hz, SonarCfg.elevation_fov_deg, Profile.elevation_sidelobe_strength);
	}

	if (bOutputGroundTruth)
	{
		ScratchSemanticIds.SetNumZeroed(RangeBins * AzimuthBins * 2);
	}
	if (bOutputRangeNormal)
	{
		ScratchRangeNormal.SetNumZeroed(RangeBins * AzimuthBins * 4);
	}

	const uint32 Channels = 1u + (bWaterLayers ? 4u : 0u) +
		(bOutputGroundTruth ? 1u : 0u) +
		(bOutputDecomp ? 3u : 0u) +
		(bOutputRangeNormal ? 1u : 0u);
	const uint32 Shape[4] = { Channels, static_cast<uint32>(RangeBins), static_cast<uint32>(AzimuthBins), 1u };
	LatestPolarU8.SetNumZeroed(RangeBins * AzimuthBins);
	LatestSeqId = 0;
	RenderedPreviewSeqId = -1;
	bPreviewDirty = true;
	if (IpcServer)
	{
		RegisterShmSlot(IpcServer, MARIS_DTYPE_F32, 3, Shape);
	}
	else
	{
		LocalBuffer.SetNumZeroed(static_cast<int32>(Channels) * RangeBins * AzimuthBins);
	}
}

bool UMarisOptiXFLSSonar::ValidWaterGrid(const AcousticSonarConfig& Config) const
{
	// Match the generic acoustic library's normalized preset grid exactly.
	const bool HF = Config.mode == ACOUSTIC_MODE_M1200D_HF_2100KHZ;
	return (HF || Config.mode == ACOUSTIC_MODE_M1200D_LF_1200KHZ)
		&& Config.range_min_m > 0 && Config.range_max_m > Config.range_min_m
		&& Config.range_max_m <= (HF ? 30.f : 40.f)
		&& Config.azimuth_fov_deg == (HF ? 60.f : 130.f)
		&& Config.elevation_fov_deg == (HF ? 12.f : 20.f);
}

bool UMarisOptiXFLSSonar::ApplyRuntimeConfig(const TSharedPtr<FJsonObject>& Config)
{
    if (bNativeFixtureRequested)
    {
        FString Error;
        // IPC routes by these envelope fields and passes the whole request here.
        auto Update=MakeShared<FJsonObject>();
        if (Config.IsValid()) {
            Update->Values=Config->Values;
            Update->RemoveField(TEXT("agent_id"));
            Update->RemoveField(TEXT("sensor_id"));
        }
        const bool Ok=NativeFixture.IsValid() && NativeFixture->Arm(Update,Error);
        if (!Ok) UE_LOG(LogMarisSim,Error,TEXT("Native fixture capture update failed: %s"),*Error);
        return Ok;
    }

	if (!Config.IsValid() || !SensorHandle || !AcousticSubsystem.IsValid()) return false;

	auto Next = SonarCfg;
	AcousticMode Mode = SonarCfg.mode;
	FString ModeStr;
	if (Config->TryGetStringField(TEXT("mode"), ModeStr) && !ModeStr.IsEmpty())
	{
		if (ModeStr.Equals(TEXT("HF"), ESearchCase::IgnoreCase) || ModeStr.Contains(TEXT("2100")))
			Mode = ACOUSTIC_MODE_M1200D_HF_2100KHZ;
		else if (ModeStr.Equals(TEXT("LF"), ESearchCase::IgnoreCase) || ModeStr.Contains(TEXT("1200")))
			Mode = ACOUSTIC_MODE_M1200D_LF_1200KHZ;
		else return false;
	}

	const bool bSwitch = Mode != SonarCfg.mode;
	if (bSwitch)
	{
		AcousticModeProfile::Apply(Next, Mode, bReceiverV15);
		Next.num_range_bins = SonarCfg.num_range_bins;
		Next.num_beams = SonarCfg.num_beams;
	}
	AcousticAdvancedPhysicsConfig Profile{};
	bool bHasProfile = false;
	if (!ReadModeSettings(*Config, Next, Profile, bHasProfile)) return false;
	if (bWaterLayers && !ValidWaterGrid(Next)) return false;

	if (bSwitch || bHasProfile)
	{
		if (!bHasProfile && Next.receiver)
		{
			Profile = AcousticModeProfile::Frontend(Next);
			bHasProfile = true;
		}
		FString Error;
		if (!AcousticModeProfile::Install(*AcousticSubsystem.Get(), Next, bHasProfile ? &Profile : nullptr,
			ReceiverHistory, SensorHandle, Error))
		{
			UE_LOG(LogMarisSim, Error, TEXT("Sonar mode switch failed: %s"), *Error);
			return false;
		}
		FaultPingCounter = WaterSyncCounter = 0;
		LatestPolarU8.Init(0, RangeBins * AzimuthBins);
		LatestSeqId = 0;
		RenderedPreviewSeqId = -1;
	}
	else
	{
		if (!AcousticSubsystem->UpdateSensorConfig(SensorHandle, ReceiverHistory.Bind(Next))) return false;
		ReceiverHistory.Reset();
	}
	SonarCfg = Next;
	if (bSwitch || bHasProfile || Config->HasField(TEXT("self_noise"))) BaseSelfNoiseLevel = Next.self_noise_level;
	bPreviewDirty = true;
	return true;
}

bool UMarisOptiXFLSSonar::ApplyModeAndRange(const FString& ModeStr, float RangeMaxM)
{
	const auto Config = MakeShared<FJsonObject>();
	Config->SetStringField(TEXT("mode"), ModeStr);
	if (RangeMaxM > 0.f) Config->SetNumberField(TEXT("range_max_m"), RangeMaxM);
	return ApplyRuntimeConfig(Config);
}

FString UMarisOptiXFLSSonar::GetActiveModeString() const
{
	if (SonarCfg.mode == ACOUSTIC_MODE_M1200D_HF_2100KHZ)
	{
		return TEXT("HF");
	}
	if (SonarCfg.mode == ACOUSTIC_MODE_CUSTOM)
	{
		return TEXT("CUSTOM");
	}
	return TEXT("LF");
}

bool UMarisOptiXFLSSonar::GetLatestSonarFrame(FMarisSonarFrameView& OutView) const
{
	OutView.RangeBins = RangeBins;
	OutView.AzimuthBins = AzimuthBins;
	OutView.Mode = GetActiveModeString();
	OutView.RangeMaxM = SonarCfg.range_max_m;
	OutView.FovHorizontalDeg = SonarCfg.azimuth_fov_deg;
	OutView.SeqId = LatestSeqId;
	OutView.bValid = (LatestSeqId > 0) && (LatestPolarU8.Num() == RangeBins * AzimuthBins);
	OutView.PolarIntensity = LatestPolarU8;
	return OutView.bValid;
}

static void EvalOculusCopperColor(uint8 ValueU8, uint8& OutB, uint8& OutG, uint8& OutR)
{
	const float T = static_cast<float>(ValueU8) / 255.0f;
	// Authentic Oculus ViewPoint "Copper" LUT: black -> bronze -> copper -> orange -> gold-white
	static constexpr float Stops[5][3] = {
	{0.00f, 0.00f, 0.00f},
	{0.18f, 0.09f, 0.04f},
	{0.68f, 0.35f, 0.12f},
	{0.98f, 0.72f, 0.32f},
	{1.00f, 0.98f, 0.90f}
	};
	static constexpr float Edges[5] = { 0.00f, 0.22f, 0.52f, 0.82f, 1.00f };
	const float V = FMath::Clamp(T, 0.0f, 1.0f);
	int32 Idx0 = 0;
	while (Idx0 < 3 && V > Edges[Idx0 + 1]) { ++Idx0; }
	const float Frac = (V - Edges[Idx0]) / FMath::Max(1e-5f, Edges[Idx0 + 1] - Edges[Idx0]);
	const float R = FMath::Lerp(Stops[Idx0][0], Stops[Idx0 + 1][0], Frac);
	const float G = FMath::Lerp(Stops[Idx0][1], Stops[Idx0 + 1][1], Frac);
	const float B = FMath::Lerp(Stops[Idx0][2], Stops[Idx0 + 1][2], Frac);
	OutR = static_cast<uint8>(FMath::Clamp(R * 255.0f, 0.0f, 255.0f));
	OutG = static_cast<uint8>(FMath::Clamp(G * 255.0f, 0.0f, 255.0f));
	OutB = static_cast<uint8>(FMath::Clamp(B * 255.0f, 0.0f, 255.0f));
}

UTexture2D* UMarisOptiXFLSSonar::GetOrUpdatePreviewTexture(int32 FanWidth, int32 FanHeight)
{
	const int32 W = FMath::Clamp(FanWidth, 64, 1024);
	const int32 H = FMath::Clamp(FanHeight, 64, 1024);

	if (!PreviewTexture || PreviewTexWidth != W || PreviewTexHeight != H)
	{
		PreviewTexture = UTexture2D::CreateTransient(W, H, PF_B8G8R8A8, TEXT("MarisSonarPreview"));
		if (!PreviewTexture)
		{
			return nullptr;
		}
		PreviewTexture->SRGB = true;
		PreviewTexture->Filter = TF_Bilinear;
		PreviewTexture->AddressX = TA_Clamp;
		PreviewTexture->AddressY = TA_Clamp;
		PreviewTexture->UpdateResource();
		PreviewTexWidth = W;
		PreviewTexHeight = H;
		bPreviewDirty = true;
		RenderedPreviewSeqId = -1;
	}

	if (!bPreviewDirty && RenderedPreviewSeqId == LatestSeqId)
	{
		return PreviewTexture;
	}

	bPreviewDirty = false;
	RenderedPreviewSeqId = LatestSeqId;

	if (!PreviewTexture->GetResource())
	{
		return PreviewTexture;
	}

	const int32 PixelCount = W * H;
	uint8* Bgra = new uint8[PixelCount * 4];
	const bool bHasFrame = (LatestPolarU8.Num() == RangeBins * AzimuthBins) && RangeBins > 1 && AzimuthBins > 1;

	const float HalfFovRad = FMath::DegreesToRadians(FMath::Clamp(SonarCfg.azimuth_fov_deg * 0.5f, 5.0f, 89.0f));
	const float OriginX = static_cast<float>(W) * 0.5f;
	const float OriginY = static_cast<float>(H) - 4.0f;
	const float MaxRadiusPx = FMath::Max(
		8.0f,
		FMath::Min(static_cast<float>(H) - 8.0f, (static_cast<float>(W) * 0.5f - 4.0f) / FMath::Max(0.25f, FMath::Sin(HalfFovRad))));

	for (int32 Py = 0; Py < H; ++Py)
	{
		const float Dy = OriginY - (static_cast<float>(Py) + 0.5f);
		for (int32 Px = 0; Px < W; ++Px)
		{
			const int32 OutIdx = (Py * W + Px) * 4;
			const float Dx = (static_cast<float>(Px) + 0.5f) - OriginX;
			const float RNorm = FMath::Sqrt(Dx * Dx + Dy * Dy) / MaxRadiusPx;
			const float Theta = FMath::Atan2(Dx, FMath::Max(1e-4f, Dy));

			if (Dy < 0.0f || RNorm > 1.0f || FMath::Abs(Theta) > HalfFovRad)
			{
				Bgra[OutIdx + 0] = 16;
				Bgra[OutIdx + 1] = 10;
				Bgra[OutIdx + 2] = 6;
				Bgra[OutIdx + 3] = 0;
				continue;
			}

			uint8 Intensity = 0;
			if (bHasFrame)
			{
				const float AzNorm = (Theta / HalfFovRad + 1.0f) * 0.5f;
				const int32 RIdx = FMath::Clamp(FMath::FloorToInt(RNorm * static_cast<float>(RangeBins - 1)), 0, RangeBins - 1);
				const int32 BIdx = FMath::Clamp(FMath::FloorToInt(AzNorm * static_cast<float>(AzimuthBins - 1)), 0, AzimuthBins - 1);
				Intensity = LatestPolarU8[RIdx * AzimuthBins + BIdx];
			}

			uint8 B = 0, G = 0, R = 0;
			EvalOculusCopperColor(Intensity, B, G, R);
			Bgra[OutIdx + 0] = B;
			Bgra[OutIdx + 1] = G;
			Bgra[OutIdx + 2] = R;
			Bgra[OutIdx + 3] = 255;
		}
	}

	FUpdateTextureRegion2D* Region = new FUpdateTextureRegion2D(0, 0, 0, 0, W, H);
	PreviewTexture->UpdateTextureRegions(
		0,
		1,
		Region,
		static_cast<uint32>(W * 4),
		4u,
		Bgra,
		[](uint8* SrcData, const FUpdateTextureRegion2D* Regions)
		{
			delete[] SrcData;
			delete Regions;
		});

	return PreviewTexture;
}

bool UMarisOptiXFLSSonar::InjectFault(const TSharedPtr<FJsonObject>& FaultCfg)
{
    if (bNativeFixtureRequested) return false;
	if (!FaultCfg.IsValid())
	{
		return false;
	}
	double D = 0.0;
	int32 I = 0;
	if (FaultCfg->TryGetNumberField(TEXT("drop_frame_prob"), D)) DropFrameProb = FMath::Clamp(static_cast<float>(D), 0.0f, 1.0f);
	if (FaultCfg->TryGetNumberField(TEXT("dead_beam_start"), I)) DeadBeamStart = FMath::Max(0, I);
	if (FaultCfg->TryGetNumberField(TEXT("dead_beam_count"), I)) DeadBeamCount = FMath::Max(0, I);
	if (FaultCfg->TryGetNumberField(TEXT("interference_amp"), D)) InterferenceAmp = FMath::Clamp(static_cast<float>(D), 0.0f, 1.0f);
	if (FaultCfg->TryGetNumberField(TEXT("extra_noise"), D)) ExtraNoiseScale = FMath::Clamp(static_cast<float>(D), 0.0f, 1.0f);
	return true;
}

void UMarisOptiXFLSSonar::ApplyFaultsToPolar(float* OutPolar)
{
	if (!OutPolar)
	{
		return;
	}
	++FaultPingCounter;
	const int32 N = RangeBins * AzimuthBins;

	if (DropFrameProb > 0.0f)
	{
		const uint32 H = HashCombine(FaultPingCounter, 0x9E3779B9u);
		const float U = static_cast<float>(H & 0xFFFFu) / 65535.0f;
		if (U < DropFrameProb)
		{
			FMemory::Memzero(OutPolar, static_cast<SIZE_T>(N) * sizeof(float));
			return;
		}
	}

	if (InterferenceAmp > 0.0f)
	{
		const int32 ArcR = static_cast<int32>((FaultPingCounter * 37u) % static_cast<uint32>(FMath::Max(16, RangeBins - 8))) + 4;
		for (int32 r = FMath::Max(0, ArcR - 2); r <= FMath::Min(RangeBins - 1, ArcR + 2); ++r)
		{
			const float W = InterferenceAmp * (1.0f - 0.3f * FMath::Abs(r - ArcR));
			for (int32 b = 0; b < AzimuthBins; ++b)
			{
				OutPolar[r * AzimuthBins + b] = FMath::Clamp(OutPolar[r * AzimuthBins + b] + W, 0.0f, 1.0f);
			}
		}
	}

	if (ExtraNoiseScale > 0.0f)
	{
		for (int32 i = 0; i < N; ++i)
		{
			const uint32 H = HashCombine(FaultPingCounter * 1315423911u, static_cast<uint32>(i));
			const float U = static_cast<float>(H & 0xFFFFu) / 65535.0f;
			OutPolar[i] = FMath::Clamp(OutPolar[i] + ExtraNoiseScale * U, 0.0f, 1.0f);
		}
	}

	if (DeadBeamCount > 0 && DeadBeamStart < AzimuthBins)
	{
		const int32 B0 = FMath::Clamp(DeadBeamStart, 0, AzimuthBins);
		const int32 B1 = FMath::Clamp(DeadBeamStart + DeadBeamCount, 0, AzimuthBins);
		for (int32 r = 0; r < RangeBins; ++r)
		{
			float* Row = OutPolar + r * AzimuthBins;
			for (int32 b = B0; b < B1; ++b)
			{
				Row[b] = 0.0f;
			}
		}
	}
}

void UMarisOptiXFLSSonar::SyncWaterZoneIfPresent(double TimeSec)
{
	// Dynamic wave surface from AcousticWaterEnvironment is handled by ApplyWorldWaterEnvironmentIfPresent.
	if (!AcousticSubsystem.IsValid())
	{
		return;
	}
	if (UWorld* World = GetWorld())
	{
		if (TActorIterator<AAcousticWaterEnvironment> It(World); It)
		{
			if (It->bEnableDynamicWaveSurface)
			{
				It->ApplyEnvironmentToWorld(TimeSec);
			}
		}
	}
}

void UMarisOptiXFLSSonar::CaptureToShm(
	MarisIpcServerHandle IpcServer,
	uint64 SeqId,
	uint64 SimTimeNs)
{
    if (bNativeFixtureRequested)
    {
        if (!NativeFixture.IsValid() || !NativeFixture->IsArmed()) return;
        const int32 N=RangeBins*AzimuthBins;
        const bool HasShm=IpcServer && ShmPtr && ShmSlotIdx>=0;
        if (HasShm && ShmByteSize!=uint64(N)*sizeof(float)) return;
        float* Polar=HasShm?static_cast<float*>(ShmPtr):LocalBuffer.GetData();
        FString Error;
        if (!NativeFixture->Render(GetComponentTransform(),SeqId,SimTimeNs,Polar,Error))
        {
            UE_LOG(LogMarisSim,Error,TEXT("Native fixture capture failed: %s"),*Error);
            return;
        }
        for (int32 I=0;I<N;++I) LatestPolarU8[I]=uint8(FMath::Clamp(Polar[I],0.f,1.f)*255.f);
        LatestSeqId=int64(SeqId); bPreviewDirty=true;
        if (HasShm) FMarisRuntimeLoader::Get().Api().ipc_server_commit_slot(IpcServer,ShmSlotIdx,SeqId,SimTimeNs);
        return;
    }
	if (!SensorHandle || !AcousticSubsystem.IsValid())
	{
		return;
	}

	const bool bHasShm = (IpcServer != nullptr && ShmPtr != nullptr && ShmSlotIdx >= 0);
	const int32 Channels = 1 + (bWaterLayers ? 4 : 0) +
		(bOutputGroundTruth ? 1 : 0) +
		(bOutputDecomp ? 3 : 0) +
		(bOutputRangeNormal ? 1 : 0);
	const int32 N = RangeBins * AzimuthBins;

	float* OutPolar = nullptr;
	if (bHasShm)
	{
		if (ShmByteSize<uint64(Channels)*N*sizeof(float) || (bWaterLayers && ShmByteSize!=uint64(Channels)*N*sizeof(float))) return;
		OutPolar = static_cast<float*>(ShmPtr);
	}
	else
	{
		const int32 NeededFloats = Channels * N;
		if (LocalBuffer.Num() != NeededFloats)
		{
			LocalBuffer.SetNumZeroed(NeededFloats);
		}
		OutPolar = LocalBuffer.GetData();
	}
	if (!OutPolar)
	{
		return;
	}

	AcousticSubsystem->TickDynamicActors();

	FVector LinVelCm = FVector::ZeroVector;
	FVector OwnerVelCm = FVector::ZeroVector;
	FVector AngVelRad = FVector::ZeroVector;
	if (AActor* Owner = GetAttachmentRootActor())
	{
		OwnerVelCm = Owner->GetVelocity();
		LinVelCm = OwnerVelCm;
		if (UPrimitiveComponent* Prim = Cast<UPrimitiveComponent>(Owner->GetRootComponent()))
		{
			AngVelRad = Prim->GetPhysicsAngularVelocityInRadians();
			if (Prim->IsSimulatingPhysics())
			{
				// Velocity at the phase centre includes omega cross mounting offset.
				LinVelCm = Prim->GetPhysicsLinearVelocityAtPoint(GetComponentLocation());
			}
		}
	}

	const double TimeSec = static_cast<double>(SimTimeNs) * 1e-9;
	if ((WaterSyncCounter++ % 4u) == 0u)
	{
		SyncWaterZoneIfPresent(TimeSec);
	}

	if (bEnableThrusterSelfNoise)
	{
		const float SpeedMps = static_cast<float>(OwnerVelCm.Size()) * 0.01f;
		const float TargetNoise = FMath::Clamp(BaseSelfNoiseLevel + 0.12f * SpeedMps, 0.0f, SonarCfg.receiver ? 1.0f : 0.95f);
		if (FMath::Abs(TargetNoise - SonarCfg.self_noise_level) > 0.02f)
		{
			auto Next = SonarCfg;
			Next.self_noise_level = TargetNoise;
			if (AcousticSubsystem->UpdateSensorConfig(SensorHandle, ReceiverHistory.Bind(Next)))
			{
				SonarCfg = Next;
				ReceiverHistory.SelfNoiseChanged();
			}
		}
	}

	int32 NextChannel = 1;

	AcousticRenderOutputs Out{};
	AcousticReceiverIO ReceiverIO{};
	if (SonarCfg.receiver && bEnableThrusterSelfNoise)
	{
		ReceiverHistory.Begin(ReceiverIO, SonarCfg);
		Out.noise_fork = &ReceiverIO.fork;
	}
	Out.polar_intensity = OutPolar;
	if (bOutputGroundTruth && ScratchSemanticIds.Num() == N * 2)
	{
		Out.gt_semantic_instance = ScratchSemanticIds.GetData();
		++NextChannel;
	}
	if (bOutputDecomp)
	{
		Out.decomp_direct = OutPolar + NextChannel * N;
		Out.decomp_multipath = OutPolar + (NextChannel + 1) * N;
		Out.decomp_reverb = OutPolar + (NextChannel + 2) * N;
		NextChannel += 3;
	}
	if (bOutputRangeNormal && ScratchRangeNormal.Num() == N * 4)
	{
		Out.gt_range_normal = ScratchRangeNormal.GetData();
	}

	// Explicit preview rigs retain their isolated WaterPolar diagnostic.
	// Native pressure, decomposition and truth come from the physical field.
	FAcousticMediumView View;
	AcousticMediumSnapshot Snapshot{};
	const auto* Session = GetWorld()->GetSubsystem<UMarisSimSubsystem>();
	const auto* Physical = Session && !bWaterLayers ? Session->GetWaterField() : nullptr;
	if (Physical)
	{
		if (!Physical->frame.matches(TimeSec, Physical->tick)) return;
		Snapshot = View.Bind(Physical->frame);
		if (!WaterLayout) WaterLayout = MakeShared<FJsonObject>();
		WaterLayout->SetStringField(TEXT("layout"), TEXT("native_medium_v2"));
		WaterLayout->SetBoolField(TEXT("faults_enabled"), DropFrameProb > 0 || DeadBeamCount > 0 ||
			InterferenceAmp > 0 || ExtraNoiseScale > 0);
		WaterLayout->SetNumberField(TEXT("water_tick"), Physical->frame.tick);
		WaterLayout->SetNumberField(TEXT("channels"), Channels);
		WaterLayout->SetNumberField(TEXT("rows"), RangeBins);
		WaterLayout->SetNumberField(TEXT("beams"), AzimuthBins);
		WaterLayout->SetStringField(TEXT("mode"), GetActiveModeString());
		WaterLayout->SetNumberField(TEXT("min_m"), SonarCfg.range_min_m);
		WaterLayout->SetNumberField(TEXT("max_m"), SonarCfg.range_max_m);
	}
	FString Err;
	if (!AcousticSubsystem->RenderPing(SensorHandle, GetComponentTransform(), LinVelCm, AngVelRad, TimeSec, Out, Err, Physical ? &Snapshot : nullptr))
	{
		UE_LOG(LogMarisSim, Error, TEXT("UMarisOptiXFLSSonar RenderPing failed: %s"), *Err);
		return;
	}

	if (Out.noise_fork) ReceiverHistory.Commit();
	ApplyFaultsToPolar(OutPolar);
	const float* Preview = OutPolar;
	if (bWaterLayers)
	{
		const auto* Sim = GetWorld()->GetSubsystem<UMarisSimSubsystem>();
		const auto* Field = Sim ? Sim->GetWaterField() : nullptr;
		if (!Field) return;
		float* Layers = OutPolar + (Channels-4)*N;
		MarisWater::Fan Fan{MarisWater::transform(GetComponentTransform()), RangeBins, AzimuthBins,
			SonarCfg.range_min_m, SonarCfg.range_max_m, FMath::DegreesToRadians(SonarCfg.azimuth_fov_deg),
			FMath::DegreesToRadians(SonarCfg.elevation_fov_deg), SonarCfg.mode==ACOUSTIC_MODE_M1200D_HF_2100KHZ};
		// Reject packets whose near face is wholly behind a visibility blocker.
		// Centre-line approximation, not an elevation-resolved acoustic shadow.
		const FCollisionQueryParams Params(SCENE_QUERY_STAT(MarisCloudVisibility), false, GetOwner());
		const FVector Start = GetComponentLocation();
		MarisWater::polar(*Field,Fan,OutPolar,Layers,MarisWater::Workers{},[&](const MarisWater::Cloud& C)
		{
			const FVector Delta = FVector(C.p.x,C.p.y,C.p.z)*100 - Start;
			const double Radius = C.radius*100;
			if (Delta.SizeSquared() <= Radius*Radius) return true;
			return !GetWorld()->LineTraceTestByChannel(Start, Start+Delta-Delta.GetSafeNormal()*Radius,
				ECC_Visibility, Params);
		});
		Preview = Layers;
		WaterLayout->SetNumberField(TEXT("channels"), Channels);
		WaterLayout->SetNumberField(TEXT("rows"), RangeBins);
		WaterLayout->SetNumberField(TEXT("beams"), AzimuthBins);
		WaterLayout->SetStringField(TEXT("mode"), GetActiveModeString());
		WaterLayout->SetNumberField(TEXT("min_m"), Fan.nearM);
		WaterLayout->SetNumberField(TEXT("max_m"), Fan.farM);
		WaterLayout->SetNumberField(TEXT("azimuth_deg"), SonarCfg.azimuth_fov_deg);
		WaterLayout->SetNumberField(TEXT("elevation_deg"), SonarCfg.elevation_fov_deg);
	}

	if (LatestPolarU8.Num() != N)
	{
		LatestPolarU8.SetNumZeroed(N);
	}
	for (int32 i = 0; i < N; ++i)
	{
		LatestPolarU8[i] = static_cast<uint8>(FMath::Clamp(Preview[i], 0.0f, 1.0f) * 255.0f);
	}
	LatestSeqId = static_cast<int64>(SeqId);
	bPreviewDirty = true;

	int32 FillIdx = 1;
	if (bOutputGroundTruth && ScratchSemanticIds.Num() == N * 2)
	{
		float* OutSem = OutPolar + FillIdx * N;
		for (int32 i = 0; i < N; ++i)
		{
			OutSem[i] = static_cast<float>(ScratchSemanticIds[i * 2]);
		}
		++FillIdx;
	}
	if (bOutputDecomp)
	{
		FillIdx += 3;
	}
	if (bOutputRangeNormal && ScratchRangeNormal.Num() == N * 4)
	{
		float* OutRange = OutPolar + FillIdx * N;
		for (int32 i = 0; i < N; ++i)
		{
			OutRange[i] = ScratchRangeNormal[i * 4];
		}
	}

	if (bHasShm)
	{
		if (FMarisRuntimeLoader::Get().Api().ipc_server_commit_slot(IpcServer, ShmSlotIdx, SeqId, SimTimeNs)==0 && (bWaterLayers || Physical))
			WaterSequence = SeqId;
	}
}

void UMarisOptiXFLSSonar::ShutdownSensor()
{
    NativeFixture.Reset();
	if (SensorHandle && AcousticSubsystem.IsValid())
	{
		AcousticSubsystem->DestroySensor(SensorHandle);
		SensorHandle = nullptr;
	}
	ScratchSemanticIds.Empty();
	ScratchRangeNormal.Empty();
	ScratchWaterHeights.Empty();
	LocalBuffer.Empty();
	LatestPolarU8.Empty();
}

void UMarisOptiXFLSSonar::BeginDestroy()
{
	ShutdownSensor();
	Super::BeginDestroy();
}
