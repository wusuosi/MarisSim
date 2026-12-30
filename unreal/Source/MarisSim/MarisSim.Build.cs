using UnrealBuildTool;

public class MarisSim : ModuleRules
{
	public MarisSim(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"MarisSimCore",
			"UEAcousticBridge"
		});
	}
}
