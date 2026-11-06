// Copyright (c) 2026 StarTechnology. All rights reserved.

#include "WebNativeBrowserCoreModule.h"

#include "Containers/Array.h"
#include "WebNativeLog.h"
#include "LicenseManager.h"
#include "SWebNativeBrowser.h"
#include "WNBEngine.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/CoreDelegates.h"
#include "Misc/EngineVersion.h"
#include "Misc/OutputDeviceHelper.h"
#include "Misc/Paths.h"
#include "Framework/Application/SlateApplication.h"
#include "RHI.h"
// UE 5.7 起 GRHIAdapterName / GRHIVendorId 从 RHI.h 迁到 RHIGlobals.h；
// 5.1~5.6 没有这个头，用 __has_include 兼容两代。
#if __has_include("RHIGlobals.h")
#include "RHIGlobals.h"
#endif

#if PLATFORM_LINUX
#include <dlfcn.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#endif

#if PLATFORM_WINDOWS
#include <winsock2.h>
#include <ws2tcpip.h>
#endif

DEFINE_LOG_CATEGORY(LogWebNative);

#if PLATFORM_LINUX
namespace
{
	const TCHAR* WnbVendorToString(EWnbGpuVendor Vendor)
	{
		switch (Vendor)
		{
		case EWnbGpuVendor::Nvidia: return TEXT("Nvidia");
		case EWnbGpuVendor::Intel:  return TEXT("Intel");
		case EWnbGpuVendor::Amd:    return TEXT("Amd");
		case EWnbGpuVendor::Lisuan: return TEXT("Lisuan");
		case EWnbGpuVendor::Other:  return TEXT("Other");
		default:                    return TEXT("Unknown");
		}
	}

	EWnbGpuVendor WnbVendorFromAdapterName(const FString& Name)
	{
		if (Name.IsEmpty())
		{
			return EWnbGpuVendor::Unknown;
		}
		if (Name.Contains(TEXT("NVIDIA"), ESearchCase::IgnoreCase) ||
			Name.Contains(TEXT("GeForce"), ESearchCase::IgnoreCase) ||
			Name.Contains(TEXT("Quadro"), ESearchCase::IgnoreCase) ||
			Name.Contains(TEXT("Tesla"), ESearchCase::IgnoreCase))
		{
			return EWnbGpuVendor::Nvidia;
		}
		if (Name.Contains(TEXT("Intel"), ESearchCase::IgnoreCase))
		{
			return EWnbGpuVendor::Intel;
		}
		if (Name.Contains(TEXT("AMD"), ESearchCase::IgnoreCase) ||
			Name.Contains(TEXT("Radeon"), ESearchCase::IgnoreCase))
		{
			return EWnbGpuVendor::Amd;
		}
		if (Name.Contains(TEXT("Lisuan"), ESearchCase::IgnoreCase))
		{
			return EWnbGpuVendor::Lisuan;
		}
		return EWnbGpuVendor::Unknown;
	}

	EWnbGpuVendor WnbVendorFromPciId(uint32 VendorId)
	{
		switch (VendorId)
		{
		case 0x10DE: return EWnbGpuVendor::Nvidia;
		case 0x8086: return EWnbGpuVendor::Intel;
		case 0x1002: return EWnbGpuVendor::Amd;
		default:     return VendorId ? EWnbGpuVendor::Other : EWnbGpuVendor::Unknown;
		}
	}

	/** 读 /sys/class/drm/cardN/device/vendor 作为不依赖 RHI 初始化的兜底。
	 *  扫描全部 16 个节点，确定厂商（Nvidia/Intel/Amd/砺算）优先于 Other：
	 *  服务器 BMC（ASPEED 等）常常是 card0，若它先返回 Other 会把后续
	 *  真正的 NVIDIA 卡盖掉，导致 N 卡误走 DMA-BUF。 */
	EWnbGpuVendor WnbVendorFromSysfs()
	{
		EWnbGpuVendor Fallback = EWnbGpuVendor::Unknown;
		for (uint32 Index = 0; Index < 16; ++Index)
		{
			const FString Path = FString::Printf(TEXT("/sys/class/drm/card%u/device/vendor"), Index);
			FILE* File = fopen(TCHAR_TO_UTF8(*Path), "r");
			if (!File)
			{
				continue;
			}
			char Line[64] = {0};
			const bool bRead = fgets(Line, sizeof(Line), File) != nullptr;
			fclose(File);
			if (!bRead)
			{
				continue;
			}
			const EWnbGpuVendor Vendor = WnbVendorFromPciId((uint32)strtoul(Line, nullptr, 16));
			if (Vendor == EWnbGpuVendor::Unknown)
			{
				continue;
			}
			if (Vendor != EWnbGpuVendor::Other)
			{
				return Vendor;
			}
			if (Fallback == EWnbGpuVendor::Unknown)
			{
				Fallback = Vendor;
			}
		}
		return Fallback;
	}

	/** 只有 NVIDIA 自己持有 DRM render 节点、且 nvidia_drm 已加载时，
	 *  dma-buf 才是真的不可用。混合显卡笔记本上 CEF 实际跑在核显，
	 *  dma-buf 仍然可用 —— 这种情况绝不能因为名字是 NVIDIA 就关掉它。 */
	bool WnbNvidiaOwnsDrmRenderNode()
	{
		bool bHasNvidiaRenderNode = false;
		for (uint32 Index = 128; Index < 140; ++Index)
		{
			const FString Path = FString::Printf(TEXT("/sys/class/drm/renderD%u/device/vendor"), Index);
			FILE* File = fopen(TCHAR_TO_UTF8(*Path), "r");
			if (!File)
			{
				continue;
			}
			char Line[64] = {0};
			const bool bRead = fgets(Line, sizeof(Line), File) != nullptr;
			fclose(File);
			if (!bRead)
			{
				continue;
			}
			if ((uint32)strtoul(Line, nullptr, 16) == 0x10DE)
			{
				bHasNvidiaRenderNode = true;
				break;
			}
		}
		if (!bHasNvidiaRenderNode)
		{
			return false;
		}

		FILE* Modules = fopen("/proc/modules", "r");
		if (!Modules)
		{
			return false;
		}
		char Line[512];
		bool bHasDrmModule = false;
		while (fgets(Line, sizeof(Line), Modules))
		{
			if (strncmp(Line, "nvidia_drm ", 11) == 0)
			{
				bHasDrmModule = true;
				break;
			}
		}
		fclose(Modules);
		return bHasDrmModule;
	}

	EWnbGpuVendor WnbDetectGpuVendor(FString& OutAdapterName, const TCHAR*& OutSource, uint32& OutVendorId)
	{
		OutAdapterName = GRHIAdapterName;
		OutSource      = TEXT("RHI");
		OutVendorId    = GRHIVendorId;

		EWnbGpuVendor Vendor = WnbVendorFromAdapterName(OutAdapterName);
		if (Vendor != EWnbGpuVendor::Unknown)
		{
			return Vendor;
		}

		if (GRHIVendorId != 0)
		{
			OutSource = TEXT("VulkanId");
			if (OutAdapterName.IsEmpty())
			{
				OutAdapterName = FString::Printf(TEXT("<rhi vendor 0x%04x>"), GRHIVendorId);
			}
			return WnbVendorFromPciId(GRHIVendorId);
		}

		OutSource = TEXT("sysfs");
		OutVendorId = 0;
		Vendor = WnbVendorFromSysfs();
		if (Vendor == EWnbGpuVendor::Unknown)
		{
			OutSource = TEXT("none");
		}
		return Vendor;
	}

	/** 加速选路：N 卡独占 DRM 时跳过 DMA-BUF，改走 GPU 光栅（GPU 画 + 整帧读回）。
	 *  其余厂商（Intel/AMD/砺算/识别不出）一律先试 DMA-BUF。
	 *  offgpu=true 时完全不检测，保持老的纯 CPU 行为。 */
	void WnbResolveAccelerationPlan(FWebNativeBrowserRuntimeOptions& Options)
	{
		const bool bExplicitGpuRaster       = Options.bGpuRasterExplicit;
		const bool bExplicitSharedTexture   = Options.bSharedTextureExplicit;
		const bool bConfiguredGpuRaster     = Options.bGpuRaster;
		const bool bConfiguredSharedTexture = Options.bSharedTexture;

		if (Options.bOffGpu)
		{
			Options.bGpuRaster     = bExplicitGpuRaster     ? bConfiguredGpuRaster     : false;
			Options.bSharedTexture = bExplicitSharedTexture ? bConfiguredSharedTexture : true;
			UE_LOG(LogWebNative, Display,
				TEXT("[WNB] accel plan: offgpu=1 -> start at tier=CPU"));
			return;
		}

		FString AdapterName;
		const TCHAR* Source = TEXT("RHI");
		uint32 VendorId = 0;
		Options.GpuVendor      = WnbDetectGpuVendor(AdapterName, Source, VendorId);
		Options.GpuAdapterName = AdapterName;

		UE_LOG(LogWebNative, Display,
			TEXT("[WNB] GPU detect: vendor=%s adapter=\"%s\" vendorId=0x%04x source=%s"),
			WnbVendorToString(Options.GpuVendor), *Options.GpuAdapterName, VendorId, Source);

		const bool bIsNvidia             = (Options.GpuVendor == EWnbGpuVendor::Nvidia);
		const bool bNvidiaDmaBufUnusable = bIsNvidia && WnbNvidiaOwnsDrmRenderNode();

		Options.bGpuRaster     = true;
		Options.bSharedTexture = !bNvidiaDmaBufUnusable;

		if (bIsNvidia && !bNvidiaDmaBufUnusable)
		{
			UE_LOG(LogWebNative, Display,
				TEXT("[WNB] NVIDIA adapter without a DRM render node (hybrid GPU): keeping the DMA-BUF route"));
		}

		if (bExplicitGpuRaster)
		{
			Options.bGpuRaster = bConfiguredGpuRaster;
		}
		if (bExplicitSharedTexture)
		{
			Options.bSharedTexture = bConfiguredSharedTexture;
		}

		UE_LOG(LogWebNative, Display,
			TEXT("[WNB] accel plan: offgpu=0 -> start at tier=%s (gpu_raster=%d shared_texture=%d)"),
			Options.bSharedTexture ? TEXT("DMA-BUF") : (Options.bGpuRaster ? TEXT("GPU-Raster") : TEXT("CPU")),
			Options.bGpuRaster ? 1 : 0,
			Options.bSharedTexture ? 1 : 0);
	}
}
#endif

