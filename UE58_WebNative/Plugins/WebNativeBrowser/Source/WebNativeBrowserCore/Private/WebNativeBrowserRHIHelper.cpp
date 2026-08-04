// Copyright (c) 2026 StarTechnology. All rights reserved.

#include "WebNativeBrowserRHIHelper.h"
#include "WebNativeLog.h"

#include "HAL/PlatformProcess.h"
#include "Misc/CommandLine.h"
#include "RenderingThread.h"
#include "RHI.h"
#include "RHICommandList.h"
#include "Slate/SlateTextures.h"



#if PLATFORM_WINDOWS
#include "ID3D11DynamicRHI.h"
#include "ID3D12DynamicRHI.h"

#include "Windows/AllowWindowsPlatformTypes.h"
#include "d3d11_1.h"
#include "d3d12.h"
#include "dxgi1_4.h"
#include "Windows/HideWindowsPlatformTypes.h"

#include <algorithm>
#endif

#if PLATFORM_LINUX
#include "IVulkanDynamicRHI.h"

// We deliberately do NOT include VulkanRHIPrivate.h or VulkanResources.h —
// those are private to the VulkanRHI module and not exported to plugins.
// Instead we use the public IVulkanDynamicRHI interface (RHIGetVkDevice,
// RHIGetVkPhysicalDevice, RHIGetGraphicsVkQueue, RHIGetVkImage, etc.)
// which is stable across UE 5.1-5.8.

#include <unistd.h>  // dup(), close()
#include <sys/mman.h>  // mmap(), munmap()
#include <errno.h>     // errno
#include <dlfcn.h>     // dlsym(), RTLD_DEFAULT (for vkGetInstanceProcAddr on <UE5.4)

// UE5 defines VK_NO_PROTOTYPES, so all Vulkan entry points are undeclared.
// We load them dynamically via IVulkanDynamicRHI::RHIGetVkDeviceProcAddr.
// Extension functions (not in vulkan.h core):
static PFN_vkGetMemoryFdPropertiesKHR GvkGetMemoryFdPropertiesKHR = nullptr;
static PFN_vkGetMemoryFdKHR GvkGetMemoryFdKHR = nullptr;

// Core device-level functions used by the DMA-BUF blit path:
static PFN_vkCreateCommandPool      GvkCreateCommandPool = nullptr;
static PFN_vkDestroyCommandPool     GvkDestroyCommandPool = nullptr;
static PFN_vkAllocateCommandBuffers GvkAllocateCommandBuffers = nullptr;
static PFN_vkFreeCommandBuffers     GvkFreeCommandBuffers = nullptr;
static PFN_vkBeginCommandBuffer     GvkBeginCommandBuffer = nullptr;
static PFN_vkEndCommandBuffer       GvkEndCommandBuffer = nullptr;
static PFN_vkCmdPipelineBarrier     GvkCmdPipelineBarrier = nullptr;
static PFN_vkCmdBlitImage           GvkCmdBlitImage = nullptr;
static PFN_vkCmdCopyImage           GvkCmdCopyImage = nullptr;
static PFN_vkCreateFence            GvkCreateFence = nullptr;
static PFN_vkDestroyFence           GvkDestroyFence = nullptr;
static PFN_vkGetFenceStatus         GvkGetFenceStatus = nullptr;
static PFN_vkResetFences            GvkResetFences = nullptr;
static PFN_vkQueueSubmit            GvkQueueSubmit = nullptr;
static PFN_vkWaitForFences          GvkWaitForFences = nullptr;
static PFN_vkDeviceWaitIdle         GvkDeviceWaitIdle = nullptr;
static PFN_vkResetCommandBuffer     GvkResetCommandBuffer = nullptr;
static PFN_vkCreateImage            GvkCreateImage = nullptr;
static PFN_vkDestroyImage           GvkDestroyImage = nullptr;
static PFN_vkGetImageMemoryRequirements GvkGetImageMemoryRequirements = nullptr;
static PFN_vkGetImageSubresourceLayout GvkGetImageSubresourceLayout = nullptr;
static PFN_vkAllocateMemory         GvkAllocateMemory = nullptr;
static PFN_vkFreeMemory             GvkFreeMemory = nullptr;
static PFN_vkBindImageMemory        GvkBindImageMemory = nullptr;
// Plan D: persistent HOST_VISIBLE texture (zero staging buffer)
static PFN_vkMapMemory                  GvkMapMemory = nullptr;
static PFN_vkUnmapMemory                GvkUnmapMemory = nullptr;
static PFN_vkFlushMappedMemoryRanges    GvkFlushMappedMemoryRanges = nullptr;
static PFN_vkGetPhysicalDeviceMemoryProperties GvkGetPhysicalDeviceMemoryProperties = nullptr;

// Load all core device-level Vulkan functions through the RHI's proc-addr helper.
static void LoadVulkanDeviceFunctions(IVulkanDynamicRHI* VulkanRHI)
{
	auto Load = [VulkanRHI](const char* Name) -> void* {
		return VulkanRHI->RHIGetVkDeviceProcAddr(Name);
	};
#define LOAD_VK(name) G##name = reinterpret_cast<PFN_##name>(Load(#name))
	LOAD_VK(vkCreateCommandPool);
	LOAD_VK(vkDestroyCommandPool);
	LOAD_VK(vkAllocateCommandBuffers);
	LOAD_VK(vkFreeCommandBuffers);
	LOAD_VK(vkBeginCommandBuffer);
	LOAD_VK(vkEndCommandBuffer);
	LOAD_VK(vkCmdPipelineBarrier);
	LOAD_VK(vkCmdBlitImage);
	LOAD_VK(vkCmdCopyImage);
	LOAD_VK(vkCreateFence);
	LOAD_VK(vkDestroyFence);
	LOAD_VK(vkGetFenceStatus);
	LOAD_VK(vkResetFences);
	LOAD_VK(vkQueueSubmit);
	LOAD_VK(vkWaitForFences);
	LOAD_VK(vkDeviceWaitIdle);
	LOAD_VK(vkResetCommandBuffer);
	LOAD_VK(vkCreateImage);
	LOAD_VK(vkDestroyImage);
	LOAD_VK(vkGetImageMemoryRequirements);
	LOAD_VK(vkGetImageSubresourceLayout);
	LOAD_VK(vkAllocateMemory);
	LOAD_VK(vkFreeMemory);
	LOAD_VK(vkBindImageMemory);
	LOAD_VK(vkMapMemory);
	LOAD_VK(vkUnmapMemory);
	LOAD_VK(vkFlushMappedMemoryRanges);
#undef LOAD_VK
}

// vkGetPhysicalDeviceMemoryProperties is an instance-level function, not a
// device-level one. Load it separately.
// UE5.4+ has RHIGetVkInstanceProcAddr; UE5.1-5.3 use vkGetInstanceProcAddr
// with the VkInstance from RHIGetVkInstance().
#if WN_UE5_4_PLUS
static void LoadVulkanInstanceFunctions(IVulkanDynamicRHI* VulkanRHI)
{
	GvkGetPhysicalDeviceMemoryProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
		VulkanRHI->RHIGetVkInstanceProcAddr("vkGetPhysicalDeviceMemoryProperties"));
}
#else
// UE5.1-5.3: IVulkanDynamicRHI has no RHIGetVkInstanceProcAddr.
// Load vkGetInstanceProcAddr from libvulkan.so.1 via dlopen/dlsym.
// We cannot use dlsym(RTLD_DEFAULT, ...) because VulkanRHI may have
// loaded libvulkan with RTLD_LOCAL, hiding its symbols from the
// global symbol table.
static void LoadVulkanInstanceFunctions(IVulkanDynamicRHI* VulkanRHI)
{
	void* VulkanLib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_NOLOAD);
	if (UNLIKELY(!VulkanLib))
	{
		UE_LOG(LogWebNative, Error, TEXT("Failed to dlopen libvulkan.so.1 — dlerror: %hs"), dlerror());
		return;
	}

	PFN_vkGetInstanceProcAddr VkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)dlsym(VulkanLib, "vkGetInstanceProcAddr");
	if (UNLIKELY(!VkGetInstanceProcAddr))
	{
		UE_LOG(LogWebNative, Error, TEXT("Failed to dlsym vkGetInstanceProcAddr from libvulkan.so.1 — dlerror: %hs"), dlerror());
		dlclose(VulkanLib);
		return;
	}

	VkInstance Instance = VulkanRHI->RHIGetVkInstance();
	GvkGetPhysicalDeviceMemoryProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
		VkGetInstanceProcAddr(Instance, "vkGetPhysicalDeviceMemoryProperties"));
	dlclose(VulkanLib);
}
#endif

// Macros to call through the loaded function pointers.
// These shadow the Vulkan function names so the call sites read naturally.
#define vkCreateCommandPool            GvkCreateCommandPool
#define vkDestroyCommandPool           GvkDestroyCommandPool
#define vkAllocateCommandBuffers       GvkAllocateCommandBuffers
#define vkFreeCommandBuffers           GvkFreeCommandBuffers
#define vkBeginCommandBuffer           GvkBeginCommandBuffer
#define vkEndCommandBuffer             GvkEndCommandBuffer
#define vkCmdPipelineBarrier           GvkCmdPipelineBarrier
#define vkCmdBlitImage                 GvkCmdBlitImage
#define vkCmdCopyImage                 GvkCmdCopyImage
#define vkCreateFence                  GvkCreateFence
#define vkDestroyFence                 GvkDestroyFence
#define vkGetFenceStatus               GvkGetFenceStatus
#define vkResetFences                  GvkResetFences
#define vkQueueSubmit                  GvkQueueSubmit
#define vkWaitForFences                GvkWaitForFences
#define vkDeviceWaitIdle               GvkDeviceWaitIdle
#define vkResetCommandBuffer           GvkResetCommandBuffer
#define vkCreateImage                  GvkCreateImage
#define vkDestroyImage                 GvkDestroyImage
#define vkGetImageMemoryRequirements   GvkGetImageMemoryRequirements
#define vkGetImageSubresourceLayout    GvkGetImageSubresourceLayout
#define vkAllocateMemory               GvkAllocateMemory
#define vkFreeMemory                   GvkFreeMemory
#define vkBindImageMemory              GvkBindImageMemory
#define vkMapMemory                    GvkMapMemory
#define vkUnmapMemory                  GvkUnmapMemory
#define vkFlushMappedMemoryRanges      GvkFlushMappedMemoryRanges
#define vkGetPhysicalDeviceMemoryProperties GvkGetPhysicalDeviceMemoryProperties
#endif

#if PLATFORM_WINDOWS
enum class EWebNativeD3D12SubmissionPhase : uint8
{
	Idle,
	Pending,
	Recording,
	Submitted,
	Mapping,
	Complete,
	Cancelled,
	Failed
};

// Declared in the private header only as an incomplete type so each helper can
// own exactly one asynchronous alpha readback without exposing implementation
// details or letting render commands capture the helper itself.
struct FWebNativeD3D12AlphaSubmission
{
	FCriticalSection Lock;
	EWebNativeD3D12SubmissionPhase Phase = EWebNativeD3D12SubmissionPhase::Idle;
	FTextureRHIRef SourceTexture;
	FTextureRHIRef ReadbackTexture;
	FGPUFenceRHIRef Fence;
	FIntPoint Origin = FIntPoint::ZeroValue;
	int32 RegionWidth = 0;
	int32 RegionHeight = 0;
	uint64 RequestId = 0;
	uint8 Alpha[FWebNativeAlphaTileResult::PixelCapacity] = {};
	bool bMapQueued = false;
	double StageStartSeconds = 0.0;
};

namespace
{
// CEF may recycle the accelerated-paint resource as soon as
// OnAcceleratedPaint returns.  The copy therefore has to be submitted through
// UE's RHI and reach a GPU fence before CopySharedTextureSync returns.
//
// A single process-wide slot is intentional.  It prevents several WebViews
// from piling more work onto a graphics queue which has stopped retiring
// commands.  Normal copies are short; contention only lasts for the bounded
// wait below.
constexpr double GWebNativeD3D12CopyTimeoutSeconds = 1.0;
constexpr double GWebNativeD3D12AlphaTimeoutSeconds = 0.25;
constexpr float GWebNativeD3D12WaitSleepSeconds = 0.0005f;

struct FWebNativeD3D12CopySubmission
{
	FCriticalSection Lock;
	EWebNativeD3D12SubmissionPhase Phase = EWebNativeD3D12SubmissionPhase::Pending;
	TComPtr<ID3D12Resource> SourceResource;
	FTextureRHIRef SourceTexture;
	FTextureRHIRef DestTexture;
	FGPUFenceRHIRef Fence;
};

class FWebNativeAcquiredCriticalSection final
{
public:
	explicit FWebNativeAcquiredCriticalSection(FCriticalSection& InCriticalSection)
		: CriticalSection(InCriticalSection)
	{
	}

	~FWebNativeAcquiredCriticalSection()
	{
		CriticalSection.Unlock();
	}

	FWebNativeAcquiredCriticalSection(const FWebNativeAcquiredCriticalSection&) = delete;
	FWebNativeAcquiredCriticalSection& operator=(const FWebNativeAcquiredCriticalSection&) = delete;

private:
	FCriticalSection& CriticalSection;
};

TAtomic<bool> GWebNativeD3D12SubmissionPoisoned{ false };
TAtomic<bool> GWebNativeD3D12AlphaReadbackDisabled{ false };
FCriticalSection GWebNativeD3D12CopySerial;
FCriticalSection GWebNativeD3D12QuarantineLock;

// Intentionally allocated once and never destructed.  If the GPU stops, the
// single in-flight CEF resource must remain alive until process teardown.  A
// normal static TSharedPtr would release RHI resources after RHI shutdown;
// leaking this one failure-only slot is both bounded and safer.
TSharedPtr<FWebNativeD3D12CopySubmission, ESPMode::ThreadSafe>& GetD3D12CopyQuarantine()
{
	static TSharedPtr<FWebNativeD3D12CopySubmission, ESPMode::ThreadSafe>* Quarantine =
		new TSharedPtr<FWebNativeD3D12CopySubmission, ESPMode::ThreadSafe>();
	return *Quarantine;
}

TArray<TSharedPtr<FWebNativeD3D12AlphaSubmission, ESPMode::ThreadSafe>>& GetD3D12AlphaQuarantine()
{
	// Alpha reads are per WebView, so several may already be in flight when a
	// shared D3D12 failure disables the path process-wide. Keep every affected
	// submission alive; new requests are rejected once the global flag is set.
	static TArray<TSharedPtr<FWebNativeD3D12AlphaSubmission, ESPMode::ThreadSafe>>* Quarantine =
		new TArray<TSharedPtr<FWebNativeD3D12AlphaSubmission, ESPMode::ThreadSafe>>();
	return *Quarantine;
}

bool TryAcquireD3D12CopySlot(double DeadlineSeconds)
{
	do
	{
		if (GWebNativeD3D12SubmissionPoisoned.Load())
		{
			return false;
		}
		if (GWebNativeD3D12CopySerial.TryLock())
		{
			return true;
		}
		FPlatformProcess::SleepNoStats(GWebNativeD3D12WaitSleepSeconds);
	}
	while (FPlatformTime::Seconds() < DeadlineSeconds);

	return false;
}

bool IsD3D12FenceComplete(const FGPUFenceRHIRef& Fence)
{
	return Fence.IsValid()
		&& Fence->NumPendingWriteCommands.GetValue() == 0
		&& Fence->Poll();
}

void PoisonD3D12Submissions(
	const TCHAR* Reason,
	const TSharedPtr<FWebNativeD3D12CopySubmission, ESPMode::ThreadSafe>& Submission = nullptr)
{
	const bool bAlreadyPoisoned = GWebNativeD3D12SubmissionPoisoned.Load();
	GWebNativeD3D12SubmissionPoisoned.Store(true);

	if (Submission.IsValid())
	{
		FScopeLock QuarantineGuard(&GWebNativeD3D12QuarantineLock);
		TSharedPtr<FWebNativeD3D12CopySubmission, ESPMode::ThreadSafe>& Quarantine = GetD3D12CopyQuarantine();
		if (!Quarantine.IsValid())
		{
			Quarantine = Submission;
		}
	}

	if (!bAlreadyPoisoned)
	{
		UE_LOG(LogWebNative, Error,
			TEXT("WebNativeBrowser: D3D12 accelerated-paint submissions disabled for this process: %s. Further GPU frames will be rejected to prevent queue and memory growth."),
			Reason);
	}
}

void QuarantineD3D12AlphaSubmission(
	const TSharedPtr<FWebNativeD3D12AlphaSubmission, ESPMode::ThreadSafe>& Submission)
{
	if (!Submission.IsValid())
	{
		return;
	}

	FScopeLock QuarantineGuard(&GWebNativeD3D12QuarantineLock);
	TArray<TSharedPtr<FWebNativeD3D12AlphaSubmission, ESPMode::ThreadSafe>>& Quarantine = GetD3D12AlphaQuarantine();
	for (const TSharedPtr<FWebNativeD3D12AlphaSubmission, ESPMode::ThreadSafe>& Existing : Quarantine)
	{
		if (Existing.Get() == Submission.Get())
		{
			return;
		}
	}
	Quarantine.Add(Submission);
}

void ProtectD3D12AlphaSubmissionAfterDisable(
	const TSharedPtr<FWebNativeD3D12AlphaSubmission, ESPMode::ThreadSafe>& Submission)
{
	if (!Submission.IsValid())
	{
		return;
	}

	bool bNeedsQuarantine = false;
	{
		FScopeLock StateGuard(&Submission->Lock);
		switch (Submission->Phase)
		{
		case EWebNativeD3D12SubmissionPhase::Pending:
			// The queued render lambda owns a shared reference and observes this
			// state before touching RHI resources.
			Submission->Phase = EWebNativeD3D12SubmissionPhase::Cancelled;
			break;
		case EWebNativeD3D12SubmissionPhase::Recording:
		case EWebNativeD3D12SubmissionPhase::Submitted:
		case EWebNativeD3D12SubmissionPhase::Mapping:
			bNeedsQuarantine = true;
			break;
		default:
			break;
		}
	}

	if (bNeedsQuarantine)
	{
		QuarantineD3D12AlphaSubmission(Submission);
	}
}

TComPtr<IDXGIAdapter> GetDXGIAdapterFromRHI()
{
	TComPtr<IDXGIAdapter> DXGIAdapter;
	if (!GDynamicRHI)
	{
		return DXGIAdapter;
	}

	const ERHIInterfaceType RHIType = GDynamicRHI->GetInterfaceType();
	if (RHIType == ERHIInterfaceType::D3D11)
	{
		TComPtr<IDXGIDevice> DXGIDevice;
		if (HRESULT Hr = GetID3D11DynamicRHI()->RHIGetDevice()->QueryInterface(IID_PPV_ARGS(&DXGIDevice)); FAILED(Hr))
		{
			UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: ID3D11Device::QueryInterface IDXGIDevice failed: 0x%08x"), Hr);
			return DXGIAdapter;
		}

		if (HRESULT Hr = DXGIDevice->GetAdapter(&DXGIAdapter); FAILED(Hr))
		{
			UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: IDXGIDevice::GetAdapter failed: 0x%08x"), Hr);
			return DXGIAdapter;
		}
	}
	else if (RHIType == ERHIInterfaceType::D3D12)
	{
		const LUID AdapterLuid = WebNativeRHICompat::GetD3D12PrimaryDevice(GetID3D12DynamicRHI())->GetAdapterLuid();
		TComPtr<IDXGIFactory4> DXGIFactory;
		if (HRESULT Hr = CreateDXGIFactory1(IID_PPV_ARGS(&DXGIFactory)); FAILED(Hr))
		{
			UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: CreateDXGIFactory1 failed: 0x%08x"), Hr);
			return DXGIAdapter;
		}

		if (HRESULT Hr = DXGIFactory->EnumAdapterByLuid(AdapterLuid, IID_PPV_ARGS(&DXGIAdapter)); FAILED(Hr))
		{
			UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: IDXGIFactory4::EnumAdapterByLuid failed: 0x%08x"), Hr);
			return DXGIAdapter;
		}
	}

	return DXGIAdapter;
}
}
#endif

