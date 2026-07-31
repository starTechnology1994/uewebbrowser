#pragma once

#include "CoreMinimal.h"
#include "Templates/Function.h"
#include "WebNativeVersionCompatibility.h"

// These public RHI APIs landed in different engine releases. Keep the gates
// separate: folding them into one "5.5+" switch breaks UE 5.5 Vulkan and
// UE 5.5-5.7 D3D12 builds.
#define WN_D3D12_HAS_RUN_ON_QUEUE WN_UE5_4_PLUS
#define WN_VULKAN_HAS_EXTERNAL_IMAGE_CALLBACK WN_UE5_5_PLUS
#define WN_VULKAN_HAS_RUN_ON_QUEUE WN_UE5_6_PLUS
#define WN_D3D12_HAS_NO_MGPU_DEVICE WN_UE5_8_PLUS

class FSlateTexture2DRHIRef;

#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#include "Microsoft/COMPointer.h"

#include "ID3D12DynamicRHI.h"

// d3d11on12.h pulls in the system d3d12.h which is incompatible with UE5's
// AgilitySDK (missing D3D12_RESOURCE_FLAG_USE_TIGHT_ALIGNMENT and friends).
// Forward-declare d3d11on12 entry point and resource-flags struct. We avoid
// #include <d3d11on12.h> because the SDK header pulls in a fresh copy of
// <d3d12.h> which collides with UE5's AgilitySDK d3d12.h (different
// D3D12_TEXTURE_COPY_LOCATION layout, different IIDs, etc.). Instead we
// reconstruct the ID3D11On12Device vtable by hand — it has exactly three
// methods and inherits directly from IUnknown, so the layout is stable
// across Windows 10 1809+ and Windows 11.
#include "Windows/AllowWindowsPlatformTypes.h"
#include "d3d11.h"
#include "d3d11_1.h"
#include "d3d12.h"

// D3D11_RESOURCE_FLAGS is normally only declared inside d3d11on12.h, but
// the struct is stable since Win10 1809 (only UINT fields), so we declare
// it here.
typedef struct D3D11_RESOURCE_FLAGS
{
	UINT BindFlags;
	UINT MiscFlags;
	UINT CPUAccessFlags;
	UINT StructureByteStride;
} D3D11_RESOURCE_FLAGS;

// Mirrors Windows SDK d3d11on12.h's ID3D11On12Device. MUST inherit from
// IUnknown (not ID3D11Device) — that's what the SDK header does and the
// vtable layout is keyed off the IUnknown base. The interface IID
// {85611e73-70a9-490e-9614-a9e302777904} matches IID_ID3D11On12Device.
MIDL_INTERFACE("85611e73-70a9-490e-9614-a9e302777904")
ID3D11On12DeviceShim : public IUnknown
{
public:
	virtual HRESULT STDMETHODCALLTYPE CreateWrappedResource(
		_In_ IUnknown *pResource12,
		_In_ const D3D11_RESOURCE_FLAGS *pFlags11,
		_In_ D3D12_RESOURCE_STATES InState,
		_In_ D3D12_RESOURCE_STATES OutState,
		_In_ REFIID riid,
		_COM_Outptr_opt_ void **ppResource11) = 0;
	virtual void STDMETHODCALLTYPE ReleaseWrappedResources(
		_In_reads_( NumResources ) ID3D11Resource *const *ppResources,
		UINT NumResources) = 0;
	virtual void STDMETHODCALLTYPE AcquireWrappedResources(
		_In_reads_( NumResources ) ID3D11Resource *const *ppResources,
		UINT NumResources) = 0;
};
typedef HRESULT (WINAPI *PFN_D3D11On12CreateDevice)(
	IUnknown *pDevice,
	UINT Flags,
	const D3D_FEATURE_LEVEL *pFeatureLevels,
	UINT FeatureLevels,
	IUnknown *const *ppCommandQueues,
	UINT NumQueues,
	UINT NodeMask,
	ID3D11Device **ppDevice,
	ID3D11DeviceContext **ppImmediateContext,
	D3D_FEATURE_LEVEL *pChosenFeatureLevel);

#include "Windows/HideWindowsPlatformTypes.h"
#endif

#if PLATFORM_LINUX
// IVulkanDynamicRHI pulls in vulkan.h with the platform's Vk definitions.
#include "IVulkanDynamicRHI.h"
#endif