// Custom output device that writes only LogWebNative messages to a
// dedicated file under Saved/Logs/cef/WebNativeBrowser.log.
// All LogWebNative messages still go through GLog and appear in the
// main UE log as well; this just adds a separate, browsable log file.
class FWebNativeBrowserLogDevice : public FOutputDevice
{
public:
	explicit FWebNativeBrowserLogDevice(const FString& InLogFilePath)
		: LogFilePath(InLogFilePath)
	{
		// Ensure parent directory exists; created by EnsureCefInitialized
		// but may not exist yet during StartupModule.
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(LogFilePath), true);
	}

	virtual ~FWebNativeBrowserLogDevice() override
	{
		if (bRegistered)
		{
			GLog->RemoveOutputDevice(this);
		}
	}

	void Register()
	{
		if (!bRegistered)
		{
			GLog->AddOutputDevice(this);
			bRegistered = true;
		}
	}

	virtual void Serialize(const TCHAR* V, ELogVerbosity::Type Verbosity, const FName& Category) override
	{
		if (Category != FName(TEXT("LogWebNative")))
		{
			return;
		}

		// FormatLogLine does NOT append LINE_TERMINATOR, add it manually
		const FString Formatted = FOutputDeviceHelper::FormatLogLine(Verbosity, Category, V, GPrintLogTimes) + TEXT("\n");
		FTCHARToUTF8 Converted(*Formatted);
		const int32 Length = Converted.Length();

		FScopeLock Lock(&WriteLock);
		FArchive* Ar = IFileManager::Get().CreateFileWriter(*LogFilePath, EFileWrite::FILEWRITE_Append);
		if (Ar)
		{
			Ar->Serialize((void*)Converted.Get(), Length);
			Ar->Flush();
			Ar->Close();
			delete Ar;
		}
	}

	virtual void Flush() override {}

	virtual bool CanBeUsedOnMultipleThreads() const override { return true; }
	virtual bool CanBeUsedOnAnyThread() const override { return true; }

private:
	FString LogFilePath;
	FCriticalSection WriteLock;
	bool bRegistered = false;
};

const TCHAR* RHIInterfaceTypeToString(ERHIInterfaceType InType)
{
	switch (InType)
	{
	case ERHIInterfaceType::D3D11:     return TEXT("D3D11");
	case ERHIInterfaceType::D3D12:     return TEXT("D3D12");
	case ERHIInterfaceType::Vulkan:    return TEXT("Vulkan");
	case ERHIInterfaceType::Metal:     return TEXT("Metal");
	case ERHIInterfaceType::OpenGL:    return TEXT("OpenGL");
	case ERHIInterfaceType::Null:      return TEXT("Null");
	case ERHIInterfaceType::Hidden:    return TEXT("Hidden");
	default:                           return TEXT("Unknown");
	}
}

#if WITH_WN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif
THIRD_PARTY_INCLUDES_START
#include "cef_app.h"
#include "cef_browser.h"
#include "cef_frame.h"
#include "cef_process_message.h"
#include "WNBRenderer.h"
#include "cef_shared_process_message_builder.h"
#include "cef_v8.h"
#include "cef_values.h"
#include "cef_version.h"
THIRD_PARTY_INCLUDES_END
#ifdef UpdateResource
#undef UpdateResource
#endif

#include "WebNativeBrowserRHIHelper.h"

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include <tlhelp32.h>
#include <psapi.h>
#include "Windows/HideWindowsPlatformTypes.h"
#endif