FWebNativeBrowserRHIHelper::FWebNativeBrowserRHIHelper()
{
#if PLATFORM_WINDOWS
	// D3D11 device creation is deferred to first CopySharedTextureSync call.
	// Creating it in the constructor (during early UI construction, frame 0-10)
	// causes GPU memory pressure that evicts Lumen's MeshSDF textures on
	// RTX 5080 / Blackwell, triggering PageFaults in BasePass/Lumen passes.
	// By deferring, Lumen fully initializes before we allocate any D3D11 resources.
#elif PLATFORM_LINUX
	bVulkanInitialized = TryAcquireVulkanDevice();
	if (!bVulkanInitialized)
	{
		UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: Linux Vulkan DMA-BUF acceleration unavailable, falling back to CPU OnPaint."));
	}
#endif
}

FWebNativeBrowserRHIHelper::~FWebNativeBrowserRHIHelper()
{
#if PLATFORM_WINDOWS
	// A process-wide D3D12 failure may occur after this WebView's last Tick, so
	// protect its own in-flight alpha resources even when Poll was never called.
	if (GWebNativeD3D12SubmissionPoisoned.Load() || GWebNativeD3D12AlphaReadbackDisabled.Load())
	{
		ProtectD3D12AlphaSubmissionAfterDisable(D3D12AlphaSubmission);
	}
#endif

	for (TPair<FSlateTexture2DRHIRef*, TSharedPtr<void>>& Entry : SlateTextureHandles)
	{
		if (Entry.Key)
		{
			Entry.Key->Cleanup();
		}
	}
	SlateTextureHandles.Reset();

#if PLATFORM_LINUX
	// Old-engine queue submissions are deferred through the render/RHI command
	// lists. Drain those lambdas before destroying the private command pool.
	if (IsInGameThread())
	{
		FlushRenderingCommands();
	}
	ReleaseVulkanDevice();

	// Free staging buffer pool
	{
		FScopeLock Lock(&StagingPoolLock);
		for (int32 i = 0; i < STAGING_POOL_SIZE; ++i)
		{
			if (StagingPool[i].Data)
			{
				FMemory::Free(StagingPool[i].Data);
				StagingPool[i].Data = nullptr;
				StagingPool[i].Size = 0;
			}
		}
	}
#endif
}

bool FWebNativeBrowserRHIHelper::IsSupported()
{
	if (FParse::Param(FCommandLine::Get(), TEXT("nodtcefaccelpaint")))
	{
		return false;
	}

#if PLATFORM_WINDOWS
	if (!GDynamicRHI || GIsAutomationTesting || GIsBuildMachine)
	{
		return false;
	}

	const ERHIInterfaceType RHIType = GDynamicRHI->GetInterfaceType();
	return RHIType == ERHIInterfaceType::D3D11
		|| (RHIType == ERHIInterfaceType::D3D12 && !GWebNativeD3D12SubmissionPoisoned.Load());
#elif PLATFORM_LINUX
	if (!GDynamicRHI || GIsAutomationTesting || GIsBuildMachine)
	{
		return false;
	}

	const ERHIInterfaceType RHIType = GDynamicRHI->GetInterfaceType();
	return RHIType == ERHIInterfaceType::Vulkan;
#else
	return false;
#endif
}

#if PLATFORM_LINUX

bool FWebNativeBrowserRHIHelper::TryAcquireVulkanDevice()
{
	// Acquire Vulkan device and queue from UE5's Vulkan RHI using ONLY the
	// public IVulkanDynamicRHI interface. This is stable across UE 5.1-5.8.
	IVulkanDynamicRHI* VulkanRHI = static_cast<IVulkanDynamicRHI*>(GDynamicRHI);
	if (!VulkanRHI)
	{
		UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: GDynamicRHI is not a Vulkan RHI."));
		return false;
	}

	VulkanDevice = VulkanRHI->RHIGetVkDevice();
	VulkanPhysicalDevice = VulkanRHI->RHIGetVkPhysicalDevice();
	VulkanQueueFamilyIndex = VulkanRHI->RHIGetGraphicsQueueFamilyIndex();
	VulkanQueue = VulkanRHI->RHIGetGraphicsVkQueue();

	if (VulkanDevice == VK_NULL_HANDLE || VulkanQueue == VK_NULL_HANDLE)
	{
		UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: Invalid Vulkan device or queue."));
		return false;
	}

	// Load all core device-level Vulkan functions (UE5 defines VK_NO_PROTOTYPES).
	LoadVulkanDeviceFunctions(VulkanRHI);
	LoadVulkanInstanceFunctions(VulkanRHI);

	if (!GvkGetPhysicalDeviceMemoryProperties)
	{
		UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: Failed to load vkGetPhysicalDeviceMemoryProperties (instance-level function). DMA-BUF acceleration unavailable."));
		return false;
	}

	// The PostConfigInit bootstrap module enables these device extensions before
	// Vulkan creates its VkDevice on UE 5.1-5.7. Device proc lookup is the only
	// valid way to obtain these entry points. An instance-proc fallback can
	// return a loader trampoline for a disabled device extension and then crash
	// at address 0 when the trampoline reaches the missing device dispatch slot.
	if (!GvkGetMemoryFdPropertiesKHR)
	{
		GvkGetMemoryFdPropertiesKHR = reinterpret_cast<PFN_vkGetMemoryFdPropertiesKHR>(
			VulkanRHI->RHIGetVkDeviceProcAddr("vkGetMemoryFdPropertiesKHR"));
	}
	if (!GvkGetMemoryFdKHR)
	{
		GvkGetMemoryFdKHR = reinterpret_cast<PFN_vkGetMemoryFdKHR>(
			VulkanRHI->RHIGetVkDeviceProcAddr("vkGetMemoryFdKHR"));
	}

	if (!GvkGetMemoryFdPropertiesKHR)
	{
		UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: VK_KHR_external_memory_fd not supported by device (vkGetMemoryFdPropertiesKHR unavailable)."));
		return false;
	}

	// Create a command pool — we only allocate VkImages and VkDeviceMemory
	// (no command buffer work), but a pool is required by Vulkan spec for
	// some memory allocation paths in ImportDmaBufSharedImage that may need
	// temporary staging operations.
	VkCommandPoolCreateInfo PoolInfo = {};
	PoolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
	PoolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
	PoolInfo.queueFamilyIndex = VulkanQueueFamilyIndex;

	if (vkCreateCommandPool(VulkanDevice, &PoolInfo, nullptr, &VulkanCommandPool) != VK_SUCCESS)
	{
		UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: Failed to create Vulkan command pool."));
		return false;
	}

	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: Linux Vulkan DMA-BUF acceleration initialized."));
	return true;
}

void FWebNativeBrowserRHIHelper::ReleaseVulkanDevice()
{
	if (VulkanDevice != VK_NULL_HANDLE && vkDeviceWaitIdle)
	{
		// This runs only when the helper is destroyed. Waiting once here makes
		// every pending fence/command buffer safe to release before the pool.
		vkDeviceWaitIdle(VulkanDevice);
	}

	{
		FScopeLock CleanupLock(&PendingDmaBufCleanupLock);
		for (FPendingDmaBufCleanup* Entry : PendingDmaBufCleanups)
		{
			if (!Entry)
			{
				continue;
			}
			if (Entry->Fence != VK_NULL_HANDLE)
			{
				vkDestroyFence(VulkanDevice, Entry->Fence, nullptr);
			}
			FreeVulkanCommandBuffer(Entry->CmdBuf);
			if (Entry->SrcImage != VK_NULL_HANDLE)
			{
				vkDestroyImage(VulkanDevice, Entry->SrcImage, nullptr);
			}
			if (Entry->SrcMemory != VK_NULL_HANDLE)
			{
				vkFreeMemory(VulkanDevice, Entry->SrcMemory, nullptr);
			}
			delete Entry;
		}
		PendingDmaBufCleanups.Reset();
	}

	if (VulkanCommandPool != VK_NULL_HANDLE)
	{
		vkDestroyCommandPool(VulkanDevice, VulkanCommandPool, nullptr);
		VulkanCommandPool = VK_NULL_HANDLE;
	}

	VulkanDevice = VK_NULL_HANDLE;
	VulkanPhysicalDevice = VK_NULL_HANDLE;
	VulkanQueue = VK_NULL_HANDLE;
	VulkanQueueFamilyIndex = UINT32_MAX;
	bVulkanInitialized = false;
}

bool FWebNativeBrowserRHIHelper::AllocateVulkanCommandBuffer(VkCommandBuffer& OutCommandBuffer)
{
	OutCommandBuffer = VK_NULL_HANDLE;
	if (VulkanDevice == VK_NULL_HANDLE || VulkanCommandPool == VK_NULL_HANDLE)
	{
		return false;
	}

	VkCommandBufferAllocateInfo AllocInfo = {};
	AllocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
	AllocInfo.commandPool = VulkanCommandPool;
	AllocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	AllocInfo.commandBufferCount = 1;

	// Vulkan requires external synchronization for all host access to a
	// command pool. Allocation happens on CEF's IPC thread while cleanup may
	// run on the game/RHI thread, so serialize both operations.
	FScopeLock PoolLock(&VulkanCommandPoolLock);
	return vkAllocateCommandBuffers(VulkanDevice, &AllocInfo, &OutCommandBuffer) == VK_SUCCESS
		&& OutCommandBuffer != VK_NULL_HANDLE;
}

void FWebNativeBrowserRHIHelper::FreeVulkanCommandBuffer(VkCommandBuffer CommandBuffer)
{
	if (CommandBuffer == VK_NULL_HANDLE || VulkanDevice == VK_NULL_HANDLE || VulkanCommandPool == VK_NULL_HANDLE)
	{
		return;
	}
	FScopeLock PoolLock(&VulkanCommandPoolLock);
	vkFreeCommandBuffers(VulkanDevice, VulkanCommandPool, 1, &CommandBuffer);
}

bool FWebNativeBrowserRHIHelper::ImportDmaBufSharedImage(const FWebNativeLinuxDmaBufFrame& Frame, const FIntPoint& ImageSize, VkImage& OutImage, VkDeviceMemory& OutMemory)
{
	if (!bVulkanInitialized || Frame.Planes.IsEmpty())
	{
		return false;
	}

	// CEF on Linux typically hands us a single DMA-BUF plane for BGRA8888.
	// Multi-plane (YUV) formats are not yet supported — log and bail.
	if (Frame.Planes.Num() > 1)
	{
		UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: Multi-plane DMA-BUF (%d planes) not yet supported."), Frame.Planes.Num());
		return false;
	}

	const FWebNativeLinuxDmaBufPlane& Plane = Frame.Planes[0];
	if (Plane.FileDescriptor < 0)
	{
		UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: Invalid DMA-BUF fd."));
		return false;
	}

	// CEF closes the fd after OnAcceleratedPaint returns. Vulkan's
	// vkAllocateMemory with VkImportMemoryFdInfoKHR takes ownership of the
	// fd and will close it when the memory is freed. To avoid a double-close
	// (CEF closing the original + Vulkan closing its copy), we dup() the fd
	// so Vulkan owns the duplicate and CEF owns the original.
	int DuplicatedFd = dup(Plane.FileDescriptor);
	if (DuplicatedFd < 0)
	{
		UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: dup() of DMA-BUF fd failed (errno=%d)."), errno);
		return false;
	}

	// CEF's DMA-BUF compositor on Linux renders only element content (text/UI)
	// on a transparent canvas — CSS background layers are omitted.  We leave
	// the DMA-BUF as-is and rely on OnPaint to draw a white backdrop behind
	// the viewport so transparent DMA-BUF areas blend to white on the GPU.
	// (CPU-side mmap fill races with CEF's GPU writes and reads stale data.)

	// Verify the DMA-BUF fd is compatible with our Vulkan device.
	// vkGetMemoryFdPropertiesKHR is an optimisation, not a requirement for
	// DMA-BUF import.  On open-source NVIDIA kernel modules the DRM PRIME
	// path does not provide the metadata this query expects.  When the
	// query fails we fall back to trying all memory types that satisfy the
	// image requirements, letting vkAllocateMemory validate the import.
	VkMemoryFdPropertiesKHR FdProps = {};
	FdProps.sType = VK_STRUCTURE_TYPE_MEMORY_FD_PROPERTIES_KHR;
	FdProps.memoryTypeBits = 0xFFFFFFFFu;

	const VkResult FdQueryResult = GvkGetMemoryFdPropertiesKHR(VulkanDevice, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, DuplicatedFd, &FdProps);
	if (FdQueryResult != VK_SUCCESS)
	{
		static bool bLoggedOnce = false;
		static int32 FdQueryFailCount = 0;
		++FdQueryFailCount;
		if (!bLoggedOnce)
		{
			bLoggedOnce = true;
			UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: vkGetMemoryFdPropertiesKHR unsupported by driver (VkResult=%d). Using direct DMA-BUF import without property query. This is normal on open-source NVIDIA kernel modules."), static_cast<int32>(FdQueryResult));
		}
		// FdProps.memoryTypeBits stays 0xFFFFFFFFu — try all memory types.
	}

	// Create VkImage for the DMA-BUF backed memory.
	// CEF's DMA-BUF uses linear memory layout (DRM_FORMAT_MOD_LINEAR, modifier=0).
	// We MUST use VK_IMAGE_TILING_LINEAR to match it — OPTIMAL tiling would
	// require more memory than the DMA-BUF provides (alignment padding),
	// leading to out-of-bounds GPU access → VK_ERROR_DEVICE_LOST.
	//
	// CRITICAL: The VkImage width MUST be derived from the DMA-BUF stride, NOT
	// the actual content width. DMA-BUF stride is typically aligned to 256 bytes
	// (e.g. 1883px * 4B = 7532 → stride 7680), while Vulkan LINEAR images have
	// their own row-pitch alignment (e.g. 128 bytes → rowPitch 7552). If we
	// create the VkImage with the content width, the VkImage rowPitch won't
	// match the DMA-BUF stride, causing the GPU to read misaligned data and
	// crash with VK_ERROR_DEVICE_LOST.
	// By using stride/pixelSize as the VkImage width, the VkImage rowPitch
	// will match the DMA-BUF stride exactly.
	const uint32 BytesPerPixel = Frame.bBGRA ? 4u : 4u;
	const uint32 VkImageWidth = static_cast<uint32>(Plane.Stride / BytesPerPixel);
	if (VkImageWidth * BytesPerPixel != static_cast<uint32>(Plane.Stride) || VkImageWidth == 0)
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: DMA-BUF stride %d is not a multiple of %u bytes per pixel."),
			Plane.Stride, BytesPerPixel);
		close(DuplicatedFd);
		return false;
	}

	VkImageCreateInfo ImageInfo = {};
	ImageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	ImageInfo.imageType = VK_IMAGE_TYPE_2D;
	// NOTE: CEF renders in sRGB colour space but DMA-BUF external-memory
	// images must use UNORM (not SRGB) for DRM_FORMAT_ARGB8888 compatibility.
	// This means sRGB→linear conversion is NOT applied by the GPU sampler,
	// causing a washed-out appearance.  A proper fix requires either a
	// custom sRGB-aware Slate shader or a post-process colour correction.
	ImageInfo.format = Frame.bBGRA ? VK_FORMAT_B8G8R8A8_UNORM : VK_FORMAT_R8G8B8A8_UNORM;
	ImageInfo.extent = { VkImageWidth, static_cast<uint32_t>(ImageSize.Y), 1 };
	ImageInfo.mipLevels = 1;
	ImageInfo.arrayLayers = 1;
	ImageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
	ImageInfo.tiling = VK_IMAGE_TILING_LINEAR;
	ImageInfo.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
	// DMA-BUF images are LINEAR-tiling — the only layout they support
	// is VK_IMAGE_LAYOUT_GENERAL. Starting from GENERAL avoids a layout
	// transition before Slate samples the texture (needed because we
	// no longer record command buffers in the zero-blit path).
	ImageInfo.initialLayout = VK_IMAGE_LAYOUT_GENERAL;
	ImageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	ImageInfo.queueFamilyIndexCount = 1;
	ImageInfo.pQueueFamilyIndices = &VulkanQueueFamilyIndex;

	// Set external memory handle type for DMA-BUF import
	VkExternalMemoryImageCreateInfo ExternalImageInfo = {};
	ExternalImageInfo.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
	ExternalImageInfo.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
	ImageInfo.pNext = &ExternalImageInfo;

	VkResult ImageCreateResult = vkCreateImage(VulkanDevice, &ImageInfo, nullptr, &OutImage);
	if (ImageCreateResult != VK_SUCCESS)
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: Failed to create Vulkan image for DMA-BUF import (VkResult=%d, tiling=LINEAR, %ux%u)."),
			static_cast<int32>(ImageCreateResult), ImageInfo.extent.width, ImageInfo.extent.height);
		close(DuplicatedFd);
		return false;
	}

	// Get memory requirements from the image.
	VkMemoryRequirements MemReqs;
	vkGetImageMemoryRequirements(VulkanDevice, OutImage, &MemReqs);

	// Get the VkImage's row pitch for LINEAR tiling (for stride comparison).
	// For LINEAR images, vkGetImageSubresourceLayout returns the actual layout.
	VkSubresourceLayout Layout = {};
	VkImageSubresource Subres = {};
	Subres.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	Subres.mipLevel = 0;
	Subres.arrayLayer = 0;
	if (GvkGetImageSubresourceLayout)
	{
		GvkGetImageSubresourceLayout(VulkanDevice, OutImage, &Subres, &Layout);
	}

	// Diagnostic log: compare DMA-BUF stride vs VkImage stride.
	// Determine the actual size of the DMA-BUF backing storage.
	// Per the Vulkan spec, when importing external memory the allocationSize
	// MUST equal the size of the external object (the DMA-BUF), NOT the
	// size returned by vkGetImageMemoryRequirements. If we pass a mismatched
	// size, vkAllocateMemory will fail with VK_ERROR_INVALID_EXTERNAL_HANDLE.
	off_t DmaBufSize = lseek(DuplicatedFd, 0, SEEK_END);
	if (DmaBufSize < 0)
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: lseek on DMA-BUF fd failed (errno=%d)."), errno);
		vkDestroyImage(VulkanDevice, OutImage, nullptr);
		OutImage = VK_NULL_HANDLE;
		close(DuplicatedFd);
		return false;
	}
	lseek(DuplicatedFd, 0, SEEK_SET);

	if (DmaBufSize < static_cast<off_t>(MemReqs.size))
	{
		UE_LOG(LogWebNative, Warning,
			TEXT("WebNativeBrowser: DMA-BUF size (%lld) is smaller than image memory requirement (%llu). The import may still work on some drivers, but rendering may be unreliable."),
			static_cast<long long>(DmaBufSize),
			static_cast<unsigned long long>(MemReqs.size));
	}

	// Use the DMA-BUF's actual size for the allocation, as required by the spec.
	const VkDeviceSize ImportAllocationSize = static_cast<VkDeviceSize>(DmaBufSize);

	VkImportMemoryFdInfoKHR ImportInfo = {};
	ImportInfo.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR;
	ImportInfo.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
	ImportInfo.fd = DuplicatedFd;  // Vulkan takes ownership of DuplicatedFd on success

	VkMemoryAllocateInfo AllocInfo = {};
	AllocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	AllocInfo.allocationSize = ImportAllocationSize;
	AllocInfo.pNext = &ImportInfo;

	// Find a memory type index that DMA-BUF supports and satisfies the image requirements
	uint32_t MemoryTypeIndex = UINT32_MAX;
	for (uint32_t i = 0; i < 32; ++i)
	{
		if ((MemReqs.memoryTypeBits & (1u << i)) && (FdProps.memoryTypeBits & (1u << i)))
		{
			MemoryTypeIndex = i;
			break;
		}
	}

	if (MemoryTypeIndex == UINT32_MAX)
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: No compatible memory type for DMA-BUF image import."));
		vkDestroyImage(VulkanDevice, OutImage, nullptr);
		OutImage = VK_NULL_HANDLE;
		close(DuplicatedFd);  // Vulkan did NOT take ownership (vkAllocateMemory not called yet)
		return false;
	}

	AllocInfo.memoryTypeIndex = MemoryTypeIndex;
	{
		VkResult AllocResult = vkAllocateMemory(VulkanDevice, &AllocInfo, nullptr, &OutMemory);
		if (AllocResult != VK_SUCCESS)
		{
			UE_LOG(LogWebNative, Error,
				TEXT("WebNativeBrowser: Failed to allocate/import DMA-BUF memory (VkResult=%d, allocationSize=%llu, dmaBufSize=%lld, memReqsSize=%llu, memoryTypeIndex=%u)."),
				static_cast<int32>(AllocResult),
				static_cast<unsigned long long>(ImportAllocationSize),
				static_cast<long long>(DmaBufSize),
				static_cast<unsigned long long>(MemReqs.size),
				MemoryTypeIndex);
			vkDestroyImage(VulkanDevice, OutImage, nullptr);
			OutImage = VK_NULL_HANDLE;
			// On vkAllocateMemory failure, the fd is NOT consumed by Vulkan per spec.
			close(DuplicatedFd);
			return false;
		}
	}

	// From here Vulkan owns DuplicatedFd — do NOT close it.

	if (vkBindImageMemory(VulkanDevice, OutImage, OutMemory, 0) != VK_SUCCESS)
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: Failed to bind DMA-BUF memory to image."));
		vkFreeMemory(VulkanDevice, OutMemory, nullptr);
		vkDestroyImage(VulkanDevice, OutImage, nullptr);
		OutImage = VK_NULL_HANDLE;
		OutMemory = VK_NULL_HANDLE;
		return false;
	}
	return true;
}

