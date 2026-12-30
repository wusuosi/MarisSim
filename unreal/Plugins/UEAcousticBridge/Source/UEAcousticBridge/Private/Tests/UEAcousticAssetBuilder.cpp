#if WITH_EDITOR && WITH_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "AcousticCalibrationPool.h"
#include "AcousticPhysicalMaterial.h"
#include "UEAcousticBridgeModule.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/World.h"
#include "Factories/WorldFactory.h"
#include "HAL/FileManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionCameraVectorWS.h"
#include "Materials/MaterialExpressionCameraPositionWS.h"
#include "Materials/MaterialExpressionComponentMask.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionFresnel.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionSceneTexture.h"
#include "Materials/MaterialExpressionSceneDepth.h"
#include "Materials/MaterialExpressionScreenPosition.h"
#include "Materials/MaterialExpressionTime.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionWorldPosition.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

namespace
{
	UPackage* PrepareCleanPackage(const FString& LongPackageName, const FString& Ext)
	{
		if (UPackage* Existing = FindPackage(nullptr, *LongPackageName))
		{
			ResetLoaders(Existing);
		}
		const FString Filename = FPackageName::LongPackageNameToFilename(LongPackageName, Ext);
		if (IFileManager::Get().FileExists(*Filename))
		{
			IFileManager::Get().Delete(*Filename, false, true);
		}
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(Filename), true);
		return CreatePackage(*LongPackageName);
	}

	bool SaveAssetPackage(UPackage* Pkg, UObject* Asset, const FString& LongPackageName, const FString& Ext)
	{
		if (!Pkg || !Asset)
		{
			return false;
		}
		FAssetRegistryModule::AssetCreated(Asset);
		Pkg->MarkPackageDirty();

		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArgs.SaveFlags = SAVE_NoError;
		const FString Filename = FPackageName::LongPackageNameToFilename(LongPackageName, Ext);
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(Filename), true);
		return UPackage::SavePackage(Pkg, Asset, *Filename, SaveArgs);
	}

	// -------------------------------------------------------------------------
	// Underwater Beer-Lambert post process, rebuilt in LINEAR HDR space.
	// Akkaynak-Treibitz two-coefficient radiative transfer + depth-aware forward
	// scatter PSF + world-space animated caustics + dome-port lens signature.
	// -------------------------------------------------------------------------
	UMaterial* CreateBeerLambertPostProcessMaterial(const FString& LongPkgName, const FString& AssetName)
	{
		UPackage* Pkg = PrepareCleanPackage(LongPkgName, FPackageName::GetAssetPackageExtension());
		UMaterial* Mat = NewObject<UMaterial>(Pkg, *AssetName, RF_Public | RF_Standalone);
		Mat->PreEditChange(nullptr);
		Mat->MaterialDomain = MD_PostProcess;
		Mat->BlendableLocation = BL_BeforeTonemapping;

		auto AddExpr = [&](auto* Expr)
		{
			Mat->GetExpressionCollection().AddExpression(Expr);
			return Expr;
		};

		auto* ScreenPos = AddExpr(NewObject<UMaterialExpressionScreenPosition>(Mat));

		auto* WorldPos = AddExpr(NewObject<UMaterialExpressionWorldPosition>(Mat));

		auto* CamVec = AddExpr(NewObject<UMaterialExpressionCameraVectorWS>(Mat));

		auto* SceneDepthNode = AddExpr(NewObject<UMaterialExpressionSceneDepth>(Mat));

		auto* TexColor = AddExpr(NewObject<UMaterialExpressionSceneTexture>(Mat));
		TexColor->SceneTextureId = ESceneTextureId::PPI_PostProcessInput0;
		TexColor->bFiltered = true;

		auto* MaskRGB = AddExpr(NewObject<UMaterialExpressionComponentMask>(Mat));
		MaskRGB->Input.Connect(0, TexColor);
		MaskRGB->R = 1; MaskRGB->G = 1; MaskRGB->B = 1; MaskRGB->A = 0;

		auto AddVec = [&](const TCHAR* Name, FLinearColor Default)
		{
			auto* V = AddExpr(NewObject<UMaterialExpressionVectorParameter>(Mat));
			V->ParameterName = Name;
			V->DefaultValue = Default;
			return V;
		};
		auto AddScl = [&](const TCHAR* Name, float Default)
		{
			auto* S = AddExpr(NewObject<UMaterialExpressionScalarParameter>(Mat));
			S->ParameterName = Name;
			S->DefaultValue = Default;
			return S;
		};

		auto* VecExtinction  = AddVec(TEXT("ExtinctionRGB"),          FLinearColor(0.14f, 0.045f, 0.032f, 1.0f));
		auto* VecBackscatter = AddVec(TEXT("BackscatterCoeffRGB"),    FLinearColor(0.065f, 0.028f, 0.020f, 1.0f));
		auto* VecScatter     = AddVec(TEXT("ScatterColor"),           FLinearColor(0.08f, 0.34f, 0.50f, 1.0f));
		auto* SclFwd         = AddScl(TEXT("ForwardScatterStrength"), 0.15f);
		auto* SclCaustics    = AddScl(TEXT("CausticsStrength"),       0.25f);
		auto* SclSurfaceZ    = AddScl(TEXT("WaterSurfaceZCm"),        0.0f);
		auto* SclKd          = AddScl(TEXT("KdDownwelling"),          0.18f);
		auto* SclMaxDist     = AddScl(TEXT("MaxEffectDistM"),         80.0f);
		auto* SclCA          = AddScl(TEXT("ChromaticAberrationStrength"), 0.18f);
		auto* SclVignette    = AddScl(TEXT("VignetteStrength"),       0.22f);
		auto* SclNoise       = AddScl(TEXT("SensorNoiseStrength"),    0.010f);
		auto* SclBlend       = AddScl(TEXT("UnderwaterBlend"),        1.0f);
		auto* SclBypass      = AddScl(TEXT("DebugBypass"),            0.0f);

		auto* Custom = AddExpr(NewObject<UMaterialExpressionCustom>(Mat));
		Custom->Description = TEXT("UnderwaterRadiativeTransfer");
		Custom->OutputType = CMOT_Float3;
		Custom->Preamble = TEXT(
			"float2 ac_hash22(float2 p) {\n"
			"    float3 p3 = frac(float3(p.xyx) * float3(0.1031, 0.1030, 0.0973));\n"
			"    p3 += dot(p3, p3.yzx + 33.33);\n"
			"    return frac((p3.xx + p3.yz) * p3.zy);\n"
			"}\n"
			"float ac_voronoi(float2 p) {\n"
			"    float2 ip = floor(p); float2 fp = frac(p);\n"
			"    float d = 8.0;\n"
			"    for (int y = -1; y <= 1; ++y)\n"
			"    for (int x = -1; x <= 1; ++x) {\n"
			"        float2 g = float2(x, y);\n"
			"        float2 o = ac_hash22(ip + g);\n"
			"        float2 r = g + o - fp;\n"
			"        d = min(d, dot(r, r));\n"
			"    }\n"
			"    return sqrt(d);\n"
			"}\n"
			"float ac_voroEdge(float2 p) {\n"
			"    float2 ip = floor(p); float2 fp = frac(p);\n"
			"    float d1 = 8.0; float d2 = 8.0;\n"
			"    for (int y = -1; y <= 1; ++y)\n"
			"    for (int x = -1; x <= 1; ++x) {\n"
			"        float2 g = float2(x, y);\n"
			"        float2 o = ac_hash22(ip + g);\n"
			"        float2 r = g + o - fp;\n"
			"        float d = dot(r, r);\n"
			"        if (d < d1) { d2 = d1; d1 = d; } else if (d < d2) { d2 = d; }\n"
			"    }\n"
			"    return sqrt(d2) - sqrt(d1);\n"
			"}\n"
			"float ac_caustic(float2 p, float t) {\n"
			"    // Dual-layer high-frequency Voronoi edge filaments (~0.12 m / ~0.07 m cells)\n"
			"    float e1 = ac_voroEdge(p * 6.5 + float2(t * 0.050, t * 0.033));\n"
			"    float e2 = ac_voroEdge(p * 11.0 * float2(0.86, 0.60) + float2(-t * 0.041, t * 0.057) + 7.31);\n"
			"    float n1 = 1.0 - smoothstep(0.0, 0.10, e1);\n"
			"    float n2 = 1.0 - smoothstep(0.0, 0.08, e2);\n"
			"    return saturate(n1 * 0.75 + n2 * 0.55);\n"
			"}\n");
		Custom->Code = TEXT(
			"float2 uv = UV;\n"
			"float2 bufUV = GetDefaultSceneTextureUV(Parameters, 14);\n"
			"float2 depthUV = GetDefaultSceneTextureUV(Parameters, 1);\n"
			"float2 normUV = GetDefaultSceneTextureUV(Parameters, 8);\n"
			"if (DebugBypass > 0.5 && DebugBypass < 1.5) { return SceneColor; }\n"
			"if (DebugBypass > 4.5) { return float4(uv.y < 0.333 ? ExtinctionRGB.rgb * 300.0 : (uv.y < 0.666 ? ScatterColor.rgb * 0.03 : BackscatterCoeffRGB.rgb * 300.0), 1.0); }\n"
			"// Clamp every explicit scene-texture tap inside the bilinear-safe BufferUV box\n"
			"float2 uvMin = View.BufferBilinearUVMinMax.xy + View.BufferSizeAndInvSize.zw * 0.5;\n"
			"float2 uvMax = View.BufferBilinearUVMinMax.zw - View.BufferSizeAndInvSize.zw * 0.5;\n"
			"// Stored scene color = physical radiance * View.PreExposure; transfer runs in physical domain\n"
			"float preExp = max(View.PreExposure, 1e-4);\n"
			"float linearDepthCm = SceneDepthCm;\n"
			"bool bSky = (linearDepthCm > 50000.0);\n"
			"float3 viewDir = -normalize(CamVec + float3(0.0, 0.0, 1e-5));\n"
			"float cosRay = max(0.2, dot(-CamVec, View.ViewForward));\n"
			"float rayLengthCm = linearDepthCm / cosRay;\n"
			"float3 camPos = WorldPos + CamVec * rayLengthCm;\n"
			"float camDepthM = (WaterSurfaceZCm - camPos.z) * 0.01;\n"
			"float z;\n"
			"float dw;\n"
			"if (bSky) {\n"
			"    float toSurface = (viewDir.z > 0.05) ? clamp(camDepthM / max(viewDir.z, 0.05), 0.0, MaxEffectDistM) : MaxEffectDistM;\n"
			"    z = toSurface;\n"
			"    dw = (viewDir.z > 0.05) ? 0.0 : max(0.0, camDepthM);\n"
			"} else {\n"
			"    z = min(rayLengthCm * 0.01, MaxEffectDistM);\n"
			"    dw = max(0.0, (WaterSurfaceZCm - WorldPos.z) * 0.01);\n"
			"}\n"
			"// Depth-aware forward-scattering PSF (dual ring, 12 taps) in BufferUV space\n"
			"float tauS = ForwardScatterStrength * z;\n"
			"float blurPx = clamp(tauS * 3.0, 0.0, 10.0) * smoothstep(1.5, 4.0, z);\n"
			"float3 J = SceneColor / preExp;\n"
			"if (blurPx > 0.3 && !bSky) {\n"
			"    float centerD = linearDepthCm;\n"
			"    float wSum = 1.0;\n"
			"    float2 invSize = View.BufferSizeAndInvSize.zw;\n"
			"    [unroll] for (int ring = 0; ring < 2; ++ring) {\n"
			"        float rr = (ring == 0) ? 0.55 : 1.0;\n"
			"        float rw = (ring == 0) ? 1.0 : 0.6;\n"
			"        [unroll] for (int i = 0; i < 6; ++i) {\n"
			"            float a = (float(i) + 0.5 * float(ring)) * 1.04719755;\n"
			"            float2 off = float2(cos(a), sin(a)) * blurPx * rr * invSize;\n"
			"            float2 suv = clamp(bufUV + off, uvMin, uvMax);\n"
			"            float2 duv = clamp(depthUV + off, uvMin, uvMax);\n"
			"            float3 s = SceneTextureLookup(suv, 14, false).rgb / preExp;\n"
			"            float sd = ConvertFromDeviceZ(SceneTextureLookup(duv, 1, false).r);\n"
			"            float w = rw * exp(-abs(sd - centerD) * 0.02);\n"
			"            J += s * w; wSum += w;\n"
			"        }\n"
			"    }\n"
			"    J /= wSum;\n"
			"}\n"
			"// Dome-port radial chromatic aberration in BufferUV space (subtle, zero ghosting)\n"
			"float2 cuv = uv - 0.5;\n"
			"float2 bufScale = (uvMax - uvMin);\n"
			"float caAmt = ChromaticAberrationStrength * dot(cuv, cuv) * 0.012;\n"
			"if (caAmt > 1e-6) {\n"
			"    float2 caOff = cuv * caAmt * bufScale;\n"
			"    J.r = lerp(J.r, SceneTextureLookup(clamp(bufUV + caOff, uvMin, uvMax), 14, false).r / preExp, 0.75);\n"
			"    J.b = lerp(J.b, SceneTextureLookup(clamp(bufUV - caOff, uvMin, uvMax), 14, false).b / preExp, 0.75);\n"
			"}\n"
			"// Downwelling attenuation + view geometry, physical radiance domain\n"
			"float downKd = exp(-KdDownwelling * dw);\n"
			"float vert = saturate(viewDir.z * 0.5 + 0.5);\n"
			"float3 Binf = ScatterColor.rgb * (0.42 + 0.85 * downKd) * lerp(0.55, 1.45, vert);\n"
			"Binf += ScatterColor.rgb * saturate(viewDir.z) * downKd * 0.40;\n"
			"// World-space animated dual-layer Voronoi filament caustics, up-facing surfaces only\n"
			"if (CausticsStrength > 0.001 && !bSky) {\n"
			"    float3 wn = SceneTextureLookup(clamp(normUV, uvMin, uvMax), 8, false).xyz * 2.0 - 1.0;\n"
			"    float upMask = saturate((wn.z - 0.25) / 0.25);\n"
			"    if (upMask > 0.01) {\n"
			"        float t = View.GameTime;\n"
			"        float2 cp = WorldPos.xy * 0.0125; // ~0.8 m base pitch, filaments at 0.12/0.07 m\n"
			"        float cG = ac_caustic(cp, t);\n"
			"        float cR = ac_caustic(cp * 1.013 + 0.017, t);\n"
			"        float cB = ac_caustic(cp * 0.987 - 0.013, t);\n"
			"        float meanExt = dot(ExtinctionRGB.rgb, float3(0.3333, 0.3333, 0.3334));\n"
			"        float causticAmp = CausticsStrength * 0.55 * (0.35 + 0.65 * downKd);\n"
			"        float3 caustic = float3(cR, cG, cB) * causticAmp * upMask * exp(-KdDownwelling * dw) * exp(-0.5 * meanExt * z);\n"
			"        J += caustic * float3(0.88, 0.96, 1.0) * saturate(1.0 - z / MaxEffectDistM);\n"
			"    }\n"
			"}\n"
			"// Akkaynak-Treibitz: I = J_psf * exp(-betaD*z) + Binf(dw,view) * (1 - exp(-betaB*z))\n"
			"float3 trans = exp(-ExtinctionRGB.rgb * z);\n"
			"float3 inscatter = Binf * (1.0 - exp(-BackscatterCoeffRGB.rgb * z));\n"
			"float3 col = J * trans + inscatter;\n"
			"// Gentle filmic highlight rolloff in standard physical HDR radiance units\n"
			"float knee = 2.4;\n"
			"float lumaP = dot(col, float3(0.2126, 0.7152, 0.0722));\n"
			"if (lumaP > knee) { float x = lumaP - knee; col *= (knee + x / (1.0 + x / (2.5 * knee))) / lumaP; }\n"
			"// Return to the pre-exposed stored domain expected by the tonemapper\n"
			"col *= preExp;\n"
			"// Dome vignette + high-ISO shadow grain\n"
			"float r2 = dot(cuv, cuv);\n"
			"col *= 1.0 - VignetteStrength * smoothstep(0.10, 0.62, r2);\n"
			"float luma = dot(col, float3(0.299, 0.587, 0.114));\n"
			"float n = frac(sin(dot(uv * View.BufferSizeAndInvSize.xy + View.GameTime * 61.7, float2(12.9898, 78.233))) * 43758.5453);\n"
			"col += (n - 0.5) * SensorNoiseStrength * exp(-luma * 5.0);\n"
			"// Apply only while the camera is submerged\n"
			"float subMask = smoothstep(0.0, 0.05, camDepthM) * UnderwaterBlend;\n"
			"if (DebugBypass > 3.5) { return float4(subMask * 300.0, saturate(camDepthM * 0.05) * 300.0, UnderwaterBlend * 300.0, 1.0); }\n"
			"return lerp(SceneColor, max(col, 0.0), subMask);\n");

		auto AddInput = [&](const TCHAR* Name, UMaterialExpression* Expr, int32 OutputIndex = 0)
		{
			FCustomInput& In = Custom->Inputs.AddDefaulted_GetRef();
			In.InputName = Name;
			In.Input.Connect(OutputIndex, Expr);
		};
		AddInput(TEXT("UV"), ScreenPos);
		AddInput(TEXT("WorldPos"), WorldPos);
		AddInput(TEXT("CamVec"), CamVec);
		AddInput(TEXT("SceneDepthCm"), SceneDepthNode);
		AddInput(TEXT("SceneColor"), MaskRGB);
		AddInput(TEXT("ExtinctionRGB"), VecExtinction);
		AddInput(TEXT("BackscatterCoeffRGB"), VecBackscatter);
		AddInput(TEXT("ScatterColor"), VecScatter);
		AddInput(TEXT("ForwardScatterStrength"), SclFwd);
		AddInput(TEXT("CausticsStrength"), SclCaustics);
		AddInput(TEXT("WaterSurfaceZCm"), SclSurfaceZ);
		AddInput(TEXT("KdDownwelling"), SclKd);
		AddInput(TEXT("MaxEffectDistM"), SclMaxDist);
		AddInput(TEXT("ChromaticAberrationStrength"), SclCA);
		AddInput(TEXT("VignetteStrength"), SclVignette);
		AddInput(TEXT("SensorNoiseStrength"), SclNoise);
		AddInput(TEXT("UnderwaterBlend"), SclBlend);
		AddInput(TEXT("DebugBypass"), SclBypass);

		Mat->GetEditorOnlyData()->EmissiveColor.Connect(0, Custom);
		Mat->UpdateCachedExpressionData();
		Mat->PostEditChange();

		SaveAssetPackage(Pkg, Mat, LongPkgName, FPackageName::GetAssetPackageExtension());
		return Mat;
	}

	// -------------------------------------------------------------------------
	// Lit translucent marine-snow particle: invisible in shadow, ignites inside
	// skylight shafts and ROV LED cones. Camera near-fade soft disc.
	// -------------------------------------------------------------------------
	UMaterial* CreateParticleMaterial(const FString& LongPkgName, const FString& AssetName)
	{
		UPackage* Pkg = PrepareCleanPackage(LongPkgName, FPackageName::GetAssetPackageExtension());
		UMaterial* Mat = NewObject<UMaterial>(Pkg, *AssetName, RF_Public | RF_Standalone);
		Mat->PreEditChange(nullptr);
		Mat->MaterialDomain = MD_Surface;
		Mat->BlendMode = BLEND_Translucent;
		Mat->SetShadingModel(MSM_DefaultLit);
		Mat->TranslucencyLightingMode = TLM_Surface;
		Mat->bUsedWithInstancedStaticMeshes = true;

		auto AddExpr = [&](auto* Expr)
		{
			Mat->GetExpressionCollection().AddExpression(Expr);
			return Expr;
		};

		auto* VecColor = AddExpr(NewObject<UMaterialExpressionVectorParameter>(Mat));
		VecColor->ParameterName = TEXT("ParticleColor");
		VecColor->DefaultValue = FLinearColor(0.62f, 0.66f, 0.63f, 1.0f);

		auto* SclOpacity = AddExpr(NewObject<UMaterialExpressionScalarParameter>(Mat));
		SclOpacity->ParameterName = TEXT("Opacity");
		SclOpacity->DefaultValue = 0.8f;

		auto* Fresnel = AddExpr(NewObject<UMaterialExpressionFresnel>(Mat));
		Fresnel->Exponent = 2.0f;
		Fresnel->BaseReflectFraction = 0.0f;

		auto* WPos = AddExpr(NewObject<UMaterialExpressionWorldPosition>(Mat));
		auto* CamPos = AddExpr(NewObject<UMaterialExpressionCameraPositionWS>(Mat));

		auto* ConstRough = AddExpr(NewObject<UMaterialExpressionConstant>(Mat));
		ConstRough->R = 0.85f;
		auto* ConstSpec = AddExpr(NewObject<UMaterialExpressionConstant>(Mat));
		ConstSpec->R = 0.1f;

		auto* CustomOp = AddExpr(NewObject<UMaterialExpressionCustom>(Mat));
		CustomOp->Description = TEXT("ParticleSoftDiscOpacity");
		CustomOp->OutputType = CMOT_Float1;
		CustomOp->Code = TEXT(
			"// True camera distance in cm (CameraVectorWS is a unit vector and cannot be used).\n"
			"float d = length(WorldPos - CamPos);\n"
			"float nearFade = smoothstep(12.0, 55.0, d);\n"
			"return Opacity * (1.0 - Fresnel) * nearFade;\n");
		{
			FCustomInput& In0 = CustomOp->Inputs.AddDefaulted_GetRef();
			In0.InputName = TEXT("WorldPos"); In0.Input.Connect(0, WPos);
			FCustomInput& In1 = CustomOp->Inputs.AddDefaulted_GetRef();
			In1.InputName = TEXT("Fresnel"); In1.Input.Connect(0, Fresnel);
			FCustomInput& In2 = CustomOp->Inputs.AddDefaulted_GetRef();
			In2.InputName = TEXT("Opacity"); In2.Input.Connect(0, SclOpacity);
			FCustomInput& In3 = CustomOp->Inputs.AddDefaulted_GetRef();
			In3.InputName = TEXT("CamPos"); In3.Input.Connect(0, CamPos);
		}

		Mat->GetEditorOnlyData()->BaseColor.Connect(0, VecColor);
		Mat->GetEditorOnlyData()->Roughness.Connect(0, ConstRough);
		Mat->GetEditorOnlyData()->Specular.Connect(0, ConstSpec);
		Mat->GetEditorOnlyData()->Opacity.Connect(0, CustomOp);
		Mat->UpdateCachedExpressionData();
		Mat->PostEditChange();

		SaveAssetPackage(Pkg, Mat, LongPkgName, FPackageName::GetAssetPackageExtension());
		return Mat;
	}

	// -------------------------------------------------------------------------
	// Generic double-sided underwater surface: Gerstner-style ripple WPO,
	// Snell's window (critical angle 48.6 deg, n=1.333) and TIR dark mirror.
	// Acoustic geometry stays at Z=0; waves are optical-only.
	// -------------------------------------------------------------------------
	UMaterial* CreateWaterSurfaceMaterial(const FString& LongPkgName, const FString& AssetName)
	{
		UPackage* Pkg = PrepareCleanPackage(LongPkgName, FPackageName::GetAssetPackageExtension());
		UMaterial* Mat = NewObject<UMaterial>(Pkg, *AssetName, RF_Public | RF_Standalone);
		Mat->PreEditChange(nullptr);
		Mat->MaterialDomain = MD_Surface;
		Mat->BlendMode = BLEND_Translucent;
		Mat->SetShadingModel(MSM_Unlit);
		Mat->TwoSided = true;
		Mat->TranslucencyLightingMode = TLM_Surface;

		auto AddExpr = [&](auto* Expr)
		{
			Mat->GetExpressionCollection().AddExpression(Expr);
			return Expr;
		};

		auto* WorldPos = AddExpr(NewObject<UMaterialExpressionWorldPosition>(Mat));
		auto* CamVec = AddExpr(NewObject<UMaterialExpressionCameraVectorWS>(Mat));
		auto* Time = AddExpr(NewObject<UMaterialExpressionTime>(Mat));

		auto AddVec = [&](const TCHAR* Name, FLinearColor Default)
		{
			auto* V = AddExpr(NewObject<UMaterialExpressionVectorParameter>(Mat));
			V->ParameterName = Name; V->DefaultValue = Default; return V;
		};
		auto AddScl = [&](const TCHAR* Name, float Default)
		{
			auto* S = AddExpr(NewObject<UMaterialExpressionScalarParameter>(Mat));
			S->ParameterName = Name; S->DefaultValue = Default; return S;
		};

		auto* SkyTint = AddVec(TEXT("SkyTint"), FLinearColor(0.55f, 0.80f, 0.94f, 1.0f));
		// Standard physical HDR radiance tints (calibrated to UE5 10-lux outdoor daylight + SkyAtmosphere)
		auto* DeepTint = AddVec(TEXT("DeepTint"), FLinearColor(0.015f, 0.085f, 0.135f, 1.0f));
		auto* SclWaveN = AddScl(TEXT("WaveNormalStrength"), 0.24f);
		auto* SclSnell = AddScl(TEXT("SnellBrightness"), 1.65f);
		auto* SclOpacity = AddScl(TEXT("SurfaceOpacity"), 0.92f);
		// Water-body radiative-transfer params, synced per-clarity by AAcousticWaterEnvironment
		auto* SurfExt = AddVec(TEXT("SurfExtRGB"), FLinearColor(0.14f, 0.045f, 0.032f, 1.0f));
		auto* SurfBs = AddVec(TEXT("SurfBsRGB"), FLinearColor(0.065f, 0.028f, 0.020f, 1.0f));
		auto* SurfBinf = AddVec(TEXT("SurfBinfRGB"), FLinearColor(0.08f, 0.34f, 0.50f, 1.0f));
		auto* CamPos = AddExpr(NewObject<UMaterialExpressionCameraPositionWS>(Mat));

		// Optical-only ripple displacement (acoustic interface stays fixed at Z=0)
		auto* WpoCustom = AddExpr(NewObject<UMaterialExpressionCustom>(Mat));
		WpoCustom->Description = TEXT("SurfaceRippleWPO");
		WpoCustom->OutputType = CMOT_Float3;
		WpoCustom->Code = TEXT(
			"float2 p = WorldPos.xy * 0.01; // metres\n"
			"float h = 0.55 * sin(dot(p, float2(1.0, 0.30)) * 3.1416 + Time * 1.05)\n"
			"        + 0.35 * sin(dot(p, float2(-0.6, 1.0)) * 6.9813 - Time * 1.60)\n"
			"        + 0.12 * sin(dot(p, float2(0.8, -0.7)) * 15.708 + Time * 2.40);\n"
			"return float3(0.0, 0.0, h);\n");
		{
			FCustomInput& In0 = WpoCustom->Inputs.AddDefaulted_GetRef();
			In0.InputName = TEXT("WorldPos"); In0.Input.Connect(0, WorldPos);
			FCustomInput& In1 = WpoCustom->Inputs.AddDefaulted_GetRef();
			In1.InputName = TEXT("Time"); In1.Input.Connect(0, Time);
		}

		auto* EmissiveCustom = AddExpr(NewObject<UMaterialExpressionCustom>(Mat));
		EmissiveCustom->Description = TEXT("SnellWindowAndTIR");
		EmissiveCustom->OutputType = CMOT_Float3;
		EmissiveCustom->Preamble = TEXT(
			"float ws_hash(float2 p) {\n"
			"    return frac(sin(dot(p, float2(127.1, 311.7))) * 43758.5453123);\n"
			"}\n"
			"float ws_noise(float2 p) {\n"
			"    float2 i = floor(p); float2 f = frac(p);\n"
			"    // C2-continuous quintic interpolation eliminates all derivative seam lines\n"
			"    float2 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);\n"
			"    return lerp(lerp(ws_hash(i), ws_hash(i + float2(1,0)), u.x),\n"
			"                lerp(ws_hash(i + float2(0,1)), ws_hash(i + float2(1,1)), u.x), u.y);\n"
			"}\n"
			"float ws_height(float2 p, float t) {\n"
			"    // Organic multi-directional C2-smooth FFT-like ripple spectrum\n"
			"    float h = 0.0;\n"
			"    float amp = 0.45;\n"
			"    float2x2 rot = float2x2(0.80, -0.60, 0.60, 0.80);\n"
			"    float2 q = p * 0.65;\n"
			"    for (int i = 0; i < 5; ++i) {\n"
			"        float spd = (0.35 + 0.18 * float(i)) * ((i % 2 == 0) ? 1.0 : -1.0);\n"
			"        float n = ws_noise(q + float2(t * spd, t * spd * 0.73));\n"
			"        float d = n * 2.0 - 1.0;\n"
			"        h += amp * (1.0 - sqrt(d * d + 0.06));\n"
			"        q = mul(rot, q) * 1.92 + float2(3.7, 1.9);\n"
			"        amp *= 0.54;\n"
			"    }\n"
			"    return h;\n"
			"}\n");
		EmissiveCustom->Code = TEXT(
			"float2 p = WorldPos.xy * 0.01; // metres\n"
			"float t = Time;\n"
			"float eps = 0.004;\n"
			"float h0 = ws_height(p, t);\n"
			"float hx = ws_height(p + float2(eps, 0.0), t);\n"
			"float hy = ws_height(p + float2(0.0, eps), t);\n"
			"float2 grad = float2(hx - h0, hy - h0) / eps;\n"
			"float3 n = normalize(float3(-grad.x * WaveNormalStrength * 1.65, -grad.y * WaveNormalStrength * 1.65, 1.0));\n"
			"float3 D = -normalize(CamVec + float3(0.0, 0.0, 1e-5));\n"
			"float3 sunDir = normalize(float3(-0.37, -0.15, 0.91));\n"
			"float3 col;\n"
			"if (CamVec.z > 0.0) {\n"
			"    // Above-water view: realistic reflective pool water with sun sparkle\n"
			"    float fres = pow(1.0 - saturate(dot(normalize(CamVec), n)), 4.0);\n"
			"    float3 refl = reflect(-normalize(CamVec), n);\n"
			"    float spec = pow(saturate(dot(refl, sunDir)), 96.0) * 2.2;\n"
			"    col = lerp(DeepTint.rgb * 1.8, SkyTint.rgb * 0.85, fres) + float3(1.0, 0.96, 0.85) * spec;\n"
			"} else {\n"
			"    // Underwater up-look: organic broken Snell window (48.6 deg) + shimmering sun glint + deep teal TIR\n"
			"    float cosI = saturate(dot(D, n));\n"
			"    float cosC = 0.6613;\n"
			"    float win = smoothstep(cosC - 0.10, cosC + 0.08, cosI);\n"
			"    float3 sky = lerp(float3(0.32, 0.68, 0.82), float3(0.86, 0.96, 1.0), saturate((cosI - 0.50) * 2.0)) * SnellBrightness;\n"
			"    // Warm sun-refraction glint on wave crests (signature liquid highlight)\n"
			"    float3 halfV = normalize(D + sunDir);\n"
			"    float glint = pow(saturate(dot(n, halfV)), 26.0) * (0.4 + 0.9 * win);\n"
			"    float crest = smoothstep(0.42, 0.78, h0);\n"
			"    float3 tir = DeepTint.rgb * (0.55 + 0.95 * crest) + float3(0.04, 0.24, 0.30) * crest * (1.0 - win);\n"
			"    col = lerp(tir, sky, win) + float3(1.0, 0.93, 0.72) * glint * 1.35;\n"
			"}\n"
			"// Akkaynak-Treibitz distance transfer over camera-to-surface distance\n"
			"float dSurf = length(WorldPos - CamPos) * 0.01;\n"
			"float3 veilS = SurfBinfRGB.rgb * (1.0 - exp(-SurfBsRGB.rgb * dSurf));\n"
			"col = col * exp(-SurfExtRGB.rgb * dSurf) + veilS;\n"
			"float lumaS = dot(col, float3(0.2126, 0.7152, 0.0722));\n"
			"if (lumaS > 2.4) { float x = lumaS - 2.4; col *= (2.4 + x / (1.0 + x / 6.0)) / lumaS; }\n"
			"return col;\n");
		{
			FCustomInput& In0 = EmissiveCustom->Inputs.AddDefaulted_GetRef();
			In0.InputName = TEXT("WorldPos"); In0.Input.Connect(0, WorldPos);
			FCustomInput& In1 = EmissiveCustom->Inputs.AddDefaulted_GetRef();
			In1.InputName = TEXT("CamVec"); In1.Input.Connect(0, CamVec);
			FCustomInput& In2 = EmissiveCustom->Inputs.AddDefaulted_GetRef();
			In2.InputName = TEXT("Time"); In2.Input.Connect(0, Time);
			FCustomInput& In3 = EmissiveCustom->Inputs.AddDefaulted_GetRef();
			In3.InputName = TEXT("SkyTint"); In3.Input.Connect(0, SkyTint);
			FCustomInput& In4 = EmissiveCustom->Inputs.AddDefaulted_GetRef();
			In4.InputName = TEXT("DeepTint"); In4.Input.Connect(0, DeepTint);
			FCustomInput& In5 = EmissiveCustom->Inputs.AddDefaulted_GetRef();
			In5.InputName = TEXT("WaveNormalStrength"); In5.Input.Connect(0, SclWaveN);
			FCustomInput& In6 = EmissiveCustom->Inputs.AddDefaulted_GetRef();
			In6.InputName = TEXT("SnellBrightness"); In6.Input.Connect(0, SclSnell);
			FCustomInput& In7 = EmissiveCustom->Inputs.AddDefaulted_GetRef();
			In7.InputName = TEXT("CamPos"); In7.Input.Connect(0, CamPos);
			FCustomInput& In8 = EmissiveCustom->Inputs.AddDefaulted_GetRef();
			In8.InputName = TEXT("SurfExtRGB"); In8.Input.Connect(0, SurfExt);
			FCustomInput& In9 = EmissiveCustom->Inputs.AddDefaulted_GetRef();
			In9.InputName = TEXT("SurfBsRGB"); In9.Input.Connect(0, SurfBs);
			FCustomInput& In10 = EmissiveCustom->Inputs.AddDefaulted_GetRef();
			In10.InputName = TEXT("SurfBinfRGB"); In10.Input.Connect(0, SurfBinf);
		}

		Mat->GetEditorOnlyData()->WorldPositionOffset.Connect(0, WpoCustom);
		Mat->GetEditorOnlyData()->EmissiveColor.Connect(0, EmissiveCustom);
		Mat->GetEditorOnlyData()->Opacity.Connect(0, SclOpacity);
		Mat->UpdateCachedExpressionData();
		Mat->PostEditChange();

		SaveAssetPackage(Pkg, Mat, LongPkgName, FPackageName::GetAssetPackageExtension());
		return Mat;
	}

	// -------------------------------------------------------------------------
	// Generic animated underwater caustics LightFunction (attach to DirectionalLight)
	// Projects shadow-respecting caustics on seafloor/props AND carves volumetric God Rays!
	// -------------------------------------------------------------------------
	UMaterial* CreateCausticsLightFunctionMaterial(const FString& LongPkgName, const FString& AssetName)
	{
		UPackage* Pkg = PrepareCleanPackage(LongPkgName, FPackageName::GetAssetPackageExtension());
		UMaterial* Mat = NewObject<UMaterial>(Pkg, *AssetName, RF_Public | RF_Standalone);
		Mat->PreEditChange(nullptr);
		Mat->MaterialDomain = MD_LightFunction;

		auto AddExpr = [&](auto* Expr)
		{
			Mat->GetExpressionCollection().AddExpression(Expr);
			return Expr;
		};

		auto* WorldPos = AddExpr(NewObject<UMaterialExpressionWorldPosition>(Mat));
		auto* Time = AddExpr(NewObject<UMaterialExpressionTime>(Mat));
		auto* SclStrength = AddExpr(NewObject<UMaterialExpressionScalarParameter>(Mat));
		SclStrength->ParameterName = TEXT("CausticsContrast");
		SclStrength->DefaultValue = 0.92f;
		auto* SclScale = AddExpr(NewObject<UMaterialExpressionScalarParameter>(Mat));
		SclScale->ParameterName = TEXT("CausticsScale");
		SclScale->DefaultValue = 0.0095f;

		auto* Custom = AddExpr(NewObject<UMaterialExpressionCustom>(Mat));
		Custom->Description = TEXT("UnderwaterCausticsLF");
		Custom->OutputType = CMOT_Float3;
		// UE can emit the same custom expression preamble in multiple light-function passes.
		Custom->Preamble = TEXT(
			"#ifndef MARIS_UNDERWATER_CAUSTICS_LF_HELPERS\n"
			"#define MARIS_UNDERWATER_CAUSTICS_LF_HELPERS\n"
			"float2 lf_hash22(float2 p) {\n"
			"    float3 p3 = frac(float3(p.xyx) * float3(0.1031, 0.1030, 0.0973));\n"
			"    p3 += dot(p3, p3.yzx + 33.33);\n"
			"    return frac((p3.xx + p3.yz) * p3.zy);\n"
			"}\n"
			"float lf_voroEdge(float2 p) {\n"
			"    float2 ip = floor(p); float2 fp = frac(p);\n"
			"    float d1 = 8.0; float d2 = 8.0;\n"
			"    for (int y = -1; y <= 1; ++y)\n"
			"    for (int x = -1; x <= 1; ++x) {\n"
			"        float2 g = float2(x, y);\n"
			"        float2 o = lf_hash22(ip + g);\n"
			"        float2 r = g + o - fp;\n"
			"        float d = dot(r, r);\n"
			"        if (d < d1) { d2 = d1; d1 = d; } else if (d < d2) { d2 = d; }\n"
			"    }\n"
			"    return sqrt(d2) - sqrt(d1);\n"
			"}\n"
			"#endif\n");
		Custom->Code = TEXT(
			"float2 p = WorldPos.xy * CausticsScale;\n"
			"float t = Time;\n"
			"// Crisp ~1.0m optical caustic web + secondary interference nodes\n"
			"float e1 = lf_voroEdge(p * 1.00 + float2(t * 0.16, t * 0.11));\n"
			"float e2 = lf_voroEdge(p * 1.55 * float2(0.84, -0.68) + float2(-t * 0.12, t * 0.15) + 4.7);\n"
			"float c1 = pow(1.0 - smoothstep(0.0, 0.22, e1), 2.4);\n"
			"float c2 = pow(1.0 - smoothstep(0.0, 0.18, e2), 2.2);\n"
			"float pat = saturate(c1 * 0.85 + c2 * 0.65 + c1 * c2 * 1.2);\n"
			"float depthM = max(0.0, -WorldPos.z * 0.01);\n"
			"float depthFade = exp(-0.045 * depthM);\n"
			"// High-contrast optical modulation: dark troughs (0.38) to glowing nodes (2.4)\n"
			"float v = lerp(1.0, 0.38 + 2.05 * pat, saturate(CausticsContrast * depthFade));\n"
			"return float3(v, v, v);\n");
		{
			FCustomInput& In0 = Custom->Inputs.AddDefaulted_GetRef();
			In0.InputName = TEXT("WorldPos"); In0.Input.Connect(0, WorldPos);
			FCustomInput& In1 = Custom->Inputs.AddDefaulted_GetRef();
			In1.InputName = TEXT("Time"); In1.Input.Connect(0, Time);
			FCustomInput& In2 = Custom->Inputs.AddDefaulted_GetRef();
			In2.InputName = TEXT("CausticsContrast"); In2.Input.Connect(0, SclStrength);
			FCustomInput& In3 = Custom->Inputs.AddDefaulted_GetRef();
			In3.InputName = TEXT("CausticsScale"); In3.Input.Connect(0, SclScale);
		}

		Mat->GetEditorOnlyData()->EmissiveColor.Connect(0, Custom);
		Mat->UpdateCachedExpressionData();
		Mat->PostEditChange();

		SaveAssetPackage(Pkg, Mat, LongPkgName, FPackageName::GetAssetPackageExtension());
		return Mat;
	}

	// -------------------------------------------------------------------------
	// Generic World-Space Triplanar Wet Concrete PBR material (zero UV stretch/black patches)
	// Reusable across pools, basins, dams, harbor walls, and piers; preserves PM_Concrete.
	// -------------------------------------------------------------------------
	UMaterial* CreateWetConcreteTriplanarMaterial(const FString& LongPkgName, const FString& AssetName)
	{
		UPackage* Pkg = PrepareCleanPackage(LongPkgName, FPackageName::GetAssetPackageExtension());
		UMaterial* Mat = NewObject<UMaterial>(Pkg, *AssetName, RF_Public | RF_Standalone);
		Mat->PreEditChange(nullptr);
		Mat->MaterialDomain = MD_Surface;
		Mat->BlendMode = BLEND_Opaque;
		Mat->SetShadingModel(MSM_DefaultLit);
		Mat->TwoSided = true;
		Mat->bTangentSpaceNormal = false;
		if (UPhysicalMaterial* ConcretePM = LoadObject<UPhysicalMaterial>(
			nullptr, TEXT("/UEAcousticBridge/PhysicalMaterials/PM_Concrete.PM_Concrete")))
		{
			Mat->PhysMaterial = ConcretePM;
		}

		auto AddExpr = [&](auto* Expr)
		{
			Mat->GetExpressionCollection().AddExpression(Expr);
			return Expr;
		};

		auto* WorldPos = AddExpr(NewObject<UMaterialExpressionWorldPosition>(Mat));
		auto* BaseTint = AddExpr(NewObject<UMaterialExpressionVectorParameter>(Mat));
		BaseTint->ParameterName = TEXT("ConcreteTint");
		BaseTint->DefaultValue = FLinearColor(0.36f, 0.40f, 0.41f, 1.0f);

		auto* Custom = AddExpr(NewObject<UMaterialExpressionCustom>(Mat));
		Custom->Description = TEXT("WetConcreteTriplanar");
		Custom->OutputType = CMOT_Float4; // xyz = BaseColor, w = Roughness
		Custom->Preamble = TEXT(
			"float wc_hash(float2 p) { return frac(sin(dot(p, float2(127.1, 311.7))) * 43758.5453123); }\n"
			"float wc_noise(float2 p) {\n"
			"    float2 i = floor(p); float2 f = frac(p);\n"
			"    float2 u = f * f * (3.0 - 2.0 * f);\n"
			"    return lerp(lerp(wc_hash(i), wc_hash(i + float2(1,0)), u.x),\n"
			"                lerp(wc_hash(i + float2(0,1)), wc_hash(i + float2(1,1)), u.x), u.y);\n"
			"}\n"
			"float wc_fbm(float2 p) {\n"
			"    float v = 0.0; float a = 0.5;\n"
			"    for (int i = 0; i < 4; ++i) { v += a * wc_noise(p); p = p * 2.07 + float2(13.1, 7.3); a *= 0.5; }\n"
			"    return v;\n"
			"}\n"
			"float2 wc_panel(float2 m) {\n"
			"    // 2.0 m architectural formwork concrete panels + recessed tie-rod holes\n"
			"    float2 f = frac(m * 0.5);\n"
			"    float seamX = smoothstep(0.0, 0.012, min(f.x, 1.0 - f.x));\n"
			"    float seamY = smoothstep(0.0, 0.012, min(f.y, 1.0 - f.y));\n"
			"    float seam = seamX * seamY;\n"
			"    float2 h1 = f - float2(0.25, 0.25); float2 h2 = f - float2(0.75, 0.25);\n"
			"    float2 h3 = f - float2(0.25, 0.75); float2 h4 = f - float2(0.75, 0.75);\n"
			"    float hd = min(min(length(h1), length(h2)), min(length(h3), length(h4)));\n"
			"    float hole = smoothstep(0.014, 0.022, hd);\n"
			"    return float2(seam, hole);\n"
			"}\n");
		Custom->Code = TEXT(
			"float3 pM = WorldPos * 0.01;\n"
			"float3 wn = normalize(Parameters.WorldNormal);\n"
			"float3 an = abs(wn);\n"
			"// Pick dominant triplanar projection UV in world meters\n"
			"float2 uvM = (an.z > 0.65) ? pM.xy : ((an.x > an.y) ? pM.yz : pM.xz);\n"
			"float macro = wc_fbm(uvM * 0.45);\n"
			"float micro = wc_fbm(uvM * 3.80);\n"
			"float stains = wc_fbm(float2(uvM.x * 1.4, uvM.y * 0.35 + 5.2));\n"
			"float2 ph = wc_panel(uvM);\n"
			"// Per-panel subtle tone variation\n"
			"float panelVar = 0.92 + 0.16 * wc_hash(floor(uvM * 0.5));\n"
			"float3 col = ConcreteTint.rgb * panelVar * (0.78 + 0.40 * macro) * (0.86 + 0.28 * micro);\n"
			"// Waterline mineral scale near Z=0 and subtle organic patina\n"
			"float wlBand = exp(-abs(pM.z + 0.08) * 5.0);\n"
			"col = lerp(col, col * float3(1.22, 1.24, 1.18), wlBand * 0.35 * (0.5 + 0.5 * stains));\n"
			"// Vertical wet streaks & dark seams/tie-holes\n"
			"col *= lerp(0.55, 1.0, ph.x) * lerp(0.45, 1.0, ph.y);\n"
			"col *= (0.84 + 0.24 * stains);\n"
			"// Subtle yellow inspection lane guides on the floor (|y| ~ 2.4m)\n"
			"if (an.z > 0.8) {\n"
			"    float lane = 1.0 - smoothstep(0.04, 0.09, abs(abs(pM.y) - 2.6));\n"
			"    float laneX = smoothstep(-9.5, -8.5, pM.x) * (1.0 - smoothstep(8.5, 9.5, pM.x));\n"
			"    float wear = saturate(0.35 + 0.85 * macro);\n"
			"    col = lerp(col, float3(0.52, 0.40, 0.12), lane * laneX * wear * 0.55);\n"
			"}\n"
			"// Mottled wet concrete roughness (0.24..0.68) so pool floor catches caustics & wet specular\n"
			"float rough = clamp(0.24 + 0.42 * (1.0 - stains * 0.65) * (0.65 + 0.35 * micro), 0.22, 0.72);\n"
			"return float4(col, rough);\n");
		{
			FCustomInput& In0 = Custom->Inputs.AddDefaulted_GetRef();
			In0.InputName = TEXT("WorldPos"); In0.Input.Connect(0, WorldPos);
			FCustomInput& In1 = Custom->Inputs.AddDefaulted_GetRef();
			In1.InputName = TEXT("ConcreteTint"); In1.Input.Connect(0, BaseTint);
		}

		auto* MaskRGB = AddExpr(NewObject<UMaterialExpressionComponentMask>(Mat));
		MaskRGB->Input.Connect(0, Custom);
		MaskRGB->R = 1; MaskRGB->G = 1; MaskRGB->B = 1; MaskRGB->A = 0;

		auto* MaskA = AddExpr(NewObject<UMaterialExpressionComponentMask>(Mat));
		MaskA->Input.Connect(0, Custom);
		MaskA->R = 0; MaskA->G = 0; MaskA->B = 0; MaskA->A = 1;

		auto* SpecConst = AddExpr(NewObject<UMaterialExpressionConstant>(Mat));
		SpecConst->R = 0.58f;

		Mat->GetEditorOnlyData()->BaseColor.Connect(0, MaskRGB);
		Mat->GetEditorOnlyData()->Roughness.Connect(0, MaskA);
		Mat->GetEditorOnlyData()->Specular.Connect(0, SpecConst);
		Mat->UpdateCachedExpressionData();
		Mat->PostEditChange();

		SaveAssetPackage(Pkg, Mat, LongPkgName, FPackageName::GetAssetPackageExtension());
		return Mat;
	}

	void BuildOpticalMaterialAssets(FAutomationTestBase& Test)
	{
		UMaterial* PPMat = CreateBeerLambertPostProcessMaterial(
			TEXT("/UEAcousticBridge/Materials/M_UnderwaterBeerLambertPP"),
			TEXT("M_UnderwaterBeerLambertPP"));
		Test.TestNotNull(TEXT("M_UnderwaterBeerLambertPP created"), PPMat);

		UMaterial* PtMat = CreateParticleMaterial(
			TEXT("/UEAcousticBridge/Materials/M_UnderwaterParticle"),
			TEXT("M_UnderwaterParticle"));
		Test.TestNotNull(TEXT("M_UnderwaterParticle created"), PtMat);

		UMaterial* SurfMat = CreateWaterSurfaceMaterial(
			TEXT("/UEAcousticBridge/Materials/M_UnderwaterSurface"),
			TEXT("M_UnderwaterSurface"));
		Test.TestNotNull(TEXT("M_UnderwaterSurface created"), SurfMat);

		UMaterial* LfMat = CreateCausticsLightFunctionMaterial(
			TEXT("/UEAcousticBridge/Materials/M_UnderwaterCausticsLF"),
			TEXT("M_UnderwaterCausticsLF"));
		Test.TestNotNull(TEXT("M_UnderwaterCausticsLF created"), LfMat);

		UMaterial* ConcMat = CreateWetConcreteTriplanarMaterial(
			TEXT("/UEAcousticBridge/Materials/M_MarisWetConcrete_Triplanar"),
			TEXT("M_MarisWetConcrete_Triplanar"));
		Test.TestNotNull(TEXT("M_MarisWetConcrete_Triplanar created"), ConcMat);
	}
}