#if PLATFORM_LINUX
#include <dirent.h>
#include <signal.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace
{
#if PLATFORM_WINDOWS
struct FWebNativeProcessSnapshotEntry
{
	uint32 ProcessId = 0;
	uint32 ParentProcessId = 0;
	FString ExecutableName;
};

bool CollectProcessSnapshot(TArray<FWebNativeProcessSnapshotEntry>& OutEntries)
{
	HANDLE Snapshot = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (Snapshot == INVALID_HANDLE_VALUE)
	{
		return false;
	}

	PROCESSENTRY32 Entry;
	Entry.dwSize = sizeof(PROCESSENTRY32);
	if (::Process32First(Snapshot, &Entry))
	{
		do
		{
			FWebNativeProcessSnapshotEntry SnapshotEntry;
			SnapshotEntry.ProcessId = static_cast<uint32>(Entry.th32ProcessID);
			SnapshotEntry.ParentProcessId = static_cast<uint32>(Entry.th32ParentProcessID);
			SnapshotEntry.ExecutableName = FString(Entry.szExeFile);
			OutEntries.Add(MoveTemp(SnapshotEntry));
		}
		while (::Process32Next(Snapshot, &Entry));
	}

	::CloseHandle(Snapshot);
	return true;
}

TSet<uint32> FindDescendantProcessIds(const TArray<FWebNativeProcessSnapshotEntry>& Entries, uint32 RootProcessId)
{
	TSet<uint32> DescendantIds;
	DescendantIds.Add(RootProcessId);

	bool bAddedProcess = true;
	while (bAddedProcess)
	{
		bAddedProcess = false;
		for (const FWebNativeProcessSnapshotEntry& Entry : Entries)
		{
			if (!DescendantIds.Contains(Entry.ProcessId) && DescendantIds.Contains(Entry.ParentProcessId))
			{
				DescendantIds.Add(Entry.ProcessId);
				bAddedProcess = true;
			}
		}
	}

	DescendantIds.Remove(RootProcessId);
	return DescendantIds;
}
#endif

#if PLATFORM_LINUX
struct FProcProcessSnapshotEntry
{
	uint32 ProcessId = 0;
	uint32 ParentProcessId = 0;
	FString ExecutableName;
};

bool CollectProcessSnapshot(TArray<FProcProcessSnapshotEntry>& OutEntries)
{
	DIR* Dir = opendir("/proc");
	if (!Dir) return false;

	struct dirent* Entry;
	while ((Entry = readdir(Dir)) != nullptr)
	{
		if (Entry->d_type != DT_DIR) continue;
		uint32 Pid = FCStringAnsi::Atoi(Entry->d_name);
		if (Pid == 0) continue;

		FProcProcessSnapshotEntry SnapEntry;
		SnapEntry.ProcessId = Pid;

		// Read /proc/[pid]/exe first (full path), fall back to Name from status
		{
			char ExePath[256];
			snprintf(ExePath, sizeof(ExePath), "/proc/%u/exe", Pid);
			char ExeBuf[512];
			ssize_t ExeLen = readlink(ExePath, ExeBuf, sizeof(ExeBuf) - 1);
			if (ExeLen > 0)
			{
				ExeBuf[ExeLen] = '\0';
				SnapEntry.ExecutableName = FString(UTF8_TO_TCHAR(ExeBuf));
			}
		}

		// Read PPid from /proc/[pid]/status (key-value format, more reliable than stat)
		char StatusPath[256];
		snprintf(StatusPath, sizeof(StatusPath), "/proc/%u/status", Pid);
		FILE* StatusFile = fopen(StatusPath, "r");
		if (StatusFile)
		{
			char LineBuf[512];
			while (fgets(LineBuf, sizeof(LineBuf), StatusFile))
			{
				if (strncmp(LineBuf, "PPid:", 5) == 0)
				{
					SnapEntry.ParentProcessId = static_cast<uint32>(atol(LineBuf + 5));
				}
				// Fallback if exe link wasn't available
				else if (SnapEntry.ExecutableName.IsEmpty() && strncmp(LineBuf, "Name:", 5) == 0)
				{
					char* Ptr = LineBuf + 5;
					while (*Ptr == '\t' || *Ptr == ' ') ++Ptr;
					size_t Len = strlen(Ptr);
					while (Len > 0 && (Ptr[Len - 1] == '\n' || Ptr[Len - 1] == '\r')) --Len;
					Ptr[Len] = '\0';
					SnapEntry.ExecutableName = FString(UTF8_TO_TCHAR(Ptr));
				}
			}
			fclose(StatusFile);
		}

		OutEntries.Add(MoveTemp(SnapEntry));
	}

	closedir(Dir);
	return true;
}

TSet<uint32> FindDescendantProcessIds(const TArray<FProcProcessSnapshotEntry>& Entries, uint32 RootProcessId)
{
	TSet<uint32> DescendantIds;
	DescendantIds.Add(RootProcessId);

	bool bAddedProcess = true;
	while (bAddedProcess)
	{
		bAddedProcess = false;
		for (const FProcProcessSnapshotEntry& Entry : Entries)
		{
			if (!DescendantIds.Contains(Entry.ProcessId) && DescendantIds.Contains(Entry.ParentProcessId))
			{
				DescendantIds.Add(Entry.ProcessId);
				bAddedProcess = true;
			}
		}
	}

	DescendantIds.Remove(RootProcessId);
	return DescendantIds;
}
#endif

void AppendCefArgs(CefRefPtr<CefCommandLine> CommandLine, const FString& ArgsText)
{
	if (!CommandLine || ArgsText.TrimStartAndEnd().IsEmpty())
	{
		return;
	}

	TArray<FString> Tokens;
	ArgsText.ParseIntoArrayWS(Tokens);
	for (FString Token : Tokens)
	{
		Token = Token.TrimStartAndEnd();
		Token.RemoveFromStart(TEXT("--"));
		if (Token.IsEmpty())
		{
			continue;
		}

		FString SwitchName;
		FString SwitchValue;
		if (Token.Split(TEXT("="), &SwitchName, &SwitchValue))
		{
			if (!SwitchName.IsEmpty())
			{
				CommandLine->AppendSwitchWithValue(
					std::string(TCHAR_TO_UTF8(*SwitchName)),
					std::string(TCHAR_TO_UTF8(*SwitchValue)));
			}
		}
		else
		{
			CommandLine->AppendSwitch(std::string(TCHAR_TO_UTF8(*Token)));
		}
	}
}

#if PLATFORM_LINUX
/** Detect whether VA-API hardware video acceleration is available at runtime.
 *  Uses dlopen/dlsym to probe libva without introducing a link-time dependency. */
static bool IsVaApiAvailable()
{
	void* VaHandle = dlopen("libva.so.2", RTLD_NOW | RTLD_GLOBAL);
	if (!VaHandle)
	{
		return false;
	}
	using VaInitFn = int (*)(void*, int*, int*);
	VaInitFn VaInit = reinterpret_cast<VaInitFn>(dlsym(VaHandle, "vaInitialize"));
	bool bAvailable = false;
	if (VaInit)
	{
		int Major = 0, Minor = 0;
		bAvailable = (VaInit(nullptr, &Major, &Minor) == 0);
	}
	dlclose(VaHandle);
	return bAvailable;
}
#endif

class FWebNativeBrowserBrowserApp final : public CefApp, public CefBrowserProcessHandler
{
public:
	FWebNativeBrowserBrowserApp() = default;

	virtual CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override
	{
		return this;
	}

	// 渲染进程处理器（Linux --single-process 时由库实现）
	virtual CefRefPtr<CefRenderProcessHandler> GetRenderProcessHandler() override
	{
		return wnb::WNBGetRenderProcessHandler();
	}

	// -- CefBrowserProcessHandler --------------------------------------------

	virtual void OnBeforeCommandLineProcessing(const CefString& ProcessType, CefRefPtr<CefCommandLine> CommandLine) override
	{
		if (!CommandLine)
		{
			return;
		}

		// ProcessType is empty for the browser process, and a non-empty
		// token (e.g. "renderer", "gpu-process") for helpers. CEF's
		// minimal helper binary does not carry our OnBeforeCommandLine
		// overrides, so we also re-apply GPU flags here for any process
		// that didn't already get them. In practice the helper binary
		// ignores these — that is why we also need OnBeforeChildProcessLaunch.
		AppendCommonCommandLineSwitches(CommandLine);
	}

	// ── 现场调试用：从环境变量注入任意 Chromium 开关 ─────────────────────
	// 格式：WNB_CEF_SWITCHES="--ozone-platform=headless --use-gl=egl"
	// 目的：不用重编 CEF/插件，就能在服务器上逐个 A/B 试验 GPU 后端组合。
	// 只影响 CEF 子进程启动参数，不影响 UE 渲染。
	static void AppendEnvCommandLineSwitches(CefRefPtr<CefCommandLine> CommandLine)
	{
		if (!CommandLine)
		{
			return;
		}

		const FString Raw = FPlatformMisc::GetEnvironmentVariable(TEXT("WNB_CEF_SWITCHES"));
		if (Raw.IsEmpty())
		{
			return;
		}

		TArray<FString> Tokens;
		Raw.ParseIntoArrayWS(Tokens);

		FString Applied;
		for (FString Token : Tokens)
		{
			Token.TrimStartAndEndInline();
			// 去掉前导的 '-' / '--'，CefCommandLine 只接受 switch 名
			while (Token.StartsWith(TEXT("-")))
			{
				Token = Token.Mid(1);
			}
			if (Token.IsEmpty())
			{
				continue;
			}

			FString Name = Token;
			FString Value;
			int32 EqualsIndex = INDEX_NONE;
			if (Token.FindChar(TEXT('='), EqualsIndex))
			{
				Name = Token.Left(EqualsIndex);
				Value = Token.Mid(EqualsIndex + 1);
			}
			if (Name.IsEmpty())
			{
				continue;
			}

			if (Value.IsEmpty())
			{
				CommandLine->AppendSwitch(TCHAR_TO_UTF8(*Name));
			}
			else
			{
				CommandLine->AppendSwitchWithValue(TCHAR_TO_UTF8(*Name), TCHAR_TO_UTF8(*Value));
			}
			Applied += TEXT("--") + Token + TEXT(" ");
		}

		static bool bLoggedEnvSwitches = false;
		if (!bLoggedEnvSwitches && !Applied.IsEmpty())
		{
			bLoggedEnvSwitches = true;
			UE_LOG(LogWebNative, Warning,
				TEXT("WebNativeBrowser: [CEF-SWITCHES] applied from WNB_CEF_SWITCHES: %s"),
				*Applied);
		}
	}

	// Called on the browser process *just before* CEF launches a helper
	// process (renderer / GPU / utility). This is the supported way to
	// inject command-line switches into a child whose binary we cannot
	// recompile. The minimal CEF helper doesn't run our CefApp instance,
	// so OnBeforeCommandLineProcessing never fires inside it.
	virtual void OnBeforeChildProcessLaunch(CefRefPtr<CefCommandLine> CommandLine) override
	{
		if (!CommandLine)
		{
			return;
		}
		AppendCommonCommandLineSwitches(CommandLine);

		// Bind every native Helper to this exact UE process. The Helper uses
		// this private switch only for abnormal-exit cleanup; normal shutdown
		// continues to use CefShutdown() and KillResidualCefSubprocesses().
		const FString OwnerPid = FString::Printf(TEXT("%u"), FPlatformProcess::GetCurrentProcessId());
		CommandLine->AppendSwitchWithValue("webnative-owner-pid", TCHAR_TO_UTF8(*OwnerPid));
	}

	// -- original AppendCommonCommandLineSwitches (unchanged) ---------------
	void AppendCommonCommandLineSwitches(CefRefPtr<CefCommandLine> CommandLine)
	{
		AppendEnvCommandLineSwitches(CommandLine);

		const FWebNativeBrowserRuntimeOptions& Options = FWebNativeBrowserCoreModule::Get().GetRuntimeOptions();

#if PLATFORM_LINUX
		// Linux 专属：GPU 光栅化与共享纹理交付解耦。
		// N 卡独占 DRM 时 dma-buf 内容对第三方上下文不可见，但 GPU 光栅
		// （GPU 画 + OnPaint 整帧读回）完全可用，所以这条分支不要求共享纹理。
		// 其他平台这段不编译，Windows 行为零变化。
		// 必须同时要求 !bOffGpu：offgpu=true 的语义是"纯 CPU"，
		// 若现场同时残留 gpu_raster=1（常见：先按 GPU-Raster 配过、
		// 后来改 offgpu 忘了删 gpu_raster），本条分支会先命中并给 CEF
		// 开 GPU，而 UE 侧仍按 offgpu 处理 → 两侧语义不一致、白占显存。
		if (Options.bGpuRaster && !Options.bOffGpu)
		{
			CommandLine->AppendSwitch("enable-gpu");
			CommandLine->AppendSwitch("enable-gpu-compositing");
			CommandLine->AppendSwitch("enable-gpu-rasterization");
			CommandLine->AppendSwitch("ignore-gpu-blocklist");
		}
		else
#endif
		if (!Options.bOffGpu && FWebNativeBrowserRHIHelper::IsSupported()
#if PLATFORM_LINUX
			&& Options.bSharedTexture          // 只有要共享纹理才开 GPU 合成
#endif
			)
		{
			CommandLine->AppendSwitch("enable-gpu");
			CommandLine->AppendSwitch("enable-gpu-compositing");

#if PLATFORM_WINDOWS
			const uint64 AdapterLuid = FWebNativeBrowserRHIHelper::GetRHIAdapterLuid();
			if (AdapterLuid != 0)
			{
				CommandLine->AppendSwitchWithValue("use-angle", "d3d11");
				CommandLine->AppendSwitchWithValue(
					"use-adapter-luid",
					std::string(TCHAR_TO_UTF8(*FString::Printf(TEXT("%d,%u"), static_cast<int32>(AdapterLuid >> 32), static_cast<uint32>(AdapterLuid & 0xffffffff)))));
			}
#elif PLATFORM_LINUX
			// On Linux, let CEF auto-select its GL backend.
			// We used to force egl/angle but they fail on NVIDIA+headless.
			// FD_CLOEXEC (set above) prevents GPU FD ownership crashes.
#endif
		}
		else
		{
			CommandLine->AppendSwitch("disable-gpu");
			CommandLine->AppendSwitch("disable-gpu-compositing");
		}

		CommandLine->AppendSwitch("enable-begin-frame-scheduling");
#if PLATFORM_LINUX
		if (IsVaApiAvailable())
		{
			CommandLine->AppendSwitch("enable-accelerated-video-decode");
		}
#else
		CommandLine->AppendSwitch("enable-accelerated-video-decode");
#endif
		CommandLine->AppendSwitch("disable-pinch");
		CommandLine->AppendSwitch("disable-background-networking");
		CommandLine->AppendSwitch("disable-component-update");
		CommandLine->AppendSwitch("disable-domain-reliability");
		CommandLine->AppendSwitch("disable-extensions");
		CommandLine->AppendSwitch("disable-gpu-shader-disk-cache");
		CommandLine->AppendSwitch("disable-sync");
		CommandLine->AppendSwitchWithValue("touch-events", Options.bTouch ? "enabled" : "disabled");
		CommandLine->AppendSwitchWithValue("autoplay-policy", "no-user-gesture-required");
#if PLATFORM_LINUX
		{
			FString Features = TEXT("PlatformHEVCDecoderSupport,Vulkan");
			if (IsVaApiAvailable())
			{
				Features += TEXT(",VaapiVideoDecoder,VaapiVideoEncoder");
			}
			CommandLine->AppendSwitchWithValue("enable-features", TCHAR_TO_UTF8(*Features));
		}
#else
		CommandLine->AppendSwitchWithValue("enable-features", "PlatformHEVCDecoderSupport");
#endif
		CommandLine->AppendSwitchWithValue("ipc-connection-timeout", "120");
		CommandLine->AppendSwitchWithValue("remote-debugging-address", "127.0.0.1");
		CommandLine->AppendSwitchWithValue("remote-allow-origins", "*");

		// Built-in default cef_args: site isolation & privacy features that
		// break embedded webview use cases.  These are always applied first;
		// any cef_args from DefaultGame.ini are appended afterwards and can
		// override individual switches (CEF's AppendSwitch is idempotent —
		// the last value wins for switch-with-value, and duplicate boolean
		// switches are ignored).
		FString DisabledFeatures =
			TEXT("SitePerProcess,IsolateOrigins,OutOfBlinkCors,"
				 "BlockInsecurePrivateNetworkRequests,PrivateNetworkAccessSendPreflights,"
				 "PrivateNetworkAccessRespectPreflightResults,PrivateNetworkAccessPermissionPrompt,"
				 "SameSiteByDefaultCookies,CookiesWithoutSameSiteMustBeSecure,SchemefulSameSite,"
				 "ThirdPartyStoragePartitioning,PartitionedCookies,ThirdPartyCookiesDeprecationTrial,"
				 "TrackingProtection3pcd");
#if PLATFORM_LINUX
		if (Options.bLinuxSingleProcess)
		{
			DisabledFeatures += TEXT(",NetworkService");
		}
#endif
		CommandLine->AppendSwitchWithValue(
			"disable-features",
			std::string(TCHAR_TO_UTF8(*DisabledFeatures)));
		AppendCefArgs(CommandLine, TEXT("disable-site-isolation-trials"));
		AppendCefArgs(CommandLine, TEXT("disable-web-security"));
		AppendCefArgs(CommandLine, TEXT("allow-file-access-from-files"));
		AppendCefArgs(CommandLine, TEXT("allow-universal-access-from-files"));
		AppendCefArgs(CommandLine, TEXT("allow-running-insecure-content"));
		AppendCefArgs(CommandLine, TEXT("allow-insecure-localhost"));

#if PLATFORM_LINUX
		// Linux 下根据配置选择单进程/多进程模式。
		// 单进程（默认）：兼容性好，避免国产化硬件上 NetworkService Mojo IPC 挂起。
		// 多进程：性能更好（V8 独立 malloc arena），Renderer/Utility 为独立子进程。
		if (Options.bLinuxSingleProcess)
		{
			CommandLine->AppendSwitch("single-process");
		}
#endif

		AppendCefArgs(CommandLine, Options.CefCoreArgs);
		AppendCefArgs(CommandLine, Options.CefArgs);
	}

	IMPLEMENT_REFCOUNTING(FWebNativeBrowserBrowserApp);
};
}
#endif

#define LOCTEXT_NAMESPACE "FWebNativeBrowserCoreModule"

FWebNativeBrowserCoreModule& FWebNativeBrowserCoreModule::Get()
{
	return FModuleManager::LoadModuleChecked<FWebNativeBrowserCoreModule>("WebNativeBrowserCore");
}