void FWebNativeBrowserRHIHelper::ReleaseDmaBufSharedImage(VkImage Image, VkDeviceMemory Memory)
{
	if (Image != VK_NULL_HANDLE)
	{
		vkDestroyImage(VulkanDevice, Image, nullptr);
	}
	if (Memory != VK_NULL_HANDLE)
	{
		vkFreeMemory(VulkanDevice, Memory, nullptr);
	}
}

#endif // PLATFORM_LINUX

uint64 FWebNativeBrowserRHIHelper::GetRHIAdapterLuid()
{
	uint64 Result = 0;

#if PLATFORM_WINDOWS
	if (!GDynamicRHI)
	{
		return Result;
	}

	LUID AdapterLuid = {};
	const ERHIInterfaceType RHIType = GDynamicRHI->GetInterfaceType();
	if (RHIType == ERHIInterfaceType::D3D11)
	{
		TComPtr<IDXGIAdapter> DXGIAdapter = GetDXGIAdapterFromRHI();
		DXGI_ADAPTER_DESC AdapterDesc = {};
		if (DXGIAdapter.IsValid() && SUCCEEDED(DXGIAdapter->GetDesc(&AdapterDesc)))
		{
			AdapterLuid = AdapterDesc.AdapterLuid;
		}
	}
	else if (RHIType == ERHIInterfaceType::D3D12)
	{
		AdapterLuid = WebNativeRHICompat::GetD3D12PrimaryDevice(GetID3D12DynamicRHI())->GetAdapterLuid();
	}

	Result = (static_cast<uint64>(AdapterLuid.HighPart) << 32) | static_cast<uint32>(AdapterLuid.LowPart);
#endif

	return Result;
}

bool FWebNativeBrowserRHIHelper::IsReady() const
{
#if PLATFORM_WINDOWS
	if (bD3DDeviceRemoved.Load())
	{
		return false;
	}

	const ERHIInterfaceType RHIType = GDynamicRHI ? GDynamicRHI->GetInterfaceType() : ERHIInterfaceType::Hidden;
	// D3D11 device is created lazily in CopySharedTextureSync; IsReady just
	// validates the RHI type so the constructor enables GPU mode immediately.
	return RHIType == ERHIInterfaceType::D3D11
		|| (RHIType == ERHIInterfaceType::D3D12 && !GWebNativeD3D12SubmissionPoisoned.Load());
#elif PLATFORM_LINUX
	return bVulkanInitialized;
#else
	return false;
#endif
}

FSlateTexture2DRHIRef* FWebNativeBrowserRHIHelper::CreateTexture(const FIntPoint& TextureSize)
{
	if (TextureSize.X <= 0 || TextureSize.Y <= 0)
	{
		UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: CreateTexture rejected invalid size %dx%d."), TextureSize.X, TextureSize.Y);
		return nullptr;
	}

#if PLATFORM_WINDOWS
	// The D3D11 bridge opens the destination through a shared handle. D3D12 now
	// copies entirely through UE's RHI, so its destination remains an ordinary UE
	// texture and does not need a shared heap or simultaneous-access flag.
	const ERHIInterfaceType RHIType = GDynamicRHI ? GDynamicRHI->GetInterfaceType() : ERHIInterfaceType::Hidden;
	ETextureCreateFlags Flags = ETextureCreateFlags::RenderTargetable | ETextureCreateFlags::SRGB;
	if (RHIType == ERHIInterfaceType::D3D11)
	{
		Flags |= ETextureCreateFlags::Shared;
	}

	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: creating Slate texture %dx%d RHI=%s Flags=0x%llx."),
		TextureSize.X, TextureSize.Y,
		RHIInterfaceTypeToString(RHIType),
		(uint64)Flags);

	FSlateTexture2DRHIRef* Texture = new FSlateTexture2DRHIRef(
		TextureSize.X,
		TextureSize.Y,
		PF_B8G8R8A8,
		nullptr,
		Flags,
		true);
	BeginInitResource(Texture);
	FlushRenderingCommands();
	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: Slate texture %dx%d created (valid=%d)."), TextureSize.X, TextureSize.Y, Texture->IsValid() ? 1 : 0);
	return Texture;
#elif PLATFORM_LINUX
	if (!bVulkanInitialized)
	{
		UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: CreateTexture rejected, Vulkan not initialized."));
		return nullptr;
	}

	// Plan D: persistent HOST_VISIBLE VkImage + vkMapMemory (zero staging buffer).
	//
	// The previous path used ETextureCreateFlags::CPUWritable and RHILockTexture2D,
	// but on UE 5.8 Vulkan, RHILockTexture2D still routes through FStagingManager
	// (see VulkanTexture.cpp: RHILockTexture calls Device->GetStagingManager().AcquireBuffer).
	// The staging buffer pool grows with frame rate and is only reclaimed by
	// FDeviceMemoryManager::TrimMemory after 100+ frames, causing RSS growth.
	//
	// The new path creates a LINEAR-tiling VkImage backed by HOST_VISIBLE|HOST_COHERENT
	// memory, maps it once with vkMapMemory, and wraps it via RHICreateTexture2DFromResource.
	// UploadDmaBufToHostImage then memcpy's DMA-BUF content directly into the mapped
	// memory — no staging buffer, no FStagingManager, fixed memory footprint.
	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: creating Linux Vulkan HOST_VISIBLE texture %dx%d (zero-staging)."), TextureSize.X, TextureSize.Y);

	FSlateTexture2DRHIRef* Texture = nullptr;
	if (!CreateHostVisibleTexture(TextureSize, Texture))
	{
		UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: CreateHostVisibleTexture failed for %dx%d."), TextureSize.X, TextureSize.Y);
		return nullptr;
	}

	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: Linux Vulkan HOST_VISIBLE texture %dx%d created (valid=%d)."), TextureSize.X, TextureSize.Y, Texture->IsValid() ? 1 : 0);
	return Texture;
#else
	UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: CreateTexture not supported on this platform."));
	return nullptr;
#endif
}

void FWebNativeBrowserRHIHelper::ReleaseTexture(FSlateTexture2DRHIRef*& SlateTexture)
{
	if (!SlateTexture)
	{
		return;
	}

	SlateTextureHandles.Remove(SlateTexture);

#if PLATFORM_WINDOWS
	// Invalidate the cached destination D3D11 wrapper.
	if (CachedDestSlateTexture == SlateTexture)
	{
		CachedDestSlateTexture = nullptr;
		CachedDestD3D11Texture.Reset();
	}
#endif

#if PLATFORM_LINUX && WN_USE_VULKAN_DMABUF
	// Remove the host-mapped tracking entry. The underlying VkImage/VkDeviceMemory
	// is destroyed via the ExternalDeleteCallback when the FRHITexture is released.
	{
		FScopeLock Lock(&HostMappedTexturesLock);
		HostMappedTextures.Remove(SlateTexture);
	}
#endif

	// Synchronously release the RHI resource (ReleaseRHI on the render thread,
	// followed by FlushRenderingCommands).  This guarantees the underlying
	// VkImage / VkDeviceMemory is freed via the ExternalDeleteCallback before
	// we delete the C++ object, preventing GPU memory accumulation when the
	// texture is resized frequently.
	//
	// We must NOT call Cleanup() here: Cleanup() enqueues BeginCleanup(this)
	// which defers `delete this` to a future frame.  If we then `delete` the
	// object ourselves we get a double-free.  ReleaseResourceAndFlush only
	// calls ReleaseResource() (→ ReleaseRHI) and flushes — it does NOT enqueue
	// a deferred delete, so it is safe to `delete` the object afterwards.
	ReleaseResourceAndFlush(SlateTexture);
	delete SlateTexture;
	SlateTexture = nullptr;
}

bool FWebNativeBrowserRHIHelper::EnsureShareable(FSlateTexture2DRHIRef* SlateTexture)
{
	if (!SlateTexture)
	{
		return false;
	}

	if (TSharedPtr<void>* ExistingHandle = SlateTextureHandles.Find(SlateTexture))
	{
		return ExistingHandle->IsValid();
	}

#if PLATFORM_WINDOWS
	FTextureRHIRef TextureRef = SlateTexture->GetRHIRef();
	if (!TextureRef.IsValid() || !TextureRef->GetNativeResource())
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: Slate RHI texture is not initialized yet."));
		SlateTextureHandles.Add(SlateTexture, TSharedPtr<void>());
		return false;
	}

	const ERHIInterfaceType RHIType = GDynamicRHI ? GDynamicRHI->GetInterfaceType() : ERHIInterfaceType::Hidden;
	if (RHIType == ERHIInterfaceType::D3D11)
	{
		HANDLE SharedHandle = nullptr;
		TComPtr<IDXGIResource> DXGIResource;
		if (HRESULT Hr = static_cast<ID3D11Texture2D*>(TextureRef->GetNativeResource())->QueryInterface(IID_PPV_ARGS(&DXGIResource)); FAILED(Hr))
		{
			UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: ID3D11Texture2D::QueryInterface IDXGIResource failed: 0x%08x"), Hr);
		}
		else if (HRESULT SharedHandleHr = DXGIResource->GetSharedHandle(&SharedHandle); FAILED(SharedHandleHr))
		{
			UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: IDXGIResource::GetSharedHandle failed: 0x%08x"), SharedHandleHr);
		}

		SlateTextureHandles.Add(SlateTexture, MakeShareable(SharedHandle, [](HANDLE) {}));
		return SharedHandle != nullptr;
	}
	else if (RHIType == ERHIInterfaceType::D3D12)
	{
		// D3D12 RHI: Create a shared handle from the UE D3D12 texture.
		// Our private D3D11 device can open this handle via OpenSharedResource1.
		ID3D12DynamicRHI* D3D12RHI = GetID3D12DynamicRHI();
		if (!D3D12RHI)
		{
			SlateTextureHandles.Add(SlateTexture, TSharedPtr<void>());
			return false;
		}

		ID3D12Device* D3D12Device = WebNativeRHICompat::GetD3D12PrimaryDevice(D3D12RHI);
		ID3D12Resource* D3D12Resource = D3D12RHI->RHIGetResource(TextureRef.GetReference());
		if (!D3D12Device || !D3D12Resource)
		{
			SlateTextureHandles.Add(SlateTexture, TSharedPtr<void>());
			return false;
		}

		HANDLE SharedHandle = nullptr;
		const HRESULT CreateHandleHr = D3D12Device->CreateSharedHandle(
			D3D12Resource,
			nullptr,
			GENERIC_ALL,
			nullptr,
			&SharedHandle);
		if (FAILED(CreateHandleHr))
		{
			UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: ID3D12Device::CreateSharedHandle failed: 0x%08x"), CreateHandleHr);
			SlateTextureHandles.Add(SlateTexture, TSharedPtr<void>());
			return false;
		}

		SlateTextureHandles.Add(SlateTexture, MakeShareable(SharedHandle, [](HANDLE h) { ::CloseHandle(h); }));
		return true;
	}

	SlateTextureHandles.Add(SlateTexture, TSharedPtr<void>());
	return false;
#elif PLATFORM_LINUX
	if (!bVulkanInitialized)
	{
		return false;
	}

	FTextureRHIRef TextureRef = SlateTexture->GetRHIRef();
	if (!TextureRef.IsValid())
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: Slate RHI texture is not initialized yet."));
		SlateTextureHandles.Add(SlateTexture, TSharedPtr<void>());
		return false;
	}

	// On Linux Vulkan, the "shared handle" is just a non-null sentinel
	// indicating the texture is ready. The actual VkImage is retrieved
	// from the RHI resource at blit time.
	//
	// Note: GetNativeResource() may return null for externally-created
	// VkImages (RHICreateTexture2DFromResource with ExternalOwner), so we
	// must NOT check it here — doing so would cause EnsureShareable to
	// return false every frame, breaking alpha readback and other paths.
	SlateTextureHandles.Add(SlateTexture, MakeShareable(reinterpret_cast<void*>(1), [](void*) {}));
	return true;
#else
	return false;
#endif
}

// ---------- CEF shared handle duplication ----------
// CEF recycles shared-texture NT handles when OnAcceleratedPaint returns.
// DuplicateHandle keeps the kernel object alive for the complete bounded copy
// operation, including any UE render/RHI work submitted before returning.

void* FWebNativeBrowserRHIHelper::DuplicateSharedHandle(void* SourceHandle)
{
#if PLATFORM_WINDOWS
	if (!SourceHandle)
	{
		return nullptr;
	}
	HANDLE Duplicated = nullptr;
	if (!::DuplicateHandle(::GetCurrentProcess(), static_cast<HANDLE>(SourceHandle),
		::GetCurrentProcess(), &Duplicated,
		0, 0, DUPLICATE_SAME_ACCESS))
	{
		UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: DuplicateHandle failed: %d"),
			static_cast<int32>(::GetLastError()));
		return nullptr;
	}
	return Duplicated;
#else
	return nullptr;
#endif
}

void FWebNativeBrowserRHIHelper::CloseSharedHandle(void* Handle)
{
#if PLATFORM_WINDOWS
	if (Handle)
	{
		::CloseHandle(static_cast<HANDLE>(Handle));
	}
#endif
}

#if PLATFORM_WINDOWS

