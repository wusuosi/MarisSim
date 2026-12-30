#include "MarisWaterView.h"
#include "MarisWaterSubsystem.h"
#include "Water/WaterRuntime.h"
#include "Engine/BlendableInterface.h"
#include "Engine/World.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "EngineUtils.h"
#include "Materials/Material.h"
#include "GlobalShader.h"
#include "RenderGraphUtils.h"
#include "ScreenPass.h"
#include "FXRenderingUtils.h"
#include "PostProcess/PostProcessMaterialInputs.h"
#include "SceneView.h"

namespace
{
class FMarisWaterPS final : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FMarisWaterPS);
    SHADER_USE_PARAMETER_STRUCT(FMarisWaterPS,FGlobalShader);
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D, WaterInput)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D, WaterDepth)
        SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<float4>, WaterData)
        SHADER_PARAMETER(FVector4f, WaterInputRect)
        SHADER_PARAMETER(FVector4f, WaterOutputRect)
        SHADER_PARAMETER(FVector4f, WaterDepthRect)
        SHADER_PARAMETER(FVector4f, WaterZ)
        SHADER_PARAMETER(FVector4f, WaterLens)
        SHADER_PARAMETER(FVector4f, WaterEye)
        SHADER_PARAMETER(FVector4f, WaterForward)
        SHADER_PARAMETER(FVector4f, WaterRight)
        SHADER_PARAMETER(FVector4f, WaterUp)
        SHADER_PARAMETER(FVector4f, WaterLow)
        SHADER_PARAMETER(FVector4f, WaterHigh)
        SHADER_PARAMETER(FVector4f, WaterTint)
        SHADER_PARAMETER(float, WaterLab)
        RENDER_TARGET_BINDING_SLOTS()
    END_SHADER_PARAMETER_STRUCT()

    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P)
    {
        return IsFeatureLevelSupported(P.Platform,ERHIFeatureLevel::SM5);
    }
    static void ModifyCompilationEnvironment(const FGlobalShaderPermutationParameters& P,FShaderCompilerEnvironment& Env)
    {
        FGlobalShader::ModifyCompilationEnvironment(P,Env);
        Env.SetDefine(TEXT("MW_X"),MarisWater::ViewPacket::X);
        Env.SetDefine(TEXT("MW_Y"),MarisWater::ViewPacket::Y);
        Env.SetDefine(TEXT("MW_STEPS"),MarisWater::ViewPacket::Steps);
    }
};
IMPLEMENT_GLOBAL_SHADER(FMarisWaterPS,"/Plugin/MarisWater/Private/MarisWater.usf","WaterPS",SF_Pixel);

struct FWaterFrame
{
    const FSceneViewStateInterface* State=nullptr;
    FIntRect Rect;
    MarisWater::Lens Lens;
    MarisWater::Bounds Box;
    MarisWater::ViewPacket Packet;
    MarisWater::V Tint;
    bool bLabExposure=false;
    float Visibility=0,Time=0,Caustics=0;
    uint32 Step=0;
    FMarisWaterRequest Capture;
};

// UE copies the family to the renderer. This object's lifetime follows the
// family, not the next game tick. No UObjects are touched on the render thread.
struct FWaterFamily final : ISceneViewFamilyExtentionData
{
    inline static constexpr TCHAR GSubclassIdentifier[]=TEXT("MarisWater.ViewFamily");
    const TCHAR* GetSubclassIdentifier() const override { return GSubclassIdentifier; }
    TArray<FWaterFrame> Frames;
    const FWaterFrame* Find(const FSceneView& View) const
    {
        return Frames.FindByPredicate([&](const FWaterFrame& Frame){
            return Frame.State==View.State && Frame.Rect==View.UnscaledViewRect;
        });
    }
};

