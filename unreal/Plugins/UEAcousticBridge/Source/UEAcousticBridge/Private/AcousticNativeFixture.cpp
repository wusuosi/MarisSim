#include "AcousticNativeFixture.h"
#include "AcousticCoreLoader.h"
#include "Adapters/UEAcousticCoords.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include <limits>
#include <cstdlib>
#if PLATFORM_LINUX
#include <unistd.h>
#include <sys/syscall.h>
#include <linux/fs.h>
#include <fcntl.h>
#endif
#include <type_traits>

namespace {
bool Fail(FString& E, const FString& Message) { E = Message; return false; }
bool Object(const FJsonObject& J, const TCHAR* Key, TSharedPtr<FJsonObject>& Out, FString& E)
{
    const TSharedPtr<FJsonObject>* P = nullptr;
    if (!J.TryGetObjectField(Key, P) || !P || !P->IsValid()) return Fail(E, FString(TEXT("Missing object: ")) + Key);
    Out = *P; return true;
}
template<class T> bool Number(const FJsonObject& J, const TCHAR* Key, T& Out, FString& E)
{
    double V;
    if (!J.TryGetNumberField(Key, V) || !FMath::IsFinite(V)) return Fail(E, FString(TEXT("Invalid number: ")) + Key);
    if constexpr (std::is_enum_v<T> || std::is_integral_v<T>) {
        if (V < 0 || V > 4294967295.0 || V != FMath::FloorToDouble(V)) return Fail(E, FString(TEXT("Invalid integer: ")) + Key);
    } else if (FMath::Abs(V) > MAX_flt) return Fail(E, FString(TEXT("Float overflow: ")) + Key);
    Out = static_cast<T>(V); return true;
}
bool Array(const FJsonObject& J, const TCHAR* Key, TArray<float>& Out, FString& E)
{
    const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
    if (!J.TryGetArrayField(Key, A)) return Fail(E, FString(TEXT("Missing array: ")) + Key);
    Out.Reset();
    for (const auto& X : *A) { double V; if (!X.IsValid() || !X->TryGetNumber(V) || !FMath::IsFinite(V) || FMath::Abs(V)>MAX_flt) return Fail(E, TEXT("Invalid array value")); Out.Add(float(V)); }
    return true;
}
bool Vector(const FJsonObject& J, const TCHAR* Key, float* Out, int32 N, FString& E)
{
    TArray<float> A; if (!Array(J, Key, A, E) || A.Num()!=N) return Fail(E, FString(TEXT("Invalid vector: ")) + Key);
    FMemory::Memcpy(Out, A.GetData(), N*sizeof(float)); return true;
}
bool VectorDouble(const FJsonObject& J, const TCHAR* Key, double* Out, int32 N, FString& E)
{
    const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
    if (!J.TryGetArrayField(Key, A) || A->Num()!=N) return Fail(E, FString(TEXT("Invalid vector: ")) + Key);
    for (int32 I=0; I<N; ++I)
        if (!(*A)[I].IsValid() || !(*A)[I]->TryGetNumber(Out[I]) || !FMath::IsFinite(Out[I]) || FMath::Abs(Out[I])>MAX_flt)
            return Fail(E, FString(TEXT("Invalid double vector value: ")) + Key);
    return true;
}
bool Read(const FJsonObject& J, AcousticStructure& V, FString& E)
{
    TSharedPtr<FJsonObject> Child;
    if (!Number(J, TEXT("model"), V.model, E)) return false;
    if (!Number(J, TEXT("shear_speed_mps"), V.shear_speed_mps, E)) return false;
    if (!Number(J, TEXT("longitudinal_loss_np_m"), V.longitudinal_loss_np_m, E)) return false;
    if (!Number(J, TEXT("shear_loss_np_m"), V.shear_loss_np_m, E)) return false;
    if (!Number(J, TEXT("thickness_m"), V.thickness_m, E)) return false;
    if (!Number(J, TEXT("backing"), V.backing, E)) return false;
    return true;
}

bool Read(const FJsonObject& J, AcousticMaterialDesc& V, FString& E)
{
    TSharedPtr<FJsonObject> Child;
    if (!Number(J, TEXT("material_id"), V.material_id, E)) return false;
    if (!Number(J, TEXT("acoustic_impedance"), V.acoustic_impedance, E)) return false;
    if (!Number(J, TEXT("specular_weight"), V.specular_weight, E)) return false;
    if (!Number(J, TEXT("diffuse_weight"), V.diffuse_weight, E)) return false;
    if (!Number(J, TEXT("roughness_rms_m"), V.roughness_rms_m, E)) return false;
    if (!Number(J, TEXT("corr_length_m"), V.corr_length_m, E)) return false;
    if (!Number(J, TEXT("transmission_loss"), V.transmission_loss, E)) return false;
    if (!Number(J, TEXT("flags"), V.flags, E)) return false;
    if (!Number(J, TEXT("longitudinal_speed_mps"), V.longitudinal_speed_mps, E)) return false;
    if (!Number(J, TEXT("normal_tex_id"), V.normal_tex_id, E)) return false;
    if (!Number(J, TEXT("roughness_tex_id"), V.roughness_tex_id, E)) return false;
    if (!Number(J, TEXT("impedance_tex_id"), V.impedance_tex_id, E)) return false;
    if (!Object(J, TEXT("structure"), Child, E) || !Read(*Child, V.structure, E)) return false;
    return true;
}

bool Read(const FJsonObject& J, AcousticReceiverCalibration& V, FString& E)
{
    TSharedPtr<FJsonObject> Child;
    if (!Number(J, TEXT("noise_rms"), V.noise_rms, E)) return false;
    if (!Number(J, TEXT("negative_tail_probability"), V.negative_tail_probability, E)) return false;
    if (!Number(J, TEXT("attack_s"), V.attack_s, E)) return false;
    if (!Number(J, TEXT("release_s"), V.release_s, E)) return false;
    if (!Number(J, TEXT("display_floor_db"), V.display_floor_db, E)) return false;
    if (!Number(J, TEXT("display_ceiling_db"), V.display_ceiling_db, E)) return false;
    if (!Number(J, TEXT("tail_scale_db"), V.tail_scale_db, E)) return false;
    if (!Number(J, TEXT("max_gain_db"), V.max_gain_db, E)) return false;
    if (!Number(J, TEXT("headroom_db"), V.headroom_db, E)) return false;
    if (!Number(J, TEXT("lna_knee"), V.lna_knee, E)) return false;
    if (!Number(J, TEXT("gamma"), V.gamma, E)) return false;
    return true;
}

bool Read(const FJsonObject& J, AcousticSonarConfig& V, FString& E)
{
    TSharedPtr<FJsonObject> Child;
    if (!Number(J, TEXT("mode"), V.mode, E)) return false;
    if (!Number(J, TEXT("backend"), V.backend, E)) return false;
    if (!Number(J, TEXT("center_freq_hz"), V.center_freq_hz, E)) return false;
    if (!Number(J, TEXT("azimuth_fov_deg"), V.azimuth_fov_deg, E)) return false;
    if (!Number(J, TEXT("elevation_fov_deg"), V.elevation_fov_deg, E)) return false;
    if (!Number(J, TEXT("beam_width_deg"), V.beam_width_deg, E)) return false;
    if (!Number(J, TEXT("range_min_m"), V.range_min_m, E)) return false;
    if (!Number(J, TEXT("range_max_m"), V.range_max_m, E)) return false;
    if (!Number(J, TEXT("num_beams"), V.num_beams, E)) return false;
    if (!Number(J, TEXT("num_range_bins"), V.num_range_bins, E)) return false;
    if (!Number(J, TEXT("rays_per_beam"), V.rays_per_beam, E)) return false;
    if (!Number(J, TEXT("max_bounces"), V.max_bounces, E)) return false;
    if (!Number(J, TEXT("num_elements"), V.num_elements, E)) return false;
    if (!Number(J, TEXT("pulse_length_m"), V.pulse_length_m, E)) return false;
    if (!Number(J, TEXT("sidelobe_level_db"), V.sidelobe_level_db, E)) return false;
    if (!Number(J, TEXT("gain_db"), V.gain_db, E)) return false;
    if (!Number(J, TEXT("tvg_spread_factor"), V.tvg_spread_factor, E)) return false;
    if (!Number(J, TEXT("tvg_absorption_comp"), V.tvg_absorption_comp, E)) return false;
    if (!Number(J, TEXT("dynamic_range_db"), V.dynamic_range_db, E)) return false;
    if (!Number(J, TEXT("gamma"), V.gamma, E)) return false;
    if (!Number(J, TEXT("adc_saturation_level"), V.adc_saturation_level, E)) return false;
    if (!Number(J, TEXT("self_noise_level"), V.self_noise_level, E)) return false;
    if (!Number(J, TEXT("cartesian_width"), V.cartesian_width, E)) return false;
    if (!Number(J, TEXT("cartesian_height"), V.cartesian_height, E)) return false;
    if (!Number(J, TEXT("output_mask"), V.output_mask, E)) return false;
    if (!Number(J, TEXT("random_seed"), V.random_seed, E)) return false;
    if (!Number(J, TEXT("element_pitch_m"), V.element_pitch_m, E)) return false;
    return true;
}

bool Read(const FJsonObject& J, AcousticAdvancedPhysicsConfig& V, FString& E)
{
    TSharedPtr<FJsonObject> Child;
    if (!Number(J, TEXT("kaiser_beta"), V.kaiser_beta, E)) return false;
    if (!Number(J, TEXT("wideband_sigma_m"), V.wideband_sigma_m, E)) return false;
    if (!Number(J, TEXT("elem_gain_mismatch_std"), V.elem_gain_mismatch_std, E)) return false;
    if (!Number(J, TEXT("elem_phase_mismatch_rad"), V.elem_phase_mismatch_rad, E)) return false;
    if (!Number(J, TEXT("phase_aberration_rad"), V.phase_aberration_rad, E)) return false;
    if (!Number(J, TEXT("anisotropic_scatter_strength"), V.anisotropic_scatter_strength, E)) return false;
    if (!Number(J, TEXT("anisotropic_corr_scale_m"), V.anisotropic_corr_scale_m, E)) return false;
    if (!Number(J, TEXT("specular_glint_softcap"), V.specular_glint_softcap, E)) return false;
    if (!Number(J, TEXT("range_sidelobe_level"), V.range_sidelobe_level, E)) return false;
    if (!Number(J, TEXT("pulse_length_m"), V.pulse_length_m, E)) return false;
    if (!Number(J, TEXT("fractional_bandwidth"), V.fractional_bandwidth, E)) return false;
    if (!Number(J, TEXT("num_subbands"), V.num_subbands, E)) return false;
    if (!Number(J, TEXT("elem_crosstalk_coeff"), V.elem_crosstalk_coeff, E)) return false;
    if (!Number(J, TEXT("range_ring_decay_m"), V.range_ring_decay_m, E)) return false;
    if (!Number(J, TEXT("range_ring_strength"), V.range_ring_strength, E)) return false;
    if (!Number(J, TEXT("elevation_sidelobe_strength"), V.elevation_sidelobe_strength, E)) return false;
    if (!Number(J, TEXT("ringdown_strength"), V.ringdown_strength, E)) return false;
    if (!Number(J, TEXT("boresight_seam_gain"), V.boresight_seam_gain, E)) return false;
    if (!Number(J, TEXT("boresight_seam_width_deg"), V.boresight_seam_width_deg, E)) return false;
    if (!Number(J, TEXT("gain_assist_window_m"), V.gain_assist_window_m, E)) return false;
    if (!Number(J, TEXT("gain_assist_strength"), V.gain_assist_strength, E)) return false;
    if (!Number(J, TEXT("ambient_noise_pressure"), V.ambient_noise_pressure, E)) return false;
    if (!Number(J, TEXT("noise_fir_tap"), V.noise_fir_tap, E)) return false;
    return true;
}

bool Read(const FJsonObject& J, AcousticLayerSpectrum& V, FString& E)
{
    TSharedPtr<FJsonObject> Child;
    if (!Number(J, TEXT("grain_ratio"), V.grain_ratio, E)) return false;
    if (!Number(J, TEXT("short_correlation_ratio"), V.short_correlation_ratio, E)) return false;
    if (!Number(J, TEXT("long_correlation_ratio"), V.long_correlation_ratio, E)) return false;
    if (!Number(J, TEXT("short_log2_sd"), V.short_log2_sd, E)) return false;
    if (!Number(J, TEXT("long_log2_sd"), V.long_log2_sd, E)) return false;
    if (!Number(J, TEXT("unresolved_log2_sd"), V.unresolved_log2_sd, E)) return false;
    return true;
}

bool Read(const FJsonObject& J, AcousticAcquisition& V, FString& E)
{
    TSharedPtr<FJsonObject> Child;
    if (!Number(J, TEXT("tgc_exponent"), V.tgc_exponent, E)) return false;
    if (!Number(J, TEXT("tgc_start_m"), V.tgc_start_m, E)) return false;
    if (!Number(J, TEXT("tgc_reference_m"), V.tgc_reference_m, E)) return false;
    if (!Number(J, TEXT("tgc_end_m"), V.tgc_end_m, E)) return false;
    if (!Number(J, TEXT("elevation_height_m"), V.elevation_height_m, E)) return false;
    if (!Number(J, TEXT("elevation_steering_rad"), V.elevation_steering_rad, E)) return false;
    if (!Number(J, TEXT("delay_step_s"), V.delay_step_s, E)) return false;
    if (!Number(J, TEXT("delay_rms_ns"), V.delay_rms_ns, E)) return false;
    if (!Number(J, TEXT("delay_correlation_m"), V.delay_correlation_m, E)) return false;
    if (!Number(J, TEXT("iq_full_scale"), V.iq_full_scale, E)) return false;
    if (!Number(J, TEXT("volume_samples_per_packet"), V.volume_samples_per_packet, E)) return false;
    if (!Object(J, TEXT("layer"), Child, E) || !Read(*Child, V.layer, E)) return false;
    if (!Number(J, TEXT("resonance_fraction"), V.resonance_fraction, E)) return false;
    if (!Number(J, TEXT("resonance_time_s"), V.resonance_time_s, E)) return false;
    return true;
}

// The bundle uses little-endian typed files, never native ABI struct images.
template<class T> bool Binary(const FJsonObject& J, const TCHAR* Key, const FString& Root,
    const TCHAR* Dtype, int32 Width, TArray<T>& Out, FString& E)
{
    TSharedPtr<FJsonObject> D;
    if (!Object(J, Key, D, E)) return false;
    FString File, Type;
    const TArray<TSharedPtr<FJsonValue>>* Shape = nullptr;
    if (!D->TryGetStringField(TEXT("file"),File) || !D->TryGetStringField(TEXT("dtype"),Type) || Type!=Dtype ||
        !D->TryGetArrayField(TEXT("shape"),Shape) || Shape->Num()!=(Width==1?1:2) || !FPaths::IsRelative(File)) return Fail(E,TEXT("Invalid binary descriptor"));
    // Disallow traversal even when it happens to resolve inside the bundle.
    TArray<FString> Parts; File.ReplaceInline(TEXT("\\"),TEXT("/")); File.ParseIntoArray(Parts,TEXT("/"));
    for (const FString& Part : Parts) if (Part==TEXT("..")) return Fail(E,TEXT("Bundle path traversal"));
    double Rows = 0, Columns = Width;
    if (!(*Shape)[0]->TryGetNumber(Rows) || (Width!=1 && !(*Shape)[1]->TryGetNumber(Columns)) ||
        !FMath::IsFinite(Rows) || Rows<1 || Rows!=FMath::FloorToDouble(Rows) || Columns!=Width || Rows*Width*sizeof(T)>MAX_int32)
        return Fail(E,TEXT("Invalid binary shape"));
    const FString Path = FPaths::ConvertRelativePathToFull(Root, File);
    if (!Path.StartsWith(Root + TEXT("/"))) return Fail(E,TEXT("Bundle path outside root"));
#if PLATFORM_LINUX
    char* RealPath = realpath(TCHAR_TO_UTF8(*Path),nullptr);
    char* RealRoot = realpath(TCHAR_TO_UTF8(*Root),nullptr);
    const bool Inside = RealPath && RealRoot && FString(UTF8_TO_TCHAR(RealPath)).StartsWith(FString(UTF8_TO_TCHAR(RealRoot))+TEXT("/"));
    free(RealPath); free(RealRoot);
    if (!Inside) return Fail(E,TEXT("Bundle symlink escapes root or file missing"));
#endif
    TArray<uint8> Bytes;
    if (!FFileHelper::LoadFileToArray(Bytes,*Path) || Bytes.Num()!=int64(Rows)*Width*sizeof(T)) return Fail(E,TEXT("Binary length mismatch: ")+Path);
    const uint16 Endian=1;
    if (*reinterpret_cast<const uint8*>(&Endian)!=1) return Fail(E,TEXT("Little endian host required"));
    Out.SetNumUninitialized(int32(Rows)*Width); FMemory::Memcpy(Out.GetData(),Bytes.GetData(),Bytes.Num());
    if constexpr (std::is_floating_point_v<T>) for (T V: Out) if (!FMath::IsFinite(V)) return Fail(E,TEXT("Nonfinite binary value"));
    return true;
}
bool Spectrum(const FJsonObject& J, const TCHAR* Key, AcousticRadiusSpectrum& S,
    TArray<float>& Radius, TArray<float>& Density, TArray<float>& Width, FString& E)
{
    TSharedPtr<FJsonObject> D;
    if (!Object(J,Key,D,E) || !Array(*D,TEXT("radius_m"),Radius,E) || !Array(*D,TEXT("density_m4"),Density,E) || !Array(*D,TEXT("width_m"),Width,E)) return false;
    if (Radius.Num()!=Density.Num() || Radius.Num()!=Width.Num()) return Fail(E,TEXT("Spectrum length mismatch"));
    for (int32 I=0;I<Radius.Num();++I) if (Radius[I]<=0 || Density[I]<0 || Width[I]<=0) return Fail(E,TEXT("Invalid spectrum"));
    S.count=Radius.Num(); S.radius_m=Radius.GetData(); S.density_m4=Density.GetData(); S.width_m=Width.GetData(); return true;
}
bool JsonWrite(const FString& Path, const TSharedRef<FJsonObject>& J)
{
    FString Text; auto W=TJsonWriterFactory<>::Create(&Text);
    return FJsonSerializer::Serialize(J,W) && FFileHelper::SaveStringToFile(Text,*Path);
}
TArray<TSharedPtr<FJsonValue>> JsonFloats(const float* P,int32 N)
{
    TArray<TSharedPtr<FJsonValue>> A; for (int32 I=0;I<N;++I) A.Add(MakeShared<FJsonValueNumber>(P[I])); return A;
}
}

