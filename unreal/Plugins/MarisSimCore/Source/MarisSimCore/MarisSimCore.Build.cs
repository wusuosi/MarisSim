using UnrealBuildTool;
using System.IO;

public class MarisSimCore : ModuleRules
{
	public MarisSimCore(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		string RuntimeInclude = Path.GetFullPath(Path.Combine(PluginDirectory, "..", "..", "..", "runtime", "include"));
		PublicIncludePaths.Add(RuntimeInclude);

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"RenderCore",
			"RHI",
			"Json",
			"JsonUtilities",
			"Projects",
			"MarisWater",
			"UEAcousticBridge"
		});
	}
}