FScreenPassTexture DrawWater(FRDGBuilder& Graph,const FSceneView& View,
                             const FPostProcessMaterialInputs& Inputs,const FWaterFrame* Frame)
{
    if (!Inputs.SceneTextures.SceneTextures || !View.bIsViewInfo)
        return Inputs.ReturnUntouchedSceneColorForPostProcessing(Graph);
    const FScreenPassTexture Scene=FScreenPassTexture::CopyFromSlice(Graph,Inputs.GetInput(EPostProcessMaterialInput::SceneColor));
    FScreenPassRenderTarget Out=Inputs.OverrideOutput;
    if (!Out.IsValid())
        Out=FScreenPassRenderTarget::CreateFromInput(Graph,Scene,View.GetOverwriteLoadAction(),TEXT("MarisWater.Color"));
    const auto& L=Frame->Lens;
    auto rect=[](FIntRect R){return FVector4f(R.Min.X,R.Min.Y,R.Width(),R.Height());};
    auto vec=[](MarisWater::V V,float W){return FVector4f(V.x,V.y,V.z,W);};
    auto* Params=Graph.AllocParameters<FMarisWaterPS::FParameters>();
    Params->WaterInput=Scene.Texture;
    Params->WaterDepth=(*Inputs.SceneTextures.SceneTextures.GetUniformBuffer())->SceneDepthTexture;
    Params->WaterInputRect=rect(Scene.ViewRect);
    Params->WaterOutputRect=rect(Out.ViewRect);
    Params->WaterDepthRect=rect(UE::FXRenderingUtils::GetRawViewRectUnsafe(View));
    Params->WaterZ=View.InvDeviceZToWorldZTransform;
    Params->WaterLens=FVector4f(L.fx/L.width,L.fy/L.height,(L.cx+.5f)/L.width,(L.cy+.5f)/L.height);
    Params->WaterEye=vec(L.pose.p,Frame->Packet.farM);
    Params->WaterForward=vec(L.pose.f,Frame->Time);
    Params->WaterRight=vec(L.pose.right,L.width);
    Params->WaterUp=vec(L.pose.up,L.height);
    Params->WaterLow=vec(Frame->Box.low,Frame->Caustics);
    Params->WaterHigh=vec(Frame->Box.high,View.bIsSceneCapture?1.f:0.f);
    Params->WaterTint=vec(Frame->Tint,2.995732f/Frame->Visibility);
    Params->WaterLab=Frame->bLabExposure?1.f:0.f;
    const auto& Packed=Frame->Packet.data;
    auto* Buffer=CreateStructuredBuffer(Graph,TEXT("MarisWater.Tiles"),sizeof(MarisWater::Packed),Packed.size(),
        Packed.data(),Packed.size()*sizeof(MarisWater::Packed));
    Params->WaterData=Graph.CreateSRV(Buffer);
    Params->RenderTargets[0]=Out.GetRenderTargetBinding();
    TShaderMapRef<FMarisWaterPS> Shader(GetGlobalShaderMap(View.GetShaderPlatform()));
    AddDrawScreenPass(Graph,RDG_EVENT_NAME("MarisWater step %u",Frame->Step),View,
        FScreenPassTextureViewport(Out),FScreenPassTextureViewport(Scene),Shader,Params);
    if (Frame->Capture) Frame->Capture->bSubmitted.Store(true);
    return Out;
}
}

FMarisWaterView::FMarisWaterView(const FAutoRegister& Register,UMarisWaterSubsystem* Owner)
    : FWorldSceneViewExtension(Register,Owner->GetWorld()),Water(Owner)
{
}

