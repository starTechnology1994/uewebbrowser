#include "CoreMinimal.h"
#include "Modules/ModuleManager.h"

#if PLATFORM_LINUX
#include "IVulkanDynamicRHI.h"
#endif

class FWebNativeBrowserVulkanBootstrapModule final : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
#if PLATFORM_LINUX
		// UE 5.1-5.7 keep external_memory_fd manually disabled. Request both
		// DMA-BUF dependencies before Vulkan creates the logical device. UE 5.8
		// safely de-duplicates the extension it already enables itself.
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