TSharedRef<IWebNativeBrowserView> FWebNativeBrowserCoreModule::CreateBrowserView(
	const FWebNativeBrowserViewArgs& Args)
{
	TSharedRef<SWebNativeBrowser> BrowserView =
		SNew(SWebNativeBrowser)
		.InitialURL(Args.InitialURL)
		.ViewSize(Args.ViewSize)
		.FrameRate(Args.FrameRate)
		.UseGpuAcceleratedRendering(Args.bUseGpuAcceleratedRendering)
		.AllowCpuRenderFallback(Args.bAllowCpuRenderFallback)
		.ShowCefPerformanceMonitor(Args.bShowCefPerformanceMonitor)
		.ShowDownloadNotification(Args.bShowDownloadNotification)
		.AcceptsInput(Args.bAcceptsInput)
		.AutoFocusOnMouseDown(Args.bAutoFocusOnMouseDown)
		.EnableMouseTransparency(Args.bEnableMouseTransparency)
		.MouseTransparencyAlphaThreshold(Args.MouseTransparencyAlphaThreshold)
		.MouseTransparencyMaskBlockSize(Args.MouseTransparencyMaskBlockSize)
		.AutoResizeToWidget(Args.bAutoResizeToWidget)
		.KeyboardF5(Args.bKeyboardF5)
		.CtrlScale(Args.bCtrlScale)
		.TransparentBackground(Args.bTransparentBackground)
		.MessageDispatchBudgetPerFrame(Args.MessageDispatchBudgetPerFrame)
		.OnMessage(Args.OnMessage)
		.OnLoadStateChanged(Args.OnLoadStateChanged)
		.OnUrlChanged(Args.OnUrlChanged)
		.OnBeforePopup(Args.OnBeforePopup)
		.OnLoadEnd(Args.OnLoadEnd);

	return StaticCastSharedRef<IWebNativeBrowserView>(BrowserView);
}

void FWebNativeBrowserCoreModule::EnsureMultiOpenInstanceId()
{
	// This function may be called from multiple code paths (StartupModule,
	// EnsureCefInitialized).  The first call wins; subsequent calls are
	// no-ops so a lock-acquired empty string won't be misinterpreted as
	// "not yet resolved" (which would re-enter and self-conflict).
	if (bInstanceIdResolved)
	{
		return;
	}

	// Single-instance mode: try to acquire the exclusive lock on the shared
	// cache directory.  If another live process already holds it, fall back
	// to multi-open mode so both instances get independent cache/log dirs
	// and avoid SQLite file-lock conflicts.
	//
	// Lock file is placed under WebNativeBrowser/ (not WebNativeCache/) so
	// we never touch the cache directory until we know which mode we are in.
	if (!RuntimeOptions.bMultiOpen)
	{
		const FString LockDir = FPaths::ConvertRelativePathToFull(
			FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("WebNativeBrowser")));
		const FString LockFile = FPaths::Combine(LockDir, TEXT(".wnb_instance.lock"));

		// Read existing lock to check whether another instance is alive.
		uint32 ExistingPid = 0;
		bool bLockedByOther = false;
		{
			TUniquePtr<FArchive> Reader(IFileManager::Get().CreateFileReader(*LockFile));
			if (Reader)
			{
				TArray<uint8> Data;
				Data.SetNum(Reader->TotalSize());
				Reader->Serialize(Data.GetData(), Data.Num());
				const FString PidStr = FString(UTF8_TO_TCHAR((const char*)Data.GetData()));
				ExistingPid = (uint32)FCString::Atoi64(*PidStr);
				bLockedByOther = ExistingPid != 0
					&& FPlatformProcess::IsApplicationRunning(ExistingPid);
			}
		}

		if (!bLockedByOther)
		{
			// Lock acquired — write our PID so the next concurrent instance
			// will see it and fall back to multi-open.
			IFileManager::Get().MakeDirectory(*LockDir, true);
			TUniquePtr<FArchive> Writer(IFileManager::Get().CreateFileWriter(*LockFile));
			if (Writer)
			{
				const FString PidStr = FString::Printf(TEXT("%u"), FPlatformProcess::GetCurrentProcessId());
				FTCHARToUTF8 Converter(*PidStr);
				Writer->Serialize((void*)Converter.Get(), Converter.Length());
			}

			MultiOpenInstanceId = TEXT("");
			bInstanceIdResolved = true;
			UE_LOG(LogWebNative, Display,
				TEXT("WebNativeBrowser: single-instance mode (lock acquired), cache=WebNativeCache, log=cef."));
			return;
		}

		// Another live process holds the shared cache — fall back to multi-open
		// so this instance gets an independent cache/log directory.
		UE_LOG(LogWebNative, Display,
			TEXT("WebNativeBrowser: shared cache locked by PID %u, falling back to multi-open mode."),
			ExistingPid);
		// Fall through to multi-open code below.
	}

	// Multi-open mode (either configured or auto-fallback):
	// each instance gets its own cache/log directory.
	// The leading '_' makes FString::Printf(TEXT("WebNativeCache%s"), Id)
	// produce "WebNativeCache_<timestamp>_<pid>".
	MultiOpenInstanceId = FString::Printf(
		TEXT("_%s_%u"),
		*FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S")),
		FPlatformProcess::GetCurrentProcessId());
	bInstanceIdResolved = true;

	UE_LOG(LogWebNative, Display,
		TEXT("WebNativeBrowser: multi-open mode, cache=WebNativeCache%s, log=cef%s."),
		*MultiOpenInstanceId, *MultiOpenInstanceId);
}

void FWebNativeBrowserCoreModule::StartupModule()
{
	// 输出插件版本和引擎信息
	TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("WebNativeBrowser"));
	if (Plugin.IsValid())
	{
		UE_LOG(LogWebNative, Display, TEXT("=== WebNativeBrowser 启动信息 ==="));
		UE_LOG(LogWebNative, Display, TEXT("插件版本: %s"), *Plugin->GetDescriptor().VersionName);
		UE_LOG(LogWebNative, Display, TEXT("引擎版本: %s"), *FEngineVersion::Current().ToString());
#if PLATFORM_WINDOWS
		UE_LOG(LogWebNative, Display, TEXT("运行平台: Windows (x64)"));
#elif PLATFORM_LINUX
		UE_LOG(LogWebNative, Display, TEXT("运行平台: Linux (x64)"));
#elif PLATFORM_LINUXARM64
		UE_LOG(LogWebNative, Display, TEXT("运行平台: Linux (ARM64)"));
#else
		UE_LOG(LogWebNative, Display, TEXT("运行平台: Unknown"));
#endif
		UE_LOG(LogWebNative, Display, TEXT("是否编辑器: %s"), GIsEditor ? TEXT("是") : TEXT("否"));
		UE_LOG(LogWebNative, Display, TEXT("================================"));
	}

	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: module startup."));

	// 先加载配置,然后清除旧日志/缓存 (必须在日志设备注册之前,否则文件被占用无法删除)
	LoadRuntimeOptionsFromConfig();

	// 创建日志文件,确保后续所有日志都写入文件
	FString PluginLogPath;
	EnsureMultiOpenInstanceId();
	PluginLogPath = FPaths::Combine(FPaths::ProjectLogDir(),
		*FString::Printf(TEXT("cef%s"), *MultiOpenInstanceId),
		TEXT("WebNativeBrowser.log"));
	CefLogDevice = new FWebNativeBrowserLogDevice(PluginLogPath);
	static_cast<FWebNativeBrowserLogDevice*>(CefLogDevice)->Register();

	// 设置运行环境标记（供库内运行时参数调整）
	wnb::WNBSetRuntimeContext(GIsEditor ? true : false);

	// 初始化授权管理器（离线校验，不阻塞运行）
	// 放在日志文件创建之后,确保授权信息写入 WebNativeBrowser.log
	FWebNativeBrowserLicenseManager::Get().Initialize();
	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: license status: %s"),
		*FWebNativeBrowserLicenseManager::Get().GetStatusDescription());

	PreExitHandle = FCoreDelegates::OnPreExit.AddRaw(this, &FWebNativeBrowserCoreModule::ShutdownCefRuntime);

	// UE窗口激活状态变化时(Alt+Tab等), 向CEF注入清理事件释放残留的按键状态
	// 不再调用 WasHidden(true) — 让 CEF 保持运行, 由 SWebNativeBrowser::Tick
	// 负责排水消费帧但不做 GPU 上传, 避免视频解码帧在Chromium内部堆积。
	// 打包/命令行模式下 Slate 可能未初始化, 仅在有 Slate 时注册
	if (FSlateApplication::IsInitialized())
	{
		AppActivationHandle = FSlateApplication::Get().OnApplicationActivationStateChanged().AddLambda([](const bool bIsActive)
		{
			SWebNativeBrowser::InjectInputResetToActiveBrowser();
		});
	}

}

void FWebNativeBrowserCoreModule::ShutdownModule()
{
	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: module shutdown."));
	if (PreExitHandle.IsValid())
	{
		FCoreDelegates::OnPreExit.Remove(PreExitHandle);
		PreExitHandle.Reset();
	}

	if (AppActivationHandle.IsValid() && FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().OnApplicationActivationStateChanged().Remove(AppActivationHandle);
		AppActivationHandle.Reset();
	}

	ShutdownCefRuntime();

	// OnPreExit normally performs the first cleanup. A few Chromium database
	// handles can finish releasing later in UE's shutdown sequence, so retry
	// the same exact per-process directories at module unload. This remains
	// safe for multi-open because no directory discovery or wildcard is used.
	CleanupInstanceDirectories();
	LaunchDeferredInstanceCleanup();
}

