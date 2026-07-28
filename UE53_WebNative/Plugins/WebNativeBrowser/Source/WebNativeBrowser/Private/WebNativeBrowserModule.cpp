#include "WebNativeBrowserModule.h"

#include "Containers/Array.h"
#include "WebNativeLog.h"
#include "LicenseManager.h"
#include "SWebNativeBrowser.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/CoreDelegates.h"
#include "Misc/EngineVersion.h"
#include "Misc/OutputDeviceHelper.h"
#include "Misc/Paths.h"
#include "Framework/Application/SlateApplication.h"

#if PLATFORM_LINUX
#include <dlfcn.h>
#include <fcntl.h>
#include <stdlib.h>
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
#include "cef_render_process_handler.h"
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

// SlateFileDialogs 资源覆盖: UE 引擎自带的 Engine/Content/SlateFileDialogs/ 不会
// 被 cook/pack 到独立 runtime 中,导致 Linux 桌面 FDesktopPlatformModule 弹出的
// 保存/打开对话框图标空白。我们把 PNG 资源 stage 到 <ProjectDir>/Content/SlateFileDialogs/,
// 然后在启动时注册同名 FSlateStyleSet 覆盖默认,使其从项目 Content 加载图标。
#include "Styling/SlateStyle.h"
#include "Styling/SlateStyleRegistry.h"
#include "Interfaces/IPluginManager.h"
#include "Modules/ModuleManager.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"

namespace
{
	// 注册的 StyleSet 名称必须与 FSlateFileDialogsStyle::GetStyleSetName() 一致
	// 才能覆盖 UE 默认的 SlateFileDialogsStyle。
	const FName GSlateFileDialogsStyleName(TEXT("SlateFileDialogsStyle"));
	TSharedPtr<FSlateStyleSet> GOverridingSlateFileDialogsStyle;

	void RegisterProjectSlateFileDialogsStyleOverride()
	{
		// 资源路径与 html 文件一致(打包后路径):
		//   <ProjectDir>/WebNativeBrowser/SlateFileDialogs/<Icons|Common>/xxx.png
		// 由 Build.cs 用 RuntimeDependencies + NonUFS 从 Engine/Content/SlateFileDialogs 复制过来。
		// 编辑器下也用同样路径(在运行 RunUAT BuildEditor 之前需要手动 copy 一次,见 docs)。

		// 优先查找项目根的 WebNativeBrowser/SlateFileDialogs 目录
		FString StagedDir = FPaths::Combine(FPaths::ProjectDir(), TEXT("WebNativeBrowser"), TEXT("SlateFileDialogs"));

		// 备用:也可能是 Engine/Content/SlateFileDialogs(纯编辑器,未打包)
		if (!FPaths::DirectoryExists(StagedDir))
		{
			FString EngineFallback = FPaths::Combine(FPaths::EngineContentDir(), TEXT("SlateFileDialogs"));
			if (FPaths::DirectoryExists(EngineFallback))
			{
				StagedDir = EngineFallback;
			}
			else
			{
				UE_LOG(LogWebNative, Verbose, TEXT("WebNativeBrowser: SlateFileDialogs directory not found at %s or %s, skip override."), *StagedDir, *EngineFallback);
				return;
			}
		}

		// 验证至少存在一个 PNG(防止空覆盖)
		// 注意: IFileManager::FindFiles 不支持相对路径,
		// FPaths::ProjectDir() 在打包程序里返回的是相对路径 "..\\..\\..\\UE5_8Webview",
		// 必须用 IPlatformFile::IterateDirectoryRecursively 递归遍历(参考 LicenseManager.cpp)
		IPlatformFile& PlatformFile = FPlatformFileManager::Get().GetPlatformFile();
		int32 PngFound = 0;
		if (FPaths::DirectoryExists(StagedDir))
		{
			PlatformFile.IterateDirectoryRecursively(*StagedDir, [&PngFound](const TCHAR* Filename, bool bIsDir) -> bool
			{
				if (!bIsDir && FString(Filename).EndsWith(TEXT(".png"), ESearchCase::IgnoreCase))
				{
					++PngFound;
				}
				return true; // 继续遍历
			});
		}
		if (PngFound == 0)
		{
			UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: %s exists but contains no PNG, skip override."), *StagedDir);
			return;
		}

		// ContentRoot 必须是 StagedDir 的父目录(因为 StyleSet 内部用 "SlateFileDialogs/Icons/icon_file_folder_40x" 拼接)
		FString ContentRoot = FPaths::GetPath(StagedDir);
		// 此时 ContentRoot = <ProjectDir>/WebNativeBrowser/
		// StyleSet 内部加载 SlateFileDialogs/Icons/icon_file_folder_40x.png 时会拼接为:
		//   <ProjectDir>/WebNativeBrowser/SlateFileDialogs/Icons/icon_file_folder_40x.png

		// 构造同名 StyleSet
		GOverridingSlateFileDialogsStyle = MakeShared<FSlateStyleSet>(GSlateFileDialogsStyleName);
		GOverridingSlateFileDialogsStyle->SetContentRoot(ContentRoot);

		// 关键修复: 必须先强制加载 ISlateFileDialogsModule, 让引擎先注册它的
		// SlateFileDialogsStyle, 然后我们再 Unregister + Register 覆盖。
		// 如果不先加载引擎模块, 我们先注册后, 用户点 Upload 时引擎模块才被
		// 首次加载, 它的 Initialize() 会 check(!FindSlateStyle(...)) 失败 → 崩溃。
		if (IModuleInterface* SlateFileDialogsModule = FModuleManager::Get().LoadModulePtr<IModuleInterface>(TEXT("SlateFileDialogs")))
		{
			UE_LOG(LogWebNative, Log, TEXT("WebNativeBrowser: SlateFileDialogs module loaded."));
		}

		// 现在引擎的 SlateFileDialogsStyle 应该已经注册, Unregister 它再注册我们的
		if (const ISlateStyle* ExistingStyle = FSlateStyleRegistry::FindSlateStyle(GSlateFileDialogsStyleName))
		{
			UE_LOG(LogWebNative, Log, TEXT("WebNativeBrowser: existing SlateFileDialogsStyle found, unregistering before override."));
			// UnRegisterSlateStyle 接受 const FSlateStyleSet&, 现有 style 必须是 FSlateStyleSet
			// (UE 引擎的 SlateFileDialogsStyle 就是 FSlateStyleSet)
			FSlateStyleRegistry::UnRegisterSlateStyle(*static_cast<const FSlateStyleSet*>(ExistingStyle));
		}

		// 注册到 SlateStyleRegistry,同名会覆盖默认
		FSlateStyleRegistry::RegisterSlateStyle(*GOverridingSlateFileDialogsStyle);
		UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: registered SlateFileDialogs style override at %s (PNGs=%d)"),
			*StagedDir, PngFound);
	}

	void UnregisterProjectSlateFileDialogsStyleOverride()
	{
		if (GOverridingSlateFileDialogsStyle.IsValid())
		{
			FSlateStyleRegistry::UnRegisterSlateStyle(*GOverridingSlateFileDialogsStyle);
			GOverridingSlateFileDialogsStyle.Reset();
		}
	}
}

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
	// vaInitialize is the canonical entry-point; it returns 0 (VA_STATUS_SUCCESS)
	// only when the system has a working VA driver.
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

