#pragma once

#include "CoreMinimal.h"
#include "Delegates/Delegate.h"
#include "Modules/ModuleManager.h"
#include "Misc/OutputDevice.h"

struct FWebNativeBrowserRuntimeOptions
{
	bool bClearCache = false;
	bool bClearLog = true;
	bool bOffGpu = false;
	bool bTouch = false;
	bool bKeyboardF5 = false;
	bool bCtrlScale = false;
#if PLATFORM_LINUX
	// Linux 下 CEF 进程模式：true=单进程（默认，兼容性好），false=多进程（性能更好，依赖 Helper 子进程）
	bool bLinuxSingleProcess = true;
#endif
	FString MediaPermissionPolicy = TEXT("allow");
	FString PermissionPromptPolicy = TEXT("allow");
	bool bAllowMicrophone = true;
	bool bAllowCamera = true;
	bool bAllowDesktopCapture = true;
	bool bAllowClipboard = true;
	bool bAllowGeolocation = true;
	bool bAllowNotifications = true;
	bool bAllowLocalNetworkAccess = true;
	bool bAllowFileSystemAccess = true;
	bool bAllowPointerLock = true;
	bool bAllowKeyboardLock = true;
	bool bAllowStorageAccess = true;
	bool bAllowProtectedMedia = true;
	bool bAllowLocalFonts = true;
	bool bAllowMidiSysex = false;
	bool bAllowMultipleDownloads = true;
	bool bAllowWindowManagement = true;
	bool bAllowExtendedReality = false;
	bool bAllowOtherPermissionPrompts = false;
	bool bShowCefPerformanceMonitor = false;
	bool bShowDownloadNotification = true;
	bool bGpuSharedMutexPerAdapter = true;
	int32 RemoteDebuggingPortMin = 9223;
	int32 RemoteDebuggingPortMax = 9262;
	FString CefCoreArgs = TEXT("disable-web-security no-proxy-server allow-file-access-from-files allow-universal-access-from-files allow-running-insecure-content allow-insecure-localhost");
	FString CefArgs;
};

class FWebNativeBrowserModule final : public IModuleInterface
{
public:
	static FWebNativeBrowserModule& Get();

	virtual void StartupModule() override;
	virtual void ShutdownModule() override;

	bool EnsureCefInitialized();
	bool IsCefInitialized() const { return bCefInitialized; }
	FString GetCefRuntimeDir() const;
	FString GetCefHelperPath() const;
	bool IsUsingNativeHelper() const { return bUsingNativeHelper; }
	FWebNativeBrowserRuntimeOptions GetDefaultRuntimeOptions();
	float GetCefSubprocessMemoryMB() const;
	void ApplyRuntimeOptions(const FWebNativeBrowserRuntimeOptions& InOptions);
	const FWebNativeBrowserRuntimeOptions& GetRuntimeOptions();
	int32 GetRemoteDebuggingPort() const { return ActualRemoteDebuggingPort; }

private:
	void EnsureMultiOpenInstanceId();
	void LoadRuntimeOptionsFromConfig();
	void ShutdownCefRuntime();
	void KillResidualCefSubprocesses() const;
	void CleanupInstanceDirectories();
	void LaunchDeferredInstanceCleanup() const;
	bool DeleteInstanceDirectoryWithRetry(const FString& Directory, const TCHAR* DirectoryType) const;

	FWebNativeBrowserRuntimeOptions RuntimeOptions;
	bool bCefInitialized = false;
	bool bUsingNativeHelper = false;
	bool bRuntimeOptionsLoaded = false;
	bool bCefShutdownRequested = false;
	FString ActiveSubprocessExecutableName;
	FDelegateHandle PreExitHandle;
	FDelegateHandle AppActivationHandle;
	void* LibCefHandle = nullptr;
	FOutputDevice* CefLogDevice = nullptr;
	int32 ActualRemoteDebuggingPort = 9223;
	FString MultiOpenInstanceId;
};
