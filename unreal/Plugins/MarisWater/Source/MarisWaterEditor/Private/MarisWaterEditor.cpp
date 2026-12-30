#include "MarisWaterSubsystem.h"
#include "Editor.h"
#include "HAL/IConsoleManager.h"
#include "Widgets/SWindow.h"
#include "LevelEditorViewport.h"
#include "ToolMenus.h"
#include "HAL/PlatformApplicationMisc.h"
#include "Serialization/JsonWriter.h"
#include "Framework/Docking/TabManager.h"
#include "Widgets/Docking/SDockTab.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SSlider.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSeparator.h"
#include "Widgets/Text/STextBlock.h"

namespace
{
const FName TabId(TEXT("MarisWater"));
FText Label(const TCHAR* S) { return FText::FromString(S); }
FText TabTitle() { return Label(TEXT("MarisWater · 水环境")); }
using FControls = MarisWater::Preview;

UMarisWaterSubsystem* Current()
{
    if (!GEditor || IsEngineExitRequested()) return nullptr;
    UWorld* World=GEditor->PlayWorld ? GEditor->PlayWorld.Get() : GEditor->GetEditorWorldContext().World();
    return World && !World->bIsTearingDown ? World->GetSubsystem<UMarisWaterSubsystem>() : nullptr;
}

bool Editable()
{
    auto* Water=Current();
    return Water && Water->IsLab() && !Water->IsControlledBySession();
}

bool Live()
{
    return Editable() && Current()->IsPreviewing();
}

void Redraw()
{
    if (GEditor && !IsEngineExitRequested()) GEditor->RedrawLevelEditingViewports();
}

// Add a temporary override to perspective clients only. No remembered raw
// client pointers survive a layout change, a PIE transition or closing a map.
void Realtime()
{
    if (!GEditor || IsEngineExitRequested()) return;
    auto* Water=Current();
    const FText Name=TabTitle();
    for (auto* Client:GEditor->GetLevelViewportClients())
    {
        bool Wanted=Water && Water->IsPreviewing() && !Water->Controls.paused &&
            Client->IsPerspective() && Client->GetWorld()==Water->GetWorld();
        bool Active=Client->HasRealtimeOverride(Name);
        if (Wanted && !Active) Client->AddRealtimeOverride(true,Name);
        if (!Wanted && Active) Client->RemoveRealtimeOverride(Name);
    }
}

// Copy editable values, not a snapshot of the moving particles. Use the
// SDK coordinate convention and keep its selected receiver calibration.
void CopySettings(const MarisWater::Settings& S)
{
    FString Json;
    auto Out=TJsonWriterFactory<>::Create(&Json);
    auto Triple=[&](const TCHAR* Key,MarisWater::V V){
        Out->WriteArrayStart(Key);
        Out->WriteValue(V.x); Out->WriteValue(V.y); Out->WriteValue(V.z);
        Out->WriteArrayEnd();
    };
    auto ToSdk=[](MarisWater::V V){ return MarisWater::V{V.x,-V.y,V.z}; };
    Out->WriteObjectStart();
    Out->WriteValue(TEXT("seed"),S.seed);
    Out->WriteValue(TEXT("visibility_m"),S.visibility);
    Out->WriteValue(TEXT("patchiness"),S.patchiness);
    Out->WriteValue(TEXT("patch_m"),S.patchM);
    Out->WriteValue(TEXT("sediment"),S.sediment);
    Out->WriteValue(TEXT("snow"),S.snow);
    Out->WriteValue(TEXT("size"),S.size);
    Out->WriteValue(TEXT("gas_size"),S.gasSize);
    Out->WriteValue(TEXT("microbubble_share"),S.gas.microShare);
    Out->WriteValue(TEXT("microbubble_decay_per_s"),S.gas.microDecay);
    Out->WriteValue(TEXT("bubble_decay_per_s"),S.gas.largeDecay);
    Out->WriteValue(TEXT("caustics"),S.caustics);
    Out->WriteValue(TEXT("settling_mps"),S.settling);
    Triple(TEXT("flow_mps"),ToSdk(S.flow));
    Triple(TEXT("tint"),S.tint);
    Out->WriteArrayStart(TEXT("sources"));
    for (const auto& Source:S.sources)
    {
        Out->WriteObjectStart();
        Triple(TEXT("start_m"),ToSdk(Source.start));
        Triple(TEXT("end_m"),ToSdk(Source.end));
        Out->WriteValue(TEXT("gas"),Source.gas);
        Out->WriteValue(TEXT("strength"),Source.rate);
        Out->WriteValue(TEXT("radius_m"),Source.radius);
        Out->WriteObjectEnd();
    }
    Out->WriteArrayEnd();
    Out->WriteObjectEnd();
    if (Out->Close()) FPlatformApplicationMisc::ClipboardCopy(*Json);
}

class SMarisWaterPanel final : public SCompoundWidget
{
    // The editor world can stay alive while PIE runs. Release only previews
    // started here, never a capture or an IPC-controlled water session.
    TArray<TWeakObjectPtr<UMarisWaterSubsystem>> Started;