//
// ============================================================================
// Single-process V8 bridge & RenderProcessHandler
// (mirrors WebNativeBrowserHelper.cpp for Linux --single-process mode)
// ============================================================================
// In single-process mode on Linux there is no standalone helper process,
// so the browser CefApp must also act as CefRenderProcessHandler.
// This code injects the WebNativeNativeFlush V8 function and the
// WNNativeBridgeScript JS bridge, and handles incoming UE->JS messages.
//

constexpr char WNBRMessageUEToJs[] = "WN::UE_TO_JS";
constexpr char WNBRMessageUEToJsBatch[] = "WN::UE_TO_JS_BATCH";
constexpr uint32_t WNBRUEToJSBatchMagic = 0x4A534255; // UBJS
constexpr uint32_t WNBRUEToJSBatchVersion = 1;
constexpr size_t WNBRMaxBatchScriptBytes = 16ull * 1024ull * 1024ull;
constexpr size_t WNBRBatchChunkSize = 20000;

constexpr char WNBridgeScript[] = R"JS(
(() => {
  const nativeFlush = window.WebNativeNativeFlush;
  if (typeof nativeFlush !== 'function') {
    return;
  }
  const existing = window.WebNative;
  if (existing && existing.__facefReady && existing.__facefNative) {
    return;
  }

  const listeners = Object.create(null);
  const pendingNames = [];
  const pendingBodies = [];
  let pendingChars = 0;
  let flushScheduled = false;
  const maxMessagesPerFlush = 4096;
  const maxCharsPerFlush = 4 * 1024 * 1024;

  const flush = () => {
    flushScheduled = false;
    if (pendingNames.length === 0) {
      return;
    }

    const names = pendingNames.splice(0, pendingNames.length);
    const bodies = pendingBodies.splice(0, pendingBodies.length);
    pendingChars = 0;
    nativeFlush(names, bodies);
  };

  const scheduleFlush = () => {
    if (flushScheduled) {
      return;
    }
    flushScheduled = true;
    if (typeof queueMicrotask === 'function') {
      queueMicrotask(flush);
    } else {
      Promise.resolve().then(flush);
    }
  };

  const emit = (functionName, messageBody) => {
    const name = String(functionName || '');
    const raw = messageBody == null ? '' : String(messageBody);
    let body = raw;
    if (raw.length === 0) {
      body = {};
    } else {
      try {
        body = JSON.parse(raw);
      } catch (_) {
      }
    }
    const callbacks = listeners[name] ? listeners[name].slice() : [];
    for (const callback of callbacks) {
      try {
        callback(body);
      } catch (error) {
        console.error(error);
      }
    }
    const detail = { functionName: name, messageBody: raw };
  };

  window.WebNative = {
    __facefReady: true,
    __facefNative: true,
    on(functionName, callback) {
      const name = String(functionName || '');
      if (typeof callback !== 'function') {
        return;
      }
      listeners[name] = listeners[name] || [];
      listeners[name].push(callback);
    },
    off(functionName, callback) {
      const name = String(functionName || '');
      if (!listeners[name]) {
        return;
      }
      listeners[name] = listeners[name].filter((entry) => entry !== callback);
    },
    send(functionName, messageBody) {
      const name = String(functionName || '');
      let body;
      if (messageBody == null) {
        body = '';
      } else if (typeof messageBody === 'object') {
        try {
          body = JSON.stringify(messageBody);
        } catch (error) {
          console.error('[WebNative] send: JSON.stringify failed for', functionName, error);
          body = '';
        }
      } else {
        body = String(messageBody);
      }
      pendingNames.push(name);
      pendingBodies.push(body);
      pendingChars += name.length + body.length;
      if (pendingNames.length >= maxMessagesPerFlush || pendingChars >= maxCharsPerFlush) {
        flush();
      } else {
        scheduleFlush();
      }
    },
    __receiveBatch(messages) {
      if (!Array.isArray(messages)) return;
      let lastName = '', lastCbs = null;
      for (let i = 0; i < messages.length; i++) {
        const pair = messages[i];
        if (!pair || !pair[0]) continue;
        const name = pair[0];
        const raw = pair[1] == null ? '' : pair[1];
        let cbs;
        if (name === lastName) {
          cbs = lastCbs;
        } else {
          cbs = listeners[name];
          lastName = name;
          lastCbs = cbs || null;
        }
        if (!cbs) continue;
        if (cbs.length === 1) {
          try { cbs[0](raw); } catch (_) {}
        } else {
          for (let j = 0; j < cbs.length; j++) {
            try { cbs[j](raw); } catch (_) {}
          }
        }
      }
    }
  };

  window.WebNativeReady = true;
  window.dispatchEvent(new Event('WebNativeReady'));
  window.addEventListener('beforeunload', flush);

  if (!window.__wnDialogOverride) {
    window.__wnDialogOverride = true;
    const escapeHtml = (s) => String(s).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;');
    const createModal = (title, bodyHtml, buttons) => {
      const overlay = document.createElement('div');
      overlay.style.cssText = 'position:fixed;inset:0;z-index:99999;background:rgba(0,0,0,0.32);display:flex;align-items:center;justify-content:center;opacity:0;transition:opacity 0.15s;font-family:Roboto,Helvetica,Arial,sans-serif;user-select:text;-webkit-user-select:text;';
      const box = document.createElement('div');
      box.style.cssText = 'background:#fff;border-radius:8px;box-shadow:0 4px 8px rgba(0,0,0,0.1),0 6px 20px rgba(0,0,0,0.15);min-width:340px;max-width:450px;overflow:hidden;transform:scale(0.92);transition:transform 0.15s;user-select:text;-webkit-user-select:text;';
      const header = document.createElement('div');
      header.style.cssText = 'padding:20px 24px 8px;font-size:16px;font-weight:500;color:#202124;user-select:text;-webkit-user-select:text;cursor:text;';
      header.textContent = title;
      const body = document.createElement('div');
      body.style.cssText = 'padding:8px 24px 20px;font-size:14px;color:#5f6368;line-height:1.5;white-space:pre-wrap;word-break:break-word;user-select:text;-webkit-user-select:text;cursor:text;';
      body.innerHTML = bodyHtml;
      const footer = document.createElement('div');
      footer.style.cssText = 'display:flex;justify-content:flex-end;gap:8px;padding:0 16px 16px;';
      box.appendChild(header); box.appendChild(body); box.appendChild(footer);
      overlay.appendChild(box); document.body.appendChild(overlay);
      requestAnimationFrame(() => { overlay.style.opacity = '1'; box.style.transform = 'scale(1)'; });
      const close = () => { overlay.style.opacity = '0'; setTimeout(() => overlay.remove(), 150); };
      buttons.forEach(btn => {
        const button = document.createElement('button');
        button.style.cssText = btn.style || '';
        button.textContent = btn.text;
        button.onclick = () => { close(); (btn.onClick || (() => {}))(); };
        footer.appendChild(button);
      });
    };
    const btnPrimary = 'background:#1a73e8;color:#fff;border:none;padding:8px 24px;border-radius:4px;font-size:14px;font-weight:500;cursor:pointer;';
    const btnSecondary = 'background:#fff;color:#1a73e8;border:1px solid #dadce0;padding:8px 24px;border-radius:4px;font-size:14px;font-weight:500;cursor:pointer;';
    const installOverride = () => {
      try {
        Object.defineProperty(window, 'alert', { value: function(message) { createModal(escapeHtml(message), '', [{ text: 'OK', style: btnPrimary }]); }, writable: true, configurable: true, enumerable: false });
        Object.defineProperty(window, 'confirm', { value: function(message, callback) { let result = false; createModal(escapeHtml(message), '', [{ text: 'OK', style: btnPrimary, onClick: () => { result = true; if (callback) callback(true); } }, { text: 'Cancel', style: btnSecondary, onClick: () => { if (callback) callback(false); } }]); return result; }, writable: true, configurable: true, enumerable: false });
      } catch (e) {}
    };
    installOverride();
  }
})();
)JS";

