#include "MarisLevelRegistry.h"
#include "MarisSimFrontendModule.h"
#include "Dom/JsonObject.h"
#include "Engine/Texture2D.h"
#include "HAL/FileManager.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Styling/SlateBrush.h"
#include "TextureResource.h"

EAcousticWaterClarityPreset FMarisLevelRegistry::ParseWaterClarity(const FString& Name)
{
	if (Name.Equals(TEXT("PoolClear"), ESearchCase::IgnoreCase)) return EAcousticWaterClarityPreset::PoolClear;
	if (Name.Equals(TEXT("OpenOcean"), ESearchCase::IgnoreCase)) return EAcousticWaterClarityPreset::OpenOcean;
	if (Name.Equals(TEXT("CoastalHarbor"), ESearchCase::IgnoreCase)) return EAcousticWaterClarityPreset::CoastalHarbor;
	if (Name.Equals(TEXT("TurbidEstuary"), ESearchCase::IgnoreCase)) return EAcousticWaterClarityPreset::TurbidEstuary;
	if (Name.Equals(TEXT("SiltStorm"), ESearchCase::IgnoreCase)) return EAcousticWaterClarityPreset::SiltStorm;
	return EAcousticWaterClarityPreset::PoolClear;
}

FString FMarisLevelRegistry::WaterClarityToString(EAcousticWaterClarityPreset Preset)
{
	switch (Preset)
	{
	case EAcousticWaterClarityPreset::PoolClear:     return TEXT("PoolClear");
	case EAcousticWaterClarityPreset::OpenOcean:     return TEXT("OpenOcean");
	case EAcousticWaterClarityPreset::CoastalHarbor: return TEXT("CoastalHarbor");
	case EAcousticWaterClarityPreset::TurbidEstuary: return TEXT("TurbidEstuary");
	case EAcousticWaterClarityPreset::SiltStorm:     return TEXT("SiltStorm");
	default:                                         return TEXT("Custom");
	}
}

bool FMarisLevelRegistry::LoadBrushFromImageFile(
	const FString& AbsPath,
	TStrongObjectPtr<UTexture2D>& OutTex,
	TSharedPtr<FSlateBrush>& OutBrush)
{
	if (AbsPath.IsEmpty() || !FPaths::FileExists(AbsPath))
	{
		return false;
	}

	TArray<uint8> FileData;
	if (!FFileHelper::LoadFileToArray(FileData, *AbsPath) || FileData.Num() == 0)
	{
		return false;
	}

	IImageWrapperModule& ImageWrapperModule =
		FModuleManager::LoadModuleChecked<IImageWrapperModule>(FName("ImageWrapper"));
	EImageFormat Format = ImageWrapperModule.DetectImageFormat(FileData.GetData(), FileData.Num());
	if (Format == EImageFormat::Invalid)
	{
		const FString Ext = FPaths::GetExtension(AbsPath).ToLower();
		if (Ext == TEXT("png")) Format = EImageFormat::PNG;
		else if (Ext == TEXT("jpg") || Ext == TEXT("jpeg")) Format = EImageFormat::JPEG;
	}
	if (Format == EImageFormat::Invalid)
	{
		return false;
	}

	TSharedPtr<IImageWrapper> ImageWrapper = ImageWrapperModule.CreateImageWrapper(Format);
	if (!ImageWrapper.IsValid() || !ImageWrapper->SetCompressed(FileData.GetData(), FileData.Num()))
	{
		return false;
	}

	TArray<uint8> RawBGRA;
	if (!ImageWrapper->GetRaw(ERGBFormat::BGRA, 8, RawBGRA))
	{
		return false;
	}

	const int32 W = ImageWrapper->GetWidth();
	const int32 H = ImageWrapper->GetHeight();
	if (W <= 0 || H <= 0)
	{
		return false;
	}

	UTexture2D* Tex = UTexture2D::CreateTransient(W, H, PF_B8G8R8A8);
	if (!Tex || !Tex->GetPlatformData() || Tex->GetPlatformData()->Mips.Num() == 0)
	{
		return false;
	}

	void* MipData = Tex->GetPlatformData()->Mips[0].BulkData.Lock(LOCK_READ_WRITE);
	FMemory::Memcpy(MipData, RawBGRA.GetData(), RawBGRA.Num());
	Tex->GetPlatformData()->Mips[0].BulkData.Unlock();
	Tex->SRGB = true;
	Tex->UpdateResource();

	OutTex.Reset(Tex);
	OutBrush = MakeShared<FSlateBrush>();
	OutBrush->SetResourceObject(Tex);
	OutBrush->ImageSize = FVector2D(static_cast<float>(W), static_cast<float>(H));
	OutBrush->DrawAs = ESlateBrushDrawType::Image;
	return true;
}

