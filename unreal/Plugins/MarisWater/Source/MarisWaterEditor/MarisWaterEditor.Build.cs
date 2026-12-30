using UnrealBuildTool;

public class MarisWaterEditor : ModuleRules
{
    public MarisWaterEditor(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PrivateDependencyModuleNames.AddRange(new[] {
            "Core", "CoreUObject", "Engine", "MarisWater", "Slate", "SlateCore",
            "UnrealEd", "LevelEditor", "ToolMenus", "Json", "ApplicationCore"
        });
    }
}