// -- JSON quoting helpers ---------------------------------------------------

static std::string WNBJsonQuote(const std::string& Value)
{
	std::string Result;
	Result.reserve(Value.size() + 2);
	Result.push_back('"');
	static constexpr char Hex[] = "0123456789abcdef";
	for (const unsigned char Character : Value)
	{
		switch (Character)
		{
		case '\\': Result += "\\\\"; break;
		case '"':  Result += "\\\""; break;
		case '\b': Result += "\\b"; break;
		case '\f': Result += "\\f"; break;
		case '\n': Result += "\\n"; break;
		case '\r': Result += "\\r"; break;
		case '\t': Result += "\\t"; break;
		default:
			if (Character < 0x20)
			{
				Result += "\\u00";
				Result.push_back(Hex[(Character >> 4) & 0x0f]);
				Result.push_back(Hex[Character & 0x0f]);
			}
			else { Result.push_back(static_cast<char>(Character)); }
			break;
		}
	}
	Result.push_back('"');
	return Result;
}

static size_t WNBJsonQuoteSize(const std::string& Value)
{
	size_t Size = 2;
	for (const unsigned char Character : Value)
	{
		switch (Character)
		{
		case '\\': case '"': case '\b': case '\f': case '\n': case '\r': case '\t': Size += 2; break;
		default: Size += (Character < 0x20) ? 6 : 1; break;
		}
	}
	return Size;
}

static void WNBJsonQuoteAppend(std::string& Out, const std::string& Value)
{
	static constexpr char Hex[] = "0123456789abcdef";
	Out.push_back('"');
	for (const unsigned char Character : Value)
	{
		switch (Character)
		{
		case '\\': Out += "\\\\"; break;
		case '"':  Out += "\\\""; break;
		case '\b': Out += "\\b"; break;
		case '\f': Out += "\\f"; break;
		case '\n': Out += "\\n"; break;
		case '\r': Out += "\\r"; break;
		case '\t': Out += "\\t"; break;
		default:
			if (Character < 0x20)
			{
				Out += "\\u00";
				Out.push_back(Hex[(Character >> 4) & 0x0f]);
				Out.push_back(Hex[Character & 0x0f]);
			}
			else { Out.push_back(static_cast<char>(Character)); }
			break;
		}
	}
	Out.push_back('"');
}

static std::string WNBMakeDispatchScript(const std::string& FunctionName, const std::string& MessageBody)
{
	std::string Script;
	Script.reserve(FunctionName.size() + MessageBody.size() + 512);
	Script += "(() => { const payload = { functionName: ";
	Script += WNBJsonQuote(FunctionName);
	Script += ", messageBody: ";
	Script += WNBJsonQuote(MessageBody);
	Script += " }; if (window.WebNative && typeof window.WebNative.__receive === 'function') {";
	Script += " window.WebNative.__receive(payload); return; } })();";
	return Script;
}