// Cross-version RHI compatibility helpers.
// The following APIs are unavailable on older engine versions:
//   - IVulkanDynamicRHI::RHIGetLoadedDeviceExtensions (UE 5.5)
//   - IVulkanDynamicRHI::RHIRunOnQueue (UE 5.6)
//   - ID3D12DynamicRHI::RHIRunOnQueue (UE 5.4)
//   - ID3D12DynamicRHI::RHIGetDevice_NoMGPU (UE 5.8)
//   - FAnsiString (added in UE 5.5)
//   - FVulkanRHIExternalImageDeleteCallbackInfo (added in UE 5.5)
//
// Older releases use version-specific equivalents:
//   - Vulkan copy submits are inserted into UE's RHI command stream on 5.1-5.5.
//   - Vulkan RHIGetLoadedDeviceExtensions: fall back to RHIGetAllDeviceExtensions
//     and check by extension name (less efficient but always available).
//   - D3D12 RHIRunOnQueue: call ExecuteCommandLists on RHIGetCommandQueue() directly.
//   - D3D12 RHIGetDevice_NoMGPU: call RHIGetDevice(0) (single-GPU only).
//   - FAnsiString: fall back to FString (extension names are ASCII-only).
//   - FVulkanRHIExternalImageDeleteCallbackInfo: minimal stub struct.
//
// Both paths share the same call sites in WebNativeBrowserRHIHelper.cpp through the
// WebNativeRHICompat inlined namespace below.

#if !WN_VULKAN_HAS_EXTERNAL_IMAGE_CALLBACK
// UE5.1-5.4: FAnsiString was added in UE5.5. Fall back to FString — Vulkan
// extension names and Linux device strings are ASCII-only.
using FAnsiString = FString;

// UE5.1-5.4: FVulkanRHIExternalImageDeleteCallbackInfo was added in UE5.5.
// RHICreateTexture2DFromResource on these versions does NOT accept a delete
// callback, so this type is only used as a placeholder in source code.
struct FVulkanRHIExternalImageDeleteCallbackInfo
{
	void* UserData = nullptr;
	void (*Function)(void*) = nullptr;
};
#endif

// Linux Vulkan DMA-BUF acceleration uses RHIRunOnQueue on UE 5.6+.
// On UE 5.1-5.5, the compatibility path supplies equivalent ordering so
// DMA-BUF can still be used; OnPaint CPU fallback is the last resort if Vulkan
// extension probing fails.
#if PLATFORM_LINUX
#ifndef WN_USE_VULKAN_DMABUF
// Linux CEF 144+ ships with native pixmap (DMA-BUF) OnAcceleratedPaint support
// (cef_types_linux.h: plane_count / modifier / planes[].fd). We import the
// DMA-BUF file descriptors directly into a UE5 Vulkan texture for zero-copy
// GPU compositing. The path falls back to OnPaint (CPU) if DMA-BUF extension
// probing fails at runtime.
#define WN_USE_VULKAN_DMABUF 1
#endif
#endif

// ---------- Cross-version RHI compat shim ----------
namespace WebNativeRHICompat
{
#if PLATFORM_LINUX
	// Submit work on the Vulkan graphics queue, mirroring IVulkanDynamicRHI::RHIRunOnQueue
	// (UE 5.5+). On older engines we drive the queue directly.
	inline void RunOnVulkanGraphicsQueue(
		IVulkanDynamicRHI* VulkanRHI,
		TFunction<void(VkQueue)>&& CodeToRun,
		bool bWaitForSubmission)
	{
#if WN_VULKAN_HAS_RUN_ON_QUEUE
		VulkanRHI->RHIRunOnQueue(EVulkanRHIRunOnQueueType::Graphics, MoveTemp(CodeToRun), bWaitForSubmission);
#else
		// Older engines: call the queue directly. The RHI exposes it as the only valid
		// submission path; the engine itself uses vkQueueSubmit from the RHI thread.
		VkQueue Queue = VulkanRHI->RHIGetGraphicsVkQueue();
		if (Queue != VK_NULL_HANDLE)
		{
			CodeToRun(Queue);
		}
		else if (bWaitForSubmission)
		{
			// Caller expected synchronous semantics; ensure CodeToRun runs to maintain that.
			CodeToRun(VK_NULL_HANDLE);
		}
#endif
	}