void FWebNativeBrowserCoreModule::ShutdownCefRuntime()
{
	if (bCefShutdownRequested)
	{
		return;
	}

	bCefShutdownRequested = true;
#if WITH_WN
	if (bCefInitialized)
	{
		const int32 CloseRequestedCount = SWebNativeBrowser::RequestCloseAllBrowsersForShutdown();
		if (CloseRequestedCount > 0)
		{
			UE_LOG(
				LogWebNative,
				Display,
				TEXT("WebNativeBrowser: requested close for %d tracked CEF browser(s)."),
				CloseRequestedCount);
		}

		// Require a short stable-zero interval so an asynchronous CreateBrowser
		// completion cannot race between the first snapshot and CefShutdown().
		const double CloseDeadline = FPlatformTime::Seconds() + 5.0;
		double ZeroBrowserSince = 0.0;
		int32 RemainingBrowserCount = SWebNativeBrowser::GetTrackedBrowserCount();
		while (FPlatformTime::Seconds() < CloseDeadline)
		{
			const double Now = FPlatformTime::Seconds();
			if (RemainingBrowserCount == 0)
			{
				if (ZeroBrowserSince == 0.0)
				{
					ZeroBrowserSince = Now;
				}
				else if (Now - ZeroBrowserSince >= 0.1)
				{
					break;
				}
			}
			else
			{
				ZeroBrowserSince = 0.0;
			}

			FPlatformProcess::Sleep(0.01f);
			RemainingBrowserCount = SWebNativeBrowser::GetTrackedBrowserCount();
		}

		if (RemainingBrowserCount > 0)
		{
			UE_LOG(
				LogWebNative,
				Warning,
				TEXT("WebNativeBrowser: %d CEF browser(s) did not complete OnBeforeClose within 5 seconds; continuing shutdown."),
				RemainingBrowserCount);
		}
		else if (CloseRequestedCount > 0)
		{
			UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: all CEF browsers completed OnBeforeClose."));
		}

		// Release shutdown-only CefRefPtr values before CefShutdown(), after
		// which no CEF object may be referenced.
		SWebNativeBrowser::ClearTrackedBrowsersForShutdown();
		bool bCallCefShutdown = true;
#if PLATFORM_LINUX
		if (RuntimeOptions.bLinuxSingleProcess)
		{
			// Chromium/CEF's --single-process switch is an unsupported
			// diagnostic mode. Current Linux CEF builds raise SIGTRAP from
			// CefShutdown even after every browser reached OnBeforeClose.
			// All browser-facing objects are already detached and closed above;
			// let process termination reclaim the remaining in-process Chromium
			// runtime instead of turning a normal UE exit into a crash.
			bCallCefShutdown = false;
			UE_LOG(
				LogWebNative,
				Warning,
				TEXT("WebNativeBrowser: skipping CefShutdown() for unsupported Linux single-process mode to avoid Chromium SIGTRAP during application exit."));
		}
#endif
		if (bCallCefShutdown)
		{
			UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: calling CefShutdown()."));
			CefShutdown();
			UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: CefShutdown() returned."));
		}
		bCefInitialized = false;
	}
#endif

	KillResidualCefSubprocesses();

	UE_LOG(
		LogWebNative,
		Display,
		TEXT("WebNativeBrowser: instance cleanup requested: id=%s, clear_cache=%d, clear_log=%d."),
		*MultiOpenInstanceId,
		RuntimeOptions.bClearCache ? 1 : 0,
		RuntimeOptions.bClearLog ? 1 : 0);

	// Stop writing to WebNativeBrowser.log before removing its per-instance
	// directory.
	if (CefLogDevice)
	{
		delete static_cast<FWebNativeBrowserLogDevice*>(CefLogDevice);
		CefLogDevice = nullptr;
	}

	CleanupInstanceDirectories();
}

void FWebNativeBrowserCoreModule::CleanupInstanceDirectories()
{
	if (RuntimeOptions.bClearCache)
	{
		const FString CefCacheDir = FPaths::ConvertRelativePathToFull(FPaths::Combine(
			FPaths::ProjectSavedDir(),
			*FString::Printf(TEXT("WebNativeCache%s"), *MultiOpenInstanceId)));
		DeleteInstanceDirectoryWithRetry(CefCacheDir, TEXT("cache"));
	}

	if (RuntimeOptions.bClearLog)
	{
		const FString CefLogDir = FPaths::ConvertRelativePathToFull(FPaths::Combine(
			FPaths::ProjectLogDir(),
			*FString::Printf(TEXT("cef%s"), *MultiOpenInstanceId)));
		DeleteInstanceDirectoryWithRetry(CefLogDir, TEXT("log"));
	}
}

void FWebNativeBrowserCoreModule::LaunchDeferredInstanceCleanup() const
{
	const FString CacheDirectory = FPaths::ConvertRelativePathToFull(FPaths::Combine(
		FPaths::ProjectSavedDir(),
		*FString::Printf(TEXT("WebNativeCache%s"), *MultiOpenInstanceId)));
	const FString LogDirectory = FPaths::ConvertRelativePathToFull(FPaths::Combine(
		FPaths::ProjectLogDir(),
		*FString::Printf(TEXT("cef%s"), *MultiOpenInstanceId)));
	const bool bCacheStillExists =
		RuntimeOptions.bClearCache && FPaths::DirectoryExists(CacheDirectory);
	const bool bLogStillExists =
		RuntimeOptions.bClearLog && FPaths::DirectoryExists(LogDirectory);
	if (!bCacheStillExists && !bLogStillExists)
	{
		return;
	}

	const FString HelperPath = GetCefHelperPath();
	if (HelperPath.IsEmpty())
	{
		UE_LOG(
			LogWebNative,
			Warning,
			TEXT("WebNativeBrowser: deferred cleanup was needed but the Helper executable was not found."));
		return;
	}

	FString Arguments = FString::Printf(
		TEXT("--webnative-cleanup-owner-pid=%u"),
		FPlatformProcess::GetCurrentProcessId());
	if (bCacheStillExists)
	{
		Arguments += FString::Printf(
			TEXT(" --webnative-cleanup-cache=\"%s\""),
			*CacheDirectory);
	}
	if (bLogStillExists)
	{
		Arguments += FString::Printf(
			TEXT(" --webnative-cleanup-log=\"%s\""),
			*LogDirectory);
	}

	uint32 CleanupProcessId = 0;
	FProcHandle CleanupProcess = FPlatformProcess::CreateProc(
		*HelperPath,
		*Arguments,
		true,
		true,
		true,
		&CleanupProcessId,
		0,
		nullptr,
		nullptr);
	if (!CleanupProcess.IsValid())
	{
		UE_LOG(
			LogWebNative,
			Warning,
			TEXT("WebNativeBrowser: failed to launch deferred cleanup Helper for instance %s."),
			*MultiOpenInstanceId);
		return;
	}

	FPlatformProcess::CloseProc(CleanupProcess);
	UE_LOG(
		LogWebNative,
		Display,
		TEXT("WebNativeBrowser: launched deferred cleanup Helper pid=%u for instance %s."),
		CleanupProcessId,
		*MultiOpenInstanceId);
}

bool FWebNativeBrowserCoreModule::DeleteInstanceDirectoryWithRetry(
	const FString& Directory,
	const TCHAR* DirectoryType) const
{
	FString NormalizedDirectory = FPaths::ConvertRelativePathToFull(Directory);
	FString NormalizedSavedRoot = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir());
	FPaths::NormalizeDirectoryName(NormalizedDirectory);
	FPaths::NormalizeDirectoryName(NormalizedSavedRoot);

	const FString SavedRootPrefix = NormalizedSavedRoot + TEXT("/");
#if PLATFORM_WINDOWS
	const ESearchCase::Type PathSearchCase = ESearchCase::IgnoreCase;
#else
	const ESearchCase::Type PathSearchCase = ESearchCase::CaseSensitive;
#endif
	if (!NormalizedDirectory.StartsWith(SavedRootPrefix, PathSearchCase))
	{
		UE_LOG(
			LogWebNative,
			Error,
			TEXT("WebNativeBrowser: refused to delete %s directory outside Saved: %s"),
			DirectoryType,
			*NormalizedDirectory);
		return false;
	}

	if (!FPaths::DirectoryExists(NormalizedDirectory))
	{
		UE_LOG(
			LogWebNative,
			Display,
			TEXT("WebNativeBrowser: %s directory already absent for instance %s: %s"),
			DirectoryType,
			*MultiOpenInstanceId,
			*NormalizedDirectory);
		return true;
	}

	constexpr int32 MaxDeleteAttempts = 5;
	for (int32 Attempt = 1; Attempt <= MaxDeleteAttempts; ++Attempt)
	{
		const bool bDeleteReportedSuccess =
			IFileManager::Get().DeleteDirectory(*NormalizedDirectory, false, true);
		if (bDeleteReportedSuccess || !FPaths::DirectoryExists(NormalizedDirectory))
		{
			UE_LOG(
				LogWebNative,
				Display,
				TEXT("WebNativeBrowser: removed %s directory for instance %s on attempt %d: %s"),
				DirectoryType,
				*MultiOpenInstanceId,
				Attempt,
				*NormalizedDirectory);
			return true;
		}

		if (Attempt < MaxDeleteAttempts)
		{
			FPlatformProcess::Sleep(0.05f * Attempt);
		}
	}

	UE_LOG(
		LogWebNative,
		Warning,
		TEXT("WebNativeBrowser: failed to remove %s directory for instance %s after %d attempts: %s"),
		DirectoryType,
		*MultiOpenInstanceId,
		MaxDeleteAttempts,
		*NormalizedDirectory);
	return false;
}

void FWebNativeBrowserCoreModule::KillResidualCefSubprocesses() const
{
	if (ActiveSubprocessExecutableName.IsEmpty())
	{
		return;
	}

	FPlatformProcess::Sleep(0.2f);

#if PLATFORM_WINDOWS
	TArray<FWebNativeProcessSnapshotEntry> ProcessEntries;
	if (!CollectProcessSnapshot(ProcessEntries))
	{
		return;
	}

	const uint32 CurrentProcessId = FPlatformProcess::GetCurrentProcessId();
	const TSet<uint32> DescendantProcessIds = FindDescendantProcessIds(ProcessEntries, CurrentProcessId);
	int32 KilledCount = 0;

	for (const FWebNativeProcessSnapshotEntry& Entry : ProcessEntries)
	{
		if (!DescendantProcessIds.Contains(Entry.ProcessId) ||
			!Entry.ExecutableName.Equals(ActiveSubprocessExecutableName, ESearchCase::IgnoreCase))
		{
			continue;
		}

		HANDLE ProcessHandle = ::OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, false, Entry.ProcessId);
		if (!ProcessHandle)
		{
			continue;
		}

		if (::TerminateProcess(ProcessHandle, 0))
		{
			++KilledCount;
			::WaitForSingleObject(ProcessHandle, 1000);
		}
		::CloseHandle(ProcessHandle);
	}

	if (KilledCount > 0)
	{
		UE_LOG(
			LogWebNative,
			Display,
			TEXT("WebNativeBrowser: cleaned %d residual CEF subprocess(es) owned by pid %u: %s"),
			KilledCount,
			CurrentProcessId,
			*ActiveSubprocessExecutableName);
	}
#elif PLATFORM_LINUX
	TArray<FProcProcessSnapshotEntry> ProcessEntries;
	if (!CollectProcessSnapshot(ProcessEntries))
	{
		return;
	}

	const uint32 CurrentProcessId = FPlatformProcess::GetCurrentProcessId();
	const TSet<uint32> DescendantProcessIds = FindDescendantProcessIds(ProcessEntries, CurrentProcessId);
	TArray<uint32> KilledPids;

	for (const FProcProcessSnapshotEntry& Entry : ProcessEntries)
	{
		if (!DescendantProcessIds.Contains(Entry.ProcessId))
		{
			continue;
		}

		// Match by executable name (exact filename comparison)
		const FString EntryExeName = FPaths::GetCleanFilename(Entry.ExecutableName);
		if (!EntryExeName.Equals(ActiveSubprocessExecutableName, ESearchCase::IgnoreCase))
		{
			continue;
		}

		if (kill(static_cast<pid_t>(Entry.ProcessId), SIGKILL) == 0)
		{
			KilledPids.Add(Entry.ProcessId);
		}
	}

	if (KilledPids.Num() > 0)
	{
		UE_LOG(
			LogWebNative,
			Display,
			TEXT("WebNativeBrowser: cleaned %d residual CEF subprocess(es) owned by pid %u: %s"),
			KilledPids.Num(),
			CurrentProcessId,
			*ActiveSubprocessExecutableName);
	}