static bool WNBReadUInt32FromPtr(const uint8_t*& Cursor, const uint8_t* End, uint32_t& OutValue)
{
	if (!Cursor || Cursor + sizeof(uint32_t) > End) { return false; }
	std::memcpy(&OutValue, Cursor, sizeof(uint32_t));
	Cursor += sizeof(uint32_t);
	return true;
}

static std::vector<std::string> WNBBuildBatchScriptChunks(
	const std::vector<std::pair<std::string, std::string>>& Messages)
{
	std::vector<std::string> Chunks;
	if (Messages.empty()) return Chunks;
	const size_t NumChunks = (Messages.size() + WNBRBatchChunkSize - 1) / WNBRBatchChunkSize;
	Chunks.reserve(NumChunks);
	constexpr size_t PrefixLen = 62;
	constexpr size_t SuffixLen = 6;
	for (size_t ChunkIdx = 0; ChunkIdx < NumChunks; ++ChunkIdx)
	{
		const size_t Start = ChunkIdx * WNBRBatchChunkSize;
		const size_t End = (std::min)(Start + WNBRBatchChunkSize, Messages.size());
		std::string Json;
		size_t JsonEstimate = 3;
		for (size_t i = Start; i < End; ++i)
		{
			JsonEstimate += WNBJsonQuoteSize(Messages[i].first)
				+ WNBJsonQuoteSize(Messages[i].second) + 4;
		}
		Json.reserve(JsonEstimate);
		Json += "[";
		for (size_t i = Start; i < End; ++i)
		{
			if (i > Start) Json += ",";
			Json += "[";
			WNBJsonQuoteAppend(Json, Messages[i].first);
			Json += ",";
			WNBJsonQuoteAppend(Json, Messages[i].second);
			Json += "]";
		}
		Json += "]";
		std::string Escaped;
		Escaped.reserve(Json.size() * 2 + PrefixLen + SuffixLen);
		Escaped += "window.WebNative&&window.WebNative.__receiveBatch(JSON.parse('";
		for (char c : Json)
		{
			if (c == '\\') Escaped += "\\\\";
			else if (c == '\'') Escaped += "\\'";
			else Escaped += c;
		}
		Escaped += "'))";
		if (Escaped.size() > WNBRMaxBatchScriptBytes) { Chunks.clear(); return Chunks; }
		Chunks.emplace_back(std::move(Escaped));
	}
	return Chunks;
}

// -- shared-memory message builder (JS → browser) ---------------------------

static void WNBWriteUInt32(uint8_t*& Cursor, uint32_t Value)
{
	std::memcpy(Cursor, &Value, sizeof(Value));
	Cursor += sizeof(Value);
}

static bool WNBBuildSharedMessage(
	CefRefPtr<CefV8Value> FunctionNames,
	CefRefPtr<CefV8Value> MessageBodies,
	CefRefPtr<CefProcessMessage>& OutMessage)
{
	if (!FunctionNames || !FunctionNames->IsArray() || !MessageBodies || !MessageBodies->IsArray())
		return false;
	const int Count = FunctionNames->GetArrayLength();
	if (Count <= 0 || MessageBodies->GetArrayLength() != Count) return false;

	std::vector<std::string> Names, Bodies;
	Names.reserve(static_cast<size_t>(Count));
	Bodies.reserve(static_cast<size_t>(Count));
	size_t TotalBytes = sizeof(uint32_t) * 3;
	for (int Index = 0; Index < Count; ++Index)
	{
		CefRefPtr<CefV8Value> NameValue = FunctionNames->GetValue(Index);
		CefRefPtr<CefV8Value> BodyValue = MessageBodies->GetValue(Index);
		std::string Name = NameValue ? NameValue->GetStringValue().ToString() : std::string();
		std::string Body = BodyValue ? BodyValue->GetStringValue().ToString() : std::string();
		TotalBytes += sizeof(uint32_t) * 2 + Name.size() + Body.size();
		if (TotalBytes > 64ull * 1024ull * 1024ull) return false;
		Names.emplace_back(std::move(Name));
		Bodies.emplace_back(std::move(Body));
	}

	CefRefPtr<CefSharedProcessMessageBuilder> Builder =
		CefSharedProcessMessageBuilder::Create("WN::JS_TO_UE_SHARED", TotalBytes);
	if (!Builder || !Builder->IsValid() || Builder->Size() != TotalBytes || !Builder->Memory())
		return false;

	constexpr uint32_t SharedBatchMagic = 0x42464346;
	constexpr uint32_t SharedBatchVersion = 1;
	uint8_t* Cursor = static_cast<uint8_t*>(Builder->Memory());
	WNBWriteUInt32(Cursor, SharedBatchMagic);
	WNBWriteUInt32(Cursor, SharedBatchVersion);
	WNBWriteUInt32(Cursor, static_cast<uint32_t>(Bodies.size()));
	for (size_t Index = 0; Index < Bodies.size(); ++Index)
	{
		const std::string& Name = Names[Index];
		const std::string& Body = Bodies[Index];
		WNBWriteUInt32(Cursor, static_cast<uint32_t>(Name.size()));
		WNBWriteUInt32(Cursor, static_cast<uint32_t>(Body.size()));
		if (!Name.empty()) { std::memcpy(Cursor, Name.data(), Name.size()); Cursor += Name.size(); }
		if (!Body.empty()) { std::memcpy(Cursor, Body.data(), Body.size()); Cursor += Body.size(); }
	}
	OutMessage = Builder->Build();
	return OutMessage != nullptr;
}

static void WNBSendFallbackMessages(
	CefRefPtr<CefFrame> Frame,
	CefRefPtr<CefV8Value> FunctionNames,
	CefRefPtr<CefV8Value> MessageBodies)
{
	if (!Frame || !FunctionNames || !FunctionNames->IsArray() || !MessageBodies || !MessageBodies->IsArray())
		return;
	const int Count = std::min(FunctionNames->GetArrayLength(), MessageBodies->GetArrayLength());
	for (int Index = 0; Index < Count; ++Index)
	{
		CefRefPtr<CefV8Value> NameValue = FunctionNames->GetValue(Index);
		CefRefPtr<CefV8Value> BodyValue = MessageBodies->GetValue(Index);
		CefRefPtr<CefProcessMessage> Message = CefProcessMessage::Create("WN::JS_TO_UE");
		CefRefPtr<CefListValue> MessageArguments = Message->GetArgumentList();
		MessageArguments->SetString(0, NameValue ? NameValue->GetStringValue() : CefString());
		MessageArguments->SetString(1, BodyValue ? BodyValue->GetStringValue() : CefString());
		Frame->SendProcessMessage(PID_BROWSER, Message);
	}
}