FAcousticNativeFixture::~FAcousticNativeFixture()
{
    const auto& Api=FAcousticCoreLoader::Get().GetApi();
    if (Sensor && Api.destroy_sensor) Api.destroy_sensor(Sensor);
    if (Scene && Api.destroy_scene) Api.destroy_scene(Scene);
}

bool FAcousticNativeFixture::Load(const FString& ManifestPath,const FString& OutputPath,int32 Device,FString& E)
{
    if (Scene || FPaths::IsRelative(ManifestPath) || FPaths::IsRelative(OutputPath) || OutputPath.IsEmpty()) return Fail(E,TEXT("Fixture requires absolute manifest and output paths"));
    Manifest=ManifestPath; OutputDir=OutputPath;
    FString Text,Schema; TSharedPtr<FJsonObject> J;
    if (!FFileHelper::LoadFileToString(Text,*Manifest) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),J) || !J.IsValid() ||
        !J->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("maris_native_fixture_v1")) return Fail(E,TEXT("Invalid native fixture manifest"));
    J->TryGetStringField(TEXT("bundle_id"),BundleId);
    TSharedPtr<FJsonObject> D,A;
    AcousticAdvancedAcquisitionConfig Advanced{};
    if (!Object(*J,TEXT("config"),D,E) || !Read(*D,Cfg,E) || !Object(*J,TEXT("receiver"),D,E) || !Read(*D,Receiver,E) ||
        !Array(*D,TEXT("range_m"),Ranges,E) || !Array(*D,TEXT("gain"),Gains,E) ||
        !Object(*J,TEXT("advanced"),D,E) || !Object(*D,TEXT("base"),A,E) || !Read(*A,Advanced.base,E) ||
        !Object(*D,TEXT("acquisition"),A,E) || !Read(*A,Advanced.acquisition,E)) return false;
    if (Ranges.Num()!=Gains.Num() || Ranges.Num()<1 || Cfg.num_range_bins<1 || Cfg.num_range_bins>2048 || Cfg.num_beams<1 || Cfg.num_beams>1024)
        return Fail(E,TEXT("Invalid fixture receiver/grid"));
    for (int32 I=0;I<Ranges.Num();++I) if (Gains[I]<=0 || (I && Ranges[I]<=Ranges[I-1])) return Fail(E,TEXT("Invalid receiver knots"));
    Receiver.knot_count=Ranges.Num(); Receiver.range_m=Ranges.GetData(); Receiver.gain=Gains.GetData();
    Cfg.struct_size=sizeof(Cfg); Cfg.api_version=ACOUSTIC_API_VERSION; Cfg.receiver=&Receiver;
    Advanced.base.struct_size=sizeof(Advanced);
    // The paired buffers require these flags; preserve all bundle flags as well.
    Cfg.output_mask |= ACOUSTIC_OUT_POLAR_INTENSITY|ACOUSTIC_OUT_BEAM_IQ|ACOUSTIC_OUT_GT_RANGE_NORMAL|ACOUSTIC_OUT_GT_SEMANTIC_INSTANCE;
    if (!Object(*J,TEXT("ssp"),D,E) || !Array(*D,TEXT("depths_m"),Depths,E) || !Array(*D,TEXT("sound_speeds_mps"),Speeds,E) ||
        !Number(*D,TEXT("temperature_c"),Ssp.temperature_c,E) || !Number(*D,TEXT("salinity_psu"),Ssp.salinity_psu,E) ||
        !Number(*D,TEXT("turbidity_backscatter"),Ssp.turbidity_backscatter,E) || !Number(*D,TEXT("sea_state"),Ssp.sea_state,E)) return false;
    if (Depths.Num()!=Speeds.Num()) return Fail(E,TEXT("SSP length mismatch"));
    for (int32 I=0;I<Depths.Num();++I) if (Speeds[I]<=0 || (I && Depths[I]<=Depths[I-1])) return Fail(E,TEXT("Invalid SSP samples"));
    Ssp.num_samples=Depths.Num(); Ssp.depths_m=Depths.GetData(); Ssp.sound_speeds_mps=Speeds.GetData();
    auto& Loader=FAcousticCoreLoader::Get(); if (!Loader.EnsureLoaded(E)) return false;
    const auto& Api=Loader.GetApi();
    auto Check=[&](int Result) { return Result==0 || Fail(E,Loader.GetLastErrorString()); };
    if (!Check(Api.create_scene(Device,&Scene))) return false;
    const TArray<TSharedPtr<FJsonValue>> *List=nullptr;
    TArray<AcousticMaterialDesc> Materials;
    if (!J->TryGetArrayField(TEXT("materials"),List)) return Fail(E,TEXT("Missing materials"));
    for (const auto& Item:*List) { D=Item->AsObject(); AcousticMaterialDesc M{}; if (!D.IsValid() || !Read(*D,M,E)) return false; if (M.normal_tex_id || M.roughness_tex_id || M.impedance_tex_id) return Fail(E,TEXT("Fixture texture assets are not supported by schema v1")); Materials.Add(M); }
    if (Materials.IsEmpty() || !Check(Api.register_materials(Scene,Materials.GetData(),Materials.Num()))) return false;
    const FString Root=FPaths::GetPath(FPaths::ConvertRelativePathToFull(Manifest));
    if (!J->TryGetArrayField(TEXT("meshes"),List)) return Fail(E,TEXT("Missing meshes"));
    for (const auto& Item:*List) {
        D=Item->AsObject(); AcousticMeshDesc M{}; TArray<float> V,U,N,T; TArray<uint32> I,Mat;
        if (!D.IsValid() || !Number(*D,TEXT("mesh_id"),M.mesh_id,E) || !Number(*D,TEXT("semantic_id"),M.semantic_id,E) || !Number(*D,TEXT("instance_id"),M.instance_id,E) ||
            !Binary(*D,TEXT("vertices"),Root,TEXT("<f4"),3,V,E) || !Binary(*D,TEXT("indices"),Root,TEXT("<u4"),3,I,E) || !Binary(*D,TEXT("tri_material_ids"),Root,TEXT("<u4"),1,Mat,E)) return false;
        bool Deformable=false; D->TryGetBoolField(TEXT("is_deformable"),Deformable); M.is_deformable=Deformable?1:0;
        M.num_vertices=V.Num()/3; M.num_triangles=I.Num()/3;
        if (Mat.Num()!=int32(M.num_triangles)) return Fail(E,TEXT("Triangle material count mismatch"));
        for (uint32 Index:I) if (Index>=M.num_vertices) return Fail(E,TEXT("Mesh index out of bounds"));
        if (D->HasField(TEXT("uv0")) && (!Binary(*D,TEXT("uv0"),Root,TEXT("<f4"),2,U,E) || U.Num()!=int32(M.num_vertices)*2)) return Fail(E,TEXT("Invalid UV data"));
        if (D->HasField(TEXT("normals")) && (!Binary(*D,TEXT("normals"),Root,TEXT("<f4"),3,N,E) || N.Num()!=V.Num())) return Fail(E,TEXT("Invalid normal data"));
        if (D->HasField(TEXT("tangents")) && (!Binary(*D,TEXT("tangents"),Root,TEXT("<f4"),4,T,E) || T.Num()!=int32(M.num_vertices)*4)) return Fail(E,TEXT("Invalid tangent data"));
        M.vertices_xyz=V.GetData(); M.indices_tri=I.GetData(); M.tri_material_ids=Mat.GetData(); M.uv0_xy=U.GetData(); M.normals_xyz=N.GetData(); M.tangents_xyzw=T.GetData();
        if (!Check(Api.upsert_mesh(Scene,&M))) return false;
    }
    if (!J->TryGetArrayField(TEXT("instances"),List)) return Fail(E,TEXT("Missing instances"));
    for (const auto& Item:*List) {
        D=Item->AsObject(); uint32 Id,Mesh,Semantic; float T[16];
        if (!D.IsValid() || !Number(*D,TEXT("instance_id"),Id,E) || !Number(*D,TEXT("mesh_id"),Mesh,E) || !Number(*D,TEXT("semantic_id"),Semantic,E) || !Vector(*D,TEXT("transform"),T,16,E) || !Check(Api.upsert_instance(Scene,Id,Mesh,Semantic,T))) return false;
    }
    if (!J->TryGetArrayField(TEXT("packets"),List)) return Fail(E,TEXT("Missing packets"));
    Packets.SetNum(List->Num()); TSet<uint32> Keys;
    for (int32 I=0;I<List->Num();++I) {
        D=(*List)[I]->AsObject(); auto& P=Packets[I]; auto& C=P.Cell;
        if (!D.IsValid() || !Number(*D,TEXT("packet_key"),C.packet_key,E) || !Number(*D,TEXT("radius_m"),C.radius_m,E) ||
            !Number(*D,TEXT("parabolic"),C.parabolic,E) || !Number(*D,TEXT("clip_surface"),C.clip_surface,E) || !Number(*D,TEXT("surface_z_m"),C.surface_z_m,E) ||
            !VectorDouble(*D,TEXT("xyz_m"),P.Origin,3,E) || !VectorDouble(*D,TEXT("velocity_mps"),P.AdvectionVelocity,3,E) || !Number(*D,TEXT("epoch_sec"),P.Epoch,E) ||
            !Number(*D,TEXT("temperature_c"),C.temperature_c,E) || !Number(*D,TEXT("salinity_psu"),C.salinity_psu,E) || !Number(*D,TEXT("pressure_pa"),C.pressure_pa,E) ||
            !Number(*D,TEXT("sediment_mg_l"),C.sediment_mg_l,E) || !Number(*D,TEXT("gas_fraction"),C.gas_fraction,E) ||
            !Spectrum(*D,TEXT("sediment"),C.sediment,P.SedRadius,P.SedDensity,P.SedWidth,E) || !Spectrum(*D,TEXT("bubbles"),C.bubbles,P.GasRadius,P.GasDensity,P.GasWidth,E)) return false;
        if (!C.packet_key || Keys.Contains(C.packet_key) || C.radius_m<=0 || C.parabolic>1 || C.clip_surface>1) return Fail(E,TEXT("Invalid/duplicate packet"));
        for (int32 Axis=0;Axis<3;++Axis) C.velocity_mps[Axis]=static_cast<float>(P.AdvectionVelocity[Axis]);
        Keys.Add(C.packet_key);
    }
    if (!Check(Api.set_environment(Scene,&Ssp,nullptr)) || !Check(Api.create_sensor(Scene,&Cfg,&Sensor)) || !Check(Api.set_advanced_physics(Sensor,&Advanced.base))) return false;
    if (!IFileManager::Get().MakeDirectory(*OutputDir,true)) return Fail(E,TEXT("Cannot create fixture output directory"));
    return true;
}