	// Query loaded Vulkan device extensions (UE 5.5+ uses RHIGetLoadedDeviceExtensions).
	// Falls back to RHIGetAllDeviceExtensions and string-matches the names.
	inline TArray<FAnsiString> GetLoadedVulkanDeviceExtensions(IVulkanDynamicRHI* VulkanRHI)
	{
#if WN_VULKAN_HAS_EXTERNAL_IMAGE_CALLBACK
		return VulkanRHI->RHIGetLoadedDeviceExtensions();
#else
		TArray<FAnsiString> Result;
		VkPhysicalDevice PhysDev = VulkanRHI->RHIGetVkPhysicalDevice();
		if (PhysDev == VK_NULL_HANDLE)
		{
			return Result;
		}
		TArray<VkExtensionProperties> All = VulkanRHI->RHIGetAllDeviceExtensions(PhysDev);
		Result.Reserve(All.Num());
		for (const VkExtensionProperties& Ext : All)
		{
			Result.Emplace(Ext.extensionName);
		}
		return Result;
#endif
	}
#endif // PLATFORM_LINUX

#if PLATFORM_WINDOWS
	// Submit work on the D3D12 graphics queue (UE 5.5+ uses ID3D12DynamicRHI::RHIRunOnQueue).
	// On older engines we use the publicly-exposed RHIGetCommandQueue() directly.
	inline void RunOnD3D12GraphicsQueue(
		ID3D12DynamicRHI* D3D12RHI,
		TFunction<void(ID3D12CommandQueue*)>&& CodeToRun,
		bool /*bWaitForSubmission*/)
	{
#if WN_D3D12_HAS_RUN_ON_QUEUE
		D3D12RHI->RHIRunOnQueue(ED3D12RHIRunOnQueueType::Graphics, MoveTemp(CodeToRun), true);
#else
		ID3D12CommandQueue* Queue = D3D12RHI->RHIGetCommandQueue();
		if (Queue)
		{
			CodeToRun(Queue);
		}
#endif
	}

	// Get the primary D3D12 device (UE 5.5+ uses RHIGetDevice_NoMGPU).
	inline ID3D12Device* GetD3D12PrimaryDevice(ID3D12DynamicRHI* D3D12RHI)
	{
#if WN_D3D12_HAS_NO_MGPU_DEVICE
		return D3D12RHI->RHIGetDevice_NoMGPU();
#else
		return D3D12RHI->RHIGetDevice(0);
#endif
	}
#endif // PLATFORM_WINDOWS
} // namespace WebNativeRHICompat

// Linux DMA-BUF frame descriptor — a lightweight copy of the information CEF
// passes through OnAcceleratedPaint for native-pixmap frames.
// Defined as plain structs so the rendering layer doesn't need to include CEF
// headers itself; the OnAcceleratedPaint bridge populates them from
// cef_accelerated_paint_native_pixmap_plane_t.
#if PLATFORM_LINUX && WN_USE_VULKAN_DMABUF
struct FWebNativeLinuxDmaBufPlane
{
	int32 FileDescriptor = -1;  // DMA-BUF fd (duplicated for Vulkan ownership)
	int32 Stride = 0;           // row pitch in bytes
	int32 Offset = 0;           // byte offset within the buffer
	int32 Size = 0;             // total plane size in bytes
};

struct FWebNativeLinuxDmaBufFrame
{
	uint64 Modifier = 0;        // DRM format modifier
	bool bBGRA = true;          // true = VK_FORMAT_B8G8R8A8_UNORM, false = VK_FORMAT_R8G8B8A8_UNORM
	TArray<FWebNativeLinuxDmaBufPlane> Planes;
	FIntPoint SourceSize = FIntPoint::ZeroValue;  // Actual DMA-BUF pixel dimensions (may differ from UE5 ViewSize in windowed mode)
};
#endif

// Convert ERHIInterfaceType to a human-readable string for logging.
const TCHAR* RHIInterfaceTypeToString(ERHIInterfaceType InType);

class FWebNativeBrowserRHIHelper
{
public:
	FWebNativeBrowserRHIHelper();
	~FWebNativeBrowserRHIHelper();

	static bool IsSupported();
	static uint64 GetRHIAdapterLuid();

	// Duplicate / close a CEF shared-texture NT handle. CEF recycles shared
	// textures when OnAcceleratedPaint returns; the handle must be duplicated
	// before the callback returns so that OpenSharedHandle on the RHI thread
	// still sees a valid kernel object. CloseSharedHandle releases the
	// duplicated handle after the async copy has consumed it.
	static void* DuplicateSharedHandle(void* SourceHandle);
	static void CloseSharedHandle(void* Handle);

