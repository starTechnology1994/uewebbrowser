#include "CoreMinimal.h"
#include "Modules/ModuleManager.h"

#if PLATFORM_LINUX
#include "IVulkanDynamicRHI.h"
#include <dlfcn.h>
#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"
#include "Runtime/Launch/Resources/Version.h"
#endif

class FWebNativeBrowserVulkanBootstrapModule final : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
#if PLATFORM_LINUX
		// ── Vulkan Loader Compatibility (UE5.1-5.5) ──────────────────────
		// UE5.6+ bundles its own libvulkan.so in
		// Engine/Binaries/ThirdParty/Vulkan/Linux/ with version detection
		// and automatic fallback (confirmed in engine source:
		// VulkanLinuxPlatform.cpp LoadVulkanLibrary, unconditional path
		// starts at 5.6, see GetVulkanInstanceVersion +
		// dlopen("Binaries/.../libvulkan.so")).
		// UE5.1-5.5 do NOT bundle one (UELayerPath is only set inside
		// #if VULKAN_HAS_DEBUGGING_ENABLED, i.e. Debug-only validation
		// layer path, not a loader fallback).
		// On those versions the system may ship a loader that is too new
		// (e.g. Vulkan-Loader 1.3.275 rejects ICD drivers built for
		// interface version 4, such as the gf/lisuan driver on domestic
		// Linux distributions).
		//
		// Preload our bundled compatible loader BEFORE Vulkan RHI creates
		// its first VkInstance.  Because the loader is a singleton, a
		// subsequent dlopen("libvulkan.so.1") will resolve to our copy.
		// UE5.6+ skip this step → the engine's own loader fallback is
		// sufficient and injecting ours would cause symbol conflicts.
#if ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION <= 5
		{
			// Do NOT dlopen libvulkan.so.1 here.  Preloading with
			// RTLD_GLOBAL causes symbol conflicts with VulkanRHI's
			// own loader initialization (the engine needs to set up
			// layer paths before the loader is loaded).
			//
			// Instead we append our bundled loader directory to
			// LD_LIBRARY_PATH.  If the system has a working loader
			// it will be found first; our copy acts as a pure
			// fallback for server / headless environments that have
			// no Vulkan loader installed at all.
			TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("WebNativeBrowser"));
			if (Plugin.IsValid())
			{
				FString LoaderDir = FPaths::Combine(
					Plugin->GetBaseDir(),
#if PLATFORM_CPU_ARM_FAMILY
					TEXT("Binaries/ThirdParty/CEF/Linux/arm64"));
#else
					TEXT("Binaries/ThirdParty/CEF/Linux/x86_64"));
#endif
				if (FPaths::DirectoryExists(LoaderDir))
				{
					FString OldPath = FPlatformMisc::GetEnvironmentVariable(TEXT("LD_LIBRARY_PATH"));
					FString NewPath = LoaderDir;
					if (!OldPath.IsEmpty())
					{
						NewPath = OldPath + TEXT(":") + NewPath;
					}
					FPlatformMisc::SetEnvironmentVar(TEXT("LD_LIBRARY_PATH"), *NewPath);
					UE_LOG(LogTemp, Verbose,
						TEXT("WebNativeBrowser: appended bundled loader dir to LD_LIBRARY_PATH (UE 5.%d)."),
						ENGINE_MINOR_VERSION);
				}
			}
		}
#endif // UE5.1-5.5

		// ── Vulkan DMA-BUF Extensions ────────────────────────────────────
		// UE 5.1-5.7 keep external_memory_fd manually disabled. Request
		// both DMA-BUF dependencies before Vulkan creates the logical
		// device. UE 5.8 safely de-duplicates extensions it already
		// enables itself.
		const ANSICHAR* DeviceExtensions[] =
		{
			VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,
			VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME,
		};
		IVulkanDynamicRHI::AddEnabledDeviceExtensionsAndLayers(
			MakeArrayView(DeviceExtensions),
			TArrayView<const ANSICHAR* const>());
		UE_LOG(LogTemp, Display,
			TEXT("WebNativeBrowser: requested Vulkan DMA-BUF device extensions before RHI startup."));
#endif
	}
};

IMPLEMENT_MODULE(FWebNativeBrowserVulkanBootstrapModule, WebNativeBrowserVulkanBootstrap)
