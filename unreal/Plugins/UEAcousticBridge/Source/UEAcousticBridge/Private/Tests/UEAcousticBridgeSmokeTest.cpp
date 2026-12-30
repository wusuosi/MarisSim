#include "Misc/AutomationTest.h"
#include "AcousticCoreLoader.h"
#include "AcousticPhysicalMaterial.h"
#include "AcousticWaterEnvironment.h"
#include "UEAcousticBridgeModule.h"
#include "Adapters/UEAcousticCoords.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

#if WITH_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FUEAcousticBridgeCoreSmokeTest,
	"UEAcousticBridge.CoreLoaderAndRenderSmoke",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FUEAcousticBridgeCoreSmokeTest::RunTest(const FString& Parameters)
{
	FString Err;
	const bool bLoaded = FAcousticCoreLoader::Get().EnsureLoaded(Err);
	TestTrue(FString::Printf(TEXT("Load libacoustic_core.so (%s)"), *Err), bLoaded);
	if (!bLoaded)
	{
		return false;
	}

	const FAcousticCoreAPI& Api = FAcousticCoreLoader::Get().GetApi();
	AcousticSceneHandle Scene = nullptr;
	int Rc = Api.create_scene(0, &Scene);
	TestEqual(TEXT("acoustic_create_scene_v2 rc"), Rc, 0);
	TestNotNull(TEXT("Scene handle"), Scene);
	if (Rc != 0 || !Scene)
	{
		return false;
	}

	// Upload a UE-coordinate concrete target box converted via UEAcousticCoords (200 cm cube at X=500 cm)
	const float BoxVertsCm[8][3] = {
		{400, -100, -100}, {600, -100, -100}, {600, 100, -100}, {400, 100, -100},
		{400, -100,  100}, {600, -100,  100}, {600, 100,  100}, {400, 100,  100}
	};
	TArray<float> VertsAc;
	VertsAc.SetNumUninitialized(24);
	for (int i = 0; i < 8; ++i)
	{
		UEAcousticCoords::PositionCmToAcousticM(FVector(BoxVertsCm[i][0], BoxVertsCm[i][1], BoxVertsCm[i][2]), &VertsAc[i * 3]);
	}
	const uint32 Tris[36] = {
		0,1,2, 0,2,3,  4,6,5, 4,7,6,
		0,5,1, 0,4,5,  2,7,3, 2,6,7,
		1,6,2, 1,5,6,  3,4,0, 3,7,4
	};
	uint32 TriMats[12];
	for (int i = 0; i < 12; ++i) TriMats[i] = 1; // steel

	AcousticMeshDesc Mesh{};
	Mesh.mesh_id = 1;
	Mesh.vertices_xyz = VertsAc.GetData();
	Mesh.num_vertices = 8;
	Mesh.indices_tri = Tris;
	Mesh.num_triangles = 12;
	Mesh.tri_material_ids = TriMats;
	Mesh.semantic_id = 77;
	Mesh.instance_id = 1;
	TestEqual(TEXT("acoustic_upsert_mesh rc"), Api.upsert_mesh(Scene, &Mesh), 0);

	AcousticSonarConfig Cfg{};
	Cfg.struct_size = sizeof(AcousticSonarConfig);
	Cfg.api_version = ACOUSTIC_API_VERSION;
	Cfg.mode = ACOUSTIC_MODE_M1200D_LF_1200KHZ;
	Cfg.backend = ACOUSTIC_BACKEND_ELEMENT_HQ;
	Cfg.range_min_m = 0.1f;
	Cfg.range_max_m = 12.0f;
	Cfg.num_beams = 512;
	Cfg.num_elements = 256;
	Cfg.num_range_bins = 512;
	Cfg.rays_per_beam = 256;
	Cfg.max_bounces = 2;
	Cfg.gain_db = 3.0f;
	Cfg.tvg_spread_factor = 1.05f;
	Cfg.tvg_absorption_comp = 0.25f;
	Cfg.dynamic_range_db = 55.0f;
	Cfg.cartesian_width = 512;
	Cfg.cartesian_height = 256;
	Cfg.output_mask = ACOUSTIC_OUT_POLAR_INTENSITY | ACOUSTIC_OUT_GT_SEMANTIC_INSTANCE;
	Cfg.random_seed = 1234;

	AcousticSensorHandle Sensor = nullptr;
	TestEqual(TEXT("acoustic_create_sensor rc"), Api.create_sensor(Scene, &Cfg, &Sensor), 0);

	TArray<float> Polar;
	Polar.SetNumZeroed(512 * 512);
	TArray<uint32> GtSem;
	GtSem.SetNumZeroed(512 * 512 * 2);

	AcousticPoseMotion Pose{};
	UEAcousticCoords::TransformToAcousticRowMajor4x4(FTransform::Identity, Pose.transform_4x4);
	AcousticFrameStats Stats{};

	AcousticRenderOutputs Out{};
	Out.polar_intensity = Polar.GetData();
	Out.gt_semantic_instance = GtSem.GetData();
	Out.stats = &Stats;

	TestEqual(TEXT("acoustic_render_ping rc"), Api.render_ping(Sensor, &Pose, &Out), 0);

	float MaxVal = 0.0f;
	uint32 HitSem77 = 0;
	for (int i = 0; i < Polar.Num(); ++i)
	{
		MaxVal = FMath::Max(MaxVal, Polar[i]);
		if (GtSem[i * 2] == 77u) ++HitSem77;
	}
	TestTrue(TEXT("Non-zero polar sonar intensity"), MaxVal > 0.3f);
	TestTrue(TEXT("Semantic hit on steel target"), HitSem77 > 50u);

	UE_LOG(LogUEAcousticBridge, Log,
		TEXT("UE5.9 Smoke Test PASSED: max_polar=%.3f, sem77_hits=%u, gpu_ms=%.2f ms"),
		MaxVal, HitSem77, Stats.total_frame_ms);

	Api.destroy_sensor(Sensor);
	Api.destroy_scene(Scene);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FUEAcousticBridgeFoundationTest,
	"UEAcousticBridge.FoundationMaterialsAndWaterEnv",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FUEAcousticBridgeFoundationTest::RunTest(const FString& Parameters)
{
	FString Err;
	if (!FAcousticCoreLoader::Get().EnsureLoaded(Err))
	{
		AddError(Err);
		return false;
	}
	const FAcousticCoreAPI& Api = FAcousticCoreLoader::Get().GetApi();

	// 1. Validate UAcousticPhysicalMaterial presets (Steel vs Rubber absorber) inside OptiX
	UAcousticPhysicalMaterial* MatSteel = NewObject<UAcousticPhysicalMaterial>();
	MatSteel->ApplyPreset(EAcousticMaterialPreset::Steel);
	UAcousticPhysicalMaterial* MatRubber = NewObject<UAcousticPhysicalMaterial>();
	MatRubber->ApplyPreset(EAcousticMaterialPreset::Rubber);

	TestTrue(TEXT("Steel impedance > Rubber"), MatSteel->AcousticImpedance > MatRubber->AcousticImpedance * 10.0f);
	TestTrue(TEXT("Rubber transmission loss >= 0.7"), MatRubber->TransmissionLoss >= 0.7f);

	auto RenderPlateWithMat = [&](const UAcousticPhysicalMaterial* Mat) -> float
	{
		AcousticSceneHandle Scene = nullptr;
		if (Api.create_scene(0, &Scene) != 0 || !Scene) return -1.0f;
		const AcousticMaterialDesc MatDesc = Mat->ToAcousticMaterialDesc(10u);
		Api.register_materials(Scene, &MatDesc, 1);

		const float Verts[12] = { 5.0f, -1.0f, -1.0f,  5.0f, 1.0f, -1.0f,  5.0f, 1.0f, 1.0f,  5.0f, -1.0f, 1.0f };
		const uint32 Tris[6] = { 0, 1, 2,  0, 2, 3 };
		const uint32 TriMats[2] = { 10u, 10u };
		AcousticMeshDesc Md{};
		Md.mesh_id = 1; Md.vertices_xyz = Verts; Md.num_vertices = 4;
		Md.indices_tri = Tris; Md.num_triangles = 2; Md.tri_material_ids = TriMats;
		Md.semantic_id = static_cast<uint32>(Mat->SemanticId); Md.instance_id = 1;
		Api.upsert_mesh(Scene, &Md);

		AcousticSonarConfig Cfg{};
		Cfg.struct_size = sizeof(Cfg); Cfg.api_version = ACOUSTIC_API_VERSION;
		Cfg.mode = ACOUSTIC_MODE_M1200D_LF_1200KHZ; Cfg.backend = ACOUSTIC_BACKEND_ELEMENT_HQ;
		Cfg.num_elements = 64; Cfg.range_min_m = 0.2f; Cfg.range_max_m = 10.0f;
		Cfg.num_beams = 256; Cfg.num_range_bins = 256; Cfg.rays_per_beam = 256; Cfg.max_bounces = 1;
		Cfg.gain_db = 3.0f; Cfg.tvg_spread_factor = 1.05f; Cfg.tvg_absorption_comp = 0.25f;
		Cfg.dynamic_range_db = 55.0f; Cfg.cartesian_width = 256; Cfg.cartesian_height = 128;
		Cfg.output_mask = ACOUSTIC_OUT_DECOMP_DIRECT; Cfg.random_seed = 77;
		AcousticSensorHandle Sensor = nullptr;
		Api.create_sensor(Scene, &Cfg, &Sensor);

		TArray<float> Direct;
		Direct.SetNumZeroed(256 * 256);
		AcousticPoseMotion Pose{};
		UEAcousticCoords::TransformToAcousticRowMajor4x4(FTransform::Identity, Pose.transform_4x4);
		AcousticRenderOutputs Out{};
		Out.decomp_direct = Direct.GetData();
		Api.render_ping(Sensor, &Pose, &Out);

		float Peak = 0.0f;
		for (float V : Direct) Peak = FMath::Max(Peak, V);
		Api.destroy_sensor(Sensor);
		Api.destroy_scene(Scene);
		return Peak;
	};

	const float SteelPeak = RenderPlateWithMat(MatSteel);
	const float RubberPeak = RenderPlateWithMat(MatRubber);
	UE_LOG(LogUEAcousticBridge, Log,
		TEXT("Foundation Material Test: SteelPeak=%.3f, RubberPeak=%.3f"), SteelPeak, RubberPeak);
	TestTrue(TEXT("Steel echo stronger than anechoic rubber"), SteelPeak > RubberPeak + 0.15f);

	// 2. Validate AAcousticWaterEnvironment clarity presets & optical/acoustic monotonic coupling
	AAcousticWaterEnvironment* WaterEnv = NewObject<AAcousticWaterEnvironment>();
	const EAcousticWaterClarityPreset Presets[5] = {
		EAcousticWaterClarityPreset::PoolClear,
		EAcousticWaterClarityPreset::OpenOcean,
		EAcousticWaterClarityPreset::CoastalHarbor,
		EAcousticWaterClarityPreset::TurbidEstuary,
		EAcousticWaterClarityPreset::SiltStorm
	};
	float PrevTurb = -1.0f;
	float PrevFog = -1.0f;
	for (int i = 0; i < 5; ++i)
	{
		WaterEnv->ApplyClarityPreset(Presets[i]);
		const float Turb = WaterEnv->ComputeAcousticTurbidity();
		const float Fog = WaterEnv->ComputeOpticalFogDensity();
		TestTrue(TEXT("Acoustic turbidity strictly increases across clarity presets"), Turb > PrevTurb);
		TestTrue(TEXT("Optical fog density strictly increases across clarity presets"), Fog > PrevFog);
		PrevTurb = Turb;
		PrevFog = Fog;
	}

	UE_LOG(LogUEAcousticBridge, Log,
		TEXT("Foundation WaterEnv Test PASSED: SiltStorm Turbidity=%.5f, FogDensity=%.5f"), PrevTurb, PrevFog);
	return true;
}

#endif // WITH_AUTOMATION_TESTS