// Optical-only rebuild entry: never touches maps or physical materials.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FUEAcousticBuildOpticalMaterialsTest,
	"UEAcousticBridge.BuildOpticalMaterials",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FUEAcousticBuildOpticalMaterialsTest::RunTest(const FString& Parameters)
{
	BuildOpticalMaterialAssets(*this);
	UE_LOG(LogUEAcousticBridge, Log, TEXT("UEAcousticBridge.BuildOpticalMaterials completed successfully."));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FUEAcousticBuildAssetsTest,
	"UEAcousticBridge.BuildFoundationAssets",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FUEAcousticBuildAssetsTest::RunTest(const FString& Parameters)
{
	// 1. Build & save optical materials (linear HDR pipeline)
	BuildOpticalMaterialAssets(*this);

	// 2. Build & save 10 acoustic physical material presets
	struct FPresetItem
	{
		const TCHAR* Name;
		EAcousticMaterialPreset Preset;
	};
	const FPresetItem Presets[] = {
		{ TEXT("PM_Concrete"),          EAcousticMaterialPreset::Concrete },
		{ TEXT("PM_Steel"),             EAcousticMaterialPreset::Steel },
		{ TEXT("PM_WaterAirInterface"), EAcousticMaterialPreset::WaterAirInterface },
		{ TEXT("PM_Rock"),              EAcousticMaterialPreset::Rock },
		{ TEXT("PM_Sand"),              EAcousticMaterialPreset::Sand },
		{ TEXT("PM_Mud"),               EAcousticMaterialPreset::Mud },
		{ TEXT("PM_Rubber"),            EAcousticMaterialPreset::Rubber },
		{ TEXT("PM_Wood"),              EAcousticMaterialPreset::Wood },
		{ TEXT("PM_KelpOrNet"),         EAcousticMaterialPreset::KelpOrNet },
		{ TEXT("PM_FishSwimBladder"),   EAcousticMaterialPreset::FishSwimBladder },
	};
	for (const FPresetItem& Item : Presets)
	{
		const FString PkgName = FString::Printf(TEXT("/UEAcousticBridge/PhysicalMaterials/%s"), Item.Name);
		UPackage* Pkg = PrepareCleanPackage(PkgName, FPackageName::GetAssetPackageExtension());
		UAcousticPhysicalMaterial* PM = NewObject<UAcousticPhysicalMaterial>(Pkg, Item.Name, RF_Public | RF_Standalone);
		PM->ApplyPreset(Item.Preset);
		const bool bSaved = SaveAssetPackage(Pkg, PM, PkgName, FPackageName::GetAssetPackageExtension());
		TestTrue(FString::Printf(TEXT("Saved %s"), Item.Name), bSaved);
	}

	// 3. Build & save persistent CalibrationPool.umap
	const FString MapPkgName = TEXT("/UEAcousticBridge/Maps/CalibrationPool");
	UPackage* MapPkg = PrepareCleanPackage(MapPkgName, FPackageName::GetMapPackageExtension());
	UWorldFactory* WorldFactory = NewObject<UWorldFactory>();
	WorldFactory->bInformEngineOfWorld = false;
	WorldFactory->bCreateWorldPartition = false;
	WorldFactory->WorldType = EWorldType::Inactive;

	UWorld* PoolWorld = Cast<UWorld>(WorldFactory->FactoryCreateNew(
		UWorld::StaticClass(), MapPkg, TEXT("CalibrationPool"), RF_Public | RF_Standalone, nullptr, GWarn));
	TestNotNull(TEXT("CalibrationPool UWorld created"), PoolWorld);
	if (PoolWorld)
	{
		AAcousticCalibrationPool* PoolActor = PoolWorld->SpawnActor<AAcousticCalibrationPool>(
			FVector::ZeroVector, FRotator::ZeroRotator);
		TestNotNull(TEXT("AAcousticCalibrationPool spawned into map"), PoolActor);
		const bool bSavedMap = SaveAssetPackage(MapPkg, PoolWorld, MapPkgName, FPackageName::GetMapPackageExtension());
		TestTrue(TEXT("Saved CalibrationPool.umap"), bSavedMap);
	}

	UE_LOG(LogUEAcousticBridge, Log, TEXT("UEAcousticBridge.BuildFoundationAssets completed successfully."));
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