// -- V8 handler for WebNativeNativeFlush -------------------------------------

class FWNBV8FlushHandler final : public CefV8Handler
{
public:
	bool Execute(
		const CefString& Name,
		CefRefPtr<CefV8Value> Object,
		const CefV8ValueList& Arguments,
		CefRefPtr<CefV8Value>& ReturnValue,
		CefString& Exception) override
	{
		if (Name.ToString() != "WebNativeNativeFlush") return false;
		if (Arguments.size() < 2)
		{
			Exception = "WebNativeNativeFlush requires names and bodies arrays.";
			return true;
		}
		CefRefPtr<CefV8Context> Context = CefV8Context::GetCurrentContext();
		CefRefPtr<CefFrame> Frame = Context ? Context->GetFrame() : nullptr;
		if (!Frame) { ReturnValue = CefV8Value::CreateBool(false); return true; }
#if PLATFORM_LINUX
		// Single-process mode: CefSharedProcessMessageBuilder is designed for
		// cross-process IPC and may not route correctly in-process. Use the
		// individual CefProcessMessage fallback path instead.
		WNBSendFallbackMessages(Frame, Arguments[0], Arguments[1]);
		ReturnValue = CefV8Value::CreateBool(true);
#else
		CefRefPtr<CefProcessMessage> SharedMessage;
		const bool bBuilt = WNBBuildSharedMessage(Arguments[0], Arguments[1], SharedMessage);
		if (bBuilt)
			Frame->SendProcessMessage(PID_BROWSER, SharedMessage);
		else
			WNBSendFallbackMessages(Frame, Arguments[0], Arguments[1]);
		ReturnValue = CefV8Value::CreateBool(bBuilt);
#endif
		return true;
	}
private:
	IMPLEMENT_REFCOUNTING(FWNBV8FlushHandler);
};

// ============================================================================

class FWebNativeBrowserBrowserApp final : public CefApp, public CefBrowserProcessHandler, public CefRenderProcessHandler
{
public:
	FWebNativeBrowserBrowserApp() = default;

	virtual CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override
	{
		return this;
	}

	virtual CefRefPtr<CefRenderProcessHandler> GetRenderProcessHandler() override
	{
		return this;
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
	}

	// -- CefRenderProcessHandler (for Linux single-process mode) ------------
	//
	// In --single-process mode on Linux there is no standalone helper process.
	// The browser CefApp also serves as the render process handler so that
	// OnContextCreated fires and the JS bridge (WebNativeNativeFlush +
	// WNNativeBridgeScript) gets injected into every page.

	virtual void OnContextCreated(
		CefRefPtr<CefBrowser> Browser,
		CefRefPtr<CefFrame> Frame,
		CefRefPtr<CefV8Context> Context) override
	{
		CefRefPtr<CefV8Value> Global = Context->GetGlobal();
		CefRefPtr<CefV8Value> FlushFunction = CefV8Value::CreateFunction(
			"WebNativeNativeFlush",
			new FWNBV8FlushHandler());
		Global->SetValue(
			"WebNativeNativeFlush",
			FlushFunction,
			static_cast<CefV8Value::PropertyAttribute>(
				V8_PROPERTY_ATTRIBUTE_READONLY | V8_PROPERTY_ATTRIBUTE_DONTENUM | V8_PROPERTY_ATTRIBUTE_DONTDELETE));

		Frame->ExecuteJavaScript(WNBridgeScript, Frame->GetURL(), 0);
	}

	virtual bool OnProcessMessageReceived(
		CefRefPtr<CefBrowser> Browser,
		CefRefPtr<CefFrame> Frame,
		CefProcessId SourceProcess,
		CefRefPtr<CefProcessMessage> Message) override
	{
		if (!Frame || SourceProcess != PID_BROWSER)
		{
			return false;
		}

		const std::string MessageName = Message->GetName().ToString();

		if (MessageName == WNBRMessageUEToJsBatch)
		{
			return HandleUEToJSBatchMessage(Frame, Message);
		}

		if (MessageName != WNBRMessageUEToJs)
		{
			return false;
		}

		CefRefPtr<CefListValue> Arguments = Message->GetArgumentList();
		const std::string FunctionName = Arguments && Arguments->GetSize() > 0
			? Arguments->GetString(0).ToString()
			: std::string();
		const std::string MessageBody = Arguments && Arguments->GetSize() > 1
			? Arguments->GetString(1).ToString()
			: std::string();

		const std::string Script = WNBMakeDispatchScript(FunctionName, MessageBody);
		Frame->ExecuteJavaScript(Script, Frame->GetURL(), 0);
		return true;
	}

private:
	bool HandleUEToJSBatchMessage(CefRefPtr<CefFrame> Frame, CefRefPtr<CefProcessMessage> Message)
	{
		if (!Message) return true;
		CefRefPtr<CefSharedMemoryRegion> Region = Message->GetSharedMemoryRegion();
		if (!Region || !Region->IsValid() || !Region->Memory() || Region->Size() < sizeof(uint32_t) * 3)
			return true;

		const uint8_t* ReadPtr = static_cast<const uint8_t*>(Region->Memory());
		const uint8_t* const End = ReadPtr + Region->Size();

		uint32_t Magic = 0, Version = 0, Count = 0;
		if (!WNBReadUInt32FromPtr(ReadPtr, End, Magic)
			|| !WNBReadUInt32FromPtr(ReadPtr, End, Version)
			|| !WNBReadUInt32FromPtr(ReadPtr, End, Count)
			|| Magic != WNBRUEToJSBatchMagic
			|| Version != WNBRUEToJSBatchVersion)
			return true;

		std::vector<std::pair<std::string, std::string>> Messages;
		Messages.reserve(Count);
		for (uint32_t Index = 0; Index < Count; ++Index)
		{
			uint32_t NameLength = 0, BodyLength = 0;
			if (!WNBReadUInt32FromPtr(ReadPtr, End, NameLength)
				|| !WNBReadUInt32FromPtr(ReadPtr, End, BodyLength)
				|| ReadPtr + NameLength > End)
				return true;

			std::string FunctionName(reinterpret_cast<const char*>(ReadPtr), static_cast<size_t>(NameLength));
			ReadPtr += NameLength;

			if (ReadPtr + BodyLength > End) return true;
			std::string MessageBody(reinterpret_cast<const char*>(ReadPtr), static_cast<size_t>(BodyLength));
			ReadPtr += BodyLength;
			Messages.emplace_back(std::move(FunctionName), std::move(MessageBody));
		}

		if (Messages.empty()) return true;

		const std::vector<std::string> Chunks = WNBBuildBatchScriptChunks(Messages);
		if (!Chunks.empty())
		{
			for (const std::string& Script : Chunks)
			{
				Frame->ExecuteJavaScript(Script, Frame->GetURL(), 0);
			}
		}
		else
		{
			for (const auto& Pair : Messages)
			{
				const std::string FallbackScript = WNBMakeDispatchScript(Pair.first, Pair.second);
				Frame->ExecuteJavaScript(FallbackScript, Frame->GetURL(), 0);
			}
		}
		return true;
	}

