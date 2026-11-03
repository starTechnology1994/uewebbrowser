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

#include <unistd.h>
#include <sys/mman.h>
// [M2] fstat：用 (st_dev, st_ino) 唯一标识一块 dma-buf 对象。dma-buf 的 fd 号会
// 被内核回收复用，只看 fd 号可能把旧映射误当成新 buffer（读到已释放内存 → SIGBUS）。
#include <sys/stat.h>
#include <errno.h>
#include <dlfcn.h>
#include <thread>

// NVIDIA never attaches an implicit dma-buf fence (CEF #4313), so a CPU read of
// a frame must be bracketed by DMA_BUF_IOCTL_SYNC or it can legitimately see
// stale (all-zero) memory. Guarded so an older sysroot cannot break the build.
#if defined(__has_include)
#if __has_include(<linux/dma-buf.h>) && __has_include(<sys/ioctl.h>)
#include <linux/dma-buf.h>
#include <sys/ioctl.h>
#define WN_HAVE_DMABUF_IOCTL_SYNC 1
#endif
#endif
#ifndef WN_HAVE_DMABUF_IOCTL_SYNC
#define WN_HAVE_DMABUF_IOCTL_SYNC 0
#endif

static PFN_vkGetMemoryFdPropertiesKHR GvkGetMemoryFdPropertiesKHR = nullptr;
static PFN_vkGetMemoryFdKHR GvkGetMemoryFdKHR = nullptr;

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
static PFN_vkMapMemory                  GvkMapMemory = nullptr;
static PFN_vkUnmapMemory                GvkUnmapMemory = nullptr;
static PFN_vkFlushMappedMemoryRanges    GvkFlushMappedMemoryRanges = nullptr;
static PFN_vkGetPhysicalDeviceMemoryProperties GvkGetPhysicalDeviceMemoryProperties = nullptr;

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

#if WN_UE5_4_PLUS
static void LoadVulkanInstanceFunctions(IVulkanDynamicRHI* VulkanRHI)
{
	GvkGetPhysicalDeviceMemoryProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
		VulkanRHI->RHIGetVkInstanceProcAddr("vkGetPhysicalDeviceMemoryProperties"));
}
#else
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

TSharedPtr<FWebNativeD3D12CopySubmission, ESPMode::ThreadSafe>& GetD3D12CopyQuarantine()
{
	static TSharedPtr<FWebNativeD3D12CopySubmission, ESPMode::ThreadSafe>* Quarantine =
		new TSharedPtr<FWebNativeD3D12CopySubmission, ESPMode::ThreadSafe>();
	return *Quarantine;
}

TArray<TSharedPtr<FWebNativeD3D12AlphaSubmission, ESPMode::ThreadSafe>>& GetD3D12AlphaQuarantine()
{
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
	if (IsInGameThread())
	{
		FlushRenderingCommands();
	}
	// Drain the tiled GPU copy queue before the device and its command pool go
	// away: every entry still holds a VkFence/VkCommandBuffer/VkImage/VkMemory
	// plus a strong reference to a full-size destination texture. Without this
	// they would outlive the pool that owns their command buffers and leak.
	DrainTiledCopiesInFlight();
	ReleaseVulkanDevice();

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

	LoadVulkanDeviceFunctions(VulkanRHI);
	LoadVulkanInstanceFunctions(VulkanRHI);

	if (!GvkGetPhysicalDeviceMemoryProperties)
	{
		UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: Failed to load vkGetPhysicalDeviceMemoryProperties (instance-level function). DMA-BUF acceleration unavailable."));
		return false;
	}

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
		vkDeviceWaitIdle(VulkanDevice);
	}

	// [M2] 设备拆除 / 浏览器重建：释放并清空所有缓存的 dma-buf 映射
	// （每条恰好 munmap 一次，防泄漏）。放在 waitIdle 之后、销毁池之前。
	#if WN_USE_VULKAN_DMABUF
	FlushCachedDmaBufMappings();
	#endif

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

	// Same close-out for the tiled copy queue, and for the same reason: nothing
	// may outlive the device or the command pool that owns its command buffers.
	// vkDeviceWaitIdle above already guarantees every fence has signalled.
	DrainTiledCopiesInFlight();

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

// The dma-buf a frame carries is sized by CEF's extra.coded_size, which the
// engine forwards as Frame.SourceSize. It is NOT sized by the UE window/view:
// during CEF start-up and every size switch the two legitimately differ
// (e.g. 1280x720 coded frames while the Slate view is already 1920x1080).
// Deriving the expected buffer size from the window rejects those valid
// buffers as "too small / incomplete", so every import, validation and mmap
// computation resolves the image size from the frame itself and only falls
// back to the caller-provided size when the frame carries none.
static FIntPoint WebNativeResolveDmaBufImageSize(const FWebNativeLinuxDmaBufFrame& Frame, const FIntPoint& FallbackSize)
{
	if (Frame.SourceSize.X > 0 && Frame.SourceSize.Y > 0)
	{
		return Frame.SourceSize;
	}
	return FallbackSize;
}

// Bytes of the descriptor a coded-size frame legitimately needs.
// A tiled (DRM modifier) buffer is laid out in whole tiles: stride * height is
// not its allocation size and can exceed the descriptor even when the frame is
// complete, so tiled frames are validated against the plane size CEF reported.
// Linear frames keep the historical stride * height check.
static int64 WebNativeDmaBufRequiredBytes(const FWebNativeLinuxDmaBufFrame& Frame, const FIntPoint& ImageSize)
{
	const FWebNativeLinuxDmaBufPlane& Plane = Frame.Planes[0];
	const int64 PlaneBytes = static_cast<int64>(Plane.Size);
	// Trust the plane size CEF reported for tiled buffers: their stride*height is
	// not the allocation size. Fall back to the row math if the plane has none.
	if (Frame.Modifier != 0 && PlaneBytes > 0)
	{
		return PlaneBytes;
	}
	return FMath::Max<int64>(PlaneBytes,
		static_cast<int64>(Plane.Stride) * static_cast<int64>(ImageSize.Y));
}

// Length to map/read for one frame: what the coded-size image needs, clamped
// to the descriptor's real size so a read can never cross into unmapped pages
// (that is what produced the "Bus error" SIGBUS). lseek() is authoritative.
static int32 WebNativeDmaBufMapBytes(const FWebNativeLinuxDmaBufPlane& Plane, int64 RequiredBytes, int64 ActualBytes)
{
	int64 MapBytes = FMath::Max<int64>(RequiredBytes, static_cast<int64>(Plane.Size));
	if (ActualBytes > 0 && ActualBytes < MapBytes)
	{
		MapBytes = ActualBytes;
	}
	if (MapBytes <= 0)
	{
		return 0;
	}
	return static_cast<int32>(FMath::Min<int64>(MapBytes, static_cast<int64>(0x7fffffff)));
}