bool FWebNativeBrowserRHIHelper::CopySharedTextureSync(FSlateTexture2DRHIRef* SlateTexture, void* SharedHandle, const FIntRect& DirtyRect)
{
	if (!SharedHandle || !SlateTexture)
	{
		return false;
	}

	const ERHIInterfaceType RHIType = GDynamicRHI ? GDynamicRHI->GetInterfaceType() : ERHIInterfaceType::Hidden;
	if (RHIType != ERHIInterfaceType::D3D12 && !EnsureShareable(SlateTexture))
	{
		return false;
	}

	if (bD3DDeviceRemoved.Load())
	{
		return false;
	}

	// D3D12 RHI: wrap CEF's resource with the public UE RHI and let UE own
	// command-list submission, resource-state tracking and queue ordering.
	if (RHIType == ERHIInterfaceType::D3D12)
	{
		if (GWebNativeD3D12SubmissionPoisoned.Load())
		{
			bD3DDeviceRemoved.Store(true);
			return false;
		}

		ID3D12DynamicRHI* D3D12RHI = GetID3D12DynamicRHI();
		if (!D3D12RHI)
		{
			return false;
		}
		ID3D12Device* D3D12Device = WebNativeRHICompat::GetD3D12PrimaryDevice(D3D12RHI);
		if (!D3D12Device)
		{
			return false;
		}

		auto DestTextureRef = SlateTexture->GetRHIRef();
		if (!DestTextureRef.IsValid())
		{
			return false;
		}

		const double DeadlineSeconds = FPlatformTime::Seconds() + GWebNativeD3D12CopyTimeoutSeconds;
		if (!TryAcquireD3D12CopySlot(DeadlineSeconds))
		{
			PoisonD3D12Submissions(TEXT("timed out waiting for the bounded D3D12 copy slot"));
			bD3DDeviceRemoved.Store(true);
			return false;
		}
		FWebNativeAcquiredCriticalSection CopySlotGuard(GWebNativeD3D12CopySerial);

		// Another WebView may have poisoned the queue immediately before this
		// thread acquired the serial slot.
		if (GWebNativeD3D12SubmissionPoisoned.Load())
		{
			bD3DDeviceRemoved.Store(true);
			return false;
		}

		// Opening the NT handle is safe on the CEF callback thread.  Creating
		// the FRHI wrapper is deliberately deferred to the render command.
		TComPtr<ID3D12Resource> CefResource;
		HRESULT OpenHr = D3D12Device->OpenSharedHandle(static_cast<HANDLE>(SharedHandle), IID_PPV_ARGS(&CefResource));
		if (FAILED(OpenHr))
		{
			const HRESULT RemovedReason = D3D12Device->GetDeviceRemovedReason();
			if (FAILED(RemovedReason))
			{
				PoisonD3D12Submissions(TEXT("D3D12 device was removed while opening a CEF shared texture"));
				bD3DDeviceRemoved.Store(true);
			}
			if (!bLoggedCefSharedTextureOpenFailure)
			{
				bLoggedCefSharedTextureOpenFailure = true;
				UE_LOG(LogWebNative, Warning,
					TEXT("WebNativeBrowser: D3D12 OpenSharedHandle failed: 0x%08x (removed reason 0x%08x)"),
					OpenHr, RemovedReason);
			}
			return false;
		}

		const D3D12_RESOURCE_DESC SrcDesc = CefResource->GetDesc();
		const int32 SrcWidth = static_cast<int32>(SrcDesc.Width);
		const int32 SrcHeight = static_cast<int32>(SrcDesc.Height);
		const FIntVector DestSize = DestTextureRef->GetSizeXYZ();

		const int32 CopyLeft = FMath::Max(0, DirtyRect.Min.X);
		const int32 CopyTop = FMath::Max(0, DirtyRect.Min.Y);
		const int32 CopyRight = FMath::Min3(SrcWidth, DestSize.X, FMath::Max(0, DirtyRect.Max.X));
		const int32 CopyBottom = FMath::Min3(SrcHeight, DestSize.Y, FMath::Max(0, DirtyRect.Max.Y));
		if (CopyRight <= CopyLeft || CopyBottom <= CopyTop)
		{
			return false;
		}

		TSharedRef<FWebNativeD3D12CopySubmission, ESPMode::ThreadSafe> Submission =
			MakeShared<FWebNativeD3D12CopySubmission, ESPMode::ThreadSafe>();
		Submission->SourceResource = CefResource;
		Submission->DestTexture = DestTextureRef;

		const FRHICopyTextureInfo CopyInfo = [&]()
		{
			FRHICopyTextureInfo Info;
			Info.SourcePosition = FIntVector(CopyLeft, CopyTop, 0);
			Info.DestPosition = FIntVector(CopyLeft, CopyTop, 0);
			Info.Size = FIntVector(CopyRight - CopyLeft, CopyBottom - CopyTop, 1);
			return Info;
		}();

		ENQUEUE_RENDER_COMMAND(WebNativeBrowserD3D12RHICopy)(
			[Submission, D3D12RHI, CopyInfo](FRHICommandListImmediate& RHICmdList)
			{
				{
					FScopeLock StateGuard(&Submission->Lock);
					if (Submission->Phase == EWebNativeD3D12SubmissionPhase::Cancelled)
					{
						return;
					}
					Submission->Phase = EWebNativeD3D12SubmissionPhase::Recording;
				}

				// `auto` is required here: UE5.1 returns FTexture2DRHIRef while
				// UE5.8 returns FTextureRHIRef from this public interface.
				auto SourceTextureRef = D3D12RHI->RHICreateTexture2DFromResource(
					PF_B8G8R8A8,
					ETextureCreateFlags::Shared,
					FClearValueBinding::None,
					Submission->SourceResource.Get());
				FGPUFenceRHIRef CopyFence = RHICreateGPUFence(TEXT("WebNativeBrowserD3D12CopyFence"));
				if (!SourceTextureRef.IsValid() || !CopyFence.IsValid() || !Submission->DestTexture.IsValid())
				{
					FScopeLock StateGuard(&Submission->Lock);
					Submission->Phase = EWebNativeD3D12SubmissionPhase::Failed;
					return;
				}

				{
					FScopeLock StateGuard(&Submission->Lock);
					Submission->SourceTexture = SourceTextureRef;
					Submission->Fence = CopyFence;
				}

				// D3D12RHI::RHICopyTexture uses scoped RHI resource barriers and
				// restores the external source and Slate destination states.
				RHICmdList.CopyTexture(
					SourceTextureRef.GetReference(),
					Submission->DestTexture.GetReference(),
					CopyInfo);
				RHICmdList.WriteGPUFence(CopyFence);
				RHICmdList.ImmediateFlush(EImmediateFlushType::DispatchToRHIThread);

				FScopeLock StateGuard(&Submission->Lock);
				Submission->Phase = EWebNativeD3D12SubmissionPhase::Submitted;
			});

		for (;;)
		{
			EWebNativeD3D12SubmissionPhase Phase;
			FGPUFenceRHIRef Fence;
			{
				FScopeLock StateGuard(&Submission->Lock);
				Phase = Submission->Phase;
				Fence = Submission->Fence;
			}

			if (Phase == EWebNativeD3D12SubmissionPhase::Failed
				|| Phase == EWebNativeD3D12SubmissionPhase::Cancelled)
			{
				return false;
			}
			if (Phase == EWebNativeD3D12SubmissionPhase::Submitted && IsD3D12FenceComplete(Fence))
			{
				FScopeLock StateGuard(&Submission->Lock);
				Submission->Phase = EWebNativeD3D12SubmissionPhase::Complete;
				return true;
			}

			if (FPlatformTime::Seconds() >= DeadlineSeconds)
			{
				bool bCancelledBeforeRecording = false;
				{
					FScopeLock StateGuard(&Submission->Lock);
					if (Submission->Phase == EWebNativeD3D12SubmissionPhase::Pending)
					{
						Submission->Phase = EWebNativeD3D12SubmissionPhase::Cancelled;
						bCancelledBeforeRecording = true;
					}
				}

				if (bCancelledBeforeRecording)
				{
					PoisonD3D12Submissions(TEXT("render thread did not accept the CEF texture copy within the bounded wait"));
				}
				else
				{
					PoisonD3D12Submissions(
						TEXT("CEF texture copy GPU fence timed out"),
						Submission);
				}
				bD3DDeviceRemoved.Store(true);
				return false;
			}

			FPlatformProcess::SleepNoStats(GWebNativeD3D12WaitSleepSeconds);
		}
	}

	// ── D3D11 RHI: private D3D11 device bridge path ───────────────────────
	if (!D3D11Device.IsValid() || !D3D11DeviceContext.IsValid())
	{
		TComPtr<IDXGIAdapter> DXGIAdapter = GetDXGIAdapterFromRHI();
		const D3D_FEATURE_LEVEL FeatureLevels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
		const UINT DeviceFlags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;

		if (HRESULT Hr = D3D11CreateDevice(
			DXGIAdapter.Get(),
			DXGIAdapter.Get() ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE,
			nullptr, DeviceFlags, FeatureLevels, UE_ARRAY_COUNT(FeatureLevels),
			D3D11_SDK_VERSION, &D3D11Device, &D3D11DeviceFeatureLevel, &D3D11DeviceContext); FAILED(Hr))
		{
			UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: D3D11CreateDevice (lazy) failed: 0x%08x"), Hr);
			return false;
		}
		UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: Private D3D11 device created lazily for D3D11 RHI (FL=0x%x)"), D3D11DeviceFeatureLevel);
	}

	TComPtr<ID3D11Device1> D3D11Device1;
	if (HRESULT Hr = D3D11Device->QueryInterface(IID_PPV_ARGS(&D3D11Device1)); FAILED(Hr))
	{
		return false;
	}

	TComPtr<ID3D11Texture2D> SourceTexture;
	if (HRESULT Hr = D3D11Device1->OpenSharedResource1(static_cast<HANDLE>(SharedHandle), IID_PPV_ARGS(&SourceTexture)); FAILED(Hr))
	{
		if (!bLoggedCefSharedTextureOpenFailure)
		{
			bLoggedCefSharedTextureOpenFailure = true;
			UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: D3D11 OpenSharedResource1 failed: 0x%08x"), Hr);
		}
		return false;
	}

	TComPtr<ID3D11Texture2D> DestinationTexture;
	if (CachedDestSlateTexture == SlateTexture && CachedDestD3D11Texture.IsValid())
	{
		DestinationTexture = CachedDestD3D11Texture;
	}
	else
	{
		CachedDestD3D11Texture.Reset();
		if (HRESULT Hr = D3D11Device->OpenSharedResource(static_cast<HANDLE>(SlateTextureHandles.FindRef(SlateTexture).Get()), IID_PPV_ARGS(&DestinationTexture)); FAILED(Hr))
		{
			return false;
		}
		CachedDestSlateTexture = SlateTexture;
		CachedDestD3D11Texture = DestinationTexture;
	}

	if (!DestinationTexture.IsValid())
	{
		return false;
	}

	D3D11_TEXTURE2D_DESC SourceDesc = {};
	SourceTexture->GetDesc(&SourceDesc);
	D3D11_TEXTURE2D_DESC DestDesc = {};
	DestinationTexture->GetDesc(&DestDesc);

	D3D11_BOX SourceBox = {};
	SourceBox.left = FMath::Max(0, DirtyRect.Min.X);
	SourceBox.top = FMath::Max(0, DirtyRect.Min.Y);
	SourceBox.right = FMath::Min3(static_cast<int>(SourceDesc.Width), static_cast<int>(DestDesc.Width), FMath::Max(0, DirtyRect.Max.X));
	SourceBox.bottom = FMath::Min3(static_cast<int>(SourceDesc.Height), static_cast<int>(DestDesc.Height), FMath::Max(0, DirtyRect.Max.Y));
	SourceBox.front = 0;
	SourceBox.back = 1;

	if (SourceBox.right <= SourceBox.left || SourceBox.bottom <= SourceBox.top)
	{
		return false;
	}

	// The completion query must exist before the copy is submitted. If query
	// creation fails we cannot prove that CEF's source resource is no longer in
	// use before the callback returns, so reject the frame without submitting.
	if (!D3D11CopySyncQuery.IsValid())
	{
		D3D11_QUERY_DESC QueryDesc = {};
		QueryDesc.Query = D3D11_QUERY_EVENT;
		QueryDesc.MiscFlags = 0;
		const HRESULT QueryCreateHr = D3D11Device->CreateQuery(&QueryDesc, &D3D11CopySyncQuery);
		if (FAILED(QueryCreateHr) || !D3D11CopySyncQuery.IsValid())
		{
			UE_LOG(LogWebNative, Error,
				TEXT("WebNativeBrowser: failed to create D3D11 accelerated-paint completion query: 0x%08x."),
				QueryCreateHr);
			return false;
		}
	}

	D3D11DeviceContext->CopySubresourceRegion(
		DestinationTexture.Get(), 0, SourceBox.left, SourceBox.top, 0,
		SourceTexture.Get(), 0, &SourceBox);
	D3D11DeviceContext->End(D3D11CopySyncQuery.Get());
	D3D11DeviceContext->Flush();

	{
		BOOL bQueryDone = false;
		HRESULT QueryHr = S_FALSE;
		const double QueryDeadlineSeconds = FPlatformTime::Seconds() + GWebNativeD3D12CopyTimeoutSeconds;
		do
		{
			QueryHr = D3D11DeviceContext->GetData(D3D11CopySyncQuery.Get(), &bQueryDone, sizeof(BOOL), 0);
			if (QueryHr == S_OK && bQueryDone)
			{
				break;
			}
			if (FAILED(QueryHr))
			{
				break;
			}
			FPlatformProcess::SleepNoStats(GWebNativeD3D12WaitSleepSeconds);
		}
		while (FPlatformTime::Seconds() < QueryDeadlineSeconds);

		if (QueryHr != S_OK || !bQueryDone)
		{
			const HRESULT RemovedReason = D3D11Device->GetDeviceRemovedReason();
			// Fail-stop even if GetDeviceRemovedReason still reports S_OK. Once the
			// bounded wait expires, returning CEF's resource while another private
			// copy is submitted would be unsafe and could grow driver work queues.
			bD3DDeviceRemoved.Store(true);
			UE_LOG(LogWebNative, Error,
				TEXT("WebNativeBrowser: D3D11 accelerated-paint copy did not complete within the bounded wait (query=0x%08x, removed=0x%08x)."),
				QueryHr, RemovedReason);
			return false;
		}
	}

	return true;
}
#endif // PLATFORM_WINDOWS

#if 0 // Dead code — D3D12 RHI now uses the D3D11 bridge path above
bool FWebNativeBrowserRHIHelper::CopySharedTextureD3D12RHI(FSlateTexture2DRHIRef* SlateTexture, void* SharedHandle, const FIntRect& DirtyRect)
{
	ID3D12DynamicRHI* D3D12RHI = GetID3D12DynamicRHI();
	if (!D3D12RHI)
	{
		return false;
	}

	ID3D12Device* D3D12Device = WebNativeRHICompat::GetD3D12PrimaryDevice(D3D12RHI);
	if (!D3D12Device)
	{
		return false;
	}

	FTextureRHIRef DestTextureRef = SlateTexture ? SlateTexture->GetRHIRef() : FTextureRHIRef();
	if (!DestTextureRef.IsValid())
	{
		return false;
	}

	// Open CEF's D3D11 shared texture handle directly on UE's D3D12 device.
	// The opened resource holds its own reference to the underlying allocation,
	// so the NT handle can be closed by the caller immediately after this call.
	TComPtr<ID3D12Resource> CefD3D12Resource;
	HRESULT OpenHr = D3D12Device->OpenSharedHandle(static_cast<HANDLE>(SharedHandle), IID_PPV_ARGS(&CefD3D12Resource));
	if (FAILED(OpenHr))
	{
		UE_LOG(LogWebNative, Warning,
			TEXT("WebNativeBrowser: D3D12 OpenSharedHandle failed: hr=0x%08x, handle=%p"),
			OpenHr, SharedHandle);
		return false;
	}

	// Wrap the imported D3D12 resource as an FRHITexture. This lets UE's D3D12 RHI
	// manage resource states and barriers while copying through the normal UE queue.
	FTextureRHIRef SourceTextureRef = D3D12RHI->RHICreateTexture2DFromResource(
		PF_B8G8R8A8,
		ETextureCreateFlags::Shared,
		FClearValueBinding(),
		CefD3D12Resource.Get());

	if (!SourceTextureRef.IsValid())
	{
		UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: RHICreateTexture2DFromResource failed for CEF shared texture"));
		return false;
	}

	// Clamp copy region to the actual CEF shared texture dimensions. CEF's reported
	// source size can occasionally differ from the shared handle's backing resource
	// during resizes or HiDPI scaling; copying out of bounds triggers a D3D12 RHI check.
	const D3D12_RESOURCE_DESC SourceDesc = CefD3D12Resource->GetDesc();
	const int32 SourceWidth = static_cast<int32>(SourceDesc.Width);
	const int32 SourceHeight = static_cast<int32>(SourceDesc.Height);
	const int32 CopyWidth = FMath::Min(DirtyRect.Width(), SourceWidth);
	const int32 CopyHeight = FMath::Min(DirtyRect.Height(), SourceHeight);

	if (CopyWidth <= 0 || CopyHeight <= 0)
	{
		UE_LOG(LogWebNative, Warning,
			TEXT("WebNativeBrowser: D3D12 copy region is empty: requested=%dx%d, source=%dx%d"),
			DirtyRect.Width(), DirtyRect.Height(), SourceWidth, SourceHeight);
		return false;
	}

	if (CopyWidth != DirtyRect.Width() || CopyHeight != DirtyRect.Height())
	{
		UE_LOG(LogWebNative, Verbose,
			TEXT("WebNativeBrowser: D3D12 copy region clamped from %dx%d to %dx%d (source size %dx%d)"),
			DirtyRect.Width(), DirtyRect.Height(), CopyWidth, CopyHeight, SourceWidth, SourceHeight);
	}

	FRHICopyTextureInfo CopyInfo;
	CopyInfo.Size = FIntVector(CopyWidth, CopyHeight, 1);
	CopyInfo.SourcePosition = FIntVector(DirtyRect.Min.X, DirtyRect.Min.Y, 0);
	CopyInfo.DestPosition = FIntVector(DirtyRect.Min.X, DirtyRect.Min.Y, 0);

	// Enqueue the copy on UE's rendering thread. The FRHITexture references are
	// captured by value so the underlying D3D12 resource stays alive until the
	// command list has consumed it.
	ENQUEUE_RENDER_COMMAND(WebNativeBrowserD3D12Copy)(
		[SourceTextureRef, DestTextureRef, CopyInfo](FRHICommandListImmediate& RHICmdList)
		{
			RHICmdList.CopyTexture(SourceTextureRef.GetReference(), DestTextureRef.GetReference(), CopyInfo);
		});

	return true;
}
#endif // #if 0 dead code

#if PLATFORM_LINUX && WN_USE_VULKAN_DMABUF
struct FDmaBufTextureDeletionPayload
{
	VkImage Image;
	VkDeviceMemory Memory;
};

void FWebNativeBrowserRHIHelper::OnExternalDmaBufImageDeleted(void* UserData)
{
	// Called by UE5 when the FRHITexture wrapper created via
	// RHICreateTexture2DFromResource is destroyed. We own the underlying
	// VkImage + VkDeviceMemory (heap-allocated payload) and must destroy
	// them here.
	//
	// This callback may fire on the game thread or Slate deferred-cleanup
	// thread.  vkDestroyImage / vkFreeMemory must not race with the render
	// thread's queue submissions, so we defer the actual destruction to the
	// render thread via ENQUEUE_RENDER_COMMAND.
	FDmaBufTextureDeletionPayload* Payload = static_cast<FDmaBufTextureDeletionPayload*>(UserData);
	if (!Payload)
	{
		return;
	}

	// Transfer ownership to the render-thread lambda.
	ENQUEUE_RENDER_COMMAND(DestroyDmaBufTexture)(
		[Payload](FRHICommandListImmediate& RHICmdList)
		{
			RHICmdList.EnqueueLambda([Payload](FRHICommandListImmediate&)
			{
				VkDevice Dev = (GDynamicRHI != nullptr)
					? static_cast<IVulkanDynamicRHI*>(GDynamicRHI)->RHIGetVkDevice()
					: VK_NULL_HANDLE;

				// This lambda executes at the bottom of UE's RHI command stream,
				// which serializes the empty submit with engine queue access.
				if (Dev != VK_NULL_HANDLE && GDynamicRHI)
				{
					IVulkanDynamicRHI* VkRHI = static_cast<IVulkanDynamicRHI*>(GDynamicRHI);
					VkQueue Queue = VkRHI->RHIGetGraphicsVkQueue();
					if (Queue != VK_NULL_HANDLE)
					{
						VkFenceCreateInfo FenceInfo = {};
						FenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
						VkFence Fence = VK_NULL_HANDLE;
						if (vkCreateFence(Dev, &FenceInfo, nullptr, &Fence) == VK_SUCCESS)
						{
							vkQueueSubmit(Queue, 0, nullptr, Fence);
							vkWaitForFences(Dev, 1, &Fence, VK_TRUE, UINT64_MAX);
							vkDestroyFence(Dev, Fence, nullptr);
						}
					}
				}

				if (Dev != VK_NULL_HANDLE)
				{
					if (Payload->Memory != VK_NULL_HANDLE)
					{
						vkFreeMemory(Dev, Payload->Memory, nullptr);
					}
					if (Payload->Image != VK_NULL_HANDLE)
					{
						vkDestroyImage(Dev, Payload->Image, nullptr);
					}
				}
				delete Payload;
			});
		});
}