	// -- original AppendCommonCommandLineSwitches (unchanged) ---------------
	void AppendCommonCommandLineSwitches(CefRefPtr<CefCommandLine> CommandLine)
	{
		const FWebNativeBrowserRuntimeOptions& Options = FWebNativeBrowserModule::Get().GetRuntimeOptions();
		if (!Options.bOffGpu && FWebNativeBrowserRHIHelper::IsSupported())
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
		AppendCefArgs(CommandLine,
			TEXT("disable-features=SitePerProcess,IsolateOrigins,OutOfBlinkCors,"
				 "BlockInsecurePrivateNetworkRequests,PrivateNetworkAccessSendPreflights,"
				 "PrivateNetworkAccessRespectPreflightResults,PrivateNetworkAccessPermissionPrompt,"
				 "SameSiteByDefaultCookies,CookiesWithoutSameSiteMustBeSecure,SchemefulSameSite,"
				 "ThirdPartyStoragePartitioning,PartitionedCookies,ThirdPartyCookiesDeprecationTrial,"
				 "TrackingProtection3pcd"));
		AppendCefArgs(CommandLine, TEXT("disable-site-isolation-trials"));
		AppendCefArgs(CommandLine, TEXT("disable-web-security"));
		AppendCefArgs(CommandLine, TEXT("allow-file-access-from-files"));
		AppendCefArgs(CommandLine, TEXT("allow-universal-access-from-files"));
		AppendCefArgs(CommandLine, TEXT("allow-running-insecure-content"));
		AppendCefArgs(CommandLine, TEXT("allow-insecure-localhost"));

#if PLATFORM_LINUX
		// On Linux, keep CEF single-process to avoid NetworkService IPC failures
		// on certain hardware combinations (e.g. Kylin + domestic CPUs + Lisuan GPU).
		// NetworkService runs in-process, bypassing Mojo IPC that can hang.
		CommandLine->AppendSwitch("single-process");
		AppendCefArgs(CommandLine, TEXT("disable-features=NetworkService"));
#endif

		AppendCefArgs(CommandLine, Options.CefCoreArgs);
		AppendCefArgs(CommandLine, Options.CefArgs);
	}

	IMPLEMENT_REFCOUNTING(FWebNativeBrowserBrowserApp);
};
}
#endif

#define LOCTEXT_NAMESPACE "FWebNativeBrowserModule"

FWebNativeBrowserModule& FWebNativeBrowserModule::Get()
{
	return FModuleManager::LoadModuleChecked<FWebNativeBrowserModule>("WebNativeBrowser");
}