    static FText Status()
    {
        auto* Water=Current();
        if (!Water || !Water->IsLab()) return Label(TEXT("请打开 MarisEnv_Tu160Sim2Real 的实验室关卡"));
        if (Water->IsControlledBySession()) return Label(TEXT("实验程序正在控制水体 · 面板只读"));
        if (!Water->IsPreviewing()) return Label(TEXT("预览已关 · 开启后在透视视口查看池内效果"));
        const auto& Field=*Water->GetField();
        return FText::FromString(FString::Printf(TEXT("%s · %s    %.2f s    云团 %d    示踪粒子 %d"),
            Water->GetWorld()->IsGameWorld()?TEXT("运行世界"):TEXT("编辑器"),
            Water->Controls.paused?TEXT("暂停"):TEXT("实时"),Field.time,int32(Field.clouds.size()),int32(Field.tracers.size())));
    }

    static FText Budget()
    {
        auto* Water=Current();
        if (!Water || !Water->IsVisible()) return FText::GetEmpty();
        if (!Water->LastBytes) return Label(TEXT("等待透视视口 · 请开启后处理和色调映射"));
        return FText::FromString(FString::Printf(TEXT("最近视图准备 %.2f ms   数据 %.0f KiB   裁剪 %d"),
            Water->LastBuildMs,Water->LastBytes/1024.,Water->LastDropped));
    }

    static TSharedRef<SWidget> Choices(bool Presets)
    {
        const TCHAR* Levels[]={TEXT("实验室"),TEXT("清澈"),TEXT("轻浑"),TEXT("中浑"),TEXT("重浑")};
        const TCHAR* Sources[]={TEXT("停止"),TEXT("单串冒泡"),TEXT("气泡幕"),TEXT("泥沙团")};
        auto Row=SNew(SHorizontalBox);
        for (int32 Id=0;Id<(Presets?5:4);++Id)
        {
            Row->AddSlot().FillWidth(1).Padding(2,3)
            [
                SNew(SButton).HAlign(HAlign_Center).Text(Label(Presets?Levels[Id]:Sources[Id]))
                .ButtonColorAndOpacity_Lambda([Presets,Id]{
                    auto* W=Current();
                    bool Selected=Live() && (Presets?W->Controls.level:W->Controls.source)==Id;
                    return FSlateColor(Selected?FLinearColor(.06f,.53f,.52f):FLinearColor(.17f,.19f,.22f));
                })
                .OnClicked_Lambda([Presets,Id]{
                    if (Live())
                    {
                        auto* W=Current();
                        if (Presets) W->Controls.preset(Id);
                        else W->Controls.source=Id;
                        W->UpdateControls();
                        Redraw();
                    }
                    return FReply::Handled();
                })
            ];
        }
        return Row;
    }

public:
    SLATE_BEGIN_ARGS(SMarisWaterPanel) {}
    SLATE_END_ARGS()

    ~SMarisWaterPanel()
    {
        if (!GEditor || IsEngineExitRequested()) return;
        for (auto& Water:Started)
            if (Water.IsValid()) Water->SetPreview(false);
        Realtime();
        Redraw();
    }

    void Tick(const FGeometry& Geometry,double Now,float Dt) override
    {
        SCompoundWidget::Tick(Geometry,Now,Dt);
        Realtime();
    }

    void StartPreview(FControls Controls)
    {
        if (!Editable() || GEditor->PlayWorld) return;
        auto* W=Current();
        W->Controls=Controls;
        if (W->IsPreviewing()) W->UpdateControls(true);
        else W->SetPreview(true);
        Started.AddUnique(W);
        Realtime();
        Redraw();
    }