	bool IsReady() const;
	FSlateTexture2DRHIRef* CreateTexture(const FIntPoint& TextureSize);
	void ReleaseTexture(FSlateTexture2DRHIRef*& SlateTexture);
	bool CopySharedTextureSync(FSlateTexture2DRHIRef* SlateTexture, void* SharedHandle, const FIntRect& DirtyRect);
	bool ReadTextureAlpha(FSlateTexture2DRHIRef* SlateTexture, int32 X, int32 Y, int32 SampleBlockSize, uint8& OutMaxAlpha, bool bBlocking = false);

#if PLATFORM_LINUX && WN_USE_VULKAN_DMABUF
	// Plan D: persistent HOST_VISIBLE VkImage + vkMapMemory (zero staging buffer).
	//
	// CreateHostVisibleTexture creates a LINEAR-tiling VkImage backed by
	// HOST_VISIBLE|HOST_COHERENT VkDeviceMemory, maps it once with vkMapMemory,
	// and wraps the VkImage as an FRHITexture via RHICreateTexture2DFromResource
	// so Slate can sample it. The mapped pointer is cached on this helper and
	// reused every frame.
	//
	// UploadDmaBufToHostImage mmap's the CEF DMA-BUF fd and memcpy's the
	// content rows directly into the pre-mapped VkDeviceMemory. No staging
	// buffer, no FStagingManager, no FDeviceMemoryManager pool growth — memory
	// usage is fixed at width*height*4 bytes regardless of frame rate.
	//
	// The texture persists across frames; only recreated on resize. The
	// underlying VkImage/VkDeviceMemory is destroyed via the
	// ExternalDeleteCallback when UE5 releases the FRHITexture.
	bool CreateHostVisibleTexture(const FIntPoint& TextureSize, FSlateTexture2DRHIRef*& OutTexture);
	bool UploadDmaBufToHostImage(const FWebNativeLinuxDmaBufFrame& Frame, FSlateTexture2DRHIRef* DestTexture, const FIntPoint& ContentSize);
#endif

#if PLATFORM_LINUX && WN_USE_VULKAN_DMABUF
	// Wrap a freshly-created DMA-BUF-backed Vulkan image as a UE5 FRHITexture
	// so the Slate widget can sample it directly. Zero blit, zero GPU copy —
	// the GPU just reads from the imported DMA-BUF during the Slate composite.
	// The returned texture owns the VkImage; when UE5 releases the texture
	// our external-delete callback destroys the underlying Vulkan resources.
	bool CreateSlateTextureFromDmaBuf(const FWebNativeLinuxDmaBufFrame& Frame, FSlateTexture2DRHIRef*& OutTexture, FIntPoint& OutImageSize);

	// Step 1 of zero-copy (CEF IPC thread safe, no RHI):
	// Import DMA-BUF fd → VkImage + VkDeviceMemory, then issue the
	// ownership transfer barrier.  Returns the raw Vulkan resources and
	// metadata (content size, RHI size, BGRA flag).  The caller must pass
	// these to WrapDmaBufAsSlateTexture on the game thread.
	bool ImportAndBarrierDmaBuf(const FWebNativeLinuxDmaBufFrame& Frame,
		uint64& OutVkImage, uint64& OutVkMemory, void*& OutPayload,
		FIntPoint& OutRhiSize, FIntPoint& OutContentSize, bool& bOutBGRA);

	// Step 2 of zero-copy (GAME THREAD ONLY):
	// Wrap a pre-imported VkImage + VkDeviceMemory as an FRHITexture via
	// RHICreateTexture2DFromResource and return a FSlateTexture2DRHIRef.
	// Takes ownership of the Vulkan resources; the ExternalDeleteCallback
	// will destroy them when UE5 releases the texture.
	bool WrapDmaBufAsSlateTexture(
		uint64 InVkImage, uint64 InVkMemory, void* InPayload,
		const FIntPoint& RhiSize, const FIntPoint& ContentSize, bool bBGRA,
		FSlateTexture2DRHIRef*& OutTexture, FIntPoint& OutImageSize);

	// Step 2 variant: returns the raw FRHITexture (FTextureRHIRef) without
	// wrapping it in a FSlateTexture2DRHIRef.  Use this with the texture
	// pool to avoid per-frame FSlateTexture2DRHIRef heap allocation.
	bool WrapDmaBufAsRHITexture(
		uint64 InVkImage, uint64 InVkMemory, void* InPayload,
		const FIntPoint& RhiSize, const FIntPoint& ContentSize, bool bBGRA,
		FTextureRHIRef& OutRHITexture, FIntPoint& OutImageSize);