void FWebNativeBrowserModule::StartupModule()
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

	// 单开模式: 清理多开遗留的 cef_* 和 WebNativeCache_* 目录 (带日期的)
	// cef 和 WebNativeCache 目录由 clearlog/clearcache 配置决定是否清除
	if (!RuntimeOptions.bMultiOpen)
	{
		// 清理多开遗留的 cef_* 日志目录 (带日期的,不含 cef 本身)
		{
			FString LogDirPath = FPaths::ConvertRelativePathToFull(FPaths::ProjectLogDir());
			LogDirPath.RemoveFromEnd(TEXT("/"));
			LogDirPath.RemoveFromEnd(TEXT("\\"));
			TArray<FString> LogDirs;
			IFileManager::Get().FindFiles(LogDirs, *(LogDirPath / TEXT("*")), false, true);
			for (const FString& Dir : LogDirs)
			{
				if (Dir.StartsWith(TEXT("cef_")))
				{
					const FString FullPath = FPaths::Combine(LogDirPath, Dir);
					IFileManager::Get().DeleteDirectory(*FullPath, false, true);
				}
			}
		}
		// 清理多开遗留的 WebNativeCache_* 缓存目录 (带日期的,不含 WebNativeCache 本身)
		{
			FString SavedDirPath = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir());
			SavedDirPath.RemoveFromEnd(TEXT("/"));
			SavedDirPath.RemoveFromEnd(TEXT("\\"));
			TArray<FString> CacheDirs;
			IFileManager::Get().FindFiles(CacheDirs, *(SavedDirPath / TEXT("*")), false, true);
			for (const FString& Dir : CacheDirs)
			{
				if (Dir.StartsWith(TEXT("WebNativeCache_")))
				{
					const FString FullPath = FPaths::Combine(SavedDirPath, Dir);
					IFileManager::Get().DeleteDirectory(*FullPath, false, true);
				}
			}
		}
		// 由配置决定是否清除 cef 和 WebNativeCache 目录
		if (RuntimeOptions.bClearLog)
		{
			const FString CefLogDir = FPaths::Combine(FPaths::ProjectLogDir(), TEXT("cef"));
			if (FPaths::DirectoryExists(CefLogDir))
			{
				IFileManager::Get().DeleteDirectory(*CefLogDir, false, true);
			}
		}
		if (RuntimeOptions.bClearCache)
		{
			const FString CefCacheDir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("WebNativeCache"));
			if (FPaths::DirectoryExists(CefCacheDir))
			{
				IFileManager::Get().DeleteDirectory(*CefCacheDir, false, true);
			}
		}
	}

	// 创建日志文件,确保后续所有日志都写入文件
	FString PluginLogPath;
	if (RuntimeOptions.bMultiOpen)
	{
		MultiOpenInstanceId = FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S"));
		PluginLogPath = FPaths::Combine(FPaths::ProjectLogDir(),
			*FString::Printf(TEXT("cef_%s/WebNativeBrowser.log"), *MultiOpenInstanceId));
	}
	else
	{
		PluginLogPath = FPaths::Combine(FPaths::ProjectLogDir(), TEXT("cef/WebNativeBrowser.log"));
	}
	CefLogDevice = new FWebNativeBrowserLogDevice(PluginLogPath);
	static_cast<FWebNativeBrowserLogDevice*>(CefLogDevice)->Register();

	// 初始化授权管理器 (离线验证,不影响功能,仅决定是否显示水印)
	// 放在日志文件创建之后,确保授权信息写入 WebNativeBrowser.log
	FWebNativeBrowserLicenseManager::Get().Initialize();
	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: license status: %s"),
		*FWebNativeBrowserLicenseManager::Get().GetStatusDescription());

	PreExitHandle = FCoreDelegates::OnPreExit.AddRaw(this, &FWebNativeBrowserModule::ShutdownCefRuntime);

	// UE窗口激活状态变化时(Alt+Tab等), 向CEF注入清理事件释放残留的按键状态
	// 打包/命令行模式下 Slate 可能未初始化, 仅在有 Slate 时注册
	if (FSlateApplication::IsInitialized())
	{
		AppActivationHandle = FSlateApplication::Get().OnApplicationActivationStateChanged().AddLambda([](const bool bIsActive)
		{
			if (!bIsActive)
			{
				// 窗口失去焦点时停止CEF渲染以控制内存增长
				SWebNativeBrowser::SetActiveBrowserHidden(true);
			}
			else
			{
				// 窗口恢复焦点时重新启用CEF渲染
				SWebNativeBrowser::SetActiveBrowserHidden(false);
			}
			SWebNativeBrowser::InjectInputResetToActiveBrowser();
		});
	}

	// 覆盖 SlateFileDialogs 默认 StyleSet,使其从项目 Content/SlateFileDialogs/ 加载图标
	// 必须在 SlateFileDialogs 模块 Initialize() 之后执行才能覆盖,
	// 而 SlateFileDialogs 是 Default LoadingPhase,与本模块同阶段,顺序不一定。
	// 因此在 OnPostEngineInit 之后执行最稳。
	PostEngineInitHandle = WN_ON_POST_ENGINE_INIT.AddLambda([]()
	{
		RegisterProjectSlateFileDialogsStyleOverride();
	});
}

void FWebNativeBrowserModule::ShutdownModule()
{
	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: module shutdown."));
	if (PreExitHandle.IsValid())
	{
		FCoreDelegates::OnPreExit.Remove(PreExitHandle);
		PreExitHandle.Reset();
	}

	if (PostEngineInitHandle.IsValid())
	{
		WN_ON_POST_ENGINE_INIT.Remove(PostEngineInitHandle);
		PostEngineInitHandle.Reset();
	}

	UnregisterProjectSlateFileDialogsStyleOverride();

	if (AppActivationHandle.IsValid() && FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().OnApplicationActivationStateChanged().Remove(AppActivationHandle);
		AppActivationHandle.Reset();
	}

	if (CefLogDevice)
	{
		delete static_cast<FWebNativeBrowserLogDevice*>(CefLogDevice);
		CefLogDevice = nullptr;
	}

	ShutdownCefRuntime();
}

void FWebNativeBrowserModule::ShutdownCefRuntime()
{
	if (bCefShutdownRequested)
	{
		return;
	}

	bCefShutdownRequested = true;
#if WITH_WN
	if (bCefInitialized)
	{
		UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: calling CefShutdown()."));
		CefShutdown();
		bCefInitialized = false;
	}
#endif

	KillResidualCefSubprocesses();
}

void FWebNativeBrowserModule::KillResidualCefSubprocesses() const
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

void FWebNativeBrowserModule::LoadRuntimeOptionsFromConfig()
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
		GConfig->GetBool(Section, TEXT("multi_open"), RuntimeOptions.bMultiOpen, GGameIni);
		GConfig->GetInt(Section, TEXT("debugging_port_min"), RuntimeOptions.RemoteDebuggingPortMin, GGameIni);
		GConfig->GetInt(Section, TEXT("debugging_port_max"), RuntimeOptions.RemoteDebuggingPortMax, GGameIni);
		GConfig->GetString(Section, TEXT("cefcore"), RuntimeOptions.CefCoreArgs, GGameIni);
		GConfig->GetString(Section, TEXT("cef_args"), RuntimeOptions.CefArgs, GGameIni);
	}

	bRuntimeOptionsLoaded = true;
	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: runtime options loaded: offgpu=%d, touch_events=%d, keyboard_f5=%d, ctrl_scale=%d, multi_open=%d, cefcore='%s', cef_args='%s'."),
		RuntimeOptions.bOffGpu ? 1 : 0,
		RuntimeOptions.bTouch ? 1 : 0,
		RuntimeOptions.bKeyboardF5 ? 1 : 0,
		RuntimeOptions.bCtrlScale ? 1 : 0,
		RuntimeOptions.bMultiOpen ? 1 : 0,
		*RuntimeOptions.CefCoreArgs,
		*RuntimeOptions.CefArgs);
}

FWebNativeBrowserRuntimeOptions FWebNativeBrowserModule::GetDefaultRuntimeOptions()
{
	LoadRuntimeOptionsFromConfig();
	return RuntimeOptions;
}