void FMarisWaterView::SetupView(FSceneViewFamily& Family,FSceneView& View)
{
    auto* WorldWater=Water.Get();
    if (!WorldWater || !WorldWater->IsVisible() || !View.IsPerspectiveProjection() ||
        View.bIsReflectionCapture || View.bIsPlanarReflection || View.bIsSceneCaptureCube ||
        !Family.EngineShowFlags.PostProcessing || !Family.EngineShowFlags.Tonemapper ||
        Family.GetFeatureLevel()<ERHIFeatureLevel::SM5) return;
    if (View.bIsSceneCapture && (!WorldWater->RequestedCapture ||
        Family.RenderTarget!=WorldWater->RequestedCapture->Target ||
        WorldWater->GetField()->tick!=WorldWater->RequestedCapture->Step)) return;
    const auto Field=WorldWater->GetField();
    const auto& S=Field->cfg;
    const auto& M=View.ViewMatrices;
    // The renderer fills the cached no-AA matrix after SetupView. At
    // this point it may still be identity, including on off-axis captures.
    const FMatrix Proj=M.ComputeProjectionNoAAMatrix();
    const int W=View.UnscaledViewRect.Width(),H=View.UnscaledViewRect.Height();
    if (W<1 || H<1 || Proj.M[0][0]<=0 || Proj.M[1][1]<=0) return;
    using namespace MarisWater;
    const V Eye=vec(M.GetViewOrigin()*.01);
    Bounds Box;
    Box.high.z=FMath::Min(S.surface,Box.high.z);
    if (Box.high.z<=Box.low.z || Eye.length()>FMath::Clamp(3*S.visibility,8.f,80.f)+4) return;

    // Per-family show flags are copied from the viewport or capture. Suppress
    // the legacy height fog only in single-view water passes, never globally.
    if (Family.Views.Num()==1)
    {
        Family.EngineShowFlags.SetFog(false);
        Family.EngineShowFlags.SetVolumetricFog(false);
    }
    // Omit the original material only from this view's resolved blend list.
    // BL_MAX is not a render location. Never edit a level volume or capture.
    FBlendableEntry* It=nullptr;
    while (auto* Node=View.FinalPostProcessSettings.BlendableManager.IterateBlendables<FPostProcessMaterialNode>(It))
    {
        auto* MI=Node->GetMaterialInterface();
        if (MI && MI->GetMaterial() && MI->GetMaterial()->GetFName()==TEXT("M_UnderwaterBeerLambertPP"))
            *Node=FPostProcessMaterialNode(MI,BL_MAX,Node->GetPriority(),Node->GetIsBlendable());
    }
    if (!bCached)
    {
        for (TActorIterator<AActor> ItActor(GetWorld());ItActor;++ItActor)
        {
            if (ItActor->GetClass()->GetFName()!=TEXT("AcousticWaterEnvironment")) continue;
            TInlineComponentArray<UInstancedStaticMeshComponent*> Parts(*ItActor);
            for (auto* Part:Parts)
                if (Part->GetFName()==TEXT("MarineSnowISM")) LegacySnow.Add(Part);
        }
        bCached=true;
    }
    for (auto& Part:LegacySnow) if (Part.IsValid()) View.HiddenPrimitives.Add(Part->GetPrimitiveSceneId());

    const double Start=FPlatformTime::Seconds();
    auto* Data=Family.GetOrCreateExtentionData<FWaterFamily>();
    auto& Frame=Data->Frames.AddDefaulted_GetRef();
    if (View.bIsSceneCapture) Frame.Capture=WorldWater->RequestedCapture;
    Frame.State=View.State;
    Frame.Rect=View.UnscaledViewRect;
    Frame.Lens={{Eye,vec(View.GetViewDirection()),vec(View.GetViewRight()),vec(View.GetViewUp())},
                W,H,float(.5*W*Proj.M[0][0]),float(.5*H*Proj.M[1][1]),
                float(.5*W*(1+Proj.M[2][0])-.5),float(.5*H*(1-Proj.M[2][1])-.5),1};
    Frame.Box=Box;
    Frame.bLabExposure=WorldWater->UsesLabExposure();
    Frame.Time=Field->time;
    Frame.Step=Field->tick;
    Frame.Tint=S.tint;
    Frame.Visibility=S.visibility;
    Frame.Caustics=S.caustics;
    Frame.Packet.build(*Field,Frame.Lens,Frame.Box,Workers{});
    WorldWater->LastBuildMs=1000*(FPlatformTime::Seconds()-Start);
    WorldWater->LastFocal=FVector2f(Frame.Lens.fx/W,Frame.Lens.fy/H);
    WorldWater->LastBytes=Frame.Packet.data.size()*sizeof(Packed);
    WorldWater->LastDropped=Frame.Packet.dropped;
}

void FMarisWaterView::SubscribeToPostProcessingPass(EPostProcessingPass Pass,const FSceneView& View,
    FPostProcessingPassDelegateArray& Callbacks,bool bEnabled)
{
    if (Pass!=EPostProcessingPass::Tonemap || !bEnabled) return;
    if (const auto* Family=View.Family->GetExtentionData<FWaterFamily>())
        if (const auto* Frame=Family->Find(View))
            Callbacks.Add(FPostProcessingPassDelegate::CreateStatic(&DrawWater,Frame));
}
