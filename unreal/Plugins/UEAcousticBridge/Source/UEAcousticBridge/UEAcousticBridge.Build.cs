using UnrealBuildTool;
using System;
using System.IO;

public class UEAcousticBridge : ModuleRules
{
	public UEAcousticBridge(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;

		// Only depend on the stable pure-C ABI header from ocean-acoustic-fls.
		// Never include CUDA or OptiX headers inside UE modules so UE version upgrades stay isolated.
		// Resolution order (submodule + worktree-safe):
		//   1) ACOUSTIC_CORE_INCLUDE environment variable
		//   2) Git submodule checkout (third_party/ocean-acoustic-fls/core/include)
		//   3) Vendored fallback copy (ThirdParty/include)
		//   4) Sibling checkout (../../../../../../ocean-acoustic-fls/core/include)
		string AcousticCoreInclude = null;
		string EnvInclude = Environment.GetEnvironmentVariable("ACOUSTIC_CORE_INCLUDE");
		if (!string.IsNullOrWhiteSpace(EnvInclude) && File.Exists(Path.Combine(EnvInclude, "acoustic_c_api.h")))
		{
			AcousticCoreInclude = Path.GetFullPath(EnvInclude);
		}
		else
		{
			string SubmoduleInclude = Path.GetFullPath(
				Path.Combine(ModuleDirectory, "../../../../../third_party/ocean-acoustic-fls/core/include")
			);
			string VendoredInclude = Path.GetFullPath(Path.Combine(ModuleDirectory, "ThirdParty", "include"));
			string SiblingInclude = Path.GetFullPath(
				Path.Combine(ModuleDirectory, "../../../../../../ocean-acoustic-fls/core/include")
			);
			if (File.Exists(Path.Combine(SubmoduleInclude, "acoustic_c_api.h")))
			{
				AcousticCoreInclude = SubmoduleInclude;
			}
			else if (File.Exists(Path.Combine(VendoredInclude, "acoustic_c_api.h")))
			{
				AcousticCoreInclude = VendoredInclude;
			}
			else if (File.Exists(Path.Combine(SiblingInclude, "acoustic_c_api.h")))
			{
				AcousticCoreInclude = SiblingInclude;
			}
			else
			{
				throw new BuildException(
					"Could not locate acoustic_c_api.h. Set ACOUSTIC_CORE_INCLUDE, init third_party/ocean-acoustic-fls, or keep " + VendoredInclude
				);
			}
		}
		PublicIncludePaths.Add(AcousticCoreInclude);

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"Projects",
			"Landscape",
			"PhysicsCore",
			"Json"
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"RenderCore",
			"AssetRegistry"
		});

		if (Target.bBuildEditor)
		{
			PrivateDependencyModuleNames.AddRange(new string[]
			{
				"UnrealEd",
				"AssetTools"
			});
		}

		if (Target.Platform == UnrealTargetPlatform.Linux)
		{
			PublicSystemLibraries.Add("dl");
		}
	}
}