bool FWebNativeBrowserRHIHelper::EnsureDmaBufAcquireBarrier(VkImage Image)
{
	// Issue a one-shot queue-family ownership transfer (VK_QUEUE_FAMILY_EXTERNAL
	// → our Vulkan queue family) + pipeline barrier. This ensures that CEF's
	// GPU writes to the DMA-BUF are visible to UE5's shader reads.
	//
	// Without this barrier the GPU may sample stale caches, which manifests as
	// invisible webpage content except during forced redraws (window drags).

	// Quick diagnostic — log only for the first call.
	static bool bLoggedOnce = false;
	if (!bLoggedOnce)
	{
		UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: DMA-BUF acquire barrier executing (first call)."));
		bLoggedOnce = true;
	}

	// Allocate a one-shot command buffer from our existing pool.
	VkCommandBuffer CmdBuf = VK_NULL_HANDLE;
	if (!AllocateVulkanCommandBuffer(CmdBuf))
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: Failed to allocate one-shot cmd buf for DMA-BUF barrier."));
		return false;
	}

	VkCommandBufferBeginInfo BeginInfo = {};
	BeginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	BeginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

	if (vkBeginCommandBuffer(CmdBuf, &BeginInfo) != VK_SUCCESS)
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: vkBeginCommandBuffer failed for DMA-BUF barrier."));
		FreeVulkanCommandBuffer(CmdBuf);
		return false;
	}

	// Release from external queue family (CEF GPU), acquire for our queue.
	// CRITICAL: srcAccessMask MUST include VK_ACCESS_MEMORY_WRITE_BIT so the
	// barrier waits for CEF's GPU writes to the DMA-BUF to become visible.
	// Using 0 (no access mask) allows the GPU to read stale data — on NVIDIA
	// this triggers Xid 13 "Graphics Exception: Class Mismatch", crashing the
	// GPU channel and causing FRenderCommandFence::Wait to fatal-error.
	//
	// IMPORTANT: Do NOT use VK_PIPELINE_STAGE_ALL_COMMANDS_BIT as srcStageMask
	// with VK_QUEUE_FAMILY_EXTERNAL on NVIDIA — even though the Vulkan spec says
	// srcStageMask is ignored for external queue families, NVIDIA's driver
	// interprets it as "wait for all external GPU work to finish", which can
	// block indefinitely if CEF is continuously rendering. Use TOP_OF_PIPE_BIT
	// instead to skip waiting for unrelated external work.
	VkImageMemoryBarrier Barrier = {};
	Barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	Barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;      // CEF wrote to DMA-BUF
	Barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;       // Slate will sample
	Barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
	Barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
	Barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL; // CEF wrote this DMA-BUF
	Barrier.dstQueueFamilyIndex = VulkanQueueFamilyIndex;    // we will read it
	Barrier.image = Image;
	Barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

	vkCmdPipelineBarrier(CmdBuf,
		VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,         // external work: don't wait for specific stages
		VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,     // before fragment shader reads
		0, 0, nullptr, 0, nullptr, 1, &Barrier);

	vkEndCommandBuffer(CmdBuf);

	// Submit via RHIRunOnQueue so UE5's SubmissionThread serializes this
	// with its own work. bWaitForSubmission=true — we need the barrier to
	// take effect before we wrap the image in an FRHITexture.
	IVulkanDynamicRHI* VulkanRHI = static_cast<IVulkanDynamicRHI*>(GDynamicRHI);
	if (!VulkanRHI)
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: VulkanRHI null at barrier submit."));
		FreeVulkanCommandBuffer(CmdBuf);
		return false;
	}

	bool bSuccess = true;
	WebNativeRHICompat::RunOnVulkanGraphicsQueue(VulkanRHI,
		[CmdBuf, Device = VulkanDevice, &bSuccess, this](VkQueue Queue)
		{
			if (Queue == VK_NULL_HANDLE)
			{
				bSuccess = false;
				FreeVulkanCommandBuffer(CmdBuf);
				return;
			}

			VkFenceCreateInfo FenceInfo = {};
			FenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
			VkFence Fence = VK_NULL_HANDLE;
			if (vkCreateFence(Device, &FenceInfo, nullptr, &Fence) != VK_SUCCESS)
			{
				bSuccess = false;
				FreeVulkanCommandBuffer(CmdBuf);
				return;
			}

			VkSubmitInfo SubmitInfo = {};
			SubmitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
			SubmitInfo.commandBufferCount = 1;
			SubmitInfo.pCommandBuffers = &CmdBuf;

			if (vkQueueSubmit(Queue, 1, &SubmitInfo, Fence) != VK_SUCCESS)
			{
				UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: vkQueueSubmit failed for DMA-BUF barrier."));
				vkDestroyFence(Device, Fence, nullptr);
				FreeVulkanCommandBuffer(CmdBuf);
				bSuccess = false;
				return;
			}

			// Wait for the barrier to complete with a reasonable timeout.
			// On NVIDIA with VK_QUEUE_FAMILY_EXTERNAL, using UINT64_MAX can
			// block indefinitely if the driver mishandles the external stage mask.
			const VkResult WaitResult = vkWaitForFences(Device, 1, &Fence, VK_TRUE, 5000000000ULL); // 5 sec
			if (WaitResult == VK_TIMEOUT)
			{
				UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: DMA-BUF barrier fence wait timed out after 5s; deferring resource cleanup."));
				bSuccess = false;
				FPendingDmaBufCleanup* Entry = new FPendingDmaBufCleanup();
				Entry->Fence = Fence;
				Entry->CmdBuf = CmdBuf;
				FScopeLock Lock(&PendingDmaBufCleanupLock);
				PendingDmaBufCleanups.Add(Entry);
				return;
			}
			else if (WaitResult != VK_SUCCESS)
			{
				UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: DMA-BUF barrier fence wait FAILED: %d"), (int32)WaitResult);
			}
			vkDestroyFence(Device, Fence, nullptr);
			FreeVulkanCommandBuffer(CmdBuf);
		},
		/*bWaitForSubmission=*/true);

	return bSuccess;
}

bool FWebNativeBrowserRHIHelper::CreateSlateTextureFromDmaBuf(
	const FWebNativeLinuxDmaBufFrame& Frame,
	FSlateTexture2DRHIRef*& OutTexture,
	FIntPoint& OutImageSize)
{
	OutTexture = nullptr;
	OutImageSize = FIntPoint::ZeroValue;

	if (!bVulkanInitialized)
	{
		return false;
	}

	const FIntPoint SourceImageSize = (Frame.SourceSize.X > 0 && Frame.SourceSize.Y > 0)
		? Frame.SourceSize
		: FIntPoint(0, 0);
	if (SourceImageSize.X <= 0 || SourceImageSize.Y <= 0)
	{
		UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: CreateSlateTextureFromDmaBuf invalid SourceSize %dx%d."),
			SourceImageSize.X, SourceImageSize.Y);
		return false;
	}

	// Step 1: import the DMA-BUF fd into a fresh VkImage + VkDeviceMemory.
	VkImage ImportedImage = VK_NULL_HANDLE;
	VkDeviceMemory ImportedMemory = VK_NULL_HANDLE;
	if (!ImportDmaBufSharedImage(Frame, SourceImageSize, ImportedImage, ImportedMemory))
	{
		return false;
	}

	// Step 1.5: DMA-BUF acquire barrier.
	// CEF's GPU process writes the DMA-BUF on its own Vulkan queue. Before
	// UE5 can sample it we MUST issue a queue-family ownership transfer
	// (VK_QUEUE_FAMILY_EXTERNAL → our queue family) with a pipeline barrier.
	// Without this the GPU may read stale caches — the image content briefly
	// becomes visible during window drags (forced redraw flushes caches) but
	// is invisible during normal frames.
	//
	// The barrier is a one-shot operation per import (alloc → record →
	// RHIRunOnQueue with wait). It takes ~50 µs and is only called when
	// CEF produces a new DMA-BUF frame.
	if (!EnsureDmaBufAcquireBarrier(ImportedImage))
	{
		UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: DMA-BUF acquire barrier failed; sampling may read stale data."));
		// Continue anyway — the image may still be usable on some drivers.
	}

	// Step 2: wrap the VkImage as a UE5 FRHITexture via the official
	// RHICreateTexture2DFromResource path. UE5 will manage the texture's
	// lifecycle, layout tracking, and SRV creation. When the texture is
	// destroyed, our ExternalDeleteCallback destroys the Vulkan resources.
	FDmaBufTextureDeletionPayload* Payload = new FDmaBufTextureDeletionPayload{ ImportedImage, ImportedMemory };

#if WN_VULKAN_HAS_EXTERNAL_IMAGE_CALLBACK
	FVulkanRHIExternalImageDeleteCallbackInfo DeleteCallback;
	DeleteCallback.UserData = Payload;
	DeleteCallback.Function = &FWebNativeBrowserRHIHelper::OnExternalDmaBufImageDeleted;
#endif

	IVulkanDynamicRHI* VulkanRHI = static_cast<IVulkanDynamicRHI*>(GDynamicRHI);
	if (!VulkanRHI)
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: VulkanRHI null at CreateSlateTextureFromDmaBuf."));
		ReleaseDmaBufSharedImage(ImportedImage, ImportedMemory);
		delete Payload;
		return false;
	}

	const EPixelFormat PixelFormat = Frame.bBGRA ? PF_B8G8R8A8 : PF_R8G8B8A8;
	// VkImage was created with stride-derived width (e.g. 1920 for stride 7680),
	// but the content only occupies SourceImageSize (e.g. 1883) pixels per row.
	// 
	// CRITICAL: RHICreateTexture2DFromResource uses the reported width to derive
	// the GPU row pitch for LINEAR-tiling images. If we report content width (1883)
	// the RHI calculates rowPitch ≈ 7532, but the DMA-BUF's actual rowPitch is the
	// plane stride (7680). This ~128-byte mismatch per row creates a progressive
	// shear / mosaic pattern.
	// 
	// Fix: report the full VkImage width (stride/bytesPerPixel) to the RHI so it
	// uses the correct row pitch.  For Slate UV mapping we report the content size
	// via OutImageSize → GetSize() so the viewport only samples the [0,ContentWidth)
	// region of the texture (the right-side stride padding is never accessed).
	const uint32 BytesPerPixel = 4u; // BGRA / RGBA both 4 bytes
	const uint32 ContentWidth = static_cast<uint32>(SourceImageSize.X);
	const uint32 VkImageWidth = Frame.Planes.Num() > 0
		? static_cast<uint32>(Frame.Planes[0].Stride / BytesPerPixel)
		: ContentWidth;
	const uint32 RhiWidth = VkImageWidth;   // full VkImage extent → correct row pitch
	const uint32 RhiHeight = static_cast<uint32>(SourceImageSize.Y);

#if WN_VULKAN_HAS_EXTERNAL_IMAGE_CALLBACK
	const auto WrappedRef = VulkanRHI->RHICreateTexture2DFromResource(
		PixelFormat,
		RhiWidth,
		RhiHeight,
		/*NumMips=*/1,
		/*NumSamples=*/1,
		ImportedImage,
		ETextureCreateFlags::ShaderResource| ETextureCreateFlags::SRGB,
		FClearValueBinding::Transparent,
		DeleteCallback);
#else
	const auto WrappedRef = VulkanRHI->RHICreateTexture2DFromResource(
		PixelFormat,
		RhiWidth,
		RhiHeight,
		/*NumMips=*/1,
		/*NumSamples=*/1,
		ImportedImage,
		ETextureCreateFlags::ShaderResource| ETextureCreateFlags::SRGB,
		FClearValueBinding::Transparent);
#endif

	if (!WrappedRef.IsValid())
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: RHICreateTexture2DFromResource failed for DMA-BUF import."));
		ReleaseDmaBufSharedImage(ImportedImage, ImportedMemory);
		delete Payload;
		return false;
	}

	// Step 3: wrap the FRHITexture in a FSlateTexture2DRHIRef so Slate can
	// sample it during composite. The Slate ref takes ownership of the
	// underlying FRHITexture; destruction calls our ExternalDeleteCallback.
	// IMPORTANT: pass VkImageWidth here so the SlateTexture2DRHIRef size
	// matches the RHI texture.  The content width may be smaller than the VkImage
	// width due to DMA-BUF stride alignment.  Use the full RHI width as the output
	// size so the viewport fills the entire widget area without a gap.
	// Padding columns (stride alignment) are transparent; the white backdrop
	// drawn in OnPaint fills them naturally.
	OutTexture = new FSlateTexture2DRHIRef(WrappedRef, RhiWidth, RhiHeight);
	OutImageSize = FIntPoint(static_cast<int32>(RhiWidth), static_cast<int32>(RhiHeight));

	static int32 DmaBufCreateCount = 0;
	if (++DmaBufCreateCount <= 3)
	{
		UE_LOG(LogWebNative, Display,
			TEXT("WebNativeBrowser: CreateSlateTextureFromDmaBuf ok Rhi=%dx%d Content=%dx%d (bBGRA=%d, planes=%d)."),
			RhiWidth, RhiHeight, ContentWidth, RhiHeight, Frame.bBGRA ? 1 : 0, Frame.Planes.Num());
	}

	return true;
}

bool FWebNativeBrowserRHIHelper::ImportAndBarrierDmaBuf(
	const FWebNativeLinuxDmaBufFrame& Frame,
	uint64& OutVkImage, uint64& OutVkMemory, void*& OutPayload,
	FIntPoint& OutRhiSize, FIntPoint& OutContentSize, bool& bOutBGRA)
{
	OutVkImage = 0;
	OutVkMemory = 0;
	OutPayload = nullptr;
	OutRhiSize = FIntPoint::ZeroValue;
	OutContentSize = FIntPoint::ZeroValue;
	bOutBGRA = true;

	if (!bVulkanInitialized)
	{
		return false;
	}

	const FIntPoint SourceImageSize = (Frame.SourceSize.X > 0 && Frame.SourceSize.Y > 0)
		? Frame.SourceSize
		: FIntPoint(0, 0);
	if (SourceImageSize.X <= 0 || SourceImageSize.Y <= 0)
	{
		return false;
	}

	// Step 1: import DMA-BUF → VkImage + VkDeviceMemory.
	VkImage ImportedImage = VK_NULL_HANDLE;
	VkDeviceMemory ImportedMemory = VK_NULL_HANDLE;
	if (!ImportDmaBufSharedImage(Frame, SourceImageSize, ImportedImage, ImportedMemory))
	{
		return false;
	}

	// Step 2: ownership transfer barrier (CEF's GPU → our VkDevice).
	if (!EnsureDmaBufAcquireBarrier(ImportedImage))
	{
		UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: DMA-BUF acquire barrier failed; sampling may read stale data."));
	}

	// Build metadata for the game-thread creation step.
	const uint32 BytesPerPixel = 4u;
	const uint32 ContentWidth  = static_cast<uint32>(SourceImageSize.X);
	const uint32 VkImageWidth  = Frame.Planes.Num() > 0
		? static_cast<uint32>(Frame.Planes[0].Stride / BytesPerPixel)
		: ContentWidth;

	FDmaBufTextureDeletionPayload* Payload = new FDmaBufTextureDeletionPayload{ ImportedImage, ImportedMemory };

	OutVkImage     = reinterpret_cast<uint64>(ImportedImage);
	OutVkMemory    = reinterpret_cast<uint64>(ImportedMemory);
	OutPayload     = Payload;
	OutRhiSize     = FIntPoint(static_cast<int32>(VkImageWidth), static_cast<int32>(SourceImageSize.Y));
	OutContentSize = FIntPoint(static_cast<int32>(ContentWidth),  static_cast<int32>(SourceImageSize.Y));
	bOutBGRA       = Frame.bBGRA;

	return true;
}

bool FWebNativeBrowserRHIHelper::WrapDmaBufAsSlateTexture(
	uint64 InVkImage, uint64 InVkMemory, void* InPayload,
	const FIntPoint& RhiSize, const FIntPoint& ContentSize, bool bBGRA,
	FSlateTexture2DRHIRef*& OutTexture, FIntPoint& OutImageSize)
{
	OutTexture = nullptr;
	OutImageSize = FIntPoint::ZeroValue;

	if (!InVkImage || !InVkMemory || !InPayload)
	{
		return false;
	}

	if (RhiSize.X <= 0 || RhiSize.Y <= 0)
	{
		return false;
	}

	// Build the external-delete callback that will destroy the Vulkan resources
	// when UE5 releases the FRHITexture (UE 5.5+).
#if WN_VULKAN_HAS_EXTERNAL_IMAGE_CALLBACK
	FVulkanRHIExternalImageDeleteCallbackInfo DeleteCallback;
	DeleteCallback.UserData = InPayload;
	DeleteCallback.Function = &FWebNativeBrowserRHIHelper::OnExternalDmaBufImageDeleted;
#endif

	IVulkanDynamicRHI* VulkanRHI = static_cast<IVulkanDynamicRHI*>(GDynamicRHI);
	if (!VulkanRHI)
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: VulkanRHI null at WrapDmaBufAsSlateTexture."));
		return false;
	}

	const EPixelFormat PixelFormat = bBGRA ? PF_B8G8R8A8 : PF_R8G8B8A8;

#if WN_VULKAN_HAS_EXTERNAL_IMAGE_CALLBACK
	const auto WrappedRef = VulkanRHI->RHICreateTexture2DFromResource(
		PixelFormat,
		static_cast<uint32>(RhiSize.X),
		static_cast<uint32>(RhiSize.Y),
		1, 1,
		reinterpret_cast<VkImage>(InVkImage),
		ETextureCreateFlags::ShaderResource,
		FClearValueBinding::Transparent,
		DeleteCallback);
#else
	const auto WrappedRef = VulkanRHI->RHICreateTexture2DFromResource(
		PixelFormat,
		static_cast<uint32>(RhiSize.X),
		static_cast<uint32>(RhiSize.Y),
		1, 1,
		reinterpret_cast<VkImage>(InVkImage),
		ETextureCreateFlags::ShaderResource,
		FClearValueBinding::Transparent);
#endif

	if (!WrappedRef.IsValid())
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: WrapDmaBufAsSlateTexture RHICreateTexture2DFromResource failed."));
		return false;
	}

	OutTexture = new FSlateTexture2DRHIRef(WrappedRef, RhiSize.X, RhiSize.Y);
	OutImageSize = RhiSize;

	static int32 WrapCount = 0;
	if (++WrapCount <= 3)
	{
		UE_LOG(LogWebNative, Display,
			TEXT("WebNativeBrowser: WrapDmaBufAsSlateTexture ok Rhi=%dx%d Content=%dx%d (bBGRA=%d)."),
			RhiSize.X, RhiSize.Y, ContentSize.X, ContentSize.Y, bBGRA ? 1 : 0);
	}

	return true;
}

bool FWebNativeBrowserRHIHelper::WrapDmaBufAsRHITexture(
	uint64 InVkImage, uint64 InVkMemory, void* InPayload,
	const FIntPoint& RhiSize, const FIntPoint& ContentSize, bool bBGRA,
	FTextureRHIRef& OutRHITexture, FIntPoint& OutImageSize)
{
	OutRHITexture = nullptr;
	OutImageSize = FIntPoint::ZeroValue;

	if (!InVkImage || !InVkMemory || !InPayload)
	{
		return false;
	}
	if (RhiSize.X <= 0 || RhiSize.Y <= 0)
	{
		return false;
	}

#if WN_VULKAN_HAS_EXTERNAL_IMAGE_CALLBACK
	FVulkanRHIExternalImageDeleteCallbackInfo DeleteCallback;
	DeleteCallback.UserData = InPayload;
	DeleteCallback.Function = &FWebNativeBrowserRHIHelper::OnExternalDmaBufImageDeleted;
#endif

	IVulkanDynamicRHI* VulkanRHI = static_cast<IVulkanDynamicRHI*>(GDynamicRHI);
	if (!VulkanRHI)
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: VulkanRHI null at WrapDmaBufAsRHITexture."));
		return false;
	}

	const EPixelFormat PixelFormat = bBGRA ? PF_B8G8R8A8 : PF_R8G8B8A8;

#if WN_VULKAN_HAS_EXTERNAL_IMAGE_CALLBACK
	OutRHITexture = VulkanRHI->RHICreateTexture2DFromResource(
		PixelFormat,
		static_cast<uint32>(RhiSize.X),
		static_cast<uint32>(RhiSize.Y),
		1, 1,
		reinterpret_cast<VkImage>(InVkImage),
		ETextureCreateFlags::ShaderResource,
		FClearValueBinding::Transparent,
		DeleteCallback);
#else
	OutRHITexture = VulkanRHI->RHICreateTexture2DFromResource(
		PixelFormat,
		static_cast<uint32>(RhiSize.X),
		static_cast<uint32>(RhiSize.Y),
		1, 1,
		reinterpret_cast<VkImage>(InVkImage),
		ETextureCreateFlags::ShaderResource,
		FClearValueBinding::Transparent);
#endif

	if (!OutRHITexture.IsValid())
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: WrapDmaBufAsRHITexture RHICreateTexture2DFromResource failed."));
		return false;
	}

	OutImageSize = RhiSize;

	static int32 WrapCount = 0;
	if (++WrapCount <= 3)
	{
		UE_LOG(LogWebNative, Display,
			TEXT("WebNativeBrowser: WrapDmaBufAsRHITexture ok Rhi=%dx%d Content=%dx%d (bBGRA=%d)."),
			RhiSize.X, RhiSize.Y, ContentSize.X, ContentSize.Y, bBGRA ? 1 : 0);
	}

	return true;
}