	// Copy DMA-BUF frame content into a persistent UE5 Slate texture.
	// Mirrors the Windows DuplicateSharedHandle→CopySharedTextureSync flow:
	//   1. Import DMA-BUF fd → temp VkImage (LINEAR, UNORM)
	//   2. Pipeline barrier (EXTERNAL → Graphics queue family ownership transfer)
	//   3. vkCmdCopyImage (temp → persistent VkImage, clips stride padding)
	//   4. Layout transition on persistent image (TRANSFER_DST → SHADER_READ_ONLY)
	//   5. Destroy temp VkImage
	//
	// DestTexture must be a persistent Slate texture created by CreateTexture
	// (SRGB, RenderTargetable, OPTIMAL tiling). ContentSize is the actual
	// web-page pixel dimensions — only ContentSize.X pixel columns are copied,
	// discarding DMA-BUF stride padding on the right.
	bool CopyDmaBufToTexture(const FWebNativeLinuxDmaBufFrame& Frame, FSlateTexture2DRHIRef* DestTexture, const FIntPoint& ContentSize);
#endif

private:
	bool EnsureShareable(FSlateTexture2DRHIRef* SlateTexture);
	bool ReadTextureAlphaD3D12(FSlateTexture2DRHIRef* SlateTexture, int32 X, int32 Y, int32 SampleBlockSize, uint8& OutMaxAlpha);

#if PLATFORM_LINUX && WN_USE_VULKAN_DMABUF
	// Import a DMA-BUF frame shared by CEF into a Vulkan image.
	// On success the caller owns OutImage and OutMemory; release with ReleaseDmaBufSharedImage.
	bool ImportDmaBufSharedImage(const FWebNativeLinuxDmaBufFrame& Frame, const FIntPoint& ImageSize, VkImage& OutImage, VkDeviceMemory& OutMemory);
	// Release the DMA-BUF-backed Vulkan image and memory (called from the
	// ExternalDeleteCallback when UE5's FRHITexture is destroyed).
	void ReleaseDmaBufSharedImage(VkImage Image, VkDeviceMemory Memory);

	// Issue a DMA-BUF acquire barrier: transfers ownership from CEF's GPU
	// queue (VK_QUEUE_FAMILY_EXTERNAL) to UE5's Vulkan queue with a
	// pipeline barrier. This ensures the DMA-BUF content is visible to
	// UE5's shader reads. Called once per imported frame.
	bool EnsureDmaBufAcquireBarrier(VkImage Image);
#endif

	// External-delete callback invoked by UE5 when the FRHITexture wrapper
	// created by RHICreateTexture2DFromResource is destroyed. We destroy the
	// underlying VkImage and VkDeviceMemory here.
	static void OnExternalDmaBufImageDeleted(void* UserData);

	TMap<FSlateTexture2DRHIRef*, TSharedPtr<void>> SlateTextureHandles;

#if PLATFORM_WINDOWS
	TComPtr<ID3D11Device> D3D11Device;
	TComPtr<ID3D11DeviceContext> D3D11DeviceContext;
	D3D_FEATURE_LEVEL D3D11DeviceFeatureLevel = D3D_FEATURE_LEVEL_11_0;
	TComPtr<ID3D11Query> D3D11CopySyncQuery;

	// Cached D3D11 wrapper for the UE destination texture (D3D11 RHI only).
	FSlateTexture2DRHIRef* CachedDestSlateTexture = nullptr;
	TComPtr<ID3D11Texture2D> CachedDestD3D11Texture;

	// D3D12 pure path: cached command allocator and fence for efficient
	// per-frame texture copies without creating a D3D11 device.
	TComPtr<ID3D12CommandAllocator> D3D12CopyAllocator;
	TComPtr<ID3D12Fence> D3D12CopyFence;
	uint64 D3D12CopyFenceValue = 0;
	HANDLE D3D12CopyFenceEvent = nullptr;
	TComPtr<ID3D12GraphicsCommandList> D3D12CopyCmdList;

