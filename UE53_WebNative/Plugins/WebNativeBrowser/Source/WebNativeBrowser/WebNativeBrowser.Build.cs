using System.IO;
using UnrealBuildTool;

public class WebNativeBrowser : ModuleRules
{
	public WebNativeBrowser(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		// UE PCH includes Windows.h (via MinWindows.h), which pulls in winsock.h (not winsock2.h).
		// _WINSOCKAPI_ prevents winsock.h from being included, so we can include winsock2.h in our .cpp files.
		if (Target.Platform == UnrealTargetPlatform.Win64)
		{
			PrivateDefinitions.Add("_WINSOCKAPI_");
		}

		// UE5.1 + Unity Build + VS2022: winbase.h (from Windows SDK) declares
		// _InterlockedIncrement / _InterlockedDecrement / _InterlockedExchange
		// as inline functions that collide with MSVC compiler intrinsics.
		// Disabling unity builds forces per-file PCH ordering, which ensures
		// MinWindows.h is processed before Windows.h, avoiding the conflict.
		if (Target.Version.MajorVersion == 5 && Target.Version.MinorVersion == 1)
		{
			bUseUnity = false;
		}

		// UE 5.5+ defaults to C++20; UE 5.1-5.4 defaults to C++17.
		// Forcing C++20 on UE 5.1-5.4 breaks d3dx12.h (Microsoft::ComPtr
		// namespace resolution fails). Use the engine's native standard.
#pragma warning disable CS0618 // CppStandardVersion.Cpp17 is deprecated in UE5.8+
		if (Target.Version.MajorVersion < 5 ||
			(Target.Version.MajorVersion == 5 && Target.Version.MinorVersion < 5))
		{
			CppStandard = CppStandardVersion.Cpp17;
		}
		else
		{
			CppStandard = CppStandardVersion.Cpp20;
		}
#pragma warning restore CS0618

		PublicDependencyModuleNames.AddRange(new[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"InputCore",
			"Slate",
			"SlateCore",
			"UMG"
		});

		PrivateDependencyModuleNames.AddRange(new[]
		{
			"ApplicationCore",
			"HTTP",
			"Json",
			"Projects",
			"RenderCore",
			"RHI",
			"RSA"
		});

		// DesktopPlatform is a developer (non-redistributable) module. Only
		// include it for editor builds and non-shipping game builds where
		// precompiled manifests are available.
        if (Target.Type == TargetType.Editor || Target.bBuildDeveloperTools)
        {
            PrivateDependencyModuleNames.Add("DesktopPlatform");
            PublicDefinitions.Add("HAS_DESKTOP_PLATFORM=1");
        }
        else
        {
            PublicDefinitions.Add("HAS_DESKTOP_PLATFORM=0");
        }

		if (Target.Platform == UnrealTargetPlatform.Win64)
		{
			string CefRoot = Path.Combine(ModuleDirectory, "..", "ThirdParty", "CEF", "Win64");
			string CefRuntime = Path.Combine(PluginDirectory, "Binaries", "ThirdParty", "CEF", "Win64");
			string ProjectRoot = Target.ProjectFile != null
				? Target.ProjectFile.Directory.FullName
				: Path.GetFullPath(Path.Combine(PluginDirectory, "..", ".."));
			string ProjectHelper = Path.Combine(ProjectRoot, "Binaries", "Win64", "WebNativeBrowserHelper.exe");
			string RuntimeHelper = Path.Combine(CefRuntime, "WebNativeBrowserHelper.exe");

			PrivateDependencyModuleNames.AddRange(new[]
			{
				"D3D11RHI",
				"D3D12RHI"
			});

			// UE 5.1-5.4: D3D12RHI's public header ID3D12DynamicRHI.h includes
			// WindowsD3D12ThirdParty.h which includes d3dx12.h. That header is a
			// private dependency of D3D12RHI and not exported to dependent modules.
			// Even if we add the include path, d3dx12.h has MSVC conformance bugs.
			// We provide an empty stub d3dx12.h in our own Source directory to
			// shadow it. Our code only uses raw d3d12.h types, never CD3DX12_*.
			PublicDefinitions.Add("WITH_WN=1");
		PublicDefinitions.Add("CEF_USE_BOOTSTRAP=1");
			PublicSystemIncludePaths.Add(CefRoot);
			PublicSystemIncludePaths.Add(Path.Combine(CefRoot, "include"));
			PublicAdditionalLibraries.Add(Path.Combine(CefRoot, "lib", "libcef.lib"));
			PublicAdditionalLibraries.Add(Path.Combine(CefRoot, "lib", "libcef_dll_wrapper.lib"));
			PublicSystemLibraries.AddRange(new[] { "d3d11.lib", "dxgi.lib" });
			PublicDelayLoadDLLs.Add("libcef.dll");

		// Stage CEF runtime files from Source/ThirdParty/CEF/Win64/
			// to Binaries/ThirdParty/CEF/Win64/ (same pattern as Linux).
			// Using Source/ as the staging source avoids FilePatternException
			// (source != dest), which would occur if we used Binaries/ as source.
			// Skip libcef.lib, debug.log, bootstrap.exe, bootstrapc.exe —
			// none of these are needed at runtime.
			string CefStageSource = CefRoot;
			if (Directory.Exists(CefStageSource))
			{
				// Top-level runtime files (DLLs, dat, bin, pak, json)
				string[] StageTopFiles = new[]
				{
					"libcef.dll",
					"chrome_elf.dll",
					"d3dcompiler_47.dll",
					"dxcompiler.dll",
					"dxil.dll",
					"libEGL.dll",
					"libGLESv2.dll",
					"vulkan-1.dll",
					"vk_swiftshader.dll",
					"vk_swiftshader_icd.json",
					"chrome_100_percent.pak",
					"chrome_200_percent.pak",
					"resources.pak",
					"icudtl.dat",
					"snapshot_blob.bin",
					"v8_context_snapshot.bin",
				};

				foreach (string FileName in StageTopFiles)
				{
					string SourcePath = Path.Combine(CefStageSource, FileName);
					if (File.Exists(SourcePath))
					{
						string DestPath = Path.Combine("$(PluginDir)/Binaries/ThirdParty/CEF", "Win64", FileName);
						RuntimeDependencies.Add(DestPath, SourcePath, StagedFileType.NonUFS);
					}
				}

				// Locales directory (language packs)
				string LocalesDir = Path.Combine(CefStageSource, "locales");
				if (Directory.Exists(LocalesDir))
				{
					foreach (string LocaleFile in Directory.EnumerateFiles(LocalesDir, "*.pak"))
					{
						string LocaleFileName = Path.GetFileName(LocaleFile);
						string DestPath = Path.Combine("$(PluginDir)/Binaries/ThirdParty/CEF", "Win64", "locales", LocaleFileName);
						RuntimeDependencies.Add(DestPath, LocaleFile, StagedFileType.NonUFS);
					}
				}
			}

			if (File.Exists(ProjectHelper))
			{
				RuntimeDependencies.Add(
					"$(PluginDir)/Binaries/ThirdParty/CEF/Win64/WebNativeBrowserHelper.exe",
					ProjectHelper,
					StagedFileType.NonUFS);
			}
			else if (File.Exists(RuntimeHelper))
			{
				RuntimeDependencies.Add(RuntimeHelper);
			}
			else
			{
				System.Console.WriteLine("WARNING: WebNativeBrowserHelper.exe not found. CEF subprocess will not be included in packaged builds.");
			}
		}
		else if (Target.Platform == UnrealTargetPlatform.Linux || Target.Platform == UnrealTargetPlatform.LinuxArm64)
		{
			// UE5.3 VulkanRHI module does not propagate Vulkan ThirdParty include
			// paths to dependent modules when cross-compiling. Add them explicitly.
			// Include/vulkan/ is needed for #include <vulkan.h> in IVulkanDynamicRHI.h.
			// Include/ is needed for #include "vk_video/..." in vulkan_core.h.
			if (Target.Version.MajorVersion == 5 && Target.Version.MinorVersion <= 3)
			{
				string VulkanIncludeBase = Path.Combine(EngineDirectory, "Source", "ThirdParty", "Vulkan", "Include");
				string VulkanIncludeVulkan = Path.Combine(VulkanIncludeBase, "vulkan");
				if (Directory.Exists(VulkanIncludeVulkan))
				{
					PublicSystemIncludePaths.Add(VulkanIncludeVulkan);
				}
				if (Directory.Exists(VulkanIncludeBase))
				{
					PublicSystemIncludePaths.Add(VulkanIncludeBase);
				}
			}

			// Architecture detection: UnrealArch.bIsArm64 (UE5.1-5.7) vs
			// UnrealArch.bIsX64 (UE5.8). Use ToString() string matching for
			// compatibility across UE5.1-5.8.
			string ArchStr = Target.Architecture.ToString().ToLowerInvariant();
			string CefArch = ArchStr.Contains("arm") || ArchStr.Contains("aarch")
				? "Linux/arm64" : "Linux/x86_64";
			string CefRoot = Path.Combine(ModuleDirectory, "..", "ThirdParty", "CEF", CefArch);
			string CefRuntime = Path.Combine(PluginDirectory, "Binaries", "ThirdParty", "CEF", CefArch);
			// Fallback: if arch-specific runtime dir doesn't exist, try non-arch dir.
			// Allows gradual migration: put files under Linux/x86_64 or Linux/arm64.
			string CefRuntimeFallback = Path.Combine(PluginDirectory, "Binaries", "ThirdParty", "CEF", "Linux");
			string ProjectRoot = Target.ProjectFile != null
				? Target.ProjectFile.Directory.FullName
				: Path.GetFullPath(Path.Combine(PluginDirectory, "..", ".."));
			string ProjectHelper = Target.Platform == UnrealTargetPlatform.LinuxArm64
				? Path.Combine(ProjectRoot, "Binaries", "LinuxArm64", "WebNativeBrowserHelper")
				: Path.Combine(ProjectRoot, "Binaries", "Linux", "WebNativeBrowserHelper");
			
			PublicDefinitions.Add("WITH_WN=1");
			PublicSystemIncludePaths.Add(CefRoot);
			PublicSystemIncludePaths.Add(Path.Combine(CefRoot, "include"));

			PrivateDependencyModuleNames.AddRange(new[]
			{
				"VulkanRHI"
			});

			// libcef_dll_wrapper static library (compiled separately for Linux).
			// Link this BEFORE libcef.so because it references symbols from libcef.so.
			string LibCefDllWrapperIndexed = Path.Combine(CefRoot, "lib", "libcef_dll_wrapper_indexed.a");
			string LibCefDllWrapper = Path.Combine(CefRoot, "lib", "libcef_dll_wrapper.a");
			if (File.Exists(LibCefDllWrapper))
			{
				PublicAdditionalLibraries.Add(LibCefDllWrapper);
			}
			else if (File.Exists(LibCefDllWrapperIndexed))
			{
				PublicAdditionalLibraries.Add(LibCefDllWrapperIndexed);
			}

			// Link against libcef.so for C API symbols (must come AFTER libcef_dll_wrapper).
			// Try arch-specific path first, then fallback to non-arch directory.
			string LibCefSo = Path.Combine(CefRuntime, "libcef.so");
			if (!File.Exists(LibCefSo))
			{
				LibCefSo = Path.Combine(CefRuntimeFallback, "libcef.so");
			}
			if (File.Exists(LibCefSo))
			{
				PublicAdditionalLibraries.Add(LibCefSo);
			}
			else
			{
				System.Console.WriteLine("ERROR: libcef.so not found at {0} or {1}. CEF C API symbols will be undefined.",
					Path.Combine(CefRuntime, "libcef.so"),
					Path.Combine(CefRuntimeFallback, "libcef.so"));
			}

			// Stage CEF runtime files from Source/ThirdParty/CEF/Linux/{arch}/
			// to the packaged output at Binaries/ThirdParty/CEF/Linux/{arch}/.
			// Using Source/ as the staging source avoids FilePatternException
			// (source != dest), which would occur if we used Binaries/ as source.
			string CefStageSource = CefRoot;
			if (Directory.Exists(CefStageSource))
			{
				string[] StageTopFiles = new[]
				{
					"libcef.so",
					"libEGL.so",
					"libGLESv2.so",
					"libvk_swiftshader.so",
					"vk_swiftshader_icd.json",
					"chrome_100_percent.pak",
					"chrome_200_percent.pak",
					"headless_command_resources.pak",
					"resources.pak",
					"icudtl.dat",
					"snapshot_blob.bin",
					"v8_context_snapshot.bin",
					"chrome_crashpad_handler",
					"chrome_sandbox",
				};

				foreach (string FileName in StageTopFiles)
				{
					string SourcePath = Path.Combine(CefStageSource, FileName);
					if (File.Exists(SourcePath))
					{
						string DestPath = Path.Combine("$(PluginDir)/Binaries/ThirdParty/CEF", CefArch, FileName);
						RuntimeDependencies.Add(DestPath, SourcePath, StagedFileType.NonUFS);
					}
				}

				// Locales directory (language packs)
				string LocalesDir = Path.Combine(CefStageSource, "locales");
				if (Directory.Exists(LocalesDir))
				{
					foreach (string LocaleFile in Directory.EnumerateFiles(LocalesDir, "*.pak"))
					{
						string LocaleFileName = Path.GetFileName(LocaleFile);
						string DestPath = Path.Combine("$(PluginDir)/Binaries/ThirdParty/CEF", CefArch, "locales", LocaleFileName);
						RuntimeDependencies.Add(DestPath, LocaleFile, StagedFileType.NonUFS);
					}
				}
			}

			// Stage the CEF subprocess helper from Source (avoiding source==dest).
			// Priority: Source/ThirdParty > Binaries/ThirdParty > non-arch fallback > project.
			string HelperCandidate = Path.Combine(CefRoot, "WebNativeBrowserHelper");
			if (!File.Exists(HelperCandidate))
			{
				HelperCandidate = Path.Combine(CefRuntime, "WebNativeBrowserHelper");
			}
			if (!File.Exists(HelperCandidate))
			{
				HelperCandidate = Path.Combine(CefRuntimeFallback, "WebNativeBrowserHelper");
			}
			if (!File.Exists(HelperCandidate))
			{
				HelperCandidate = ProjectHelper;
			}
			if (File.Exists(HelperCandidate))
			{
				string HelperDest = Path.Combine("$(PluginDir)/Binaries/ThirdParty/CEF", CefArch, "WebNativeBrowserHelper");
				RuntimeDependencies.Add(HelperDest, HelperCandidate, StagedFileType.NonUFS);
			}
			else
			{
				System.Console.WriteLine("WARNING: WebNativeBrowserHelper (Linux) not found. CEF subprocess will not be included in packaged builds.");
			}

			// Stage our bundled libvulkan.so.1 to a SEPARATE directory OUTSIDE
			// the CEF RPATH (Binaries/ThirdParty/CEF is in the linker's RUNPATH,
			// which takes priority over system paths and would shadow the system
			// loader on distributions that already ship one).
			// VulkanBootstrap.cpp will add this directory to LD_LIBRARY_PATH at
			// runtime ONLY when the system has no working loader.
			{
				string VulkanSource = Path.Combine(CefStageSource, "libvulkan.so.1");
				if (File.Exists(VulkanSource))
				{
					string VulkanDest = Path.Combine("$(PluginDir)/Binaries/ThirdParty/VulkanLoader", CefArch, "libvulkan.so.1");
					RuntimeDependencies.Add(VulkanDest, VulkanSource, StagedFileType.NonUFS);
				}
			}
		}
		else
		{
			PublicDefinitions.Add("WITH_WN=0");
		}

		// Stage local HTML as physical files in the packaged plugin Content directory.
		// CEF loads these pages through file://, so they must remain NonUFS. Do not
		// specify a separate source path: this marks the existing plugin Content file
		// for staging without first copying it into the project root.
		if (Target.Type != TargetType.Editor)
		{
			string HtmlSourceDir = Path.Combine(PluginDirectory, "Content", "html");
			if (Directory.Exists(HtmlSourceDir))
			{
				foreach (string HtmlFile in Directory.EnumerateFiles(HtmlSourceDir, "*.html"))
				{
					string FileName = Path.GetFileName(HtmlFile);
					RuntimeDependencies.Add(
						Path.Combine("$(PluginDir)", "Content", "html", FileName),
						StagedFileType.NonUFS);
				}
			}

			// License files are read directly from plugin Content at runtime too.
			string LicenseSourceDir = Path.Combine(PluginDirectory, "Content", "Licenses");
			if (Directory.Exists(LicenseSourceDir))
			{
				foreach (string LicenseFile in Directory.EnumerateFiles(LicenseSourceDir, "*.license"))
				{
					string FileName = Path.GetFileName(LicenseFile);
					RuntimeDependencies.Add(
						Path.Combine("$(PluginDir)", "Content", "Licenses", FileName),
						StagedFileType.NonUFS);
				}
			}

			// Stage the plugin-owned SlateFileDialogs resources for Linux packaged
			// builds. The destination must match SlateFileDialogsStyle's fixed
			// Engine/Content root; staging them under ProjectDir does not work.
			// SlateFileDialogsStyle uses FPaths::EngineContentDir() as its content
			// root. Stage these resources into the packaged Engine/Content tree so
			// the style can resolve SlateFileDialogs/... at runtime. Do not stage
			// them for the editor or for platforms that do not use this dialog.
			bool bStageSlateFileDialogResources =
				Target.Platform == UnrealTargetPlatform.Linux ||
				Target.Platform == UnrealTargetPlatform.LinuxArm64;
			string SlateFileDialogsSource = Path.Combine(PluginDirectory, "Content", "SlateFileDialogs");
			if (bStageSlateFileDialogResources && Directory.Exists(SlateFileDialogsSource))
			{
				foreach (string ResourceFile in Directory.EnumerateFiles(SlateFileDialogsSource, "*", SearchOption.AllDirectories))
				{
					if (!File.Exists(ResourceFile)) continue;
					string FileName = Path.GetFileName(ResourceFile);
					// 保持子目录结构(Icons/、Common/、Common/Window/)
					string RelativeSubdir = Path.GetDirectoryName(ResourceFile);
					string Subdir = string.Empty;
					if (!string.IsNullOrEmpty(RelativeSubdir))
					{
						int Idx = RelativeSubdir.IndexOf("SlateFileDialogs", System.StringComparison.OrdinalIgnoreCase);
						if (Idx >= 0)
						{
							Subdir = RelativeSubdir.Substring(Idx + "SlateFileDialogs".Length).TrimStart('/', '\\');
						}
					}
					string DestPath = string.IsNullOrEmpty(Subdir)
						? Path.Combine("$(EngineDir)", "Content", "SlateFileDialogs", FileName)
						: Path.Combine("$(EngineDir)", "Content", "SlateFileDialogs", Subdir, FileName);
					RuntimeDependencies.Add(DestPath, ResourceFile, StagedFileType.NonUFS);
				}
			}
		}
	}
}