bool FWebNativeBrowserRHIHelper::ImportDmaBufSharedImage(const FWebNativeLinuxDmaBufFrame& Frame, const FIntPoint& ImageSize, VkImage& OutImage, VkDeviceMemory& OutMemory)
{
	if (!bVulkanInitialized || Frame.Planes.IsEmpty())
	{
		return false;
	}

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

	int DuplicatedFd = dup(Plane.FileDescriptor);
	if (DuplicatedFd < 0)
	{
		UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: dup() of DMA-BUF fd failed (errno=%d)."), errno);
		return false;
	}

	// Create the image at CEF's coded size, never at the UE window size.
	const FIntPoint CodedSize = WebNativeResolveDmaBufImageSize(Frame, ImageSize);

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
	}

	const uint32 BytesPerPixel = 4u;
	// Tiled (non-linear) buffers: the pixel width cannot be derived from the
	// stride (NVIDIA block-linear puts whole tiles on each row), so trust the
	// logical image size reported by CEF.
	const bool bTiled = (Frame.Modifier != 0);
	uint32 VkImageWidth = static_cast<uint32>(CodedSize.X);
	if (!bTiled)
	{
		VkImageWidth = static_cast<uint32>(Plane.Stride / BytesPerPixel);
		if (VkImageWidth * BytesPerPixel != static_cast<uint32>(Plane.Stride) || VkImageWidth == 0)
		{
			UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: DMA-BUF stride %d is not a multiple of %u bytes per pixel."),
				Plane.Stride, BytesPerPixel);
			close(DuplicatedFd);
			return false;
		}
	}
	else if (VkImageWidth == 0)
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: tiled DMA-BUF has no usable image width."));
		close(DuplicatedFd);
		return false;
	}

	VkImageCreateInfo ImageInfo = {};
	ImageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	ImageInfo.imageType = VK_IMAGE_TYPE_2D;
	ImageInfo.format = Frame.bBGRA ? VK_FORMAT_B8G8R8A8_UNORM : VK_FORMAT_R8G8B8A8_UNORM;
	ImageInfo.extent = { VkImageWidth, static_cast<uint32_t>(CodedSize.Y), 1 };
	ImageInfo.mipLevels = 1;
	ImageInfo.arrayLayers = 1;
	ImageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
	ImageInfo.tiling = bTiled ? VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT : VK_IMAGE_TILING_LINEAR;
	ImageInfo.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
	ImageInfo.initialLayout = VK_IMAGE_LAYOUT_GENERAL;
	ImageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	ImageInfo.queueFamilyIndexCount = 1;
	ImageInfo.pQueueFamilyIndices = &VulkanQueueFamilyIndex;

	VkExternalMemoryImageCreateInfo ExternalImageInfo = {};
	ExternalImageInfo.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
	ExternalImageInfo.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;

	// NVIDIA hands us block-linear GBM buffers (modifier 0x300000000606014).
	// Importing them requires VK_EXT_image_drm_format_modifier with the exact
	// plane layout GBM produced; a LINEAR import silently yields an empty image.
	VkImageDrmFormatModifierExplicitCreateInfoEXT ModifierInfo = {};
	VkSubresourceLayout ModifierPlaneLayout = {};
	if (bTiled)
	{
		ModifierPlaneLayout.offset = 0;
		ModifierPlaneLayout.size = static_cast<VkDeviceSize>(Plane.Stride) * static_cast<VkDeviceSize>(CodedSize.Y);
		ModifierPlaneLayout.rowPitch = static_cast<VkDeviceSize>(Plane.Stride);
		ModifierPlaneLayout.arrayPitch = 0;
		ModifierPlaneLayout.depthPitch = 0;

		ModifierInfo.sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT;
		ModifierInfo.drmFormatModifier = Frame.Modifier;
		ModifierInfo.drmFormatModifierPlaneCount = 1;
		ModifierInfo.pPlaneLayouts = &ModifierPlaneLayout;
		ModifierInfo.pNext = &ExternalImageInfo;

		ImageInfo.pNext = &ModifierInfo;
	}
	else
	{
		ImageInfo.pNext = &ExternalImageInfo;
	}

	VkResult ImageCreateResult = vkCreateImage(VulkanDevice, &ImageInfo, nullptr, &OutImage);
	if (ImageCreateResult != VK_SUCCESS)
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: Failed to create Vulkan image for DMA-BUF import (VkResult=%d, tiling=LINEAR, %ux%u)."),
			static_cast<int32>(ImageCreateResult), ImageInfo.extent.width, ImageInfo.extent.height);
		close(DuplicatedFd);
		return false;
	}

	VkMemoryRequirements MemReqs;
	vkGetImageMemoryRequirements(VulkanDevice, OutImage, &MemReqs);

	VkSubresourceLayout Layout = {};
	VkImageSubresource Subres = {};
	Subres.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	Subres.mipLevel = 0;
	Subres.arrayLayer = 0;
	if (GvkGetImageSubresourceLayout)
	{
		GvkGetImageSubresourceLayout(VulkanDevice, OutImage, &Subres, &Layout);
	}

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

	const VkDeviceSize ImportAllocationSize = static_cast<VkDeviceSize>(DmaBufSize);

	VkImportMemoryFdInfoKHR ImportInfo = {};
	ImportInfo.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR;
	ImportInfo.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
	ImportInfo.fd = DuplicatedFd;

	VkMemoryAllocateInfo AllocInfo = {};
	AllocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	AllocInfo.allocationSize = ImportAllocationSize;
	AllocInfo.pNext = &ImportInfo;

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
		close(DuplicatedFd);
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
			close(DuplicatedFd);
			return false;
		}
	}

	// The driver keeps its own reference to the dma-buf once the memory has been
	// imported (dma_buf_get). Our duplicated descriptor must be closed here,
	// otherwise every imported frame leaks one fd - fatal once the tiled path
	// imports one buffer per frame.
	close(DuplicatedFd);
	DuplicatedFd = -1;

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

#endif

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
	if (CachedDestSlateTexture == SlateTexture)
	{
		CachedDestSlateTexture = nullptr;
		CachedDestD3D11Texture.Reset();
	}
#endif

#if PLATFORM_LINUX && WN_USE_VULKAN_DMABUF
	{
		FScopeLock Lock(&HostMappedTexturesLock);
		HostMappedTextures.Remove(SlateTexture);
	}
#endif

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

	SlateTextureHandles.Add(SlateTexture, MakeShareable(reinterpret_cast<void*>(1), [](void*) {}));
	return true;
#else
	return false;
#endif
}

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

		if (GWebNativeD3D12SubmissionPoisoned.Load())
		{
			bD3DDeviceRemoved.Store(true);
			return false;
		}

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
			bD3DDeviceRemoved.Store(true);
			UE_LOG(LogWebNative, Error,
				TEXT("WebNativeBrowser: D3D11 accelerated-paint copy did not complete within the bounded wait (query=0x%08x, removed=0x%08x)."),
				QueryHr, RemovedReason);
			return false;
		}
	}

	return true;
}
#endif

#if PLATFORM_LINUX && WN_USE_VULKAN_DMABUF
struct FDmaBufTextureDeletionPayload
{
	VkImage Image;
	VkDeviceMemory Memory;
};