	// D3D12 alpha readback (independent from copy path to avoid cross-thread races)
	TComPtr<ID3D12CommandAllocator> D3D12ReadbackAllocator;
	TComPtr<ID3D12Fence> D3D12ReadbackFence;
	uint64 D3D12ReadbackFenceValue = 0;
	HANDLE D3D12ReadbackFenceEvent = nullptr;
	TComPtr<ID3D12GraphicsCommandList> D3D12ReadbackCmdList;
	TComPtr<ID3D12Resource> D3D12ReadbackBuffer;

	TComPtr<ID3D11Texture2D> AlphaReadbackTexture;
	FIntPoint AlphaReadbackTextureSize = FIntPoint::ZeroValue;
	FIntPoint AlphaReadbackPendingOrigin = FIntPoint::ZeroValue;
	FIntPoint AlphaReadbackPendingSize = FIntPoint::ZeroValue;
	bool bAlphaReadbackPending = false;
	bool bD3DDeviceRemoved = false;
	bool bLoggedCefSharedTextureOpenFailure = false;
#elif PLATFORM_LINUX && WN_USE_VULKAN_DMABUF
	// Vulkan device acquired from UE5's RHI (not owned by this class)
	VkDevice VulkanDevice = VK_NULL_HANDLE;
	VkPhysicalDevice VulkanPhysicalDevice = VK_NULL_HANDLE;
	uint32_t VulkanQueueFamilyIndex = UINT32_MAX;
	VkQueue VulkanQueue = VK_NULL_HANDLE;
	VkCommandPool VulkanCommandPool = VK_NULL_HANDLE;
	FCriticalSection VulkanCommandPoolLock;
	bool bVulkanInitialized = false;

	// Acquire Vulkan device/queue from UE5's RHI
	bool TryAcquireVulkanDevice();
	void ReleaseVulkanDevice();
	bool AllocateVulkanCommandBuffer(VkCommandBuffer& OutCommandBuffer);
	void FreeVulkanCommandBuffer(VkCommandBuffer CommandBuffer);

	// Async DMA-BUF GPU copy cleanup.
	// CopyDmaBufToTexture submits vkCmdCopyImage + a fence via external
	// vkQueueSubmit, then stores {Fence, CmdBuf, SrcImage, SrcMemory} here
	// so the RHI thread is NOT blocked on vkWaitForFences.  Tick polls
	// with vkGetFenceStatus (non-blocking) and destroys resources when
	// the fence signals.
	struct FPendingDmaBufCleanup
	{
		VkFence Fence = VK_NULL_HANDLE;
		VkCommandBuffer CmdBuf = VK_NULL_HANDLE;
		VkImage SrcImage = VK_NULL_HANDLE;
		VkDeviceMemory SrcMemory = VK_NULL_HANDLE;
		FIntPoint ContentSize;
	};

	TArray<FPendingDmaBufCleanup*> PendingDmaBufCleanups;
	FCriticalSection PendingDmaBufCleanupLock;

	// Plan D: persistent HOST_VISIBLE texture for zero-staging DMA-BUF upload.
	// Tracks the per-texture mapped pointer so UploadDmaBufToHostImage can
	// memcpy directly without going through RHILockTexture2D (which would
	// re-enter FStagingManager and re-introduce the leak).
	struct FHostMappedTexture
	{
		VkImage Image = VK_NULL_HANDLE;
		VkDeviceMemory Memory = VK_NULL_HANDLE;
		void* MappedPtr = nullptr;       // persistent vkMapMemory pointer
		VkDeviceSize MappedSize = 0;
		VkDeviceSize RowPitch = 0;       // VkImage row pitch (bytes per row)
		FIntPoint Size = FIntPoint::ZeroValue;
	};
	TMap<FSlateTexture2DRHIRef*, FHostMappedTexture> HostMappedTextures;
	FCriticalSection HostMappedTexturesLock;

	// Staging buffer pool for Plan B (mmap + RHIUpdateTexture2D).
	// A ring buffer of N pre-allocated buffers avoids per-frame malloc/free
	// which causes memory fragmentation and RSS growth over long sessions.
	struct FStagingBuffer
	{
		uint8* Data = nullptr;
		int32 Size = 0;
		bool bInUse = false;       // allocated to a frame, pending GPU upload
	};
	static constexpr int32 STAGING_POOL_SIZE = 4;
	FStagingBuffer StagingPool[STAGING_POOL_SIZE];
	int32 StagingPoolIndex = 0;
	FCriticalSection StagingPoolLock;

public:
	void ProcessAsyncDmaBufCleanup();
#endif
};