#endif
}

void FWebNativeBrowserCoreModule::LoadRuntimeOptionsFromConfig()
{
	if (bRuntimeOptionsLoaded)
	{
		return;
	}

	const TCHAR* ConfigPath = GGameIni.IsEmpty() ? TEXT("<null>") : *GGameIni;
	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: loading runtime options from config (%s)."), ConfigPath);
	RuntimeOptions = FWebNativeBrowserRuntimeOptions();
	if (GConfig)
	{
		const TCHAR* Section = TEXT("WebNative");
		GConfig->GetBool(Section, TEXT("clear_cache"), RuntimeOptions.bClearCache, GGameIni);
		GConfig->GetBool(Section, TEXT("clear_log"), RuntimeOptions.bClearLog, GGameIni);
		GConfig->GetBool(Section, TEXT("offgpu"), RuntimeOptions.bOffGpu, GGameIni);
		GConfig->GetBool(Section, TEXT("touch_events"), RuntimeOptions.bTouch, GGameIni);
		GConfig->GetBool(Section, TEXT("keyboard_f5"), RuntimeOptions.bKeyboardF5, GGameIni);
		GConfig->GetBool(Section, TEXT("ctrl_scale"), RuntimeOptions.bCtrlScale, GGameIni);
#if PLATFORM_LINUX
		GConfig->GetBool(Section, TEXT("linux_single_process"), RuntimeOptions.bLinuxSingleProcess, GGameIni);
#endif
		GConfig->GetString(Section, TEXT("media_permission_policy"), RuntimeOptions.MediaPermissionPolicy, GGameIni);
		GConfig->GetString(Section, TEXT("permission_prompt_policy"), RuntimeOptions.PermissionPromptPolicy, GGameIni);
		GConfig->GetBool(Section, TEXT("allow_microphone"), RuntimeOptions.bAllowMicrophone, GGameIni);
		GConfig->GetBool(Section, TEXT("allow_camera"), RuntimeOptions.bAllowCamera, GGameIni);
		GConfig->GetBool(Section, TEXT("allow_desktop_capture"), RuntimeOptions.bAllowDesktopCapture, GGameIni);
		GConfig->GetBool(Section, TEXT("allow_clipboard"), RuntimeOptions.bAllowClipboard, GGameIni);
		GConfig->GetBool(Section, TEXT("allow_geolocation"), RuntimeOptions.bAllowGeolocation, GGameIni);
		GConfig->GetBool(Section, TEXT("allow_notifications"), RuntimeOptions.bAllowNotifications, GGameIni);
		GConfig->GetBool(Section, TEXT("allow_local_network_access"), RuntimeOptions.bAllowLocalNetworkAccess, GGameIni);
		GConfig->GetBool(Section, TEXT("allow_file_system_access"), RuntimeOptions.bAllowFileSystemAccess, GGameIni);
		GConfig->GetBool(Section, TEXT("allow_pointer_lock"), RuntimeOptions.bAllowPointerLock, GGameIni);
		GConfig->GetBool(Section, TEXT("allow_keyboard_lock"), RuntimeOptions.bAllowKeyboardLock, GGameIni);
		GConfig->GetBool(Section, TEXT("allow_storage_access"), RuntimeOptions.bAllowStorageAccess, GGameIni);
		GConfig->GetBool(Section, TEXT("allow_protected_media"), RuntimeOptions.bAllowProtectedMedia, GGameIni);
		GConfig->GetBool(Section, TEXT("allow_local_fonts"), RuntimeOptions.bAllowLocalFonts, GGameIni);
		GConfig->GetBool(Section, TEXT("allow_midi_sysex"), RuntimeOptions.bAllowMidiSysex, GGameIni);
		GConfig->GetBool(Section, TEXT("allow_multiple_downloads"), RuntimeOptions.bAllowMultipleDownloads, GGameIni);
		GConfig->GetBool(Section, TEXT("allow_window_management"), RuntimeOptions.bAllowWindowManagement, GGameIni);
		GConfig->GetBool(Section, TEXT("allow_extended_reality"), RuntimeOptions.bAllowExtendedReality, GGameIni);
		GConfig->GetBool(Section, TEXT("allow_other_permission_prompts"), RuntimeOptions.bAllowOtherPermissionPrompts, GGameIni);
		GConfig->GetBool(Section, TEXT("show_cef_performance_monitor"), RuntimeOptions.bShowCefPerformanceMonitor, GGameIni);
		GConfig->GetBool(Section, TEXT("show_download_notification"), RuntimeOptions.bShowDownloadNotification, GGameIni);
		GConfig->GetBool(Section, TEXT("gpu_shared_mutex_per_adapter"), RuntimeOptions.bGpuSharedMutexPerAdapter, GGameIni);
		GConfig->GetBool(Section, TEXT("multi_open"), RuntimeOptions.bMultiOpen, GGameIni);
		GConfig->GetInt(Section, TEXT("debugging_port_min"), RuntimeOptions.RemoteDebuggingPortMin, GGameIni);
		GConfig->GetInt(Section, TEXT("debugging_port_max"), RuntimeOptions.RemoteDebuggingPortMax, GGameIni);
		GConfig->GetString(Section, TEXT("cefcore"), RuntimeOptions.CefCoreArgs, GGameIni);
		GConfig->GetString(Section, TEXT("cef_args"), RuntimeOptions.CefArgs, GGameIni);
#if PLATFORM_LINUX
		// 可选手动覆盖（默认不写进 ini）。GetBool 的返回值表示"配置里是否存在"，
		// 用来区分"用户显式设过"和"没写、走自动选路"。
		RuntimeOptions.bGpuRasterExplicit =
			GConfig->GetBool(Section, TEXT("gpu_raster"), RuntimeOptions.bGpuRaster, GGameIni);
		RuntimeOptions.bSharedTextureExplicit =
			GConfig->GetBool(Section, TEXT("shared_texture"), RuntimeOptions.bSharedTexture, GGameIni);
#endif
	}

	// 环境变量优先级最高（现场排障用）：WNB_GPU_RASTER=1/0、WNB_SHARED_TEXTURE=1/0
	// 仅 Linux：这两个变量只影响 Linux 的加速选路，Windows 读到也不会改变行为。
#if PLATFORM_LINUX
	const FString EnvGpuRaster = FPlatformMisc::GetEnvironmentVariable(TEXT("WNB_GPU_RASTER"));
	if (!EnvGpuRaster.IsEmpty())
	{
		RuntimeOptions.bGpuRaster = !EnvGpuRaster.Equals(TEXT("0"));
		RuntimeOptions.bGpuRasterExplicit = true;
	}
	const FString EnvSharedTexture = FPlatformMisc::GetEnvironmentVariable(TEXT("WNB_SHARED_TEXTURE"));
	if (!EnvSharedTexture.IsEmpty())
	{
		RuntimeOptions.bSharedTexture = !EnvSharedTexture.Equals(TEXT("0"));
		RuntimeOptions.bSharedTextureExplicit = true;
	}

	WnbResolveAccelerationPlan(RuntimeOptions);
#endif

	bRuntimeOptionsLoaded = true;
	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: runtime options loaded: clear_cache=%d, clear_log=%d, multi_open=%d, offgpu=%d, touch_events=%d, keyboard_f5=%d, ctrl_scale=%d, cefcore='%s', cef_args='%s'."),
		RuntimeOptions.bClearCache ? 1 : 0,
		RuntimeOptions.bClearLog ? 1 : 0,
		RuntimeOptions.bMultiOpen ? 1 : 0,
		RuntimeOptions.bOffGpu ? 1 : 0,
		RuntimeOptions.bTouch ? 1 : 0,
		RuntimeOptions.bKeyboardF5 ? 1 : 0,
		RuntimeOptions.bCtrlScale ? 1 : 0,
		*RuntimeOptions.CefCoreArgs,
		*RuntimeOptions.CefArgs);
}

FWebNativeBrowserRuntimeOptions FWebNativeBrowserCoreModule::GetDefaultRuntimeOptions()
{
	LoadRuntimeOptionsFromConfig();
	return RuntimeOptions;
}

void FWebNativeBrowserCoreModule::ApplyRuntimeOptions(const FWebNativeBrowserRuntimeOptions& InOptions)
{
	if (bCefInitialized)
	{
		RuntimeOptions.MediaPermissionPolicy = InOptions.MediaPermissionPolicy;
		RuntimeOptions.PermissionPromptPolicy = InOptions.PermissionPromptPolicy;
		RuntimeOptions.bAllowMicrophone = InOptions.bAllowMicrophone;
		RuntimeOptions.bAllowCamera = InOptions.bAllowCamera;
		RuntimeOptions.bAllowDesktopCapture = InOptions.bAllowDesktopCapture;
		RuntimeOptions.bAllowClipboard = InOptions.bAllowClipboard;
		RuntimeOptions.bAllowGeolocation = InOptions.bAllowGeolocation;
		RuntimeOptions.bAllowNotifications = InOptions.bAllowNotifications;
		RuntimeOptions.bAllowLocalNetworkAccess = InOptions.bAllowLocalNetworkAccess;
		RuntimeOptions.bAllowFileSystemAccess = InOptions.bAllowFileSystemAccess;
		RuntimeOptions.bAllowPointerLock = InOptions.bAllowPointerLock;
		RuntimeOptions.bAllowKeyboardLock = InOptions.bAllowKeyboardLock;
		RuntimeOptions.bAllowStorageAccess = InOptions.bAllowStorageAccess;
		RuntimeOptions.bAllowProtectedMedia = InOptions.bAllowProtectedMedia;
		RuntimeOptions.bAllowLocalFonts = InOptions.bAllowLocalFonts;
		RuntimeOptions.bAllowMidiSysex = InOptions.bAllowMidiSysex;
		RuntimeOptions.bAllowMultipleDownloads = InOptions.bAllowMultipleDownloads;
		RuntimeOptions.bAllowWindowManagement = InOptions.bAllowWindowManagement;
		RuntimeOptions.bAllowExtendedReality = InOptions.bAllowExtendedReality;
		RuntimeOptions.bAllowOtherPermissionPrompts = InOptions.bAllowOtherPermissionPrompts;
		return;
	}

	const int32 PreservedPortMin = RuntimeOptions.RemoteDebuggingPortMin;
	const int32 PreservedPortMax = RuntimeOptions.RemoteDebuggingPortMax;

	RuntimeOptions = InOptions;
	// Preserve ini-only fields that widgets / Blueprint shouldn't override
	// (they come exclusively from [WebView] section in DefaultGame.ini).
	RuntimeOptions.RemoteDebuggingPortMin = PreservedPortMin;
	RuntimeOptions.RemoteDebuggingPortMax = PreservedPortMax;
	bRuntimeOptionsLoaded = true;
}