bool FAcousticNativeFixture::Arm(const TSharedPtr<FJsonObject>& Update,FString& E)
{
    if (!Sensor || bFailed || bArmed || !Update.IsValid() || Update->Values.Num()!=1) return Fail(E,TEXT("Fixture accepts one pending capture only"));
    TSharedPtr<FJsonObject> D; FString NextId; double NextTime; bool Reset;
    if (!Object(*Update,TEXT("native_fixture_capture"),D,E) || D->Values.Num()!=3 ||
        !D->TryGetStringField(TEXT("raw_id"),NextId) || !D->TryGetNumberField(TEXT("timestamp_sec"),NextTime) ||
        !FMath::IsFinite(NextTime) || !D->TryGetBoolField(TEXT("reset"),Reset) || NextId.IsEmpty() || NextId.Len()>128)
        return Fail(E,TEXT("Invalid capture metadata"));
    for (TCHAR C:NextId) if (!(C>='a'&&C<='z') && !(C>='A'&&C<='Z') && !(C>='0'&&C<='9') && C!='_' && C!='-') return Fail(E,TEXT("raw_id must be a safe identifier"));
    if (bHasFrame && NextTime<LastTimestamp && !Reset) return Fail(E,TEXT("Time rewind requires explicit reset"));
    if (!bHasFrame && !Reset) return Fail(E,TEXT("First fixture ping must reset"));
    RawId=NextId; Timestamp=NextTime; bReset=Reset; bArmed=true; return true;
}