    void Construct(const FArguments&)
    {
        auto Body=SNew(SVerticalBox).IsEnabled_Lambda(&Live).Visibility_Lambda([]{
            auto* W=Current();
            return W && W->IsControlledBySession()?EVisibility::Collapsed:EVisibility::Visible;
        });
        auto Heading=[&](const TCHAR* S){
            Body->AddSlot().AutoHeight().Padding(2,10,2,4)
                [SNew(STextBlock).Text(Label(S)).ColorAndOpacity(FLinearColor(.34f,.86f,.80f))];
        };
        auto Slider=[&](const TCHAR* Text,float Min,float Max,auto Access){
            Body->AddSlot().AutoHeight().Padding(2,4)
            [
                SNew(SHorizontalBox)
                +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
                [ SNew(SBox).WidthOverride(112)[SNew(STextBlock).Text(Label(Text))] ]
                +SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)
                [
                    SNew(SSlider).MinValue(Min).MaxValue(Max)
                    .Value_Lambda([Access,Min]{
                        auto* W=Current();
                        return W?Access(W->Controls):Min;
                    })
                    .OnValueChanged_Lambda([Access](float Value){
                        if (!Live()) return;
                        auto* W=Current();
                        Access(W->Controls)=Value;
                        W->UpdateControls();
                        Redraw();
                    })
                ]
                +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
                [
                    SNew(SBox).WidthOverride(57)
                    [ SNew(STextBlock).Justification(ETextJustify::Right).Text_Lambda([Access]{
                        auto* W=Current();
                        if (!W || W->IsControlledBySession()) return Label(TEXT("—"));
                        return FText::FromString(FString::Printf(TEXT("%.3f"),Access(W->Controls)));
                    }) ]
                ]
            ];
        };
        Heading(TEXT("水色与能见度"));
        Body->AddSlot().AutoHeight()[Choices(true)];
        Slider(TEXT("能见度  m"),.5f,15,[](FControls& C)->float& {return C.settings.visibility;});
        Slider(TEXT("浑浊不均程度"),0,1,[](FControls& C)->float& {return C.settings.patchiness;});
        Slider(TEXT("斑块尺度  m"),.5f,6,[](FControls& C)->float& {return C.settings.patchM;});
        Slider(TEXT("水波光斑"),0,1,[](FControls& C)->float& {return C.settings.caustics;});
        Heading(TEXT("悬浮物与水流"));
        Slider(TEXT("悬浮物密度"),0,1,[](FControls& C)->float& {return C.settings.snow;});
        Slider(TEXT("颗粒大小  ×"),.1f,5,[](FControls& C)->float& {return C.settings.size;});
        Slider(TEXT("沉降  m/s"),0,.2f,[](FControls& C)->float& {return C.settings.settling;});
        Slider(TEXT("水流 X  m/s"),-.5f,.5f,[](FControls& C)->float& {return C.settings.flow.x;});
        Slider(TEXT("水流 Y  m/s"),-.5f,.5f,[](FControls& C)->float& {return C.settings.flow.y;});
        Heading(TEXT("局部扰动 · 停止后已有气泡和泥沙会自然散去"));
        Body->AddSlot().AutoHeight()[Choices(false)];
        Slider(TEXT("释放强度"),0,1,[](FControls& C)->float& {return C.strength;});
        Heading(TEXT("以下参数仅影响新释放的气泡"));
        Slider(TEXT("可见气泡大小  ×"),.1f,5,[](FControls& C)->float& {return C.settings.gasSize;});
        Slider(TEXT("微泡体积占比  0–1"),0,1,[](FControls& C)->float& {return C.settings.gas.microShare;});
        Slider(TEXT("微泡消散率  1/s"),0,10,[](FControls& C)->float& {return C.settings.gas.microDecay;});
        Slider(TEXT("可见泡消散率  1/s"),0,10,[](FControls& C)->float& {return C.settings.gas.largeDecay;});
        Slider(TEXT("源位置 X  m"),-2.95f,2.95f,[](FControls& C)->float& {return C.emitter.x;});
        Slider(TEXT("源位置 Y  m"),-1.45f,1.45f,[](FControls& C)->float& {return C.emitter.y;});
        Slider(TEXT("源位置 Z  m"),-1.32f,-.02f,[](FControls& C)->float& {return C.emitter.z;});
        Heading(TEXT("UE 世界坐标 · Y 向右，水面 Z 为 0"));
        Body->AddSlot().AutoHeight().Padding(2,6)
        [
            SNew(SButton).HAlign(HAlign_Center).Text(Label(TEXT("复制实验参数  ·  JSON")))
            .ToolTipText(Label(TEXT("复制到剪贴板，供 Python 的 preset 使用。自动转换为 Y 向左，保留实验的声呐配置。")))
            .OnClicked_Lambda([]{
                if (Live()) CopySettings(Current()->GetField()->cfg);
                return FReply::Handled();
            })
        ];
        ChildSlot.Padding(12)
        [
            SNew(SVerticalBox)
            +SVerticalBox::Slot().AutoHeight().Padding(2,5)
            [SNew(STextBlock).Text_Lambda(&Status).AutoWrapText(true)]
            +SVerticalBox::Slot().AutoHeight().Padding(2,5)
            [SNew(STextBlock).Text_Lambda(&Budget).AutoWrapText(true)]
            +SVerticalBox::Slot().AutoHeight()
            [
                SNew(SHorizontalBox)
                +SHorizontalBox::Slot().FillWidth(1).Padding(2)
                [
                    SNew(SButton).HAlign(HAlign_Center).IsEnabled_Lambda(&Editable)
                    .Text_Lambda([]{return Label(Live()?TEXT("关闭预览"):TEXT("开启预览"));})
                    .OnClicked_Lambda([this]{
                        if (Editable())
                        {
                            auto* W=Current();
                            W->SetPreview(!W->IsPreviewing());
                            if (W->IsPreviewing()) Started.AddUnique(W);
                            Realtime();
                            Redraw();
                        }
                        return FReply::Handled();
                    })
                ]
                +SHorizontalBox::Slot().FillWidth(1).Padding(2)
                [
                    SNew(SButton).HAlign(HAlign_Center).Text(Label(TEXT("池内视角")))
                    .IsEnabled_Lambda([]{return Live() && !GEditor->PlayWorld && GCurrentLevelEditingViewportClient &&
                        GCurrentLevelEditingViewportClient->IsPerspective();})
                    .OnClicked_Lambda([]{
                        if (Live() && !GEditor->PlayWorld && GCurrentLevelEditingViewportClient)
                        {
                            GCurrentLevelEditingViewportClient->SetViewLocation(FVector(-180,0,-60));
                            GCurrentLevelEditingViewportClient->SetViewRotation(FRotator(-5,0,0));
                            Redraw();
                        }
                        return FReply::Handled();
                    })
                ]
                +SHorizontalBox::Slot().FillWidth(1).Padding(2)
                [
                    SNew(SButton).HAlign(HAlign_Center).IsEnabled_Lambda(&Live)
                    .Text_Lambda([]{return Label(Live() && Current()->Controls.paused?TEXT("继续"):TEXT("暂停"));})
                    .OnClicked_Lambda([]{
                        if (Live())
                        {
                            auto& C=Current()->Controls;
                            C.paused=!C.paused;
                            Realtime();
                            Redraw();
                        }
                        return FReply::Handled();
                    })
                ]
                +SHorizontalBox::Slot().FillWidth(1).Padding(2)
                [
                    SNew(SButton).HAlign(HAlign_Center).IsEnabled_Lambda(&Live).Text(Label(TEXT("重置")))
                    .OnClicked_Lambda([]{
                        if (Live())
                        {
                            auto* W=Current();
                            W->Controls=FControls{};
                            W->UpdateControls(true);
                            Realtime();
                            Redraw();
                        }
                        return FReply::Handled();
                    })
                ]
            ]
            +SVerticalBox::Slot().AutoHeight().Padding(0,7)[SNew(SSeparator)]
            +SVerticalBox::Slot().FillHeight(1)[SNew(SScrollBox)+SScrollBox::Slot()[Body]]
        ];
    }
};
}