void FWebNativeBrowserModule::ApplyRuntimeOptions(const FWebNativeBrowserRuntimeOptions& InOptions)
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

	const bool bPreservedMultiOpen = RuntimeOptions.bMultiOpen;
	const int32 PreservedPortMin = RuntimeOptions.RemoteDebuggingPortMin;
	const int32 PreservedPortMax = RuntimeOptions.RemoteDebuggingPortMax;

	RuntimeOptions = InOptions;
	// Preserve ini-only fields that widgets / Blueprint shouldn't override
	// (they come exclusively from [WebView] section in DefaultGame.ini).
	RuntimeOptions.bMultiOpen = bPreservedMultiOpen;
	RuntimeOptions.RemoteDebuggingPortMin = PreservedPortMin;
	RuntimeOptions.RemoteDebuggingPortMax = PreservedPortMax;
	bRuntimeOptionsLoaded = true;
}

const FWebNativeBrowserRuntimeOptions& FWebNativeBrowserModule::GetRuntimeOptions()
{
	LoadRuntimeOptionsFromConfig();
	return RuntimeOptions;
}

FString FWebNativeBrowserModule::GetCefRuntimeDir() const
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

FString FWebNativeBrowserModule::GetCefHelperPath() const
{
	TArray<FString> CandidatePaths;
	const FString RuntimeDir = GetCefRuntimeDir();
	if (!RuntimeDir.IsEmpty())
	{
#if PLATFORM_LINUX
		CandidatePaths.Add(FPaths::Combine(RuntimeDir, TEXT("WebNativeBrowserHelper")));
#else
		CandidatePaths.Add(FPaths::Combine(RuntimeDir, TEXT("WebNativeBrowserHelper.exe")));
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
	const FString HelperName = TEXT("WebNativeBrowserHelper.exe");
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

bool FWebNativeBrowserModule::EnsureCefInitialized()
{
#if WITH_WN
	LoadRuntimeOptionsFromConfig();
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
	// On Linux, set LD_LIBRARY_PATH so dlopen can find libcef.so dependencies
	// then manually load libcef.so before CefInitialize
	FString CurrentLdPath = FPlatformMisc::GetEnvironmentVariable(TEXT("LD_LIBRARY_PATH"));
	FString NewLdPath = RuntimeDir;
	if (!CurrentLdPath.IsEmpty())
	{
		NewLdPath = RuntimeDir + TEXT(":") + CurrentLdPath;
	}
	FPlatformMisc::SetEnvironmentVar(TEXT("LD_LIBRARY_PATH"), *NewLdPath);

	const FString LibCefPath = FPaths::Combine(RuntimeDir, TEXT("libcef.so"));
	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: loading libcef.so from %s"), *LibCefPath);
	LibCefHandle = FPlatformProcess::GetDllHandle(*LibCefPath);
	if (!LibCefHandle)
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: failed to load %s"), *LibCefPath);
		return false;
	}
	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: libcef.so loaded successfully."));
#else
	const FString LibCefPath = FPaths::Combine(RuntimeDir, TEXT("libcef.dll"));
	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: loading libcef.dll from %s"), *LibCefPath);
	LibCefHandle = FPlatformProcess::GetDllHandle(*LibCefPath);
	if (!LibCefHandle)
	{
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: failed to load %s"), *LibCefPath);
		return false;
	}
	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: libcef.dll loaded successfully."));
#endif

	CefSettings Settings;
	Settings.no_sandbox = true;
	Settings.windowless_rendering_enabled = true;
	Settings.multi_threaded_message_loop = true;
	Settings.log_severity = LOGSEVERITY_INFO;
	Settings.persist_session_cookies = true;

	// --- port Auto-Selection ---
	int32 SelectedPort = 9223;
	if (RuntimeOptions.bMultiOpen)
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
			UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: multi_open=1 but no available port in range %d-%d."),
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
		UE_LOG(LogWebNative, Error, TEXT("WebNativeBrowser: WebNativeBrowserHelper.exe is required but was not found."));
#endif
		return false;
	}
	bUsingNativeHelper = true;

	ActiveSubprocessExecutableName = FPaths::GetCleanFilename(SubprocessPath);

	const FString LocalesPath = FPaths::Combine(RuntimeDir, TEXT("locales"));
	FString CachePath;
	if (RuntimeOptions.bMultiOpen)
	{
		if (MultiOpenInstanceId.IsEmpty())
		{
			MultiOpenInstanceId = FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S"));
		}
		CachePath = FPaths::ConvertRelativePathToFull(FPaths::Combine(
			FPaths::ProjectSavedDir(),
			*FString::Printf(TEXT("WebNativeCache_%s"), *MultiOpenInstanceId)));
	}
	else
	{
		CachePath = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("WebNativeCache")));
	}
	FString LogDir;
	if (RuntimeOptions.bMultiOpen)
	{
		LogDir = FPaths::ConvertRelativePathToFull(FPaths::Combine(
			FPaths::ProjectLogDir(),
			*FString::Printf(TEXT("cef_%s"), *MultiOpenInstanceId)));
	}
	else
	{
		LogDir = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectLogDir(), TEXT("cef")));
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

	// Ensure LD_LIBRARY_PATH includes the absolute path to libcef.so.
	// UE5 sets LD_LIBRARY_PATH with RELATIVE paths (e.g. ../../../...),
	// but CEF subprocesses are spawned from different working directories
	// so relative paths don't resolve -> libcef.so not found -> error_code=1002.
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

	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: calling CefInitialize(cache=%s, log=%s, remote_debugging_port=%d, multi_open=%d, no_sandbox=1, windowless_rendering=1, multi_threaded_message_loop=1)."),
		*CachePath,
		*CefLogFilePath,
		(int32)Settings.remote_debugging_port,
		RuntimeOptions.bMultiOpen ? 1 : 0);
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
float FWebNativeBrowserModule::GetCefSubprocessMemoryMB() const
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
float FWebNativeBrowserModule::GetCefSubprocessMemoryMB() const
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
float FWebNativeBrowserModule::GetCefSubprocessMemoryMB() const
{
	return 0.0f;
}
#endif

#undef LOCTEXT_NAMESPACE

IMPLEMENT_MODULE(FWebNativeBrowserModule, WebNativeBrowser)