bool FAcousticNativeFixture::Render(const FTransform& Transform,uint64 Sequence,uint64 SimTimeNs,float* Polar,FString& E)
{
    if (!bArmed || bFailed || !Sensor || !Polar) return Fail(E,TEXT("Fixture is not armed"));
    // Consume once. Any failure requires a new sensor/session, never an implicit retry
    // against a receiver whose history might already have advanced.
    bArmed=false; bFailed=true;
    const FString Name=FString::Printf(TEXT("%020llu_%s"),static_cast<unsigned long long>(Sequence),*RawId);
    const FString Final=OutputDir/Name, Stage=OutputDir/(Name+TEXT(".partial"));
    if (IFileManager::Get().DirectoryExists(*Final) || IFileManager::Get().DirectoryExists(*Stage) || !IFileManager::Get().MakeDirectory(*Stage,true)) return Fail(E,TEXT("Capture output already exists or cannot be created"));
    const int32 Rows=Cfg.num_range_bins,N=Rows*Cfg.num_beams;
    TArray<float> CleanRe,CleanIm,BeamRe,BeamIm,FreeGain,NoisyGain,Response,RangeNormal,Surface;
    for (auto* A:{&CleanRe,&CleanIm,&BeamRe,&BeamIm}) A->SetNumZeroed(N);
    for (auto* A:{&FreeGain,&NoisyGain,&Response}) A->SetNumZeroed(Rows);
    RangeNormal.SetNumZeroed(N*4); Surface.SetNumZeroed(N*4);
    TArray<uint32> Semantic; Semantic.SetNumZeroed(N*2);
    TArray<uint8> CleanFree,Noisy,Fixed; for (auto* A:{&CleanFree,&Noisy,&Fixed}) A->SetNumZeroed(N);
    AcousticReceiverState State{}; State.rows=Rows; State.noisy_gain=NoisyGain.GetData(); State.free_gain=FreeGain.GetData();
    AcousticReceiverIO IO{}; IO.struct_size=sizeof(IO); IO.reset=bReset; IO.snapshot=&State;
    IO.fork.noise_seed=Cfg.random_seed; IO.fork.enable_clean=3; IO.fork.clean_iq_re=CleanRe.GetData(); IO.fork.clean_iq_im=CleanIm.GetData();
    IO.response=Response.GetData(); IO.clean_free=CleanFree.GetData(); IO.clean_fixed=Fixed.GetData(); IO.noisy_display=Noisy.GetData(); IO.gt_surface=Surface.GetData();
    AcousticRenderOutputs Out{}; Out.polar_intensity=Polar; Out.beam_iq_re=BeamRe.GetData(); Out.beam_iq_im=BeamIm.GetData();
    Out.gt_range_normal=RangeNormal.GetData(); Out.gt_semantic_instance=Semantic.GetData(); Out.noise_fork=&IO.fork;
    AcousticPoseMotion Pose{}; UEAcousticCoords::TransformToAcousticRowMajor4x4(Transform,Pose.transform_4x4); Pose.timestamp_sec=Timestamp;
    // Recorded replay poses have no inferred motion. Adjacent sample finite
    // differences would not equal the original exposure velocity.
    TArray<AcousticMediumCell> Cells; Cells.Reserve(Packets.Num());
    for (const auto& P:Packets) {
        auto C=P.Cell;
        for (int32 Axis=0;Axis<3;++Axis)
        {
            // Python computes displacement and centre in double, then to_c()
            // rounds once. Do not advect with the float ABI velocity.
            const double Position=P.Origin[Axis]+P.AdvectionVelocity[Axis]*(Timestamp-P.Epoch);
            if (!FMath::IsFinite(Position) || FMath::Abs(Position)>MAX_flt) return Fail(E,TEXT("Advected packet centre overflow"));
            C.xyz_m[Axis]=static_cast<float>(Position);
        }
        Cells.Add(C);
    }
    AcousticMediumSnapshot Medium{}; Medium.timestamp_sec=Timestamp; Medium.count=Cells.Num(); Medium.cells=Cells.GetData(); Ssp.medium=&Medium;
    auto& Loader=FAcousticCoreLoader::Get(); const auto& Api=Loader.GetApi();
    const int EnvironmentResult=Api.set_environment(Scene,&Ssp,nullptr); Ssp.medium=nullptr;
    if (EnvironmentResult!=0 || Api.render_ping(Sensor,&Pose,&Out)!=0) return Fail(E,Loader.GetLastErrorString());
    auto Files=MakeShared<FJsonObject>();
    auto Save=[&](const TCHAR* Key,const void* Data,int64 Bytes,const TCHAR* Dtype,TArray<int32> Shape) {
        const FString File=FString(Key)+TEXT(".bin");
        if (Bytes>MAX_int32 || !FFileHelper::SaveArrayToFile(TArrayView64<const uint8>(static_cast<const uint8*>(Data),Bytes),*(Stage/File))) return false;
        auto Desc=MakeShared<FJsonObject>(); Desc->SetStringField(TEXT("file"),File); Desc->SetStringField(TEXT("dtype"),Dtype);
        TArray<TSharedPtr<FJsonValue>> A; for (int32 Dim:Shape) A.Add(MakeShared<FJsonValueNumber>(Dim)); Desc->SetArrayField(TEXT("shape"),A); Files->SetObjectField(Key,Desc); return true;
    };
    auto SaveIQ=[&](const TCHAR* Key,const TArray<float>& Re,const TArray<float>& Im) {
        TArray<float> Complex; Complex.SetNumUninitialized(N*2); for(int32 I=0;I<N;++I){Complex[2*I]=Re[I];Complex[2*I+1]=Im[I];}
        return Save(Key,Complex.GetData(),N*8,TEXT("<c8"),{Rows,int32(Cfg.num_beams)});
    };
    const TArray<int32> ImageShape={Rows,int32(Cfg.num_beams)};
    if (!Save(TEXT("clean_free"),CleanFree.GetData(),N,TEXT("|u1"),ImageShape) || !Save(TEXT("noisy_display"),Noisy.GetData(),N,TEXT("|u1"),ImageShape) ||
        !SaveIQ(TEXT("clean_iq"),CleanRe,CleanIm) || !SaveIQ(TEXT("beam_iq"),BeamRe,BeamIm) ||
        !Save(TEXT("free_gain"),FreeGain.GetData(),Rows*4,TEXT("<f4"),{Rows}) || !Save(TEXT("noisy_gain"),NoisyGain.GetData(),Rows*4,TEXT("<f4"),{Rows}) ||
        !Save(TEXT("response"),Response.GetData(),Rows*4,TEXT("<f4"),{Rows}) || !Save(TEXT("clean_fixed"),Fixed.GetData(),N,TEXT("|u1"),ImageShape) ||
        !Save(TEXT("gt_range_normal"),RangeNormal.GetData(),N*16,TEXT("<f4"),{Rows,int32(Cfg.num_beams),4}) ||
        !Save(TEXT("gt_surface"),Surface.GetData(),N*16,TEXT("<f4"),{Rows,int32(Cfg.num_beams),4}) ||
        !Save(TEXT("gt_semantic_instance"),Semantic.GetData(),N*8,TEXT("<u4"),{Rows,int32(Cfg.num_beams),2})) return Fail(E,TEXT("Capture binary write failed"));
    auto Meta=MakeShared<FJsonObject>(); Meta->SetStringField(TEXT("schema"),TEXT("maris_native_capture_v1"));
    Meta->SetStringField(TEXT("bundle_id"),BundleId); Meta->SetNumberField(TEXT("seq_id"),double(Sequence));
    Meta->SetStringField(TEXT("bundle_manifest"),Manifest); Meta->SetStringField(TEXT("raw_id"),RawId);
    // Decimal strings preserve the full uint64 values through JSON readers.
    Meta->SetStringField(TEXT("sequence"),LexToString(Sequence)); Meta->SetStringField(TEXT("sim_time_ns"),LexToString(SimTimeNs));
    Meta->SetNumberField(TEXT("timestamp_sec"),Timestamp); Meta->SetBoolField(TEXT("reset"),bReset);
    Meta->SetArrayField(TEXT("pose_acoustic_row_major"),JsonFloats(Pose.transform_4x4,16));
    Meta->SetArrayField(TEXT("linear_vel_mps"),JsonFloats(Pose.linear_vel_mps,3)); Meta->SetArrayField(TEXT("angular_vel_radps"),JsonFloats(Pose.angular_vel_radps,3));
    Meta->SetNumberField(TEXT("state_rows"),State.rows); Meta->SetNumberField(TEXT("state_seed"),State.seed); Meta->SetNumberField(TEXT("state_next_ping"),State.next_ping); Meta->SetNumberField(TEXT("state_timestamp_sec"),State.timestamp_sec);
    Meta->SetStringField(TEXT("optical_geometry"),TEXT("legacy_map_not_bundle_geometry")); Meta->SetObjectField(TEXT("files"),Files);
    if (!JsonWrite(Stage/TEXT("metadata.json"),Meta)) return Fail(E,TEXT("Capture metadata write failed"));
#if PLATFORM_LINUX
    if (syscall(SYS_renameat2,AT_FDCWD,TCHAR_TO_UTF8(*Stage),AT_FDCWD,TCHAR_TO_UTF8(*Final),RENAME_NOREPLACE)!=0)
        return Fail(E,TEXT("Capture atomic publication failed"));
#else
    return Fail(E,TEXT("Native fixture atomic publication currently requires Linux"));
#endif
    bHasFrame=true; LastTimestamp=Timestamp; bFailed=false; return true;
}