bool FMarisLevelRegistry::ParseManifestObject(
	const TSharedPtr<FJsonObject>& Obj,
	const FString& BaseDir,
	FMarisLevelEntry& OutEntry)
{
	if (!Obj.IsValid())
	{
		return false;
	}

	if (!Obj->TryGetStringField(TEXT("level_id"), OutEntry.LevelId) || OutEntry.LevelId.IsEmpty())
	{
		return false;
	}
	Obj->TryGetStringField(TEXT("plugin_name"), OutEntry.PluginName);
	Obj->TryGetNumberField(TEXT("sort_order"), OutEntry.SortOrder);
	Obj->TryGetStringField(TEXT("display_name"), OutEntry.DisplayName);
	if (OutEntry.DisplayName.IsEmpty())
	{
		OutEntry.DisplayName = OutEntry.LevelId;
	}
	Obj->TryGetStringField(TEXT("subtitle"), OutEntry.Subtitle);
	Obj->TryGetStringField(TEXT("description"), OutEntry.Description);
	Obj->TryGetStringField(TEXT("ue_map_path"), OutEntry.UeMapPath);

	FString ClarityStr;
	if (Obj->TryGetStringField(TEXT("default_water_clarity"), ClarityStr))
	{
		OutEntry.DefaultWaterClarity = ParseWaterClarity(ClarityStr);
	}

	const TArray<TSharedPtr<FJsonValue>>* BadgesArr = nullptr;
	if (Obj->TryGetArrayField(TEXT("feature_badges"), BadgesArr) && BadgesArr)
	{
		for (const TSharedPtr<FJsonValue>& Val : *BadgesArr)
		{
			FString S;
			if (Val.IsValid() && Val->TryGetString(S))
			{
				OutEntry.FeatureBadges.Add(S);
			}
		}
	}

	const TArray<TSharedPtr<FJsonValue>>* VehiclesArr = nullptr;
	if (Obj->TryGetArrayField(TEXT("supported_vehicles"), VehiclesArr) && VehiclesArr)
	{
		for (const TSharedPtr<FJsonValue>& Val : *VehiclesArr)
		{
			FString S;
			if (Val.IsValid() && Val->TryGetString(S))
			{
				OutEntry.SupportedVehicles.Add(S);
			}
		}
	}
	if (OutEntry.SupportedVehicles.Num() == 0)
	{
		OutEntry.SupportedVehicles.Add(TEXT("BlueROV2 Heavy 8T"));
		OutEntry.SupportedVehicles.Add(TEXT("BlueROV2 Standard 6T"));
	}

	const TSharedPtr<FJsonObject>* SpawnObj = nullptr;
	if (Obj->TryGetObjectField(TEXT("default_spawn"), SpawnObj) && SpawnObj && SpawnObj->IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* PoseArr = nullptr;
		if ((*SpawnObj)->TryGetArrayField(TEXT("pose"), PoseArr) && PoseArr && PoseArr->Num() >= 6)
		{
			const float X = static_cast<float>((*PoseArr)[0]->AsNumber());
			const float Y = static_cast<float>((*PoseArr)[1]->AsNumber());
			const float Z = static_cast<float>((*PoseArr)[2]->AsNumber());
			const float Roll = static_cast<float>((*PoseArr)[3]->AsNumber());
			const float Pitch = static_cast<float>((*PoseArr)[4]->AsNumber());
			const float Yaw = static_cast<float>((*PoseArr)[5]->AsNumber());
			OutEntry.DefaultSpawnLocationM = FVector(X, Y, Z);
			OutEntry.DefaultSpawnRotation = FRotator(Pitch, Yaw, Roll);
		}
	}

	auto ResolveImg = [&](const FString& RelPath) -> FString
	{
		if (RelPath.IsEmpty())
		{
			return FString();
		}
		if (FPaths::FileExists(RelPath))
		{
			return RelPath;
		}
		FString Candidate = FPaths::ConvertRelativePathToFull(FPaths::Combine(BaseDir, RelPath));
		if (FPaths::FileExists(Candidate))
		{
			return Candidate;
		}
		if (TSharedPtr<IPlugin> FePlugin = IPluginManager::Get().FindPlugin(TEXT("MarisSimFrontend")))
		{
			Candidate = FPaths::ConvertRelativePathToFull(FPaths::Combine(FePlugin->GetBaseDir(), RelPath));
			if (FPaths::FileExists(Candidate))
			{
				return Candidate;
			}
		}
		return FString();
	};

	FString ThumbRel, BackdropRel;
	Obj->TryGetStringField(TEXT("thumbnail_image"), ThumbRel);
	Obj->TryGetStringField(TEXT("hero_backdrop_image"), BackdropRel);
	OutEntry.ThumbnailAbsPath = ResolveImg(ThumbRel);
	OutEntry.BackdropAbsPath = ResolveImg(BackdropRel.IsEmpty() ? ThumbRel : BackdropRel);

	OutEntry.bIsPlayable = !OutEntry.UeMapPath.IsEmpty() && FPackageName::DoesPackageExist(OutEntry.UeMapPath);
	return true;
}