void FWebNativeBrowserRHIHelper::OnExternalDmaBufImageDeleted(void* UserData)
{
	FDmaBufTextureDeletionPayload* Payload = static_cast<FDmaBufTextureDeletionPayload*>(UserData);
	if (!Payload)
	{
		return;
	}

	ENQUEUE_RENDER_COMMAND(DestroyDmaBufTexture)(
		[Payload](FRHICommandListImmediate& RHICmdList)
		{
			RHICmdList.EnqueueLambda([Payload](FRHICommandListImmediate&)
			{
				VkDevice Dev = (GDynamicRHI != nullptr)
					? static_cast<IVulkanDynamicRHI*>(GDynamicRHI)->RHIGetVkDevice()
					: VK_NULL_HANDLE;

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

	static bool bLoggedOnce = false;
	if (!bLoggedOnce)
	{
		UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: DMA-BUF acquire barrier executing (first call)."));
		bLoggedOnce = true;
	}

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

	VkImageMemoryBarrier Barrier = {};
	Barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	Barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
	Barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	Barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
	Barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
	Barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
	Barrier.dstQueueFamilyIndex = VulkanQueueFamilyIndex;
	Barrier.image = Image;
	Barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

	vkCmdPipelineBarrier(CmdBuf,
		VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
		VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
		0, 0, nullptr, 0, nullptr, 1, &Barrier);

	vkEndCommandBuffer(CmdBuf);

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

			const VkResult WaitResult = vkWaitForFences(Device, 1, &Fence, VK_TRUE, 5000000000ULL);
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
		true);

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

	VkImage ImportedImage = VK_NULL_HANDLE;
	VkDeviceMemory ImportedMemory = VK_NULL_HANDLE;
	if (!ImportDmaBufSharedImage(Frame, SourceImageSize, ImportedImage, ImportedMemory))
	{
		return false;
	}

	if (!EnsureDmaBufAcquireBarrier(ImportedImage))
	{
		UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: DMA-BUF acquire barrier failed; sampling may read stale data."));
	}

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
	const uint32 BytesPerPixel = 4u;
	const uint32 ContentWidth = static_cast<uint32>(SourceImageSize.X);
	const uint32 VkImageWidth = Frame.Planes.Num() > 0
		? static_cast<uint32>(Frame.Planes[0].Stride / BytesPerPixel)
		: ContentWidth;
	const uint32 RhiWidth = VkImageWidth;
	const uint32 RhiHeight = static_cast<uint32>(SourceImageSize.Y);

#if WN_VULKAN_HAS_EXTERNAL_IMAGE_CALLBACK
	const auto WrappedRef = VulkanRHI->RHICreateTexture2DFromResource(
		PixelFormat,
		RhiWidth,
		RhiHeight,
		1,
		1,
		ImportedImage,
		ETextureCreateFlags::ShaderResource| ETextureCreateFlags::SRGB,
		FClearValueBinding::Transparent,
		DeleteCallback);
#else
	const auto WrappedRef = VulkanRHI->RHICreateTexture2DFromResource(
		PixelFormat,
		RhiWidth,
		RhiHeight,
		1,
		1,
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

	VkImage ImportedImage = VK_NULL_HANDLE;
	VkDeviceMemory ImportedMemory = VK_NULL_HANDLE;
	if (!ImportDmaBufSharedImage(Frame, SourceImageSize, ImportedImage, ImportedMemory))
	{
		return false;
	}

	if (!EnsureDmaBufAcquireBarrier(ImportedImage))
	{
		UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: DMA-BUF acquire barrier failed; sampling may read stale data."));
	}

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

	const FWebNativeLinuxDmaBufPlane& Plane = Frame.Planes[0];
	const int32 BytesPerPixel = 4;
	const int32 SrcRowPitch = Plane.Stride;
	const int32 DstRowPitch = ContentSize.X * BytesPerPixel;
	const int32 TotalSize = DstRowPitch * ContentSize.Y;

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
					FMemory::Memcpy(DstRow, SrcRow, static_cast<SIZE_T>(LockedRowPitch) * ContentSize.Y);
				}
				else
				{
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

	static int32 CopyCount = 0;
	if (++CopyCount <= 3)
	{
		UE_LOG(LogWebNative, Display,
			TEXT("WebNativeBrowser: CopyDmaBufToTexture #%d %dx%d (mmap+LockTexture2D, stride=%d, size=%d)."),
			CopyCount, ContentSize.X, ContentSize.Y, SrcRowPitch, TotalSize);
	}

	return true;
}

// =============================================================================
// Tiled (DRM format modifier) dma-buf support
//
// NVIDIA hands us block-linear GBM buffers (modifier 0x300000000606014). Their
// content cannot be read row-by-row on the CPU - that is exactly why the old
// "mmap + memcpy" upload produced a grey image. The only way to get such a
// frame into the persistent Slate texture is a GPU copy on UE's graphics queue.
//
// The copy is recorded into one of our own command buffers and executed through
// RHI (WebNativeRHICompat::RunOnVulkanGraphicsQueue with bWaitForSubmission),
// i.e. exactly the same discipline EnsureDmaBufAcquireBarrier already uses.
// We deliberately avoid two patterns that broke earlier attempts:
//   * wrapping the imported VkImage with RHICreateTexture2DFromResource on a
//     non-render thread -> RHI "Missed N Commands" assert + SIGSEGV;
//   * a bare vkQueueSubmit on UE's VkQueue -> destroys UE's command counting.
// =============================================================================

/** Small statistics helper used by the diagnostics readback below. */
static void WebNativeSampleMappedBytes(
	const void* MappedPtr, VkDeviceSize Size,
	int32& OutSamples, int32& OutNonZero, int32& OutAvg, int32& OutMax)
{
	OutSamples = 0;
	OutNonZero = 0;
	OutAvg = 0;
	OutMax = 0;

	const uint8* Bytes = static_cast<const uint8*>(MappedPtr);
	if (!Bytes || Size == 0)
	{
		return;
	}

	const VkDeviceSize Step = FMath::Max<VkDeviceSize>(1, Size / 4096ull);
	uint64 Sum = 0;
	for (VkDeviceSize Offset = 0; Offset < Size; Offset += Step)
	{
		const uint8 Value = Bytes[Offset];
		Sum += Value;
		++OutSamples;
		OutNonZero += (Value != 0) ? 1 : 0;
		OutMax = FMath::Max<int32>(OutMax, static_cast<int32>(Value));
	}

	OutAvg = (OutSamples > 0) ? static_cast<int32>(Sum / static_cast<uint64>(OutSamples)) : 0;
}

// ── Tiled copies in flight ──────────────────────────────────────────────────
// The copy is submitted without waiting (blocking CEF's thread starves its
// message pump); the imported image is retired once the fence signals. Polling
// only - no vkWaitForFences on any hot path.
struct FWebNativeTiledCopyInFlight
{
	VkFence Fence = VK_NULL_HANDLE;
	VkCommandBuffer CmdBuf = VK_NULL_HANDLE;
	VkImage Image = VK_NULL_HANDLE;
	VkDeviceMemory Memory = VK_NULL_HANDLE;
	FTextureRHIRef DstRef;
	void* DstMappedPtr = nullptr;
	VkDeviceSize DstMappedSize = 0;
	FIntPoint ContentSize = FIntPoint::ZeroValue;
	double SubmitSeconds = 0.0;
	int32 Serial = 0;
};

static FCriticalSection GTiledCopyLock;
static TArray<FWebNativeTiledCopyInFlight*> GTiledCopiesInFlight;
static int32 GTiledCopySerial = 0;

// Hard bound on the in-flight queue. Reaching it is a backlog signal (frames
// arrive faster than fences retire), never a reason to destroy an object the
// GPU may still be executing: the submit is simply dropped before it creates
// anything, and the caller's failure streak drives the CPU fallback.
static constexpr int32 GTiledCopiesInFlightMax = 8;

void FWebNativeBrowserRHIHelper::DestroyTiledCopyInFlight(FWebNativeTiledCopyInFlight* Entry)
{
	if (!Entry)
	{
		return;
	}

	// FreeVulkanCommandBuffer already no-ops when the pool is gone, so a late
	// drain can never hand an old command buffer to a recreated pool.
	FreeVulkanCommandBuffer(Entry->CmdBuf);
	if (VulkanDevice != VK_NULL_HANDLE)
	{
		if (Entry->Fence != VK_NULL_HANDLE)
		{
			vkDestroyFence(VulkanDevice, Entry->Fence, nullptr);
		}
		if (Entry->Image != VK_NULL_HANDLE)
		{
			vkDestroyImage(VulkanDevice, Entry->Image, nullptr);
		}
		if (Entry->Memory != VK_NULL_HANDLE)
		{
			vkFreeMemory(VulkanDevice, Entry->Memory, nullptr);
		}
	}
	Entry->DstRef.SafeRelease();
	delete Entry;
}

void FWebNativeBrowserRHIHelper::DrainTiledCopiesInFlight()
{
	TArray<FWebNativeTiledCopyInFlight*> Pending;
	{
		FScopeLock Lock(&GTiledCopyLock);
		if (GTiledCopiesInFlight.Num() == 0)
		{
			return;
		}
		Pending = MoveTemp(GTiledCopiesInFlight);
		GTiledCopiesInFlight.Reset();
	}

	UE_LOG(LogWebNative, Display,
		TEXT("WebNativeBrowser: draining %d in-flight tiled copies at teardown."),
		Pending.Num());

	for (FWebNativeTiledCopyInFlight* Entry : Pending)
	{
		// Both call sites run after vkDeviceWaitIdle, so every fence has
		// signalled and these resources are safe to destroy.
		DestroyTiledCopyInFlight(Entry);
	}
}

bool FWebNativeBrowserRHIHelper::ProbeDmaBufImport(const FWebNativeLinuxDmaBufFrame& Frame, const FIntPoint& ImageSize)
{
	if (!bVulkanInitialized || Frame.Planes.IsEmpty())
	{
		return false;
	}

	VkImage ProbedImage = VK_NULL_HANDLE;
	VkDeviceMemory ProbedMemory = VK_NULL_HANDLE;
	const bool bImported = ImportDmaBufSharedImage(Frame, ImageSize, ProbedImage, ProbedMemory);

	if (bImported)
	{
		ReleaseDmaBufSharedImage(ProbedImage, ProbedMemory);
	}

	return bImported;
}

bool FWebNativeBrowserRHIHelper::IsDmaBufFrameEmpty(const FWebNativeLinuxDmaBufFrame& Frame, const FIntPoint& ContentSize)
{
	if (Frame.Planes.IsEmpty())
	{
		return true;
	}

	const FWebNativeLinuxDmaBufPlane& Plane = Frame.Planes[0];
	if (Plane.FileDescriptor < 0 || Plane.Size <= 0)
	{
		return false;
	}

	// Sampling is layout agnostic on purpose: a tiled buffer cannot be read
	// row-by-row, but "every sampled byte is zero" is still a reliable sign that
	// Chromium delivered an unpopulated (empty) frame, whatever the tiling is.
	// Never map beyond the real buffer size or a read would SIGBUS.
	// The image size comes from the frame's coded_size, not from the UE window.
	const FIntPoint ImageSize = WebNativeResolveDmaBufImageSize(Frame, ContentSize);
	off_t BufSize = lseek(Plane.FileDescriptor, 0, SEEK_END);
	lseek(Plane.FileDescriptor, 0, SEEK_SET);
	const int64 NeededBytes = WebNativeDmaBufRequiredBytes(Frame, ImageSize);
	if (BufSize > 0 && static_cast<int64>(BufSize) < NeededBytes)
	{
		// Stale / recycled descriptor (seen for the first frames after a resize):
		// the sample would describe a different object, so report "not empty" and
		// let the GPU path decide.
		static int32 ShortFdProbeCount = 0;
		if ((++ShortFdProbeCount) % 60 == 1)
		{
			UE_LOG(LogWebNative, Verbose,
				TEXT("WebNativeBrowser: IsDmaBufFrameEmpty skipped, descriptor too small (%lld < %lld bytes, %dx%d tiled=%d)."),
				static_cast<long long>(BufSize), static_cast<long long>(NeededBytes),
				ImageSize.X, ImageSize.Y, Frame.Modifier != 0 ? 1 : 0);
		}
		return false;
	}

	const int32 MapSize = WebNativeDmaBufMapBytes(Plane, NeededBytes, static_cast<int64>(BufSize));
	if (MapSize <= 0)
	{
		return false;
	}

	void* MappedPtr = mmap(nullptr, MapSize, PROT_READ, MAP_SHARED, Plane.FileDescriptor, Plane.Offset);
	if (MappedPtr == MAP_FAILED)
	{
		static int32 EmptyProbeMmapFailCount = 0;
		if ((++EmptyProbeMmapFailCount) % 60 == 1)
		{
			UE_LOG(LogWebNative, Verbose, TEXT("WebNativeBrowser: IsDmaBufFrameEmpty mmap failed (fd=%d, size=%d, errno=%d)."),
				Plane.FileDescriptor, Plane.Size, errno);
		}
		// Cannot prove emptiness - assume the frame carries content so the GPU
		// path still gets a chance instead of degrading for the wrong reason.
		return false;
	}

#if WN_HAVE_DMABUF_IOCTL_SYNC
	// No implicit fence on NVIDIA: start a CPU read section before touching the
	// mapping, otherwise the sample can legitimately come back all zero.
	struct dma_buf_sync SyncStart = {};
	SyncStart.flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ;
	const bool bSyncStarted = (ioctl(Plane.FileDescriptor, DMA_BUF_IOCTL_SYNC, &SyncStart) == 0);
#else
	const bool bSyncStarted = false;
#endif

	int32 NumSamples = 0;
	int32 NumNonZero = 0;
	int32 AvgByte = 0;
	int32 MaxByte = 0;
	WebNativeSampleMappedBytes(MappedPtr, static_cast<VkDeviceSize>(MapSize), NumSamples, NumNonZero, AvgByte, MaxByte);

#if WN_HAVE_DMABUF_IOCTL_SYNC
	if (bSyncStarted)
	{
		struct dma_buf_sync SyncEnd = {};
		SyncEnd.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
		ioctl(Plane.FileDescriptor, DMA_BUF_IOCTL_SYNC, &SyncEnd);
	}
#endif
	munmap(MappedPtr, MapSize);

	static int32 FrameProbeLogCount = 0;
	++FrameProbeLogCount;
	// First frame plus every 300th: enough to confirm the stream is alive
	// without writing one line per delivered frame in production.
	if (FrameProbeLogCount == 1 || (FrameProbeLogCount % 300) == 0)
	{
		UE_LOG(LogWebNative, Display,
			TEXT("[WNB][FRAMEPROBE] dma-buf %dx%d modifier=0x%llx bytes=%d sync=%d samples=%d nonzero=%d avg=%d max=%d => %s"),
			ImageSize.X, ImageSize.Y,
			static_cast<unsigned long long>(Frame.Modifier),
			MapSize, bSyncStarted ? 1 : 0,
			NumSamples, NumNonZero, AvgByte, MaxByte,
			(NumNonZero == 0) ? TEXT("EMPTY") : TEXT("HAS CONTENT"));
	}

	return NumNonZero == 0;
}

bool FWebNativeBrowserRHIHelper::CopyTiledDmaBufToTexture(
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
		return false;
	}

	if (Frame.Planes.IsEmpty() || Frame.Planes[0].FileDescriptor < 0)
	{
		return false;
	}

	// Linear frames are cheaper through the existing CPU upload path; only the
	// tiled ones need this GPU copy.
	if (Frame.Modifier == 0)
	{
		return false;
	}

	// Retire copies whose fence already signalled (poll only, no waits).
	{
		TArray<FWebNativeTiledCopyInFlight*> Retired;
		{
			FScopeLock Lock(&GTiledCopyLock);
			const double NowSeconds = FPlatformTime::Seconds();
			for (int32 Index = GTiledCopiesInFlight.Num() - 1; Index >= 0; --Index)
			{
				FWebNativeTiledCopyInFlight* Entry = GTiledCopiesInFlight[Index];
				if (!Entry)
				{
					GTiledCopiesInFlight.RemoveAtSwap(Index);
					continue;
				}

				bool bDone = false;
				if (Entry->Fence != VK_NULL_HANDLE)
				{
					const VkResult Status = vkGetFenceStatus(VulkanDevice, Entry->Fence);
					bDone = (Status == VK_SUCCESS)
						|| (Status != VK_NOT_READY)          // broken fence: recycle
						|| ((NowSeconds - Entry->SubmitSeconds) > 5.0); // stuck fence: recycle
				}
				else
				{
					bDone = true;
				}

				if (bDone)
				{
					Retired.Add(Entry);
					GTiledCopiesInFlight.RemoveAtSwap(Index);
				}
			}
		}

		for (FWebNativeTiledCopyInFlight* Entry : Retired)
		{
			if (!Entry)
			{
				continue;
			}

			// Completion breadcrumb only: the destination is HOST_VISIBLE and
			// HOST_COHERENT, so the copy is verified from the next Slate frame.
			// Sampling the mapping on every retired copy was diagnostic overhead.
			if (Entry->Serial == 1 || (Entry->Serial % 300) == 0)
			{
				UE_LOG(LogWebNative, Display,
					TEXT("[WNB][TILEDCOPY] #%d %dx%d done"),
					Entry->Serial, Entry->ContentSize.X, Entry->ContentSize.Y);
			}

			// Single place that releases a tiled in-flight entry, so the poll
			// path, the overflow guard and the teardown drain cannot drift apart.
			DestroyTiledCopyInFlight(Entry);
		}
	}

	// Capacity gate, and it must come *before* anything is imported, allocated
	// or submitted: a full queue then costs nothing but one dropped frame (the
	// caller's failure streak drives the CPU fallback). The old code evicted the
	// oldest entry here without checking its fence, which could destroy a
	// command buffer / image the GPU was still executing.
	{
		FScopeLock Lock(&GTiledCopyLock);
		if (GTiledCopiesInFlight.Num() >= GTiledCopiesInFlightMax)
		{
			static int32 CapDropCount = 0;
			if ((++CapDropCount) % 60 == 1)
			{
				UE_LOG(LogWebNative, Warning,
					TEXT("WebNativeBrowser: tiled copy queue full (%d in flight), dropping this frame."),
					GTiledCopiesInFlight.Num());
			}
			return false;
		}
	}

	// vkCmdCopyImage requires source and destination images to share a format.
	// The persistent Slate texture is always B8G8R8A8, so an RGBA frame has to
	// keep using the (already working) CPU path.
	if (!Frame.bBGRA)
	{
		static bool bLoggedFormatFallback = false;
		if (!bLoggedFormatFallback)
		{
			bLoggedFormatFallback = true;
			UE_LOG(LogWebNative, Warning,
				TEXT("WebNativeBrowser: tiled dma-buf is RGBA, GPU copy expects BGRA - falling back to CPU upload."));
		}
		return false;
	}

	// CEF's coded_size decides the image extent and every byte-count check below;
	// ContentSize (which the caller may derive from the UE view) is only a
	// fallback when the frame does not report a size.
	const FIntPoint ImageSize = WebNativeResolveDmaBufImageSize(Frame, ContentSize);
	if (ImageSize.X <= 0 || ImageSize.Y <= 0)
	{
		return false;
	}

	// Reject stale / recycled descriptors (first frames after a resize can carry
	// an fd that no longer covers the plane) before anything touches them.
	{
		const FWebNativeLinuxDmaBufPlane& Plane = Frame.Planes[0];
		const int64 NeededBytes = WebNativeDmaBufRequiredBytes(Frame, ImageSize);
		const off_t ActualBytes = lseek(Plane.FileDescriptor, 0, SEEK_END);
		lseek(Plane.FileDescriptor, 0, SEEK_SET);
		if (ActualBytes > 0 && static_cast<int64>(ActualBytes) < NeededBytes)
		{
			static int32 ShortFdCopyCount = 0;
			if ((++ShortFdCopyCount) % 120 == 1)
			{
				UE_LOG(LogWebNative, Verbose,
					TEXT("WebNativeBrowser: tiled DMA-BUF frame dropped, descriptor too small (%lld < %lld bytes, %dx%d tiled=%d)."),
					static_cast<long long>(ActualBytes), static_cast<long long>(NeededBytes),
					ImageSize.X, ImageSize.Y, Frame.Modifier != 0 ? 1 : 0);
			}
			return false;
		}
	}

	// Destination VkImage: the HOST_VISIBLE linear image behind the persistent
	// Slate texture. It was created with TRANSFER_DST usage, so it can receive a
	// GPU copy.
	FHostMappedTexture DestImage;
	{
		FScopeLock Lock(&HostMappedTexturesLock);
		const FHostMappedTexture* Found = HostMappedTextures.Find(DestTexture);
		if (!Found || Found->Image == VK_NULL_HANDLE || !Found->MappedPtr)
		{
			return false;
		}
		DestImage = *Found;
	}

	// Compare against the coded-size image, not the UE window: while CEF is at
	// 1280x720 the Slate view may already be 1920x1080, and that must not make
	// this perfectly copyable frame look "too small". A frame whose size does not
	// match the persistent texture yet is skipped for this frame only; the UE
	// layer recreates the texture at the coded size (once per size).
	if (DestImage.Size != ImageSize)
	{
		static bool bLoggedSizeMismatch = false;
		if (!bLoggedSizeMismatch)
		{
			bLoggedSizeMismatch = true;
			UE_LOG(LogWebNative, Display,
				TEXT("WebNativeBrowser: tiled DMA-BUF frame skipped, texture not resized yet (dst=%dx%d coded=%dx%d)."),
				DestImage.Size.X, DestImage.Size.Y, ImageSize.X, ImageSize.Y);
		}
		return false;
	}

	VkImage SrcImage = VK_NULL_HANDLE;
	VkDeviceMemory SrcMemory = VK_NULL_HANDLE;
	if (!ImportDmaBufSharedImage(Frame, ImageSize, SrcImage, SrcMemory))
	{
		static int32 ImportFailCount = 0;
		if ((++ImportFailCount) % 30 == 1)
		{
			UE_LOG(LogWebNative, Warning,
				TEXT("WebNativeBrowser: tiled DMA-BUF import failed (count=%d, modifier=0x%llx, %dx%d)."),
				ImportFailCount, static_cast<unsigned long long>(Frame.Modifier), ImageSize.X, ImageSize.Y);
		}
		return false;
	}

	IVulkanDynamicRHI* VulkanRHI = static_cast<IVulkanDynamicRHI*>(GDynamicRHI);
	if (!VulkanRHI)
	{
		ReleaseDmaBufSharedImage(SrcImage, SrcMemory);
		return false;
	}

	VkCommandBuffer CmdBuf = VK_NULL_HANDLE;
	if (!AllocateVulkanCommandBuffer(CmdBuf))
	{
		ReleaseDmaBufSharedImage(SrcImage, SrcMemory);
		return false;
	}

	VkCommandBufferBeginInfo BeginInfo = {};
	BeginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	BeginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

	if (vkBeginCommandBuffer(CmdBuf, &BeginInfo) != VK_SUCCESS)
	{
		FreeVulkanCommandBuffer(CmdBuf);
		ReleaseDmaBufSharedImage(SrcImage, SrcMemory);
		return false;
	}

	const VkImageSubresourceRange FullRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

	// 1) Acquire: the buffer was written by CEF's GPU process (a foreign queue
	//    family), so the writes have to be made visible to us first. Same
	//    primitive as EnsureDmaBufAcquireBarrier.
	VkImageMemoryBarrier AcquireBarrier = {};
	AcquireBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	AcquireBarrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
	AcquireBarrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
	AcquireBarrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
	AcquireBarrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
	AcquireBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
	AcquireBarrier.dstQueueFamilyIndex = VulkanQueueFamilyIndex;
	AcquireBarrier.image = SrcImage;
	AcquireBarrier.subresourceRange = FullRange;

	// 2) Source layout: GENERAL (the layout ImportDmaBufSharedImage creates the
	//    image with) -> TRANSFER_SRC_OPTIMAL.
	VkImageMemoryBarrier SrcToTransfer = {};
	SrcToTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	SrcToTransfer.srcAccessMask = 0;
	SrcToTransfer.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
	SrcToTransfer.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
	SrcToTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	SrcToTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	SrcToTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	SrcToTransfer.image = SrcImage;
	SrcToTransfer.subresourceRange = FullRange;

	// 3) Destination layout: the persistent HOST_VISIBLE image is sampled by
	//    Slate (claimed SHADER_READ_ONLY by RHI, actually GENERAL), so restore
	//    GENERAL afterwards - that keeps RHI's bookkeeping unchanged.
	VkImageMemoryBarrier DstToTransfer = {};
	DstToTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	DstToTransfer.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
	DstToTransfer.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	DstToTransfer.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
	DstToTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	DstToTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	DstToTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	DstToTransfer.image = DestImage.Image;
	DstToTransfer.subresourceRange = FullRange;

	VkImageMemoryBarrier DstFromTransfer = DstToTransfer;
	DstFromTransfer.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	DstFromTransfer.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
	DstFromTransfer.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	DstFromTransfer.newLayout = VK_IMAGE_LAYOUT_GENERAL;

	vkCmdPipelineBarrier(CmdBuf,
		VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
		0, 0, nullptr, 0, nullptr, 1, &AcquireBarrier);

	vkCmdPipelineBarrier(CmdBuf,
		VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
		0, 0, nullptr, 0, nullptr, 1, &SrcToTransfer);

	vkCmdPipelineBarrier(CmdBuf,
		VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
		0, 0, nullptr, 0, nullptr, 1, &DstToTransfer);

	VkImageCopy CopyRegion = {};
	CopyRegion.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
	CopyRegion.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
	CopyRegion.srcOffset = { 0, 0, 0 };
	CopyRegion.dstOffset = { 0, 0, 0 };
	CopyRegion.extent = {
		static_cast<uint32_t>(ImageSize.X),
		static_cast<uint32_t>(ImageSize.Y),
		1u };

	vkCmdCopyImage(CmdBuf,
		SrcImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
		DestImage.Image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		1, &CopyRegion);

	vkCmdPipelineBarrier(CmdBuf,
		VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
		0, 0, nullptr, 0, nullptr, 1, &DstFromTransfer);

	if (vkEndCommandBuffer(CmdBuf) != VK_SUCCESS)
	{
		FreeVulkanCommandBuffer(CmdBuf);
		ReleaseDmaBufSharedImage(SrcImage, SrcMemory);
		return false;
	}

	// Submit through RHI (never a bare vkQueueSubmit on UE's queue) and DO NOT
	// wait: this runs on CEF's thread and blocking it starves CEF's message pump,
	// so the imported image is retired later, once its fence signals.
	// Retirement is polled (never waited) at the top of the next call.
	VkFence CopyFence = VK_NULL_HANDLE;
	{
		VkFenceCreateInfo FenceInfo = {};
		FenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
		if (vkCreateFence(VulkanDevice, &FenceInfo, nullptr, &CopyFence) != VK_SUCCESS)
		{
			FreeVulkanCommandBuffer(CmdBuf);
			ReleaseDmaBufSharedImage(SrcImage, SrcMemory);
			return false;
		}
	}

	WebNativeRHICompat::RunOnVulkanGraphicsQueue(VulkanRHI,
		[CmdBuf, Fence = CopyFence](VkQueue Queue)
		{
			if (Queue == VK_NULL_HANDLE)
			{
				return;
			}

			VkSubmitInfo SubmitInfo = {};
			SubmitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
			SubmitInfo.commandBufferCount = 1;
			SubmitInfo.pCommandBuffers = &CmdBuf;

			if (vkQueueSubmit(Queue, 1, &SubmitInfo, Fence) != VK_SUCCESS)
			{
				static bool bLoggedSubmitFailure = false;
				if (!bLoggedSubmitFailure)
				{
					bLoggedSubmitFailure = true;
					UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: tiled DMA-BUF copy submit failed."));
				}
			}
		},
		false);

	FWebNativeTiledCopyInFlight* InFlight = new FWebNativeTiledCopyInFlight();
	InFlight->Fence = CopyFence;
	InFlight->CmdBuf = CmdBuf;
	InFlight->Image = SrcImage;
	InFlight->Memory = SrcMemory;
	InFlight->DstRef = DestTexture->GetRHIRef();
	InFlight->DstMappedPtr = DestImage.MappedPtr;
	InFlight->DstMappedSize = DestImage.MappedSize;
	InFlight->ContentSize = ImageSize;
	InFlight->SubmitSeconds = FPlatformTime::Seconds();
	InFlight->Serial = ++GTiledCopySerial;

	bool bQueueFullAfterSubmit = false;
	{
		FScopeLock Lock(&GTiledCopyLock);
		if (GTiledCopiesInFlight.Num() >= GTiledCopiesInFlightMax)
		{
			// The capacity gate above runs before anything is created, so getting
			// here means another producer enqueued in between. Never evict a
			// possibly-executing entry (that was the old unbounded-destroy bug):
			// bound-wait on OUR OWN fence and release only our own resources.
			bQueueFullAfterSubmit = true;
		}
		else
		{
			GTiledCopiesInFlight.Add(InFlight);
		}
	}

	if (bQueueFullAfterSubmit)
	{
		if (CopyFence != VK_NULL_HANDLE)
		{
			// Same bounded wait the older async cleanup queue uses on overflow;
			// the entry was submitted, so it must be retired, not leaked.
			vkWaitForFences(VulkanDevice, 1, &CopyFence, VK_TRUE, 100000000ULL);
		}
		static int32 OverflowDropCount = 0;
		if ((++OverflowDropCount) % 60 == 1)
		{
			UE_LOG(LogWebNative, Warning,
				TEXT("WebNativeBrowser: tiled copy queue filled after submit (%d in flight), dropping this frame."),
				GTiledCopiesInFlightMax);
		}
		DestroyTiledCopyInFlight(InFlight);
		return false;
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

	// [M1] 内存类型选择改成三趟查找：优先可缓存（HOST_CACHED）的 HOST_VISIBLE 内存。
	// 原来的单趟查找只要求 HOST_VISIBLE|HOST_COHERENT，并 break 在第一个匹配项上；
	// 在离散 GPU 上这通常命中写合并 / 非缓存的 BAR 窗口，每帧 8.29 MB memcpy 实测
	// 有效带宽只有 ~73 MB/s（正常 memcpy 的 1/20~1/200）。
	// 注意：HOST_CACHED 的类型可能不带 HOST_COHERENT 位，这种类型在 memcpy 之后
	// 必须用 vkFlushMappedMemoryRanges 刷新（见 UploadDmaBufToHostImage 的 M1 分支），
	// 否则 GPU 会读到未回写的缓存行。第三趟回落原逻辑，失败语义不变。
	const VkMemoryPropertyFlags RequiredFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
	const VkMemoryPropertyFlags CachedCoherentFlags =
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
	const VkMemoryPropertyFlags CachedFlags =
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;

	uint32_t MemoryTypeIndex = UINT32_MAX;
	VkMemoryPropertyFlags MemoryTypeFlags = 0;
	for (int32 Pass = 0; Pass < 3 && MemoryTypeIndex == UINT32_MAX; ++Pass)
	{
		// Pass 0: HOST_VISIBLE|HOST_CACHED|HOST_COHERENT（最理想，无需 flush）
		// Pass 1: HOST_VISIBLE|HOST_CACHED（非一致，依赖每次拷贝后的 flush）
		// Pass 2: 原有兜底 HOST_VISIBLE|HOST_COHERENT
		const VkMemoryPropertyFlags WantFlags =
			(Pass == 0) ? CachedCoherentFlags : ((Pass == 1) ? CachedFlags : RequiredFlags);
		for (uint32_t i = 0; i < MemProps.memoryTypeCount; ++i)
		{
			if ((MemReqs.memoryTypeBits & (1u << i))
				&& (MemProps.memoryTypes[i].propertyFlags & WantFlags) == WantFlags)
			{
				MemoryTypeIndex = i;
				MemoryTypeFlags = MemProps.memoryTypes[i].propertyFlags;
				break;
			}
		}
	}

	if (MemoryTypeIndex == UINT32_MAX)
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: CreateHostVisibleTexture no HOST_VISIBLE|HOST_COHERENT memory type found."));
		vkDestroyImage(VulkanDevice, NewImage, nullptr);
		return false;
	}

	const bool bMemoryTypeCached = (MemoryTypeFlags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) != 0;
	const bool bMemoryTypeCoherent = (MemoryTypeFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;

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

	FMemory::Memzero(MappedPtr, static_cast<SIZE_T>(Layout.size));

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
		VkDevice Dev = (GDynamicRHI != nullptr)
			? static_cast<IVulkanDynamicRHI*>(GDynamicRHI)->RHIGetVkDevice()
			: VK_NULL_HANDLE;
		if (Dev != VK_NULL_HANDLE)
		{
			if (P->MappedPtr)
			{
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
			1,
			1,
			NewImage,
			ETextureCreateFlags::ShaderResource | ETextureCreateFlags::SRGB,
			FClearValueBinding::Transparent,
			DeleteCallback);
#else
		VulkanRHI->RHICreateTexture2DFromResource(
			PF_B8G8R8A8,
			static_cast<uint32_t>(TextureSize.X),
			static_cast<uint32_t>(TextureSize.Y),
			1,
			1,
			NewImage,
			ETextureCreateFlags::ShaderResource | ETextureCreateFlags::SRGB,
			FClearValueBinding::Transparent);
#endif

	if (!WrappedRef.IsValid())
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: CreateHostVisibleTexture RHICreateTexture2DFromResource failed."));
		vkUnmapMemory(VulkanDevice, NewMemory);
		vkFreeMemory(VulkanDevice, NewMemory, nullptr);
		vkDestroyImage(VulkanDevice, NewImage, nullptr);
		delete Payload;
		return false;
	}

	OutTexture = new FSlateTexture2DRHIRef(WrappedRef, TextureSize.X, TextureSize.Y);

	{
		FScopeLock Lock(&HostMappedTexturesLock);
		FHostMappedTexture& Entry = HostMappedTextures.Add(OutTexture);
		Entry.Image = NewImage;
		Entry.Memory = NewMemory;
		Entry.MappedPtr = MappedPtr;
		Entry.MappedSize = Layout.size;
		Entry.RowPitch = Layout.rowPitch;
		Entry.Size = TextureSize;
		// [M1] 记录这块 VkDeviceMemory 的属性：非 HOST_COHERENT 时上传路径每帧
		// 拷贝后必须 flush（见 UploadDmaBufToHostImage）。
		Entry.MemoryTypeIndex = MemoryTypeIndex;
		Entry.MemoryPropertyFlags = MemoryTypeFlags;
		Entry.bHostCoherent = bMemoryTypeCoherent;
	}

	UE_LOG(LogWebNative, Display,
		TEXT("WebNativeBrowser: CreateHostVisibleTexture %dx%d ok (rowPitch=%llu, memSize=%llu, memType=%u, flags=0x%02X, cached=%d, coherent=%d)."),
		TextureSize.X, TextureSize.Y,
		static_cast<unsigned long long>(Layout.rowPitch),
		static_cast<unsigned long long>(Layout.size),
		MemoryTypeIndex,
		static_cast<uint32>(MemoryTypeFlags),
		bMemoryTypeCached ? 1 : 0,
		bMemoryTypeCoherent ? 1 : 0);

	return true;
}

// ---------------------------------------------------------------------------
// [M2] dma-buf 映射缓存（复用映射，不再每帧 mmap/munmap）
//
// 实测证据（麒麟 V10 + 海光 C86-4G + 砺算 Lisuan 7G100）：
//   memcpy=43.8~54.3ms flush=0.00ms mmap=0.22~0.29ms munmap=0.04~0.08ms
// mmap 本身不慢，但 8.29 MB / 4 KB = 2025 个页，每帧一张新映射 → memcpy 的
// 第一次触碰每页都要缺页，2025 × ~20µs ≈ 40 ms。把映射留下复用，缺页只在
// 第一帧付一次。
//
// 安全边界（缺一不可）：
//   1) 身份含 fstat 的 (st_dev, st_ino)：fd 号会被回收，光比 fd 号有误命中风险；
//   2) 每帧仍然 DMA_BUF_IOCTL_SYNC(START|READ) / SYNC(END|READ)：持久映射不会
//      改变缓存一致性要求，省掉它会读到 GPU 没刷出的旧帧；
//   3) 仍然 memcpy 到 CPU 侧的 HOST_VISIBLE 纹理：命中检测 / alpha 掩码 / 穿透
//      判定都依赖 CPU 像素，这条绝不能省；
//   4) 上限 4 条，淘汰时 munmap 一次，且只淘汰 RefCount == 0 的条目。
// ---------------------------------------------------------------------------
void FWebNativeBrowserRHIHelper::FlushCachedDmaBufMappings()
{
	int32 NumFlushed = 0;
	{
		FScopeLock Lock(&CachedDmaBufMappingsLock);
		for (FCachedDmaBufMapping& Entry : CachedDmaBufMappings)
		{
			if (Entry.Ptr != nullptr && Entry.MapSize > 0)
			{
				munmap(Entry.Ptr, static_cast<size_t>(Entry.MapSize));
				Entry.Ptr = nullptr;
				++NumFlushed;
			}
		}
		CachedDmaBufMappings.Reset();
	}

	if (NumFlushed > 0)
	{
		UE_LOG(LogWebNative, Display,
			TEXT("[WNB][XFER-CACHE] flushed %d cached dma-buf mapping(s) (munmap)."), NumFlushed);
	}
}

void FWebNativeBrowserRHIHelper::ReleaseCachedDmaBufMapping(void* Ptr)
{
	if (Ptr == nullptr)
	{
		return;
	}

	FScopeLock Lock(&CachedDmaBufMappingsLock);
	for (FCachedDmaBufMapping& Entry : CachedDmaBufMappings)
	{
		if (Entry.Ptr == Ptr && Entry.RefCount > 0)
		{
			--Entry.RefCount;
			Entry.LastUsedSeconds = FPlatformTime::Seconds();
			return;
		}
	}
}

void* FWebNativeBrowserRHIHelper::AcquireCachedDmaBufMapping(
	const FWebNativeLinuxDmaBufFrame& Frame, const FIntPoint& ImageSize, int32 MapSize,
	bool& bOutHit, bool& bOutCached, int32& OutCacheSize)
{
	bOutHit = false;
	bOutCached = false;
	OutCacheSize = 0;

	const FWebNativeLinuxDmaBufPlane& Plane = Frame.Planes[0];

	// fd 号会被内核回收：再用 (st_dev, st_ino) 锁定这块 dma-buf 对象本身。
	uint64 Inode = 0;
	uint64 Device = 0;
	struct stat StatInfo;
	if (fstat(Plane.FileDescriptor, &StatInfo) == 0)
	{
		Inode = static_cast<uint64>(StatInfo.st_ino);
		Device = static_cast<uint64>(StatInfo.st_dev);
	}

	FScopeLock Lock(&CachedDmaBufMappingsLock);
	OutCacheSize = CachedDmaBufMappings.Num();

	for (FCachedDmaBufMapping& Entry : CachedDmaBufMappings)
	{
		// [M2] 身份只用 (dev, ino) —— 不用 fd 号。
		// 实测：CEF 每帧交来的 fd 号都在变（84 → 134 → 136 → 25 → 32 → 24 …），
		// 但 st_ino 只有 3 个固定值（4090857 / 4118963 / 4089229）：同一个 dma-buf
		// 对象被 dup 出不同 fd 号反复交付。若把 fd 纳入身份，命中率只有 31%
		// （hitTotal=559/1800），等于白缓存；把 fd 去掉后 3 个对象正好占 3 个槽位。
		// 映射自己持有一份该 dma-buf 的引用（mmap 的 VMA 引着 inode），对象在我们
		// 缓存期间不会消失，ino 也不会被回收复用，所以 (dev,ino) 是稳定且唯一的身份。
		if (Entry.Ptr != nullptr
			&& Entry.Inode == Inode
			&& Entry.Device == Device
			&& Entry.Offset == Plane.Offset
			&& Entry.MapSize == MapSize
			&& Entry.Width == ImageSize.X
			&& Entry.Height == ImageSize.Y
			&& Entry.Stride == Plane.Stride
			&& Entry.Modifier == Frame.Modifier)
		{
			++Entry.RefCount;
			Entry.LastUsedSeconds = FPlatformTime::Seconds();
			// fd 号每帧都可能不同：只记最近的，方便日志对照。
			Entry.FileDescriptor = Plane.FileDescriptor;
			bOutHit = true;
			bOutCached = true;
			return Entry.Ptr;
		}
	}

	void* MappedPtr = mmap(nullptr, MapSize, PROT_READ, MAP_SHARED, Plane.FileDescriptor, Plane.Offset);
	if (MappedPtr == MAP_FAILED)
	{
		return nullptr;
	}

	// 选槽位：空槽 → 未满则新增 → 否则淘汰最久未用且没人持有的 → 都不行则不缓存。
	int32 SlotIndex = INDEX_NONE;
	for (int32 i = 0; i < CachedDmaBufMappings.Num(); ++i)
	{
		if (CachedDmaBufMappings[i].Ptr == nullptr)
		{
			SlotIndex = i;
			break;
		}
	}
	if (SlotIndex == INDEX_NONE && CachedDmaBufMappings.Num() < MAX_CACHED_DMABUF_MAPPINGS)
	{
		SlotIndex = CachedDmaBufMappings.AddDefaulted();
	}
	if (SlotIndex == INDEX_NONE)
	{
		int32 VictimIndex = INDEX_NONE;
		double OldestSeconds = 0.0;
		for (int32 i = 0; i < CachedDmaBufMappings.Num(); ++i)
		{
			const FCachedDmaBufMapping& Entry = CachedDmaBufMappings[i];
			if (Entry.RefCount == 0 && Entry.Ptr != nullptr
				&& (VictimIndex == INDEX_NONE || Entry.LastUsedSeconds < OldestSeconds))
			{
				VictimIndex = i;
				OldestSeconds = Entry.LastUsedSeconds;
			}
		}
		if (VictimIndex != INDEX_NONE)
		{
			munmap(CachedDmaBufMappings[VictimIndex].Ptr, static_cast<size_t>(CachedDmaBufMappings[VictimIndex].MapSize));
			SlotIndex = VictimIndex;
		}
	}

	// 容量满且每条都还在用：把裸映射交出去，调用方用完自己 munmap（bOutCached=false）。
	if (SlotIndex == INDEX_NONE)
	{
		UE_LOG(LogWebNative, Verbose,
			TEXT("[WNB][XFER-CACHE] cache full and busy, mapping fd=%d size=%d without caching."),
			Plane.FileDescriptor, MapSize);
		return MappedPtr;
	}

	FCachedDmaBufMapping& Entry = CachedDmaBufMappings[SlotIndex];
	Entry.FileDescriptor = Plane.FileDescriptor;
	Entry.Inode = Inode;
	Entry.Device = Device;
	Entry.Offset = Plane.Offset;
	Entry.MapSize = MapSize;
	Entry.Width = ImageSize.X;
	Entry.Height = ImageSize.Y;
	Entry.Stride = Plane.Stride;
	Entry.Modifier = Frame.Modifier;
	Entry.Ptr = MappedPtr;
	Entry.RefCount = 1;
	Entry.LastUsedSeconds = FPlatformTime::Seconds();
	bOutCached = true;
	OutCacheSize = CachedDmaBufMappings.Num();

	static int32 CacheInsertLogCount = 0;
	if ((++CacheInsertLogCount) <= 5 || (CacheInsertLogCount % 300) == 0)
	{
		UE_LOG(LogWebNative, Display,
			TEXT("[WNB][XFER-CACHE] new mapping fd=%d ino=%llu size=%d %dx%d stride=%d modifier=0x%llx cacheSize=%d #%d"),
			Plane.FileDescriptor, static_cast<unsigned long long>(Inode), MapSize,
			ImageSize.X, ImageSize.Y, Plane.Stride,
			static_cast<unsigned long long>(Frame.Modifier),
			CachedDmaBufMappings.Num(), CacheInsertLogCount);
	}

	return MappedPtr;
}

bool FWebNativeBrowserRHIHelper::UploadDmaBufToHostImage(
	const FWebNativeLinuxDmaBufFrame& Frame,
	FSlateTexture2DRHIRef* DestTexture,
	const FIntPoint& ContentSize)
{
	if (!bVulkanInitialized || !DestTexture)
	{
		return false;
	}

	if (Frame.Planes.IsEmpty() || Frame.Planes[0].FileDescriptor < 0)
	{
		return false;
	}

	// CEF's coded_size decides the copied extent and the mapped length. The UE
	// window/view size is only used when the frame reports no size at all.
	const FIntPoint ImageSize = WebNativeResolveDmaBufImageSize(Frame, ContentSize);
	if (ImageSize.X <= 0 || ImageSize.Y <= 0)
	{
		return false;
	}

	// CPU 无法按行读取 tiled（block-linear）缓冲：这里按 stride 逐行拷贝会把
	// tile 布局当成行优先，结果必然是花屏。tiled 帧只允许走 GPU 导入路径
	// （CopyTiledDmaBufToTexture）；否则明确失败，让调用方的失败连击计数把
	// 浏览器降级到 CEF 的 CPU OnPaint。
	if (Frame.Modifier != 0)
	{
		return false;
	}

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

	// A frame whose coded size does not match the persistent texture yet is
	// skipped for this frame only; the UE layer recreates the texture at the
	// coded size (once per size) instead of rebuilding it every frame.
	if (Entry->Size != ImageSize)
	{
		static bool bLoggedUploadSizeSkip = false;
		if (!bLoggedUploadSizeSkip)
		{
			bLoggedUploadSizeSkip = true;
			UE_LOG(LogWebNative, Display,
				TEXT("WebNativeBrowser: DMA-BUF frame skipped, texture not resized yet (dst=%dx%d coded=%dx%d)."),
				Entry->Size.X, Entry->Size.Y, ImageSize.X, ImageSize.Y);
		}
		return false;
	}

	const FWebNativeLinuxDmaBufPlane& Plane = Frame.Planes[0];

	// Guard against stale / recycled descriptors: right after a resize CEF can
	// hand over an fd that no longer covers the plane, and touching the mapping
	// would raise SIGBUS (observed as "Bus error (core dumped)").
	const int64 NeededBytes = WebNativeDmaBufRequiredBytes(Frame, ImageSize);
	const off_t ActualBytes = lseek(Plane.FileDescriptor, 0, SEEK_END);
	lseek(Plane.FileDescriptor, 0, SEEK_SET);
	if (ActualBytes > 0 && static_cast<int64>(ActualBytes) < NeededBytes)
	{
		static int32 ShortFdCount = 0;
		if ((++ShortFdCount) % 60 == 1)
		{
			UE_LOG(LogWebNative, Warning,
				TEXT("WebNativeBrowser: DMA-BUF descriptor too small (%lld < %lld bytes, %dx%d, stride=%d, tiled=%d); dropping the frame."),
				static_cast<long long>(ActualBytes), static_cast<long long>(NeededBytes),
				ImageSize.X, ImageSize.Y, Plane.Stride, Frame.Modifier != 0 ? 1 : 0);
		}
		return false;
	}

	// Never map (or read) past the descriptor's real size - that is what used to
	// raise SIGBUS when Plane.Size was trusted over lseek().
	const int32 MapSize = WebNativeDmaBufMapBytes(Plane, NeededBytes, static_cast<int64>(ActualBytes));
	if (MapSize <= 0)
	{
		return false;
	}

	// [M2] 复用映射：命中就直接拿上一帧的 ptr（0 次 mmap、0 次缺页），
	// 未命中才 mmap 并写进缓存。失效条件 = 身份任何一项变化（fd / dev / ino /
	// offset / size / 尺寸 / stride / modifier），以及析构 / 设备拆除时的 flush。
	const double MmapStartSeconds = FPlatformTime::Seconds();
	bool bCacheHit = false;
	bool bMappingCached = false;
	int32 CacheSize = 0;
	void* MappedPtr = AcquireCachedDmaBufMapping(Frame, ImageSize, MapSize, bCacheHit, bMappingCached, CacheSize);
	if (MappedPtr == nullptr)
	{
		static int32 MmapFailCount = 0;
		if ((++MmapFailCount) % 60 == 1)
		{
			UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: UploadDmaBufToHostImage mmap failed (fd=%d, size=%d, errno=%d)."),
				Plane.FileDescriptor, MapSize, errno);
		}
		return false;
	}
	const double MmapEndSeconds = FPlatformTime::Seconds();

	// [M2] 每帧仍然括一次 DMA_BUF_IOCTL_SYNC(START|READ) / SYNC(END|READ)。
	// 复用映射只省缺页，不省一致性：CEF 的 dma-buf 上没有隐式 fence（CEF #4313），
	// 不括就可能读到 GPU 还没刷出的旧内容。
	#if WN_HAVE_DMABUF_IOCTL_SYNC
	struct dma_buf_sync SyncStart = {};
	SyncStart.flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ;
	const bool bSyncStarted = (ioctl(Plane.FileDescriptor, DMA_BUF_IOCTL_SYNC, &SyncStart) == 0);
	#endif
	const double CopyStartSeconds = FPlatformTime::Seconds();

	const int32 BytesPerPixel = 4;
	const int32 CopyRowBytes = ImageSize.X * BytesPerPixel;
	const uint8* SrcRow = static_cast<const uint8*>(MappedPtr);
	uint8* DstRow = static_cast<uint8*>(Entry->MappedPtr);

	const bool bWholeBlockCopy = (static_cast<VkDeviceSize>(Plane.Stride) == Entry->RowPitch
		&& CopyRowBytes == static_cast<int32>(Entry->RowPitch));
	if (bWholeBlockCopy)
	{
		FMemory::Memcpy(DstRow, SrcRow, static_cast<SIZE_T>(Entry->RowPitch) * ImageSize.Y);
	}
	else
	{
		for (int32 Y = 0; Y < ImageSize.Y; ++Y)
		{
			FMemory::Memcpy(DstRow, SrcRow, CopyRowBytes);
			SrcRow += Plane.Stride;
			DstRow += Entry->RowPitch;
		}
	}
	const double CopyEndSeconds = FPlatformTime::Seconds();

	// [M2] 关闭 CPU 读区段（END|READ）——必须在 memcpy 之后、下次 GPU 复用之前。
	#if WN_HAVE_DMABUF_IOCTL_SYNC
	if (bSyncStarted)
	{
		struct dma_buf_sync SyncEnd = {};
		SyncEnd.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
		ioctl(Plane.FileDescriptor, DMA_BUF_IOCTL_SYNC, &SyncEnd);
	}
	#endif
	const double SyncEndSeconds = FPlatformTime::Seconds();

	// [M2] 日志节奏（前 5 帧 + 每 300 帧 + 第 1000 帧）在这里就定下来，因为下面的
	// 源/目的拆分诊断只在打日志的那几帧做（其余帧零额外开销）。
	static int32 XferLogCount = 0;
	++XferLogCount;
	const bool bLogXfer = (XferLogCount <= 5) || (XferLogCount % 300) == 0 || (XferLogCount == 1000);

	// [M2-DIAG] 把这次 8.29 MB 搬运拆成两段，判断慢在读源还是写目的：
	//   srcRead  = dma-buf 映射 → 本地 cached 缓冲（只测"读 dma-buf"）
	//   dstWrite = 本地缓冲      → HOST_VISIBLE 纹理（只测"写主机可见内存"）
	// 这是 M2 无效时决定下一步走 M3（GPU 搬，彻底不读 dma-buf）还是 M4（换目的端）
	// 的唯一实测依据。
	double DiagSrcReadMs = 0.0;
	double DiagDstWriteMs = 0.0;
	if (bLogXfer)
	{
		static TArray<uint8> DiagBuffer;
		const SIZE_T DiagBytes = static_cast<SIZE_T>(Entry->RowPitch) * static_cast<SIZE_T>(ImageSize.Y);
		if (static_cast<SIZE_T>(DiagBuffer.Num()) < DiagBytes)
		{
			DiagBuffer.SetNumUninitialized(static_cast<int32>(DiagBytes));
		}
		uint8* DiagPtr = DiagBuffer.GetData();
		const double DiagStartSeconds = FPlatformTime::Seconds();
		FMemory::Memcpy(DiagPtr, MappedPtr, DiagBytes);
		const double DiagMidSeconds = FPlatformTime::Seconds();
		FMemory::Memcpy(Entry->MappedPtr, DiagPtr, DiagBytes);
		const double DiagEndSeconds = FPlatformTime::Seconds();
		DiagSrcReadMs = (DiagMidSeconds - DiagStartSeconds) * 1000.0;
		DiagDstWriteMs = (DiagEndSeconds - DiagMidSeconds) * 1000.0;
	}

	// [M1] 非一致（non-coherent）主机可见内存：memcpy 只写进 CPU 缓存，必须显式
	// flush（GvkFlushMappedMemoryRanges 在 LoadVulkanDeviceFunctions 里已加载），
	// 否则 GPU 会采样到未回写的旧内容（译文/花屏）。
	// offset 取 0（vkMapMemory 从 0 开始映射），size 用 VK_WHOLE_SIZE 可省掉
	// limits.nonCoherentAtomSize 的对齐计算，对整块 allocation 也合法。
	double FlushMs = 0.0;
	if (!Entry->bHostCoherent)
	{
		const double FlushStartSeconds = FPlatformTime::Seconds();
		if (GvkFlushMappedMemoryRanges != nullptr && Entry->Memory != VK_NULL_HANDLE)
		{
			VkMappedMemoryRange Range = {};
			Range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
			Range.memory = Entry->Memory;
			Range.offset = 0;
			Range.size = VK_WHOLE_SIZE;
			const VkResult FlushResult = GvkFlushMappedMemoryRanges(VulkanDevice, 1, &Range);
			if (FlushResult != VK_SUCCESS)
			{
				static int32 FlushFailCount = 0;
				if ((++FlushFailCount) % 60 == 1)
				{
					UE_LOG(LogWebNative, Warning,
						TEXT("WebNativeBrowser: UploadDmaBufToHostImage vkFlushMappedMemoryRanges failed (VkResult=%d, memType=%u)."),
						static_cast<int32>(FlushResult), Entry->MemoryTypeIndex);
				}
			}
		}
		else
		{
			static int32 FlushUnavailableCount = 0;
			if ((++FlushUnavailableCount) % 60 == 1)
			{
				UE_LOG(LogWebNative, Warning,
					TEXT("WebNativeBrowser: UploadDmaBufToHostImage non-coherent memory but vkFlushMappedMemoryRanges unavailable (memType=%u); frame may be stale."),
					Entry->MemoryTypeIndex);
			}
		}
		FlushMs = (FPlatformTime::Seconds() - FlushStartSeconds) * 1000.0;
	}

	const double MunmapStartSeconds = FPlatformTime::Seconds();
	// [M2] 缓存命中/已入缓存 → 只减引用计数，映射留给下一帧复用（munmap 留到
	// 淘汰或 flush 时做，每条恰好一次）；只有"缓存满且全在用"的裸映射当场释放。
	if (!bMappingCached)
	{
		munmap(MappedPtr, MapSize);
	}
	ReleaseCachedDmaBufMapping(MappedPtr);
	const double UploadEndSeconds = FPlatformTime::Seconds();

	// [M2] 计时日志：hit 命中 / memcpy 拷贝 / sync 两个 ioctl / total 整段 / 源读与
	// 目的写拆分，后面仍带 memtype 等 M1 字段，便于和 M1、对照包逐项比；
	// hitTotal/xferTotal 是累计命中率，用来判定映射复用是否真的生效。
	static int32 XferHitTotal = 0;
	static int32 XferTotal = 0;
	++XferTotal;
	if (bCacheHit)
	{
		++XferHitTotal;
	}
	if (bLogXfer)
	{
		const double MmapMs = (MmapEndSeconds - MmapStartSeconds) * 1000.0;
		const double CopyMs = (CopyEndSeconds - CopyStartSeconds) * 1000.0;
		const double SyncMs = ((CopyStartSeconds - MmapEndSeconds) + (SyncEndSeconds - CopyEndSeconds)) * 1000.0;
		const double MunmapMs = (UploadEndSeconds - MunmapStartSeconds) * 1000.0;
		const double TotalMs = (UploadEndSeconds - MmapStartSeconds) * 1000.0;
		UE_LOG(LogWebNative, Display,
			TEXT("[WNB][XFER] y=%d hit=%d memcpy=%.2fms sync=%.2fms total=%.2fms fd=%d cacheSize=%d #%d mmap=%.2fms munmap=%.2fms flush=%.2fms srcRead=%.2fms dstWrite=%.2fms memtype=0x%02X(cached=%d,coherent=%d,idx=%u) rows=%d block=%d cachedMapping=%d hitTotal=%d/%d"),
			ImageSize.Y, bCacheHit ? 1 : 0, CopyMs, SyncMs, TotalMs,
			Plane.FileDescriptor, CacheSize, XferLogCount,
			MmapMs, MunmapMs, FlushMs, DiagSrcReadMs, DiagDstWriteMs,
			static_cast<uint32>(Entry->MemoryPropertyFlags),
			(Entry->MemoryPropertyFlags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) ? 1 : 0,
			Entry->bHostCoherent ? 1 : 0,
			Entry->MemoryTypeIndex,
			ImageSize.Y, bWholeBlockCopy ? 1 : 0, bMappingCached ? 1 : 0,
			XferHitTotal, XferTotal);
	}

	static int32 UploadCount = 0;
	if (++UploadCount <= 3)
	{
		UE_LOG(LogWebNative, Display,
			TEXT("WebNativeBrowser: UploadDmaBufToHostImage #%d %dx%d (mmap+vkMapMemory, srcStride=%d, dstRowPitch=%llu)."),
			UploadCount, ImageSize.X, ImageSize.Y, Plane.Stride,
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

	for (int32 i = PendingDmaBufCleanups.Num() - 1; i >= 0; --i)
	{
		FPendingDmaBufCleanup* Entry = PendingDmaBufCleanups[i];
		const VkResult Result = vkGetFenceStatus(VulkanDevice, Entry->Fence);

		if (Result == VK_SUCCESS)
		{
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
		}
		else
		{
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

	static int32 CleanupTickCounter = 0;
	if (++CleanupTickCounter % 500 == 0 && PendingDmaBufCleanups.Num() > 0)
	{
		UE_LOG(LogWebNative, Display,
			TEXT("WebNativeBrowser: DMA-BUF cleanup pending=%d (tick=%d)."),
			PendingDmaBufCleanups.Num(), CleanupTickCounter);
	}

	constexpr int32 MaxPendingCleanups = 16;
	if (PendingDmaBufCleanups.Num() >= MaxPendingCleanups)
	{
		UE_LOG(LogWebNative, Warning,
			TEXT("WebNativeBrowser: DMA-BUF async cleanup queue overflow (%d entries). Blocking on oldest fence."),
			PendingDmaBufCleanups.Num());

		FPendingDmaBufCleanup* Oldest = PendingDmaBufCleanups[0];
		const VkResult WaitResult = vkWaitForFences(VulkanDevice, 1, &Oldest->Fence, VK_TRUE, 100000000ULL);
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
#endif

#if PLATFORM_WINDOWS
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
			return EWebNativeAlphaTilePollResult::Pending;
		}

		if (!bBlocking)
		{
			return EWebNativeAlphaTilePollResult::Pending;
		}
		FPlatformProcess::SleepNoStats(GWebNativeD3D12WaitSleepSeconds);
	}
}

#endif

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