const FWebNativeBrowserRuntimeOptions& FWebNativeBrowserCoreModule::GetRuntimeOptions()
{
	LoadRuntimeOptionsFromConfig();
	return RuntimeOptions;
}

FString FWebNativeBrowserCoreModule::GetCefRuntimeDir() const
{
	const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("WebNativeBrowser"));
	if (!Plugin.IsValid())
	{
		return FString();
	}

#if PLATFORM_LINUX
	#if defined(__aarch64__) || defined(__arm64__)
		const FString PlatformDir = TEXT("Linux/arm64");
	#else
		const FString PlatformDir = TEXT("Linux/x86_64");
	#endif
#else
	const FString PlatformDir = TEXT("Win64");
#endif

	return FPaths::ConvertRelativePathToFull(
		FPaths::Combine(Plugin->GetBaseDir(), TEXT("Binaries"), TEXT("ThirdParty"), TEXT("CEF"), PlatformDir));
}

FString FWebNativeBrowserCoreModule::GetCefHelperPath() const
{
	TArray<FString> CandidatePaths;
	const FString RuntimeDir = GetCefRuntimeDir();
	if (!RuntimeDir.IsEmpty())
	{
#if PLATFORM_LINUX
		CandidatePaths.Add(FPaths::Combine(RuntimeDir, TEXT("WebNativeBrowserHelper")));
#else
		CandidatePaths.Add(FPaths::Combine(RuntimeDir, TEXT("WebNativeBrowserHelper.bin")));
#endif
	}

#if PLATFORM_LINUX
#if defined(__aarch64__) || defined(__arm64__)
	const FString PlatformSubDir = TEXT("LinuxArm64");
#else
	const FString PlatformSubDir = TEXT("Linux");
#endif
	const FString HelperName = TEXT("WebNativeBrowserHelper");
#else
	const FString PlatformSubDir = TEXT("Win64");
	const FString HelperName = TEXT("WebNativeBrowserHelper.bin");
#endif

	CandidatePaths.Add(FPaths::ConvertRelativePathToFull(
		FPaths::Combine(FPaths::ProjectDir(), TEXT("Binaries"), PlatformSubDir, HelperName)));

	const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("WebNativeBrowser"));
	if (Plugin.IsValid())
	{
		CandidatePaths.Add(FPaths::ConvertRelativePathToFull(
			FPaths::Combine(Plugin->GetBaseDir(), TEXT("Binaries"), PlatformSubDir, HelperName)));
	}

	for (const FString& CandidatePath : CandidatePaths)
	{
		if (FPaths::FileExists(CandidatePath))
		{
			return CandidatePath;
		}
	}

	return FString();
}

static bool IsPortAvailable(int32 Port)
{
#if PLATFORM_WINDOWS
	WSADATA WsaData;
	if (WSAStartup(MAKEWORD(2, 2), &WsaData) != 0)
	{
		return false;
	}
	SOCKET Sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (Sock == INVALID_SOCKET)
	{
		WSACleanup();
		return false;
	}
	sockaddr_in Addr;
	Addr.sin_family = AF_INET;
	Addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	Addr.sin_port = htons(static_cast<u_short>(Port));
	int Result = bind(Sock, reinterpret_cast<sockaddr*>(&Addr), sizeof(Addr));
	closesocket(Sock);
	WSACleanup();
	return Result == 0;
#else
	int Sock = socket(AF_INET, SOCK_STREAM, 0);
	if (Sock < 0)
	{
		return false;
	}
	sockaddr_in Addr;
	Addr.sin_family = AF_INET;
	Addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	Addr.sin_port = htons(static_cast<uint16_t>(Port));
	int Result = bind(Sock, reinterpret_cast<sockaddr*>(&Addr), sizeof(Addr));
	close(Sock);
	return Result == 0;
#endif
}

bool FWebNativeBrowserCoreModule::EnsureCefInitialized()
{
#if WITH_WN
	LoadRuntimeOptionsFromConfig();
	if (bCefShutdownRequested)
	{
		UE_LOG(LogWebNative, Verbose, TEXT("WebNativeBrowser: CEF initialization rejected because shutdown has started."));
		return false;
	}
	if (bCefInitialized)
	{
		UE_LOG(LogWebNative, Verbose, TEXT("WebNativeBrowser: EnsureCefInitialized() called, CEF already initialized."));
		return true;
	}

	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: starting CEF initialization."));

	const FString RuntimeDir = GetCefRuntimeDir();
	if (RuntimeDir.IsEmpty() || !FPaths::DirectoryExists(RuntimeDir))
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: CEF runtime directory is missing: %s"), *RuntimeDir);
		return false;
	}
	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: CEF runtime directory resolved: %s"), *RuntimeDir);

#if PLATFORM_WINDOWS
	FPlatformProcess::AddDllDirectory(*RuntimeDir);
#endif
	FPlatformMisc::SetEnvironmentVar(TEXT("WN_RUNTIME_DIR"), *RuntimeDir);

#if PLATFORM_LINUX
	// On Linux, set LD_LIBRARY_PATH so dlopen can find libcef_wn.so dependencies
	// then manually load libcef_wn.so before CefInitialize
	FString CurrentLdPath = FPlatformMisc::GetEnvironmentVariable(TEXT("LD_LIBRARY_PATH"));
	FString NewLdPath = RuntimeDir;
	if (!CurrentLdPath.IsEmpty())
	{
		NewLdPath = RuntimeDir + TEXT(":") + CurrentLdPath;
	}
	FPlatformMisc::SetEnvironmentVar(TEXT("LD_LIBRARY_PATH"), *NewLdPath);

	const FString LibCefPath = FPaths::Combine(RuntimeDir, TEXT("libcef_wn.so"));
	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: loading libcef_wn.so from %s"), *LibCefPath);
	LibCefHandle = FPlatformProcess::GetDllHandle(*LibCefPath);
	if (!LibCefHandle)
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: failed to load %s"), *LibCefPath);
		return false;
	}
	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: libcef_wn.so loaded successfully."));
#else
	const FString LibCefPath = FPaths::Combine(RuntimeDir, TEXT("libcef_wn.dll"));
	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: loading libcef_wn.dll from %s"), *LibCefPath);
	LibCefHandle = FPlatformProcess::GetDllHandle(*LibCefPath);
	if (!LibCefHandle)
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: failed to load %s"), *LibCefPath);
		return false;
	}
	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: libcef_wn.dll loaded successfully."));
#endif

	CefSettings Settings;
	Settings.no_sandbox = true;
	Settings.windowless_rendering_enabled = true;
	Settings.multi_threaded_message_loop = true;
	Settings.log_severity = LOGSEVERITY_INFO;
	Settings.persist_session_cookies = true;

	// --- port Auto-Selection ---
	int32 SelectedPort = 19223;
	{
		bool bFound = false;
		for (int32 Port = RuntimeOptions.RemoteDebuggingPortMin; Port <= RuntimeOptions.RemoteDebuggingPortMax; ++Port)
		{
			if (IsPortAvailable(Port))
			{
				SelectedPort = Port;
				bFound = true;
				break;
			}
		}
		if (!bFound)
		{
			UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: no available port in range %d-%d."),
				RuntimeOptions.RemoteDebuggingPortMin, RuntimeOptions.RemoteDebuggingPortMax);
			return false;
		}
	}
	ActualRemoteDebuggingPort = SelectedPort;
	Settings.remote_debugging_port = SelectedPort;
	const FString UserAgent = FString::Printf(
		TEXT("Mozilla/5.0 (%s) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/%d.%d.%d.%d Safari/537.36"),
#if PLATFORM_LINUX
		TEXT("X11; Linux x86_64"),
#else
		TEXT("Windows NT 10.0; Win64; x64"),
#endif
		CHROME_VERSION_MAJOR,
		CHROME_VERSION_MINOR,
		CHROME_VERSION_BUILD,
		CHROME_VERSION_PATCH);
	CefString(&Settings.user_agent).FromString(std::string(TCHAR_TO_UTF8(*UserAgent)));
	CefString(&Settings.accept_language_list).FromString("zh-CN,zh;q=0.9,en-US;q=0.8,en;q=0.7");

	const FString SubprocessPath = GetCefHelperPath();
	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: subprocess helper resolved: %s"), *SubprocessPath);
	if (SubprocessPath.IsEmpty() || !FPaths::FileExists(SubprocessPath))
	{
#if PLATFORM_LINUX
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: WebNativeBrowserHelper is required but was not found."));
#else
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: WebNativeBrowserHelper.bin is required but was not found."));
#endif
		return false;
	}
	bUsingNativeHelper = true;

	ActiveSubprocessExecutableName = FPaths::GetCleanFilename(SubprocessPath);

	const FString LocalesPath = FPaths::Combine(RuntimeDir, TEXT("locales"));
	FString CachePath;
	{
		EnsureMultiOpenInstanceId();
		CachePath = FPaths::ConvertRelativePathToFull(FPaths::Combine(
			FPaths::ProjectSavedDir(),
			*FString::Printf(TEXT("WebNativeCache%s"), *MultiOpenInstanceId)));
	}
	FString LogDir;
	{
		LogDir = FPaths::ConvertRelativePathToFull(FPaths::Combine(
			FPaths::ProjectLogDir(),
			*FString::Printf(TEXT("cef%s"), *MultiOpenInstanceId)));
	}
	const FString CefLogFilePath = FPaths::Combine(LogDir, TEXT("cef.log"));

	IFileManager::Get().MakeDirectory(*CachePath, true);
	IFileManager::Get().MakeDirectory(*LogDir, true);

	CefString(&Settings.browser_subprocess_path).FromString(std::string(TCHAR_TO_UTF8(*SubprocessPath)));
	CefString(&Settings.resources_dir_path).FromString(std::string(TCHAR_TO_UTF8(*RuntimeDir)));
	CefString(&Settings.locales_dir_path).FromString(std::string(TCHAR_TO_UTF8(*LocalesPath)));
	CefString(&Settings.cache_path).FromString(std::string(TCHAR_TO_UTF8(*CachePath)));
	CefString(&Settings.log_file).FromString(std::string(TCHAR_TO_UTF8(*CefLogFilePath)));

#if PLATFORM_WINDOWS
	CefMainArgs MainArgs(GetModuleHandle(nullptr));
#else
	CefMainArgs MainArgs;
#endif

	CefRefPtr<CefApp> BrowserApp = new FWebNativeBrowserBrowserApp();
	bCefShutdownRequested = false;