bool FWebNativeBrowserRHIHelper::CopyDmaBufToTexture(
	const FWebNativeLinuxDmaBufFrame& Frame,
	FSlateTexture2DRHIRef* DestTexture,
	const FIntPoint& ContentSize)
{
	if (!bVulkanInitialized || !DestTexture || !DestTexture->IsValid())
	{
		return false;
	}

	if (ContentSize.X <= 0 || ContentSize.Y <= 0)
	{
		UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: CopyDmaBufToTexture invalid ContentSize %dx%d."),
			ContentSize.X, ContentSize.Y);
		return false;
	}

	if (Frame.Planes.IsEmpty() || Frame.Planes[0].FileDescriptor < 0)
	{
		UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: CopyDmaBufToTexture invalid DMA-BUF fd."));
		return false;
	}

	// ============================================================================
	// Plan C: mmap + RHILockTexture2D (CPUWritable texture, no staging buffer)
	//
	// Plan B used RHIUpdateTexture2D which internally allocates a staging buffer
	// via FStagingManager. UE's staging buffer pool grows but never shrinks,
	// causing ~10KB/frame RSS growth (7GB+ over 24h).
	//
	// Plan C uses a CPUWritable texture so we can LockTexture2D and write
	// directly into the texture's mapped memory. No staging buffer, no
	// FStagingManager, no FDeviceMemoryManager page allocation.
	//
	// Cost: ~1-2ms per frame (mmap + memcpy 15MB + Lock/Unlock).
	// Memory: stable — texture memory is fixed-size, no pool growth.
	// ============================================================================

	const FWebNativeLinuxDmaBufPlane& Plane = Frame.Planes[0];
	const int32 BytesPerPixel = 4;
	const int32 SrcRowPitch = Plane.Stride;
	const int32 DstRowPitch = ContentSize.X * BytesPerPixel;
	const int32 TotalSize = DstRowPitch * ContentSize.Y;

	// mmap the DMA-BUF fd
	void* MappedPtr = mmap(nullptr, Plane.Size, PROT_READ, MAP_SHARED, Plane.FileDescriptor, Plane.Offset);
	if (MappedPtr == MAP_FAILED)
	{
		static int32 MmapFailCount = 0;
		if ((++MmapFailCount) % 60 == 1)
		{
			UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: mmap DMA-BUF failed (fd=%d, size=%d, errno=%d)."),
				Plane.FileDescriptor, Plane.Size, errno);
		}
		return false;
	}

	FTextureRHIRef DestRHIRef = DestTexture->GetRHIRef();
	if (!DestRHIRef.IsValid())
	{
		munmap(MappedPtr, Plane.Size);
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: DestTexture RHI ref invalid in CopyDmaBufToTexture."));
		return false;
	}

	// Upload via RHILockTexture2D — write directly into texture memory.
	// No staging buffer needed, no FStagingManager involvement.
	ENQUEUE_RENDER_COMMAND(WebNativeBrowserDmaBufUpload)(
		[DestRHIRef, MappedPtr, ContentSize, SrcRowPitch, DstRowPitch, TotalSize, PlaneSize = Plane.Size](FRHICommandListImmediate& RHICmdList)
		{
			uint32 LockedRowPitch = 0;
			void* LockedData = RHICmdList.LockTexture2D(DestRHIRef.GetReference(), 0, RLM_WriteOnly, LockedRowPitch, false);

			if (LockedData && LockedRowPitch > 0)
			{
				const uint8* SrcRow = static_cast<const uint8*>(MappedPtr);
				uint8* DstRow = static_cast<uint8*>(LockedData);

				if (SrcRowPitch == static_cast<int32>(LockedRowPitch))
				{
					// Source and destination row pitches match — single memcpy
					FMemory::Memcpy(DstRow, SrcRow, static_cast<SIZE_T>(LockedRowPitch) * ContentSize.Y);
				}
				else
				{
					// Row by row copy, handling pitch differences
					const int32 CopyRowBytes = FMath::Min(static_cast<int32>(LockedRowPitch), DstRowPitch);
					for (int32 Y = 0; Y < ContentSize.Y; ++Y)
					{
						FMemory::Memcpy(DstRow, SrcRow, CopyRowBytes);
						SrcRow += SrcRowPitch;
						DstRow += LockedRowPitch;
					}
				}

				RHICmdList.UnlockTexture2D(DestRHIRef.GetReference(), 0, false);
			}
			else
			{
				UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: RHILockTexture2D failed in CopyDmaBufToTexture."));
			}

			munmap(MappedPtr, PlaneSize);
		});

	// Diagnostic log (first 3 frames only).
	static int32 CopyCount = 0;
	if (++CopyCount <= 3)
	{
		UE_LOG(LogWebNative, Display,
			TEXT("WebNativeBrowser: CopyDmaBufToTexture #%d %dx%d (mmap+LockTexture2D, stride=%d, size=%d)."),
			CopyCount, ContentSize.X, ContentSize.Y, SrcRowPitch, TotalSize);
	}

	return true;
}

bool FWebNativeBrowserRHIHelper::CreateHostVisibleTexture(const FIntPoint& TextureSize, FSlateTexture2DRHIRef*& OutTexture)
{
	OutTexture = nullptr;

	if (!bVulkanInitialized || TextureSize.X <= 0 || TextureSize.Y <= 0)
	{
		return false;
	}

	IVulkanDynamicRHI* VulkanRHI = static_cast<IVulkanDynamicRHI*>(GDynamicRHI);
	if (!VulkanRHI || VulkanDevice == VK_NULL_HANDLE)
	{
		return false;
	}

	// Create a LINEAR-tiling VkImage with HOST_VISIBLE|HOST_COHERENT memory.
	// LINEAR tiling is required because:
	//   1. OPTIMAL tiling does not allow vkMapMemory on the image's memory
	//      (NVIDIA/AMD disallow mapping OPTIMAL images on most memory types).
	//   2. LINEAR images support direct host writes via vkMapMemory, which is
	//      exactly what we need to bypass UE's FStagingManager.
	//
	// We use VK_IMAGE_LAYOUT_GENERAL as the initial layout because:
	//   - The texture will be sampled by Slate (SHADER_READ_ONLY equivalent).
	//   - LINEAR images only support GENERAL layout on most implementations.
	//   - UE's RHI tracks the wrapped texture as SRVGraphics; the GENERAL
	//     layout is compatible with shader reads on LINEAR images.
	VkImageCreateInfo ImageInfo = {};
	ImageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	ImageInfo.imageType = VK_IMAGE_TYPE_2D;
	ImageInfo.format = VK_FORMAT_B8G8R8A8_UNORM;
	ImageInfo.extent = { static_cast<uint32_t>(TextureSize.X), static_cast<uint32_t>(TextureSize.Y), 1 };
	ImageInfo.mipLevels = 1;
	ImageInfo.arrayLayers = 1;
	ImageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
	ImageInfo.tiling = VK_IMAGE_TILING_LINEAR;
	ImageInfo.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	ImageInfo.initialLayout = VK_IMAGE_LAYOUT_GENERAL;
	ImageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	ImageInfo.queueFamilyIndexCount = 1;
	ImageInfo.pQueueFamilyIndices = &VulkanQueueFamilyIndex;

	VkImage NewImage = VK_NULL_HANDLE;
	VkResult ImageResult = vkCreateImage(VulkanDevice, &ImageInfo, nullptr, &NewImage);
	if (ImageResult != VK_SUCCESS)
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: CreateHostVisibleTexture vkCreateImage failed (VkResult=%d, %dx%d)."),
			static_cast<int32>(ImageResult), TextureSize.X, TextureSize.Y);
		return false;
	}

	// Get memory requirements and find a HOST_VISIBLE|HOST_COHERENT memory type.
	VkMemoryRequirements MemReqs;
	vkGetImageMemoryRequirements(VulkanDevice, NewImage, &MemReqs);

	VkPhysicalDeviceMemoryProperties MemProps = {};
	if (!vkGetPhysicalDeviceMemoryProperties)
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: vkGetPhysicalDeviceMemoryProperties not loaded."));
		vkDestroyImage(VulkanDevice, NewImage, nullptr);
		return false;
	}
	vkGetPhysicalDeviceMemoryProperties(VulkanPhysicalDevice, &MemProps);

	const VkMemoryPropertyFlags RequiredFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
	uint32_t MemoryTypeIndex = UINT32_MAX;
	for (uint32_t i = 0; i < MemProps.memoryTypeCount; ++i)
	{
		if ((MemReqs.memoryTypeBits & (1u << i))
			&& (MemProps.memoryTypes[i].propertyFlags & RequiredFlags) == RequiredFlags)
		{
			MemoryTypeIndex = i;
			break;
		}
	}

	if (MemoryTypeIndex == UINT32_MAX)
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: CreateHostVisibleTexture no HOST_VISIBLE|HOST_COHERENT memory type found."));
		vkDestroyImage(VulkanDevice, NewImage, nullptr);
		return false;
	}

	VkMemoryAllocateInfo AllocInfo = {};
	AllocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	AllocInfo.allocationSize = MemReqs.size;
	AllocInfo.memoryTypeIndex = MemoryTypeIndex;

	VkDeviceMemory NewMemory = VK_NULL_HANDLE;
	VkResult AllocResult = vkAllocateMemory(VulkanDevice, &AllocInfo, nullptr, &NewMemory);
	if (AllocResult != VK_SUCCESS)
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: CreateHostVisibleTexture vkAllocateMemory failed (VkResult=%d, size=%llu)."),
			static_cast<int32>(AllocResult), static_cast<unsigned long long>(MemReqs.size));
		vkDestroyImage(VulkanDevice, NewImage, nullptr);
		return false;
	}

	if (vkBindImageMemory(VulkanDevice, NewImage, NewMemory, 0) != VK_SUCCESS)
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: CreateHostVisibleTexture vkBindImageMemory failed."));
		vkFreeMemory(VulkanDevice, NewMemory, nullptr);
		vkDestroyImage(VulkanDevice, NewImage, nullptr);
		return false;
	}

	// Get the row pitch for the LINEAR image so we know how to lay out rows
	// when memcpy'ing from the DMA-BUF (which has its own stride).
	VkSubresourceLayout Layout = {};
	VkImageSubresource Subres = {};
	Subres.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	Subres.mipLevel = 0;
	Subres.arrayLayer = 0;
	if (GvkGetImageSubresourceLayout)
	{
		GvkGetImageSubresourceLayout(VulkanDevice, NewImage, &Subres, &Layout);
	}
	else
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: vkGetImageSubresourceLayout not loaded."));
		vkFreeMemory(VulkanDevice, NewMemory, nullptr);
		vkDestroyImage(VulkanDevice, NewImage, nullptr);
		return false;
	}

	// Map the memory persistently. HOST_COHERENT memory does not require
	// explicit flush/invalidate — host writes are automatically visible
	// to device reads. The mapping stays open until the texture is released.
	void* MappedPtr = nullptr;
	VkResult MapResult = vkMapMemory(VulkanDevice, NewMemory, 0, VK_WHOLE_SIZE, 0, &MappedPtr);
	if (MapResult != VK_SUCCESS || !MappedPtr)
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: CreateHostVisibleTexture vkMapMemory failed (VkResult=%d)."),
			static_cast<int32>(MapResult));
		vkFreeMemory(VulkanDevice, NewMemory, nullptr);
		vkDestroyImage(VulkanDevice, NewImage, nullptr);
		return false;
	}

	// Zero the mapped memory so the first frame doesn't sample uninitialized
	// data if Slate composites before the first UploadDmaBufToHostImage call.
	FMemory::Memzero(MappedPtr, static_cast<SIZE_T>(Layout.size));

	// Build the external-delete callback so UE5 destroys our VkImage/VkDeviceMemory
	// when the FRHITexture wrapper is released.  The payload is heap-allocated
	// and owned by the callback.
	struct FHostImageDeletePayload
	{
		VkImage Image;
		VkDeviceMemory Memory;
		void* MappedPtr;
	};
	FHostImageDeletePayload* Payload = new FHostImageDeletePayload{ NewImage, NewMemory, MappedPtr };

#if WN_VULKAN_HAS_EXTERNAL_IMAGE_CALLBACK
	FVulkanRHIExternalImageDeleteCallbackInfo DeleteCallback;
	DeleteCallback.UserData = Payload;
	DeleteCallback.Function = [](void* UserData)
	{
		FHostImageDeletePayload* P = static_cast<FHostImageDeletePayload*>(UserData);
		if (!P) return;
		// Unmap before freeing memory.
		VkDevice Dev = (GDynamicRHI != nullptr)
			? static_cast<IVulkanDynamicRHI*>(GDynamicRHI)->RHIGetVkDevice()
			: VK_NULL_HANDLE;
		if (Dev != VK_NULL_HANDLE)
		{
			if (P->MappedPtr)
			{
				// vkUnmapMemory is loaded into GvkUnmapMemory via the function-pointer shim.
				GvkUnmapMemory(Dev, P->Memory);
			}
			if (P->Memory != VK_NULL_HANDLE) GvkFreeMemory(Dev, P->Memory, nullptr);
			if (P->Image != VK_NULL_HANDLE)  GvkDestroyImage(Dev, P->Image, nullptr);
		}
		delete P;
	};
#endif

	const auto WrappedRef =
#if WN_VULKAN_HAS_EXTERNAL_IMAGE_CALLBACK
		VulkanRHI->RHICreateTexture2DFromResource(
			PF_B8G8R8A8,
			static_cast<uint32_t>(TextureSize.X),
			static_cast<uint32_t>(TextureSize.Y),
			/*NumMips=*/1,
			/*NumSamples=*/1,
			NewImage,
			ETextureCreateFlags::ShaderResource | ETextureCreateFlags::SRGB,
			FClearValueBinding::Transparent,
			DeleteCallback);
#else
		VulkanRHI->RHICreateTexture2DFromResource(
			PF_B8G8R8A8,
			static_cast<uint32_t>(TextureSize.X),
			static_cast<uint32_t>(TextureSize.Y),
			/*NumMips=*/1,
			/*NumSamples=*/1,
			NewImage,
			ETextureCreateFlags::ShaderResource | ETextureCreateFlags::SRGB,
			FClearValueBinding::Transparent);
#endif

	if (!WrappedRef.IsValid())
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: CreateHostVisibleTexture RHICreateTexture2DFromResource failed."));
		vkUnmapMemory(VulkanDevice, NewMemory); // unmap before free
		vkFreeMemory(VulkanDevice, NewMemory, nullptr);
		vkDestroyImage(VulkanDevice, NewImage, nullptr);
		delete Payload;
		return false;
	}

	// Wrap the FRHITexture in a FSlateTexture2DRHIRef so Slate can sample it.
	// The constructor that takes an FTextureRHIRef does NOT recreate the
	// texture — it just holds the ref. ReleaseRHI will SafeRelease it, which
	// triggers our ExternalDeleteCallback.
	OutTexture = new FSlateTexture2DRHIRef(WrappedRef, TextureSize.X, TextureSize.Y);

	// Cache the mapped pointer so UploadDmaBufToHostImage can write directly.
	{
		FScopeLock Lock(&HostMappedTexturesLock);
		FHostMappedTexture& Entry = HostMappedTextures.Add(OutTexture);
		Entry.Image = NewImage;
		Entry.Memory = NewMemory;
		Entry.MappedPtr = MappedPtr;
		Entry.MappedSize = Layout.size;
		Entry.RowPitch = Layout.rowPitch;
		Entry.Size = TextureSize;
	}

	UE_LOG(LogWebNative, Display,
		TEXT("WebNativeBrowser: CreateHostVisibleTexture %dx%d ok (rowPitch=%llu, memSize=%llu, memType=%u)."),
		TextureSize.X, TextureSize.Y,
		static_cast<unsigned long long>(Layout.rowPitch),
		static_cast<unsigned long long>(Layout.size),
		MemoryTypeIndex);

	return true;
}

bool FWebNativeBrowserRHIHelper::UploadDmaBufToHostImage(
	const FWebNativeLinuxDmaBufFrame& Frame,
	FSlateTexture2DRHIRef* DestTexture,
	const FIntPoint& ContentSize)
{
	if (!bVulkanInitialized || !DestTexture || ContentSize.X <= 0 || ContentSize.Y <= 0)
	{
		return false;
	}

	if (Frame.Planes.IsEmpty() || Frame.Planes[0].FileDescriptor < 0)
	{
		return false;
	}

	// Look up the pre-mapped pointer for this texture.
	FHostMappedTexture* Entry = nullptr;
	{
		FScopeLock Lock(&HostMappedTexturesLock);
		Entry = HostMappedTextures.Find(DestTexture);
	}
	if (!Entry || !Entry->MappedPtr)
	{
		UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: UploadDmaBufToHostImage no mapped pointer for texture."));
		return false;
	}

	const FWebNativeLinuxDmaBufPlane& Plane = Frame.Planes[0];

	// mmap the DMA-BUF fd so we can read CEF's frame content.
	void* MappedPtr = mmap(nullptr, Plane.Size, PROT_READ, MAP_SHARED, Plane.FileDescriptor, Plane.Offset);
	if (MappedPtr == MAP_FAILED)
	{
		static int32 MmapFailCount = 0;
		if ((++MmapFailCount) % 60 == 1)
		{
			UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: UploadDmaBufToHostImage mmap failed (fd=%d, size=%d, errno=%d)."),
				Plane.FileDescriptor, Plane.Size, errno);
		}
		return false;
	}

	// Copy rows from the DMA-BUF into the persistent HOST_VISIBLE VkImage memory.
	// The DMA-BUF has its own stride (Plane.Stride, typically aligned to 256
	// bytes), and the VkImage has its own row pitch (Entry->RowPitch, from
	// vkGetImageSubresourceLayout). We copy ContentSize.X pixels per row,
	// discarding stride padding on both sides.
	const int32 BytesPerPixel = 4;
	const int32 CopyRowBytes = ContentSize.X * BytesPerPixel;
	const uint8* SrcRow = static_cast<const uint8*>(MappedPtr);
	uint8* DstRow = static_cast<uint8*>(Entry->MappedPtr);

	if (static_cast<VkDeviceSize>(Plane.Stride) == Entry->RowPitch
		&& CopyRowBytes == static_cast<int32>(Entry->RowPitch))
	{
		// Source and destination row pitches match exactly — single memcpy.
		FMemory::Memcpy(DstRow, SrcRow, static_cast<SIZE_T>(Entry->RowPitch) * ContentSize.Y);
	}
	else
	{
		// Row-by-row copy, clipping to content width.
		for (int32 Y = 0; Y < ContentSize.Y; ++Y)
		{
			FMemory::Memcpy(DstRow, SrcRow, CopyRowBytes);
			SrcRow += Plane.Stride;
			DstRow += Entry->RowPitch;
		}
	}

	// Unmap the DMA-BUF. The VkImage memory mapping is persistent and
	// stays open — no vkUnmapMemory here.
	munmap(MappedPtr, Plane.Size);

	// HOST_COHERENT memory does not require vkFlushMappedMemoryRanges — host
	// writes are automatically visible to device reads. This is guaranteed
	// by the Vulkan spec for VK_MEMORY_PROPERTY_HOST_COHERENT_BIT memory.

	static int32 UploadCount = 0;
	if (++UploadCount <= 3)
	{
		UE_LOG(LogWebNative, Display,
			TEXT("WebNativeBrowser: UploadDmaBufToHostImage #%d %dx%d (mmap+vkMapMemory, srcStride=%d, dstRowPitch=%llu)."),
			UploadCount, ContentSize.X, ContentSize.Y, Plane.Stride,
			static_cast<unsigned long long>(Entry->RowPitch));
	}

	return true;
}