class FMarisWaterEditorModule final : public IModuleInterface
{
    TWeakPtr<SMarisWaterPanel> Panel;
    IConsoleObject* PreviewCommand=nullptr;

    // A console action for repeatable editor-only comparisons. Keep the
    // current camera fixed and never touch an active game or sensor session.
    void Preview(const TArray<FString>& Args)
    {
        if (!Editable() || GEditor->PlayWorld) return;
        auto* W=Current();
        if (Args.Num()==1 && Args[0]==TEXT("off"))
        {
            W->SetPreview(false);
            Realtime();
            Redraw();
            return;
        }
        if (Args.Num()==1 && (Args[0]==TEXT("pause") || Args[0]==TEXT("resume")))
        {
            if (!W->IsPreviewing()) return;
            W->Controls.paused=Args[0]==TEXT("pause");
            Realtime();
            Redraw();
            return;
        }
        if (Args.Num()==1 && Args[0]==TEXT("status"))
        {
            UE_LOG(LogTemp,Display,TEXT("MarisWater preview=%d step=%u level=%d source=%d visibility=%.2f patchiness=%.2f snow=%.2f bytes=%d ms=%.3f dropped=%d panel=%d paused=%d lab=%d focal=%.4f,%.4f"),
                W->IsPreviewing(),W->GetField()->tick,W->Controls.level,W->Controls.source,
                W->Controls.settings.visibility,W->Controls.settings.patchiness,W->Controls.settings.snow,
                W->LastBytes,W->LastBuildMs,W->LastDropped,Panel.IsValid(),
                W->Controls.paused,W->UsesLabExposure(),W->LastFocal.X,W->LastFocal.Y);
            return;
        }
        if (Args.Num()>6) return;
        for (const FString& Arg:Args) if (!Arg.IsNumeric() || !FMath::IsFinite(FCString::Atof(*Arg))) return;
        FControls C;
        if (Args.Num()>0) C.preset(FCString::Atoi(*Args[0]));
        if (Args.Num()>1) C.source=FMath::Clamp(FCString::Atoi(*Args[1]),0,3);
        if (Args.Num()>2) C.settings.visibility=FMath::Clamp(FCString::Atof(*Args[2]),.5f,15.f);
        if (Args.Num()>3) C.settings.patchiness=MarisWater::sat(FCString::Atof(*Args[3]));
        if (Args.Num()>4) C.settings.snow=MarisWater::sat(FCString::Atof(*Args[4]));
        if (Args.Num()>5) C.strength=MarisWater::sat(FCString::Atof(*Args[5]));
        const bool bNew=!Panel.IsValid();
        auto Tab=FGlobalTabmanager::Get()->TryInvokeTab(TabId);
        if (!Tab) return;
        if (auto Widget=Panel.Pin()) Widget->StartPreview(C);
        // Avoid covering the middle of the image with a new floating panel.
        auto Window=Tab->GetParentWindow();
        auto Root=FGlobalTabmanager::Get()->GetRootWindow();
        if (bNew && Root && Window && Window!=Root && Window->GetParentWindow()==Root)
        {
            auto Size=Root->GetSizeInScreen();
            if (Size.X>850 && Size.Y>500)
                Window->MoveWindowTo(Root->GetPositionInScreen()+FVector2D(Size.X-440,65));
        }
    }

