using System.IO;
using UnrealBuildTool;

public class WebNativeBrowserVulkanBootstrap : ModuleRules
{
	public WebNativeBrowserVulkanBootstrap(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicDependencyModuleNames.Add("Core");
		PrivateDependencyModuleNames.Add("Projects");

		if (Target.Platform == UnrealTargetPlatform.Linux || Target.Platform == UnrealTargetPlatform.LinuxArm64)
		{
			PrivateDependencyModuleNames.Add("RHI");
			PrivateDependencyModuleNames.Add("VulkanRHI");

			if (Target.Version.MajorVersion == 5 && Target.Version.MinorVersion <= 4)
			{
				string VulkanIncludeBase = Path.Combine(EngineDirectory, "Source", "ThirdParty", "Vulkan", "Include");
				PublicSystemIncludePaths.Add(VulkanIncludeBase);
				PublicSystemIncludePaths.Add(Path.Combine(VulkanIncludeBase, "vulkan"));
			}
		}
	}
}