void FWebNativeBrowserRHIHelper::ProcessAsyncDmaBufCleanup()
{
	if (!bVulkanInitialized || VulkanDevice == VK_NULL_HANDLE)
	{
		return;
	}

	FScopeLock Lock(&PendingDmaBufCleanupLock);

	// Iterate backwards for safe RemoveAtSwap.
	for (int32 i = PendingDmaBufCleanups.Num() - 1; i >= 0; --i)
	{
		FPendingDmaBufCleanup* Entry = PendingDmaBufCleanups[i];
		const VkResult Result = vkGetFenceStatus(VulkanDevice, Entry->Fence);

		if (Result == VK_SUCCESS)
		{
			// GPU copy complete — safe to destroy resources.
			vkDestroyFence(VulkanDevice, Entry->Fence, nullptr);
			FreeVulkanCommandBuffer(Entry->CmdBuf);
			if (Entry->SrcImage != VK_NULL_HANDLE)
			{
				vkDestroyImage(VulkanDevice, Entry->SrcImage, nullptr);
			}
			if (Entry->SrcMemory != VK_NULL_HANDLE)
			{
				vkFreeMemory(VulkanDevice, Entry->SrcMemory, nullptr);
			}

			PendingDmaBufCleanups.RemoveAtSwap(i);
			delete Entry;
		}
		else if (Result == VK_NOT_READY)
		{
			// Still in-flight — skip, poll again next Tick.
		}
		else
		{
			// Unexpected error (VK_ERROR_DEVICE_LOST, etc.)
			UE_LOG(LogWebNative, Warning,
				TEXT("WebNativeBrowser: vkGetFenceStatus error %d during async DMA-BUF cleanup (%dx%d)."),
				static_cast<int32>(Result), Entry->ContentSize.X, Entry->ContentSize.Y);

			vkDestroyFence(VulkanDevice, Entry->Fence, nullptr);
			FreeVulkanCommandBuffer(Entry->CmdBuf);
			if (Entry->SrcImage != VK_NULL_HANDLE)
			{
				vkDestroyImage(VulkanDevice, Entry->SrcImage, nullptr);
			}
			if (Entry->SrcMemory != VK_NULL_HANDLE)
			{
				vkFreeMemory(VulkanDevice, Entry->SrcMemory, nullptr);
			}

			PendingDmaBufCleanups.RemoveAtSwap(i);
			delete Entry;
		}
	}

	// Diagnostic: log pending count every 500 frames.
	static int32 CleanupTickCounter = 0;
	if (++CleanupTickCounter % 500 == 0 && PendingDmaBufCleanups.Num() > 0)
	{
		UE_LOG(LogWebNative, Display,
			TEXT("WebNativeBrowser: DMA-BUF cleanup pending=%d (tick=%d)."),
			PendingDmaBufCleanups.Num(), CleanupTickCounter);
	}

	// Safety cap: if the queue grows beyond 16 entries (should never happen
	// under normal operation — a GPU copy takes microseconds, Tick polls
	// every 16 ms), do a blocking wait on the oldest entry to drain.
	constexpr int32 MaxPendingCleanups = 16;
	if (PendingDmaBufCleanups.Num() >= MaxPendingCleanups)
	{
		UE_LOG(LogWebNative, Warning,
			TEXT("WebNativeBrowser: DMA-BUF async cleanup queue overflow (%d entries). Blocking on oldest fence."),
			PendingDmaBufCleanups.Num());

		FPendingDmaBufCleanup* Oldest = PendingDmaBufCleanups[0];
		const VkResult WaitResult = vkWaitForFences(VulkanDevice, 1, &Oldest->Fence, VK_TRUE, 100000000ULL); // 100ms
		if (WaitResult == VK_SUCCESS)
		{
			vkDestroyFence(VulkanDevice, Oldest->Fence, nullptr);
			FreeVulkanCommandBuffer(Oldest->CmdBuf);
			if (Oldest->SrcImage != VK_NULL_HANDLE) vkDestroyImage(VulkanDevice, Oldest->SrcImage, nullptr);
			if (Oldest->SrcMemory != VK_NULL_HANDLE) vkFreeMemory(VulkanDevice, Oldest->SrcMemory, nullptr);
			PendingDmaBufCleanups.RemoveAt(0);
			delete Oldest;
		}
		else if (WaitResult == VK_TIMEOUT)
		{
			// The submission is still using these resources. Keep them queued and
			// retry on a later tick; freeing here caused intermittent device loss.
			UE_LOG(LogWebNative, Warning,
				TEXT("WebNativeBrowser: DMA-BUF cleanup fence still pending after 100ms; retaining resources."));
		}
		else
		{
			UE_LOG(LogWebNative, Error,
				TEXT("WebNativeBrowser: vkWaitForFences failed %d during async cleanup safety drain."),
				static_cast<int32>(WaitResult));
		}
	}
}
#endif // PLATFORM_LINUX && WN_USE_VULKAN_DMABUF

#if PLATFORM_WINDOWS
// D3D12 alpha readback through UE's RHI.  The readback texture is only as large
// as the requested hit-test block (at most 16x16), and both GPU and render-thread
// waits are bounded.
#if 0 // Replaced below by the non-blocking single-slot state machine.
bool FWebNativeBrowserRHIHelper::ReadTextureAlphaD3D12LegacyDisabled(FSlateTexture2DRHIRef* SlateTexture, int32 X, int32 Y, int32 SampleBlockSize, uint8& OutMaxAlpha, bool bBlocking)
{
	// The per-frame hover prefetch is explicitly non-blocking. Until this path
	// has a persistent asynchronous readback slot, do not enqueue a synchronous
	// GPU/RenderThread round-trip for it. Mouse-down/touch-down callers request
	// an accurate bounded readback by passing bBlocking=true.
	if (!bBlocking)
	{
		return false;
	}

	if (bD3DDeviceRemoved.Load()
		|| GWebNativeD3D12AlphaReadbackDisabled.Load()
		|| GWebNativeD3D12SubmissionPoisoned.Load())
	{
		return false;
	}

	auto TextureRef = SlateTexture->GetRHIRef();
	if (!TextureRef.IsValid())
	{
		return false;
	}

	const FIntVector SourceSize = TextureRef->GetSizeXYZ();
	const int32 SrcWidth = SourceSize.X;
	const int32 SrcHeight = SourceSize.Y;
	if (SrcWidth <= 0 || SrcHeight <= 0)
	{
		return false;
	}

	const int32 BlockSize = FMath::Clamp(SampleBlockSize, 1, 16);
	const int32 HalfBlock = BlockSize / 2;
	const int32 Left = FMath::Clamp(X - HalfBlock, 0, SrcWidth - 1);
	const int32 Top = FMath::Clamp(Y - HalfBlock, 0, SrcHeight - 1);
	const int32 Right = FMath::Clamp(Left + BlockSize, Left + 1, SrcWidth);
	const int32 Bottom = FMath::Clamp(Top + BlockSize, Top + 1, SrcHeight);
	const int32 RegionWidth = Right - Left;
	const int32 RegionHeight = Bottom - Top;
	if (RegionWidth <= 0 || RegionHeight <= 0)
	{
		return false;
	}

	const double CopyDeadlineSeconds = FPlatformTime::Seconds() + GWebNativeD3D12AlphaTimeoutSeconds;
	if (!TryAcquireD3D12AlphaSlot(CopyDeadlineSeconds))
	{
		GWebNativeD3D12AlphaReadbackDisabled.Store(true);
		return false;
	}
	FWebNativeAcquiredCriticalSection AlphaSlotGuard(GWebNativeD3D12AlphaSerial);

	if (GWebNativeD3D12SubmissionPoisoned.Load()
		|| GWebNativeD3D12AlphaReadbackDisabled.Load())
	{
		return false;
	}

	TSharedRef<FWebNativeD3D12AlphaSubmission, ESPMode::ThreadSafe> Submission =
		MakeShared<FWebNativeD3D12AlphaSubmission, ESPMode::ThreadSafe>();
	Submission->SourceTexture = TextureRef;
	Submission->RegionWidth = RegionWidth;
	Submission->RegionHeight = RegionHeight;

	ENQUEUE_RENDER_COMMAND(WebNativeBrowserD3D12AlphaCopy)(
		[Submission, Left, Top](FRHICommandListImmediate& RHICmdList)
		{
			{
				FScopeLock StateGuard(&Submission->Lock);
				if (Submission->Phase == EWebNativeD3D12SubmissionPhase::Cancelled)
				{
					return;
				}
				Submission->Phase = EWebNativeD3D12SubmissionPhase::Recording;
			}

			const FRHITextureCreateDesc ReadbackDesc = FRHITextureCreateDesc::Create2D(
				TEXT("WebNativeBrowserAlphaReadback"),
				Submission->RegionWidth,
				Submission->RegionHeight,
				Submission->SourceTexture->GetFormat())
				.SetFlags(ETextureCreateFlags::CPUReadback | ETextureCreateFlags::HideInVisualizeTexture)
				.SetInitialState(ERHIAccess::CopyDest);
			FTextureRHIRef ReadbackTexture = RHICreateTexture(ReadbackDesc);
			FGPUFenceRHIRef ReadbackFence = RHICreateGPUFence(TEXT("WebNativeBrowserD3D12AlphaFence"));
			if (!ReadbackTexture.IsValid() || !ReadbackFence.IsValid())
			{
				FScopeLock StateGuard(&Submission->Lock);
				Submission->Phase = EWebNativeD3D12SubmissionPhase::Failed;
				return;
			}

			{
				FScopeLock StateGuard(&Submission->Lock);
				Submission->ReadbackTexture = ReadbackTexture;
				Submission->Fence = ReadbackFence;
			}

			FRHICopyTextureInfo CopyInfo;
			CopyInfo.SourcePosition = FIntVector(Left, Top, 0);
			CopyInfo.DestPosition = FIntVector::ZeroValue;
			CopyInfo.Size = FIntVector(Submission->RegionWidth, Submission->RegionHeight, 1);
			RHICmdList.CopyTexture(
				Submission->SourceTexture.GetReference(),
				ReadbackTexture.GetReference(),
				CopyInfo);
			RHICmdList.WriteGPUFence(ReadbackFence);
			RHICmdList.ImmediateFlush(EImmediateFlushType::DispatchToRHIThread);

			FScopeLock StateGuard(&Submission->Lock);
			Submission->Phase = EWebNativeD3D12SubmissionPhase::Submitted;
		});

	bool bCopyReady = false;
	while (FPlatformTime::Seconds() < CopyDeadlineSeconds)
	{
		EWebNativeD3D12SubmissionPhase Phase;
		FGPUFenceRHIRef Fence;
		{
			FScopeLock StateGuard(&Submission->Lock);
			Phase = Submission->Phase;
			Fence = Submission->Fence;
		}

		if (Phase == EWebNativeD3D12SubmissionPhase::Failed
			|| Phase == EWebNativeD3D12SubmissionPhase::Cancelled)
		{
			GWebNativeD3D12AlphaReadbackDisabled.Store(true);
			return false;
		}
		if (Phase == EWebNativeD3D12SubmissionPhase::Submitted && IsD3D12FenceComplete(Fence))
		{
			bCopyReady = true;
			break;
		}

		FPlatformProcess::SleepNoStats(GWebNativeD3D12WaitSleepSeconds);
	}

	if (!bCopyReady)
	{
		bool bCancelledBeforeRecording = false;
		{
			FScopeLock StateGuard(&Submission->Lock);
			if (Submission->Phase == EWebNativeD3D12SubmissionPhase::Pending)
			{
				Submission->Phase = EWebNativeD3D12SubmissionPhase::Cancelled;
				bCancelledBeforeRecording = true;
			}
		}

		if (!bCancelledBeforeRecording)
		{
			QuarantineD3D12AlphaSubmission(Submission);
			PoisonD3D12Submissions(TEXT("D3D12 alpha readback GPU fence timed out"));
			bD3DDeviceRemoved.Store(true);
		}
		GWebNativeD3D12AlphaReadbackDisabled.Store(true);
		return false;
	}

	{
		FScopeLock StateGuard(&Submission->Lock);
		Submission->Phase = EWebNativeD3D12SubmissionPhase::Recording;
	}

	ENQUEUE_RENDER_COMMAND(WebNativeBrowserD3D12AlphaMap)(
		[Submission](FRHICommandListImmediate& RHICmdList)
		{
			void* MappedData = nullptr;
			int32 MappedRowPitchPixels = 0;
			int32 MappedHeight = 0;
			RHICmdList.Transition(FRHITransitionInfo(
				Submission->ReadbackTexture.GetReference(),
				ERHIAccess::CopyDest,
				ERHIAccess::CPURead));
			RHICmdList.MapStagingSurface(
				Submission->ReadbackTexture.GetReference(),
				Submission->Fence.GetReference(),
				MappedData,
				MappedRowPitchPixels,
				MappedHeight);

			const bool bHasMappedData = MappedData != nullptr;
			const bool bMapped = bHasMappedData
				&& MappedRowPitchPixels >= Submission->RegionWidth
				&& MappedHeight >= Submission->RegionHeight;
			uint8 MaxAlpha = 0;
			if (bMapped)
			{
				const uint8* MappedBytes = static_cast<const uint8*>(MappedData);
				const int32 RowPitchBytes = MappedRowPitchPixels * 4;
				for (int32 Row = 0; Row < Submission->RegionHeight; ++Row)
				{
					const uint8* RowData = MappedBytes + Row * RowPitchBytes;
					for (int32 Col = 0; Col < Submission->RegionWidth; ++Col)
					{
						MaxAlpha = FMath::Max(MaxAlpha, RowData[Col * 4 + 3]);
					}
				}
			}
			if (bHasMappedData)
			{
				RHICmdList.UnmapStagingSurface(Submission->ReadbackTexture.GetReference());
			}
			RHICmdList.Transition(FRHITransitionInfo(
				Submission->ReadbackTexture.GetReference(),
				ERHIAccess::CPURead,
				ERHIAccess::CopyDest));

			FScopeLock StateGuard(&Submission->Lock);
			Submission->MaxAlpha = MaxAlpha;
			Submission->Phase = bMapped
				? EWebNativeD3D12SubmissionPhase::Complete
				: EWebNativeD3D12SubmissionPhase::Failed;
		});

	const double MapDeadlineSeconds = FPlatformTime::Seconds() + GWebNativeD3D12AlphaTimeoutSeconds;
	while (FPlatformTime::Seconds() < MapDeadlineSeconds)
	{
		EWebNativeD3D12SubmissionPhase Phase;
		uint8 MaxAlpha;
		{
			FScopeLock StateGuard(&Submission->Lock);
			Phase = Submission->Phase;
			MaxAlpha = Submission->MaxAlpha;
		}

		if (Phase == EWebNativeD3D12SubmissionPhase::Complete)
		{
			OutMaxAlpha = MaxAlpha;
			return true;
		}
		if (Phase == EWebNativeD3D12SubmissionPhase::Failed)
		{
			GWebNativeD3D12AlphaReadbackDisabled.Store(true);
			return false;
		}

		FPlatformProcess::SleepNoStats(GWebNativeD3D12WaitSleepSeconds);
	}

	// The GPU copy completed, so a delayed render-thread map is safe to finish
	// later. Keep this single submission alive and disable further alpha
	// readbacks so a blocked render thread cannot accumulate more work.
	QuarantineD3D12AlphaSubmission(Submission);
	GWebNativeD3D12AlphaReadbackDisabled.Store(true);
	return false;
}
#endif

EWebNativeAlphaTileRequestResult FWebNativeBrowserRHIHelper::RequestTextureAlphaTileD3D12(
	FSlateTexture2DRHIRef* SlateTexture,
	const FIntPoint& TileOrigin,
	uint64 RequestId)
{
	if (!SlateTexture || RequestId == 0 || bD3DDeviceRemoved.Load()
		|| GWebNativeD3D12SubmissionPoisoned.Load()
		|| GWebNativeD3D12AlphaReadbackDisabled.Load())
	{
		return EWebNativeAlphaTileRequestResult::Failed;
	}

	auto TextureRef = SlateTexture->GetRHIRef();
	if (!TextureRef.IsValid())
	{
		return EWebNativeAlphaTileRequestResult::Failed;
	}

	const FIntVector SourceSize = TextureRef->GetSizeXYZ();
	if (SourceSize.X <= 0 || SourceSize.Y <= 0)
	{
		return EWebNativeAlphaTileRequestResult::Failed;
	}

	const FIntPoint Origin(
		FMath::Clamp(TileOrigin.X, 0, SourceSize.X - 1),
		FMath::Clamp(TileOrigin.Y, 0, SourceSize.Y - 1));
	const FIntPoint RegionSize(
		FMath::Min(FWebNativeAlphaTileResult::TileEdge, SourceSize.X - Origin.X),
		FMath::Min(FWebNativeAlphaTileResult::TileEdge, SourceSize.Y - Origin.Y));
	if (RegionSize.X <= 0 || RegionSize.Y <= 0)
	{
		return EWebNativeAlphaTileRequestResult::Failed;
	}

	if (!D3D12AlphaSubmission.IsValid())
	{
		D3D12AlphaSubmission = MakeShared<FWebNativeD3D12AlphaSubmission, ESPMode::ThreadSafe>();
	}

	const TSharedPtr<FWebNativeD3D12AlphaSubmission, ESPMode::ThreadSafe> Submission = D3D12AlphaSubmission;
	{
		FScopeLock StateGuard(&Submission->Lock);
		if (Submission->Phase != EWebNativeD3D12SubmissionPhase::Idle)
		{
			return EWebNativeAlphaTileRequestResult::Busy;
		}

		Submission->Phase = EWebNativeD3D12SubmissionPhase::Pending;
		Submission->SourceTexture = TextureRef;
		Submission->Origin = Origin;
		Submission->RegionWidth = RegionSize.X;
		Submission->RegionHeight = RegionSize.Y;
		Submission->RequestId = RequestId;
		Submission->bMapQueued = false;
		Submission->StageStartSeconds = FPlatformTime::Seconds();
		FMemory::Memzero(Submission->Alpha, sizeof(Submission->Alpha));
	}

	ENQUEUE_RENDER_COMMAND(WebNativeBrowserD3D12AlphaTileCopy)(
		[Submission](FRHICommandListImmediate& RHICmdList)
		{
			{
				FScopeLock StateGuard(&Submission->Lock);
				if (Submission->Phase == EWebNativeD3D12SubmissionPhase::Cancelled)
				{
					return;
				}
				if (Submission->Phase != EWebNativeD3D12SubmissionPhase::Pending)
				{
					return;
				}
				Submission->Phase = EWebNativeD3D12SubmissionPhase::Recording;
				Submission->StageStartSeconds = FPlatformTime::Seconds();
			}

			FTextureRHIRef ReadbackTexture = Submission->ReadbackTexture;
			const FIntVector ExistingSize = ReadbackTexture.IsValid()
				? ReadbackTexture->GetSizeXYZ()
				: FIntVector::ZeroValue;
			if (!ReadbackTexture.IsValid()
				|| ExistingSize.X != FWebNativeAlphaTileResult::TileEdge
				|| ExistingSize.Y != FWebNativeAlphaTileResult::TileEdge
				|| ReadbackTexture->GetFormat() != Submission->SourceTexture->GetFormat())
			{
				const FRHITextureCreateDesc ReadbackDesc = FRHITextureCreateDesc::Create2D(
					TEXT("WebNativeBrowserAlphaTileReadback"),
					FWebNativeAlphaTileResult::TileEdge,
					FWebNativeAlphaTileResult::TileEdge,
					Submission->SourceTexture->GetFormat())
					.SetFlags(ETextureCreateFlags::CPUReadback | ETextureCreateFlags::HideInVisualizeTexture)
					.SetInitialState(ERHIAccess::CopyDest);
				ReadbackTexture = RHICreateTexture(ReadbackDesc);
			}

			FGPUFenceRHIRef ReadbackFence = Submission->Fence;
			if (!ReadbackFence.IsValid())
			{
				ReadbackFence = RHICreateGPUFence(TEXT("WebNativeBrowserD3D12AlphaTileFence"));
			}
			else
			{
				ReadbackFence->Clear();
			}

			if (!ReadbackTexture.IsValid() || !ReadbackFence.IsValid())
			{
				FScopeLock StateGuard(&Submission->Lock);
				Submission->Phase = EWebNativeD3D12SubmissionPhase::Failed;
				return;
			}

			{
				FScopeLock StateGuard(&Submission->Lock);
				Submission->ReadbackTexture = ReadbackTexture;
				Submission->Fence = ReadbackFence;
			}

			FRHICopyTextureInfo CopyInfo;
			CopyInfo.SourcePosition = FIntVector(Submission->Origin.X, Submission->Origin.Y, 0);
			CopyInfo.DestPosition = FIntVector::ZeroValue;
			CopyInfo.Size = FIntVector(Submission->RegionWidth, Submission->RegionHeight, 1);
			RHICmdList.CopyTexture(
				Submission->SourceTexture.GetReference(),
				ReadbackTexture.GetReference(),
				CopyInfo);
			RHICmdList.WriteGPUFence(ReadbackFence);
			RHICmdList.ImmediateFlush(EImmediateFlushType::DispatchToRHIThread);

			FScopeLock StateGuard(&Submission->Lock);
			Submission->Phase = EWebNativeD3D12SubmissionPhase::Submitted;
			Submission->StageStartSeconds = FPlatformTime::Seconds();
		});

	return EWebNativeAlphaTileRequestResult::Started;
}