    void StartupModule() override
    {
        PreviewCommand=IConsoleManager::Get().RegisterConsoleCommand(TEXT("MarisWater.Preview"),
            TEXT("Open the lab panel. Optional: level source visibility patchiness snow strength, or off or status."),
            FConsoleCommandWithArgsDelegate::CreateRaw(this,&FMarisWaterEditorModule::Preview));
        FTabManager::RegisterDefaultTabWindowSize(FTabId(TabId),FVector2D(400,700));
        FGlobalTabmanager::Get()->RegisterNomadTabSpawner(TabId,FOnSpawnTab::CreateLambda([this](const FSpawnTabArgs&){
            auto Widget=SNew(SMarisWaterPanel);
            Panel=Widget;
            return SNew(SDockTab).TabRole(ETabRole::NomadTab)[SNew(SBox).MinDesiredWidth(340)[Widget]];
        })).SetDisplayName(TabTitle()).SetMenuType(ETabSpawnerMenuType::Hidden);
        UToolMenus::RegisterStartupCallback(FSimpleMulticastDelegate::FDelegate::CreateRaw(this,&FMarisWaterEditorModule::RegisterMenus));
    }
    void RegisterMenus()
    {
        FToolMenuOwnerScoped Owner(this);
        auto* Menu=UToolMenus::Get()->ExtendMenu(TEXT("LevelEditor.MainMenu.Window"));
        Menu->FindOrAddSection(TEXT("WindowLayout")).AddMenuEntry(TabId,TabTitle(),
            Label(TEXT("调节实验室水下成像与局部扰动")),FSlateIcon(),
            FUIAction(FExecuteAction::CreateLambda([]{ FGlobalTabmanager::Get()->TryInvokeTab(TabId); })));
    }
    void ShutdownModule() override
    {
        IConsoleManager::Get().UnregisterConsoleObject(PreviewCommand);
        FTabManager::UnregisterDefaultTabWindowSize(FTabId(TabId));
        UToolMenus::UnRegisterStartupCallback(this);
        UToolMenus::UnregisterOwner(this);
        FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(TabId);
    }
};
IMPLEMENT_MODULE(FMarisWaterEditorModule,MarisWaterEditor)