bool FMarisLevelRegistry::ParseManifestFile(
	const FString& FilePath,
	const FString& BaseDir,
	FMarisLevelEntry& OutEntry)
{
	FString JsonStr;
	if (!FFileHelper::LoadFileToString(JsonStr, *FilePath))
	{
		return false;
	}
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonStr);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		return false;
	}
	return ParseManifestObject(Root, BaseDir, OutEntry);
}

TArray<FMarisLevelEntry> FMarisLevelRegistry::DiscoverLevels()
{
	TMap<FString, FMarisLevelEntry> ById;

	const FString ProjectDir = FPaths::ProjectDir();
	const FString MarisRoot = FPaths::ConvertRelativePathToFull(FPaths::Combine(ProjectDir, TEXT("..")));

	// 1. Built-in / planned catalog entries
	const FString BuiltinCatalogPath = FPaths::Combine(MarisRoot, TEXT("environments/catalog/builtin_levels.json"));
	if (FPaths::FileExists(BuiltinCatalogPath))
	{
		FString JsonStr;
		if (FFileHelper::LoadFileToString(JsonStr, *BuiltinCatalogPath))
		{
			TSharedPtr<FJsonObject> Root;
			const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonStr);
			if (FJsonSerializer::Deserialize(Reader, Root) && Root.IsValid())
			{
				const TArray<TSharedPtr<FJsonValue>>* LevelsArr = nullptr;
				if (Root->TryGetArrayField(TEXT("levels"), LevelsArr) && LevelsArr)
				{
					const FString CatalogDir = FPaths::GetPath(BuiltinCatalogPath);
					for (const TSharedPtr<FJsonValue>& Val : *LevelsArr)
					{
						if (Val.IsValid() && Val->Type == EJson::Object)
						{
							FMarisLevelEntry Entry;
							if (ParseManifestObject(Val->AsObject(), CatalogDir, Entry))
							{
								ById.Add(Entry.LevelId, MoveTemp(Entry));
							}
						}
					}
				}
			}
		}
	}

	// 2. Scan MarisSim/environments/plugins/*/level_manifest.json
	const FString EnvPluginsDir = FPaths::Combine(MarisRoot, TEXT("environments/plugins"));
	if (FPaths::DirectoryExists(EnvPluginsDir))
	{
		TArray<FString> SubDirs;
		IFileManager::Get().FindFiles(SubDirs, *FPaths::Combine(EnvPluginsDir, TEXT("*")), false, true);
		for (const FString& DirName : SubDirs)
		{
			const FString PluginDir = FPaths::Combine(EnvPluginsDir, DirName);
			const FString ManifestPath = FPaths::Combine(PluginDir, TEXT("level_manifest.json"));
			if (FPaths::FileExists(ManifestPath))
			{
				FMarisLevelEntry Entry;
				if (ParseManifestFile(ManifestPath, PluginDir, Entry))
				{
					ById.Add(Entry.LevelId, MoveTemp(Entry));
				}
			}
		}
	}

	// 3. Scan all enabled UE plugins for level_manifest.json (overrides builtin entries)
	for (const TSharedRef<IPlugin>& Plugin : IPluginManager::Get().GetEnabledPlugins())
	{
		const FString ManifestPath = FPaths::Combine(Plugin->GetBaseDir(), TEXT("level_manifest.json"));
		if (FPaths::FileExists(ManifestPath))
		{
			FMarisLevelEntry Entry;
			if (ParseManifestFile(ManifestPath, Plugin->GetBaseDir(), Entry))
			{
				ById.Add(Entry.LevelId, MoveTemp(Entry));
			}
		}
	}

	// Fallback if no catalog was present
	if (ById.Num() == 0)
	{
		FMarisLevelEntry Fallback;
		Fallback.LevelId = TEXT("calibration_pool");
		Fallback.PluginName = TEXT("UEAcousticBridge");
		Fallback.SortOrder = 10;
		Fallback.DisplayName = TEXT("Calibration Pool");
		Fallback.Subtitle = TEXT("Opto-Acoustic Benchmark Tank");
		Fallback.Description = TEXT("Standard multi-material acoustic calibration tank with steel, concrete, rubber, and rock targets.");
		Fallback.UeMapPath = TEXT("/UEAcousticBridge/Maps/CalibrationPool");
		Fallback.FeatureBadges = { TEXT("VERIFIED / LF & HF"), TEXT("10 MATERIALS") };
		Fallback.DefaultWaterClarity = EAcousticWaterClarityPreset::PoolClear;
		Fallback.SupportedVehicles = { TEXT("BlueROV2 Heavy 8T"), TEXT("BlueROV2 Standard 6T") };
		Fallback.bIsPlayable = FPackageName::DoesPackageExist(Fallback.UeMapPath);
		ById.Add(Fallback.LevelId, MoveTemp(Fallback));
	}

	TArray<FMarisLevelEntry> Result;
	ById.GenerateValueArray(Result);
	Result.Sort([](const FMarisLevelEntry& A, const FMarisLevelEntry& B)
	{
		if (A.SortOrder != B.SortOrder)
		{
			return A.SortOrder < B.SortOrder;
		}
		return A.DisplayName < B.DisplayName;
	});

	for (FMarisLevelEntry& Entry : Result)
	{
		LoadBrushFromImageFile(Entry.ThumbnailAbsPath, Entry.ThumbnailTexture, Entry.ThumbnailBrush);
		if (!Entry.BackdropAbsPath.IsEmpty() && Entry.BackdropAbsPath == Entry.ThumbnailAbsPath)
		{
			Entry.BackdropTexture = Entry.ThumbnailTexture;
			Entry.BackdropBrush = Entry.ThumbnailBrush;
		}
		else
		{
			LoadBrushFromImageFile(Entry.BackdropAbsPath, Entry.BackdropTexture, Entry.BackdropBrush);
		}
	}

	return Result;
}