EWebNativeAlphaTilePollResult FWebNativeBrowserRHIHelper::PollTextureAlphaTileD3D12(
	FWebNativeAlphaTileResult& OutResult,
	double BlockingDeadlineSeconds)
{
	OutResult = FWebNativeAlphaTileResult();
	if (!D3D12AlphaSubmission.IsValid())
	{
		return GWebNativeD3D12SubmissionPoisoned.Load() || GWebNativeD3D12AlphaReadbackDisabled.Load()
			? EWebNativeAlphaTilePollResult::Failed
			: EWebNativeAlphaTilePollResult::Idle;
	}

	const TSharedPtr<FWebNativeD3D12AlphaSubmission, ESPMode::ThreadSafe> Submission = D3D12AlphaSubmission;
	if (GWebNativeD3D12SubmissionPoisoned.Load() || GWebNativeD3D12AlphaReadbackDisabled.Load())
	{
		// Another WebView may have disabled the process-wide path while this
		// helper still owns an in-flight copy/map. Cancel work that has not
		// started and retain every already-recording submission until teardown.
		ProtectD3D12AlphaSubmissionAfterDisable(Submission);
		return EWebNativeAlphaTilePollResult::Failed;
	}
	const bool bBlocking = BlockingDeadlineSeconds > 0.0;

	for (;;)
	{
		EWebNativeD3D12SubmissionPhase Phase;
		FGPUFenceRHIRef Fence;
		double StageStartSeconds = 0.0;
		{
			FScopeLock StateGuard(&Submission->Lock);
			Phase = Submission->Phase;
			Fence = Submission->Fence;
			StageStartSeconds = Submission->StageStartSeconds;
		}

		if (Phase == EWebNativeD3D12SubmissionPhase::Idle)
		{
			return EWebNativeAlphaTilePollResult::Idle;
		}

		if (Phase == EWebNativeD3D12SubmissionPhase::Submitted && IsD3D12FenceComplete(Fence))
		{
			bool bQueueMap = false;
			{
				FScopeLock StateGuard(&Submission->Lock);
				if (Submission->Phase == EWebNativeD3D12SubmissionPhase::Submitted && !Submission->bMapQueued)
				{
					Submission->Phase = EWebNativeD3D12SubmissionPhase::Mapping;
					Submission->bMapQueued = true;
					Submission->StageStartSeconds = FPlatformTime::Seconds();
					bQueueMap = true;
				}
			}

			if (bQueueMap)
			{
				ENQUEUE_RENDER_COMMAND(WebNativeBrowserD3D12AlphaTileMap)(
					[Submission](FRHICommandListImmediate& RHICmdList)
					{
						void* MappedData = nullptr;
						int32 MappedRowPitchPixels = 0;
						int32 MappedHeight = 0;
						RHICmdList.Transition(FRHITransitionInfo(
							Submission->ReadbackTexture.GetReference(),
							ERHIAccess::CopyDest,
							ERHIAccess::CPURead));
						RHICmdList.MapStagingSurface(
							Submission->ReadbackTexture.GetReference(),
							Submission->Fence.GetReference(),
							MappedData,
							MappedRowPitchPixels,
							MappedHeight);

						const bool bHasMappedData = MappedData != nullptr;
						const bool bMapped = bHasMappedData
							&& MappedRowPitchPixels >= Submission->RegionWidth
							&& MappedHeight >= Submission->RegionHeight;
						uint8 TileAlpha[FWebNativeAlphaTileResult::PixelCapacity] = {};
						if (bMapped)
						{
							const uint8* MappedBytes = static_cast<const uint8*>(MappedData);
							const int32 RowPitchBytes = MappedRowPitchPixels * 4;
							for (int32 Row = 0; Row < Submission->RegionHeight; ++Row)
							{
								const uint8* RowData = MappedBytes + Row * RowPitchBytes;
								for (int32 Col = 0; Col < Submission->RegionWidth; ++Col)
								{
									TileAlpha[Row * FWebNativeAlphaTileResult::TileEdge + Col] = RowData[Col * 4 + 3];
								}
							}
						}
						if (bHasMappedData)
						{
							RHICmdList.UnmapStagingSurface(Submission->ReadbackTexture.GetReference());
						}
						RHICmdList.Transition(FRHITransitionInfo(
							Submission->ReadbackTexture.GetReference(),
							ERHIAccess::CPURead,
							ERHIAccess::CopyDest));

						FScopeLock StateGuard(&Submission->Lock);
						FMemory::Memcpy(Submission->Alpha, TileAlpha, sizeof(TileAlpha));
						Submission->Phase = bMapped
							? EWebNativeD3D12SubmissionPhase::Complete
							: EWebNativeD3D12SubmissionPhase::Failed;
					});
			}
		}

		{
			FScopeLock StateGuard(&Submission->Lock);
			Phase = Submission->Phase;
			StageStartSeconds = Submission->StageStartSeconds;
			if (Phase == EWebNativeD3D12SubmissionPhase::Complete)
			{
				OutResult.RequestId = Submission->RequestId;
				OutResult.SourceTexture = Submission->SourceTexture;
				OutResult.Origin = Submission->Origin;
				OutResult.Size = FIntPoint(Submission->RegionWidth, Submission->RegionHeight);
				FMemory::Memcpy(OutResult.Alpha, Submission->Alpha, sizeof(OutResult.Alpha));

				Submission->SourceTexture.SafeRelease();
				Submission->RequestId = 0;
				Submission->Origin = FIntPoint::ZeroValue;
				Submission->RegionWidth = 0;
				Submission->RegionHeight = 0;
				Submission->bMapQueued = false;
				Submission->StageStartSeconds = 0.0;
				Submission->Phase = EWebNativeD3D12SubmissionPhase::Idle;
				return OutResult.IsValid()
					? EWebNativeAlphaTilePollResult::Ready
					: EWebNativeAlphaTilePollResult::Failed;
			}
		}

		if (Phase == EWebNativeD3D12SubmissionPhase::Failed
			|| Phase == EWebNativeD3D12SubmissionPhase::Cancelled)
		{
			GWebNativeD3D12AlphaReadbackDisabled.Store(true);
			return EWebNativeAlphaTilePollResult::Failed;
		}

		const double NowSeconds = FPlatformTime::Seconds();
		const bool bStageTimedOut = StageStartSeconds > 0.0
			&& NowSeconds - StageStartSeconds >= GWebNativeD3D12AlphaTimeoutSeconds;
		const bool bCallTimedOut = bBlocking && NowSeconds >= BlockingDeadlineSeconds;
		if (bStageTimedOut)
		{
			bool bCancelledBeforeRecording = false;
			{
				FScopeLock StateGuard(&Submission->Lock);
				if (Submission->Phase == EWebNativeD3D12SubmissionPhase::Pending)
				{
					Submission->Phase = EWebNativeD3D12SubmissionPhase::Cancelled;
					bCancelledBeforeRecording = true;
				}
			}
			if (!bCancelledBeforeRecording)
			{
				QuarantineD3D12AlphaSubmission(Submission);
			}
			GWebNativeD3D12AlphaReadbackDisabled.Store(true);
			return EWebNativeAlphaTilePollResult::Failed;
		}
		if (bCallTimedOut)
		{
			// The input deadline is not a GPU fault. Leave the single bounded
			// submission active so a later non-blocking Tick can retire it.
			return EWebNativeAlphaTilePollResult::Pending;
		}

		if (!bBlocking)
		{
			return EWebNativeAlphaTilePollResult::Pending;
		}
		FPlatformProcess::SleepNoStats(GWebNativeD3D12WaitSleepSeconds);
	}
}

#endif // PLATFORM_WINDOWS

EWebNativeAlphaTileRequestResult FWebNativeBrowserRHIHelper::RequestTextureAlphaTile(
	FSlateTexture2DRHIRef* SlateTexture,
	const FIntPoint& TileOrigin,
	uint64 RequestId,
	FWebNativeAlphaTileResult& OutCompletedResult)
{
	OutCompletedResult = FWebNativeAlphaTileResult();
	if (!SlateTexture || RequestId == 0)
	{
		return EWebNativeAlphaTileRequestResult::Failed;
	}

#if PLATFORM_WINDOWS
	const ERHIInterfaceType RHIType = GDynamicRHI ? GDynamicRHI->GetInterfaceType() : ERHIInterfaceType::Hidden;
	if (RHIType == ERHIInterfaceType::D3D12)
	{
		return RequestTextureAlphaTileD3D12(SlateTexture, TileOrigin, RequestId);
	}
	if (RHIType != ERHIInterfaceType::D3D11 || bAlphaReadbackDisabled
		|| bD3DDeviceRemoved.Load() || bAlphaReadbackPending)
	{
		return bAlphaReadbackPending
			? EWebNativeAlphaTileRequestResult::Busy
			: EWebNativeAlphaTileRequestResult::Failed;
	}
	if (!EnsureShareable(SlateTexture) || !D3D11Device.IsValid() || !D3D11DeviceContext.IsValid())
	{
		return EWebNativeAlphaTileRequestResult::Failed;
	}

	TComPtr<ID3D11Texture2D> SourceTexture;
	if (CachedDestSlateTexture == SlateTexture && CachedDestD3D11Texture.IsValid())
	{
		SourceTexture = CachedDestD3D11Texture;
	}
	else
	{
		const TSharedPtr<void> SharedHandle = SlateTextureHandles.FindRef(SlateTexture);
		if (!SharedHandle.IsValid()
			|| FAILED(D3D11Device->OpenSharedResource(
				static_cast<HANDLE>(SharedHandle.Get()),
				IID_PPV_ARGS(&SourceTexture))))
		{
			return EWebNativeAlphaTileRequestResult::Failed;
		}
		CachedDestSlateTexture = SlateTexture;
		CachedDestD3D11Texture = SourceTexture;
	}
	if (!SourceTexture.IsValid())
	{
		return EWebNativeAlphaTileRequestResult::Failed;
	}

	D3D11_TEXTURE2D_DESC SourceDesc = {};
	SourceTexture->GetDesc(&SourceDesc);
	if (SourceDesc.Width == 0 || SourceDesc.Height == 0)
	{
		return EWebNativeAlphaTileRequestResult::Failed;
	}

	const FIntPoint Origin(
		FMath::Clamp(TileOrigin.X, 0, static_cast<int32>(SourceDesc.Width) - 1),
		FMath::Clamp(TileOrigin.Y, 0, static_cast<int32>(SourceDesc.Height) - 1));
	const FIntPoint RegionSize(
		FMath::Min(FWebNativeAlphaTileResult::TileEdge, static_cast<int32>(SourceDesc.Width) - Origin.X),
		FMath::Min(FWebNativeAlphaTileResult::TileEdge, static_cast<int32>(SourceDesc.Height) - Origin.Y));

	if (!AlphaReadbackTexture.IsValid() || AlphaReadbackTextureFormat != SourceDesc.Format)
	{
		D3D11_TEXTURE2D_DESC ReadbackDesc = {};
		ReadbackDesc.Width = FWebNativeAlphaTileResult::TileEdge;
		ReadbackDesc.Height = FWebNativeAlphaTileResult::TileEdge;
		ReadbackDesc.MipLevels = 1;
		ReadbackDesc.ArraySize = 1;
		ReadbackDesc.Format = SourceDesc.Format;
		ReadbackDesc.SampleDesc.Count = 1;
		ReadbackDesc.Usage = D3D11_USAGE_STAGING;
		ReadbackDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

		AlphaReadbackTexture.Reset();
		AlphaReadbackTextureFormat = DXGI_FORMAT_UNKNOWN;
		if (FAILED(D3D11Device->CreateTexture2D(&ReadbackDesc, nullptr, &AlphaReadbackTexture)))
		{
			return EWebNativeAlphaTileRequestResult::Failed;
		}
		AlphaReadbackTextureFormat = SourceDesc.Format;
	}

	D3D11_BOX SourceBox = {};
	SourceBox.left = Origin.X;
	SourceBox.top = Origin.Y;
	SourceBox.right = Origin.X + RegionSize.X;
	SourceBox.bottom = Origin.Y + RegionSize.Y;
	SourceBox.front = 0;
	SourceBox.back = 1;

	AlphaReadbackPendingResult = FWebNativeAlphaTileResult();
	AlphaReadbackPendingResult.RequestId = RequestId;
	AlphaReadbackPendingResult.SourceTexture = SlateTexture->GetRHIRef();
	AlphaReadbackPendingResult.Origin = Origin;
	AlphaReadbackPendingResult.Size = RegionSize;
	D3D11DeviceContext->CopySubresourceRegion(
		AlphaReadbackTexture.Get(), 0, 0, 0, 0, SourceTexture.Get(), 0, &SourceBox);
	D3D11DeviceContext->Flush();
	bAlphaReadbackPending = true;
	AlphaReadbackStageStartSeconds = FPlatformTime::Seconds();
	return EWebNativeAlphaTileRequestResult::Started;

#elif PLATFORM_LINUX && WN_USE_VULKAN_DMABUF
	if (!HostMappedTexturesLock.TryLock())
	{
		return EWebNativeAlphaTileRequestResult::Busy;
	}

	FHostMappedTexture* Entry = HostMappedTextures.Find(SlateTexture);
	if (!Entry || !Entry->MappedPtr || Entry->Size.X <= 0 || Entry->Size.Y <= 0)
	{
		HostMappedTexturesLock.Unlock();
		return EWebNativeAlphaTileRequestResult::Failed;
	}

	const FIntPoint Origin(
		FMath::Clamp(TileOrigin.X, 0, Entry->Size.X - 1),
		FMath::Clamp(TileOrigin.Y, 0, Entry->Size.Y - 1));
	const FIntPoint RegionSize(
		FMath::Min(FWebNativeAlphaTileResult::TileEdge, Entry->Size.X - Origin.X),
		FMath::Min(FWebNativeAlphaTileResult::TileEdge, Entry->Size.Y - Origin.Y));
	OutCompletedResult.RequestId = RequestId;
	OutCompletedResult.SourceTexture = SlateTexture->GetRHIRef();
	OutCompletedResult.Origin = Origin;
	OutCompletedResult.Size = RegionSize;

	const uint8* MappedBytes = static_cast<const uint8*>(Entry->MappedPtr);
	for (int32 Row = 0; Row < RegionSize.Y; ++Row)
	{
		const uint8* RowData = MappedBytes + (Origin.Y + Row) * Entry->RowPitch + Origin.X * 4;
		for (int32 Col = 0; Col < RegionSize.X; ++Col)
		{
			OutCompletedResult.Alpha[Row * FWebNativeAlphaTileResult::TileEdge + Col] = RowData[Col * 4 + 3];
		}
	}
	HostMappedTexturesLock.Unlock();
	return OutCompletedResult.IsValid()
		? EWebNativeAlphaTileRequestResult::Completed
		: EWebNativeAlphaTileRequestResult::Failed;
#else
	return EWebNativeAlphaTileRequestResult::Failed;
#endif
}

EWebNativeAlphaTilePollResult FWebNativeBrowserRHIHelper::PollTextureAlphaTile(
	FWebNativeAlphaTileResult& OutResult,
	double BlockingDeadlineSeconds)
{
	OutResult = FWebNativeAlphaTileResult();

#if PLATFORM_WINDOWS
	const ERHIInterfaceType RHIType = GDynamicRHI ? GDynamicRHI->GetInterfaceType() : ERHIInterfaceType::Hidden;
	if (RHIType == ERHIInterfaceType::D3D12)
	{
		return PollTextureAlphaTileD3D12(OutResult, BlockingDeadlineSeconds);
	}
	if (RHIType != ERHIInterfaceType::D3D11 || bAlphaReadbackDisabled || bD3DDeviceRemoved.Load())
	{
		return EWebNativeAlphaTilePollResult::Failed;
	}
	if (!bAlphaReadbackPending)
	{
		return EWebNativeAlphaTilePollResult::Idle;
	}

	const bool bBlocking = BlockingDeadlineSeconds > 0.0;
	for (;;)
	{
		D3D11_MAPPED_SUBRESOURCE Mapped = {};
		const HRESULT MapHr = D3D11DeviceContext->Map(
			AlphaReadbackTexture.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &Mapped);
		if (MapHr == DXGI_ERROR_WAS_STILL_DRAWING)
		{
			const double NowSeconds = FPlatformTime::Seconds();
			if (NowSeconds - AlphaReadbackStageStartSeconds >= GWebNativeD3D12AlphaTimeoutSeconds)
			{
				bAlphaReadbackPending = false;
				bAlphaReadbackDisabled = true;
				AlphaReadbackPendingResult = FWebNativeAlphaTileResult();
				return EWebNativeAlphaTilePollResult::Failed;
			}
			if (bBlocking && NowSeconds >= BlockingDeadlineSeconds)
			{
				return EWebNativeAlphaTilePollResult::Pending;
			}
			if (!bBlocking)
			{
				return EWebNativeAlphaTilePollResult::Pending;
			}
			FPlatformProcess::SleepNoStats(GWebNativeD3D12WaitSleepSeconds);
			continue;
		}

		bAlphaReadbackPending = false;
		if (FAILED(MapHr))
		{
			bAlphaReadbackDisabled = true;
			AlphaReadbackPendingResult = FWebNativeAlphaTileResult();
			return EWebNativeAlphaTilePollResult::Failed;
		}

		for (int32 Row = 0; Row < AlphaReadbackPendingResult.Size.Y; ++Row)
		{
			const uint8* RowData = static_cast<const uint8*>(Mapped.pData) + Row * Mapped.RowPitch;
			for (int32 Col = 0; Col < AlphaReadbackPendingResult.Size.X; ++Col)
			{
				AlphaReadbackPendingResult.Alpha[Row * FWebNativeAlphaTileResult::TileEdge + Col] = RowData[Col * 4 + 3];
			}
		}
		D3D11DeviceContext->Unmap(AlphaReadbackTexture.Get(), 0);

		OutResult = AlphaReadbackPendingResult;
		AlphaReadbackPendingResult = FWebNativeAlphaTileResult();
		AlphaReadbackStageStartSeconds = 0.0;
		return OutResult.IsValid()
			? EWebNativeAlphaTilePollResult::Ready
			: EWebNativeAlphaTilePollResult::Failed;
	}
#elif PLATFORM_LINUX && WN_USE_VULKAN_DMABUF
	return EWebNativeAlphaTilePollResult::Idle;
#else
	return EWebNativeAlphaTilePollResult::Idle;
#endif
}