#if PLATFORM_LINUX
	// Mark ALL inheritable file descriptors as FD_CLOEXEC BEFORE CefInitialize().
	// CEF creates subprocesses via fork()+exec().  With FD_CLOEXEC, the kernel
	// automatically closes those FDs in the child during exec(), so the child
	// never sees the parent's Vulkan/DRI/DRM/socket handles and never triggers
	// Chromium's CrashOnFdOwnershipViolation().
	//
	// We skip stdin(0), stdout(1), stderr(2) so subprocesses can still print.
	{
		int MaxFd = getdtablesize();
		UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: marking FDs 3..%d as FD_CLOEXEC"), MaxFd - 1);
		int Marked = 0;
		for (int Fd = 3; Fd < MaxFd; ++Fd)
		{
			int Flags = fcntl(Fd, F_GETFD);
			if (Flags == -1)
			{
				continue; // fd not in use
			}
			if (Flags & FD_CLOEXEC)
			{
				continue; // already marked
			}
			fcntl(Fd, F_SETFD, Flags | FD_CLOEXEC);
			++Marked;

			// Log the first few and then only every 100th to avoid spam
			if (Marked <= 5 || Marked % 100 == 0)
			{
				char LinkTarget[256];
				char LinkPath[64];
				snprintf(LinkPath, sizeof(LinkPath), "/proc/self/fd/%d", Fd);
				ssize_t Len = readlink(LinkPath, LinkTarget, sizeof(LinkTarget) - 1);
				if (Len > 0)
				{
					LinkTarget[Len] = '\0';
				}
				else
				{
					snprintf(LinkTarget, sizeof(LinkTarget), "<unknown>");
				}
				UE_LOG(LogWebNative, Display,
					TEXT("WebNativeBrowser: set FD_CLOEXEC on fd=%d -> %s"),
					Fd, UTF8_TO_TCHAR(LinkTarget));
			}
		}
		UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: FD_CLOEXEC marked on %d FDs total"), Marked);
	}

	// Ensure DISPLAY is set for CEF subprocesses (GPU, network, renderer).
	// On Deepin/X11, this is typically ":0".  CEF's GPU process needs EGL
	// which requires a display connection; without it the GPU process will
	// fail to init ANGLE/EGL -> error_code=1002 -> "GPU process isn't usable".
	{
		const char* Display = getenv("DISPLAY");
		if (!Display || Display[0] == '\0')
		{
			setenv("DISPLAY", ":0", 1);
			UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: DISPLAY was empty, set to :0 for CEF subprocesses."));
		}
		else
		{
			UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: DISPLAY=%s already set."), UTF8_TO_TCHAR(Display));
		}
	}

	// Ensure LD_LIBRARY_PATH includes the absolute path to libcef_wn.so.
	// UE5 sets LD_LIBRARY_PATH with RELATIVE paths (e.g. ../../../...),
	// but CEF subprocesses are spawned from different working directories
	// so relative paths don't resolve -> libcef_wn.so not found -> error_code=1002.
	{
		TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin("WebNativeBrowser");
		if (Plugin.IsValid())
		{

#if defined(__aarch64__) || defined(__arm64__)
			const TCHAR* CefArchDir = TEXT("Linux/arm64");
#else
			const TCHAR* CefArchDir = TEXT("Linux/x86_64");
#endif
			FString CefLibDir = FPaths::ConvertRelativePathToFull(Plugin->GetBaseDir() / TEXT("Binaries/ThirdParty/CEF") / CefArchDir);
			FTCHARToUTF8 CefLibDirUtf8(*CefLibDir);
			const char* Existing = getenv("LD_LIBRARY_PATH");
			FString CefLdPath = CefLibDir;
			if (Existing && Existing[0] != '\0')
			{
				CefLdPath = CefLibDir + TEXT(":") + UTF8_TO_TCHAR(Existing);
			}
			FTCHARToUTF8 CefLdPathUtf8(*CefLdPath);
			setenv("LD_LIBRARY_PATH", CefLdPathUtf8.Get(), 1);
			UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: LD_LIBRARY_PATH=%s"), *CefLdPath);

			// Ensure the CEF helper binary has execute permission at ALL candidate paths.
			// Packaging + file copy (SCP/archive) can strip +x, which
			// leads to error_code=1002 (GPU process exec fails).
			// We match the same search order used by GetCefHelperPath().
			{
				TArray<FString> ChmodPaths;
				// Candidate 1: plugin ThirdParty directory
				ChmodPaths.Add(CefLibDir / TEXT("WebNativeBrowserHelper"));
				// Candidate 2: project binaries directory
#if defined(__aarch64__) || defined(__arm64__)
				const FString BinariesPlatform = TEXT("LinuxArm64");
#else
				const FString BinariesPlatform = TEXT("Linux");
#endif
				ChmodPaths.Add(FPaths::ConvertRelativePathToFull(
					FPaths::Combine(FPaths::ProjectDir(), TEXT("Binaries"), BinariesPlatform, TEXT("WebNativeBrowserHelper"))));
				// Candidate 3: plugin binaries directory
				ChmodPaths.Add(FPaths::ConvertRelativePathToFull(
					FPaths::Combine(Plugin->GetBaseDir(), TEXT("Binaries"), BinariesPlatform, TEXT("WebNativeBrowserHelper"))));

				for (const FString& CandidatePath : ChmodPaths)
				{
					if (!FPaths::FileExists(CandidatePath))
					{
						continue;
					}
					FTCHARToUTF8 CandidatePathUtf8(*CandidatePath);
					if (chmod(CandidatePathUtf8.Get(), 0755) == 0)
					{
						UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: chmod 755 on helper %s"), *CandidatePath);
					}
					else if (errno != EPERM && errno != EACCES)
					{
						// EPERM/EACCES are expected if we don't own the file;
						// only warn for unexpected errors.
						UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: chmod failed on helper %s (errno=%d)"), *CandidatePath, errno);
					}
				}
			}
		}
	}
#endif

	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: calling CefInitialize(cache=%s, log=%s, remote_debugging_port=%d, no_sandbox=1, windowless_rendering=1, multi_threaded_message_loop=1)."),
		*CachePath,
		*CefLogFilePath,
		(int32)Settings.remote_debugging_port);
	// 通知库当前是否 Linux 单进程模式
#if PLATFORM_LINUX
	wnb::WNBSetSingleProcessMode(RuntimeOptions.bLinuxSingleProcess);
#endif
	bCefInitialized = CefInitialize(MainArgs, Settings, BrowserApp, nullptr);
	if (!bCefInitialized)
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: CefInitialize failed."));
	}
	else
	{
		const ERHIInterfaceType RHIType = GDynamicRHI ? GDynamicRHI->GetInterfaceType() : ERHIInterfaceType::Hidden;
		UE_LOG(
			LogWebNative,
			Display,
			TEXT("WebNativeBrowser: CEF initialized, Chromium %s, subprocess=%s, native bridge=%s, RHI=%s, cache=%s, log=%s, media_permission=%s, permission_prompt=%s, cefcore=\"%s\", cef_args=\"%s\""),
			TEXT(CEF_VERSION),
			*SubprocessPath,
			bUsingNativeHelper ? TEXT("true") : TEXT("false"),
			RHIInterfaceTypeToString(RHIType),
			*CachePath,
			*CefLogFilePath,
			*RuntimeOptions.MediaPermissionPolicy,
			*RuntimeOptions.PermissionPromptPolicy,
			*RuntimeOptions.CefCoreArgs,
			*RuntimeOptions.CefArgs);
	}

	return bCefInitialized;
#else
	return false;
#endif
}

#if PLATFORM_LINUX
float FWebNativeBrowserCoreModule::GetCefSubprocessMemoryMB() const
{
	if (!bCefInitialized)
	{
		return 0.0f;
	}

	TArray<FProcProcessSnapshotEntry> Snapshot;
	if (!CollectProcessSnapshot(Snapshot))
	{
		return 0.0f;
	}

	const TSet<uint32> DescendantPids = FindDescendantProcessIds(Snapshot, static_cast<uint32>(getpid()));

	// Filter by executable name — exclude non-CEF subprocesses like UnrealTraceServer (bootstrap).
	TSet<uint32> CefPids;
	for (const FProcProcessSnapshotEntry& Entry : Snapshot)
	{
		if (DescendantPids.Contains(Entry.ProcessId) &&
			FPaths::GetCleanFilename(Entry.ExecutableName).Equals(ActiveSubprocessExecutableName, ESearchCase::IgnoreCase))
		{
			CefPids.Add(Entry.ProcessId);
		}
	}

	if (CefPids.Num() == 0)
	{
		return 0.0f;
	}

	int64 TotalVmRssKB = 0;
	for (uint32 Pid : CefPids)
	{
		char StatusPath[256];
		snprintf(StatusPath, sizeof(StatusPath), "/proc/%u/status", Pid);
		FILE* StatusFile = fopen(StatusPath, "r");
		if (StatusFile)
		{
			char LineBuf[512];
			while (fgets(LineBuf, sizeof(LineBuf), StatusFile))
			{
				if (strncmp(LineBuf, "VmRSS:", 6) == 0)
				{
					TotalVmRssKB += atol(LineBuf + 6);
					break;
				}
			}
			fclose(StatusFile);
		}
	}

	return static_cast<float>(TotalVmRssKB) / 1024.0f;
}
#elif PLATFORM_WINDOWS
float FWebNativeBrowserCoreModule::GetCefSubprocessMemoryMB() const
{
	if (!bCefInitialized)
	{
		return 0.0f;
	}

	TArray<FWebNativeProcessSnapshotEntry> Snapshot;
	if (!CollectProcessSnapshot(Snapshot))
	{
		return 0.0f;
	}

	const TSet<uint32> DescendantPids = FindDescendantProcessIds(Snapshot, FPlatformProcess::GetCurrentProcessId());

	// Filter by executable name — exclude non-CEF subprocesses.
	TSet<uint32> CefPids;
	for (const FWebNativeProcessSnapshotEntry& Entry : Snapshot)
	{
		if (DescendantPids.Contains(Entry.ProcessId) &&
			FPaths::GetCleanFilename(Entry.ExecutableName).Equals(ActiveSubprocessExecutableName, ESearchCase::IgnoreCase))
		{
			CefPids.Add(Entry.ProcessId);
		}
	}

	if (CefPids.Num() == 0)
	{
		return 0.0f;
	}

	int64 TotalWorkingSetBytes = 0;
	for (uint32 Pid : CefPids)
	{
		const HANDLE ProcessHandle = ::OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, false, Pid);
		if (!ProcessHandle)
		{
			continue;
		}

		PROCESS_MEMORY_COUNTERS MemCounters = {};
		MemCounters.cb = sizeof(MemCounters);
		if (::GetProcessMemoryInfo(ProcessHandle, &MemCounters, sizeof(MemCounters)))
		{
			TotalWorkingSetBytes += static_cast<int64>(MemCounters.WorkingSetSize);
		}
		::CloseHandle(ProcessHandle);
	}

	return static_cast<float>(TotalWorkingSetBytes) / (1024.0f * 1024.0f);
}
#else
float FWebNativeBrowserCoreModule::GetCefSubprocessMemoryMB() const
{
	return 0.0f;
}
#endif

#undef LOCTEXT_NAMESPACE

IMPLEMENT_MODULE(FWebNativeBrowserCoreModule, WebNativeBrowserCore)
