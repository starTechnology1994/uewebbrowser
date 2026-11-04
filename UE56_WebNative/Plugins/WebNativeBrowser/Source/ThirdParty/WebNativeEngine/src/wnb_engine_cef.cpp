// Copyright (c) 2026 StarTechnology. All rights reserved.

// 防止 windows.h 的 min/max 宏破坏 std::min/std::max（CEF 头可能间接引入）
#ifdef _WIN32
#define NOMINMAX
#endif

#include "wnb_engine_cef.h"
#include "wnb_browser.h"
#include "wnb_platform.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdint>

#ifdef _WIN32
#include <windows.h>
#endif

namespace wnb
{

namespace
{

// 与 UE 侧 FWebNativeCefClosureTask 等价：ref-counted closure，在 CEF UI 线程执行。
class WNBCefClosureTask final : public CefTask
{
public:
	using Fn = void (*)(BrowserEngine* Engine, uint64_t Param);
	WNBCefClosureTask(BrowserEngine* InEngine, Fn InFn, uint64_t InParam)
		: Engine(InEngine)
		, FnImpl(InFn)
		, Param(InParam)
	{
	}

	void Execute() override
	{
		if (FnImpl)
		{
			FnImpl(Engine, Param);
		}
	}

private:
	BrowserEngine* Engine;
	Fn FnImpl;
	uint64_t Param;
	IMPLEMENT_REFCOUNTING(WNBCefClosureTask);
};

// ---- 文件对话框（Linux 等无可用原生对话框平台，异步弹 UE Slate 对话框）----
// OnFileDialog（CEF UI 线程）保存 Callback 并通知 UE 层；UE 层弹完对话框后
// 调用 WNBFileDialogComplete，由本任务在 CEF UI 线程执行 Continue/Cancel。
struct WNBFileDialogEntry
{
	CefRefPtr<CefBrowser> Browser;
	CefRefPtr<CefFileDialogCallback> Callback;
};

std::mutex g_FileDialogLock;
std::map<uint64_t, WNBFileDialogEntry> g_PendingFileDialogs;
std::atomic<uint64_t> g_NextFileDialogRequestId{ 1 };

class WNBFileDialogCompletionTask final : public CefTask
{
public:
	WNBFileDialogCompletionTask(uint64_t InRequestId, std::vector<std::string> InFiles, bool InSuccess)
		: RequestId(InRequestId)
		, Files(std::move(InFiles))
		, bSuccess(InSuccess)
	{
	}

	void Execute() override
	{
		WNBFileDialogEntry Entry;
		{
			std::lock_guard<std::mutex> Lock(g_FileDialogLock);
			auto It = g_PendingFileDialogs.find(RequestId);
			if (It == g_PendingFileDialogs.end())
			{
				return;  // 已取消/超时/浏览器已关闭
			}
			Entry = std::move(It->second);
			g_PendingFileDialogs.erase(It);
		}

		if (!Entry.Callback)
		{
			return;
		}

		if (bSuccess && !Files.empty())
		{
			std::vector<CefString> FilePaths;
			FilePaths.reserve(Files.size());
			for (const std::string& File : Files)
			{
				FilePaths.push_back(CefString(File));
			}
			Entry.Callback->Continue(FilePaths);
		}
		else
		{
			Entry.Callback->Cancel();
		}
	}

private:
	uint64_t RequestId;
	std::vector<std::string> Files;
	bool bSuccess;
	IMPLEMENT_REFCOUNTING(WNBFileDialogCompletionTask);
};

// ---- 共享内存/字节序辅助（与 UE 侧 ReadUInt32FromBytes/WriteUInt32ToBytes 一致）----
bool ReadUInt32FromBytes(const uint8_t*& Cursor, const uint8_t* End, uint32_t& OutValue)
{
	if (!Cursor || !End || Cursor > End
		|| static_cast<size_t>(End - Cursor) < sizeof(uint32_t))
	{
		return false;
	}
	std::memcpy(&OutValue, Cursor, sizeof(uint32_t));
	Cursor += sizeof(uint32_t);
	return true;
}

void WriteUInt32ToBytes(uint8_t*& Cursor, uint32_t Value)
{
	std::memcpy(Cursor, &Value, sizeof(uint32_t));
	Cursor += sizeof(uint32_t);
}

// FIntRect 等价（UE FIntRect 的 Min/Max 语义）
struct WNIntRect
{
	int32_t MinX = 0;
	int32_t MinY = 0;
	int32_t MaxX = 0;
	int32_t MaxY = 0;

	WNIntRect() = default;
	WNIntRect(int32_t InMinX, int32_t InMinY, int32_t InMaxX, int32_t InMaxY)
		: MinX(InMinX)
		, MinY(InMinY)
		, MaxX(InMaxX)
		, MaxY(InMaxY)
	{
	}

	bool IsEmpty() const { return MaxX <= MinX || MaxY <= MinY; }
};

WNIntRect MakeClampedRect(const CefRect& DirtyRect, int32_t Width, int32_t Height)
{
	WNIntRect Result;
	Result.MinX = std::max(0, DirtyRect.x);
	Result.MinY = std::max(0, DirtyRect.y);
	Result.MaxX = std::min(Width, DirtyRect.x + DirtyRect.width);
	Result.MaxY = std::min(Height, DirtyRect.y + DirtyRect.height);
	return Result;
}

// CefMouseEvent 构造（与 UE 侧 FImpl::MakeCefMouseEvent 一致）
CefMouseEvent MakeCefMouseEvent(int X, int Y, uint32_t Modifiers)
{
	CefMouseEvent Event = {};
	Event.x = X;
	Event.y = Y;
	Event.modifiers = static_cast<uint32_t>(Modifiers);
	return Event;
}

} // namespace

// ---- 全局浏览器跟踪（对应 UE 侧 GTrackedCefBrowsers）----
// Track the actual CEF browser lifetime. CloseBrowser() is asynchronous, and
// CefShutdown() must not run until every browser has completed OnBeforeClose().
static std::mutex GTrackedCefBrowsersLock;
static std::vector<CefRefPtr<CefBrowser>> GTrackedCefBrowsers;
static bool GClosingAllCefBrowsers = false;

static void TrackCefBrowser(const CefRefPtr<CefBrowser>& Browser)
{
	if (!Browser)
	{
		return;
	}

	bool bCloseImmediately = false;
	{
		std::lock_guard<std::mutex> Lock(GTrackedCefBrowsersLock);
		GTrackedCefBrowsers.push_back(Browser);
		bCloseImmediately = GClosingAllCefBrowsers;
	}

	if (bCloseImmediately && Browser->IsValid())
	{
		Browser->GetHost()->CloseBrowser(true);
	}
}

static void UntrackCefBrowser(const CefRefPtr<CefBrowser>& Browser)
{
	if (!Browser)
	{
		return;
	}

	std::lock_guard<std::mutex> Lock(GTrackedCefBrowsersLock);
	const int32_t BrowserId = Browser->GetIdentifier();
	GTrackedCefBrowsers.erase(
		std::remove_if(GTrackedCefBrowsers.begin(), GTrackedCefBrowsers.end(),
			[BrowserId](const CefRefPtr<CefBrowser>& Candidate)
			{
				return Candidate && Candidate->GetIdentifier() == BrowserId;
			}),
		GTrackedCefBrowsers.end());
}

// ---- 单进程浏览器→引擎路由表（Linux --single-process V8 flush 直连）----
static std::mutex GEngineByBrowserIdLock;
static std::map<int32_t, BrowserEngine*> GEngineByBrowserId;

void RegisterEngineByBrowserId(int32_t BrowserId, BrowserEngine* Engine)
{
	if (BrowserId < 0 || !Engine)
	{
		return;
	}
	std::lock_guard<std::mutex> Lock(GEngineByBrowserIdLock);
	GEngineByBrowserId[BrowserId] = Engine;
}

BrowserEngine* FindEngineByBrowserId(int32_t BrowserId)
{
	std::lock_guard<std::mutex> Lock(GEngineByBrowserIdLock);
	const auto It = GEngineByBrowserId.find(BrowserId);
	return It != GEngineByBrowserId.end() ? It->second : nullptr;
}

void UnregisterEngineByBrowserId(int32_t BrowserId)
{
	std::lock_guard<std::mutex> Lock(GEngineByBrowserIdLock);
	GEngineByBrowserId.erase(BrowserId);
}

BrowserEngine::BrowserEngine(const WNBBrowserCreateParams& Params, const WNBBrowserCallbacks& Callbacks)
	: Cbs(Callbacks)
	, InitialURL(Params.InitialURL ? Params.InitialURL : "")
	, CurrentPageURL(Params.InitialURL ? Params.InitialURL : "")
	, ViewSize(Params.ViewSize)
	, FrameRate(Params.FrameRate)
	// 共享纹理交付 = GPU 渲染能力 && 显式请求共享纹理。
	// GPU-Raster 档（shared_texture=0）只让 CEF 用 GPU 渲染，不设置
	// shared_texture_enabled，帧继续走 OnPaint 整帧读回。
	, bWantsAcceleratedPaint(Params.bUseGpuAcceleratedRendering && Params.bWantSharedTexture)
	, bAllowCpuRenderFallback(Params.bAllowCpuRenderFallback)
	, bTransparentBackground(Params.bTransparentBackground)
	, MessageDispatchBudgetPerFrame(Params.MessageDispatchBudgetPerFrame)
	, bShowPerformanceMonitor(Params.bShowPerformanceMonitor)
	, bShowDownloadNotification(Params.bShowDownloadNotification)
{
}

BrowserEngine::~BrowserEngine()
{
}

void BrowserEngine::LoadURL(const char* URL)
{
	std::string FinalURL = NormalizeURL(URL ? URL : "");
	{
		std::lock_guard<std::mutex> Lock(URLLock);
		// InitialURL is the desired/pending URL. It is also consumed by
		// OnAfterCreated when the browser finishes asynchronous creation.
		// Keep it distinct from CurrentPageURL so a late OnAddressChange
		// (e.g. the initial page still loading) cannot overwrite it.
		InitialURL = FinalURL;
		CurrentPageURL = FinalURL;
	}
	if (Browser && Browser->GetMainFrame())
	{
		Browser->GetMainFrame()->LoadURL(FinalURL);
	}
	// If the browser hasn't been created yet (async), the URL is stored
	// in InitialURL and will be applied in OnAfterCreated.
}

void BrowserEngine::GoBack()
{
	if (Browser && Browser->CanGoBack())
	{
		Browser->GoBack();
	}
}

void BrowserEngine::GoForward()
{
	if (Browser && Browser->CanGoForward())
	{
		Browser->GoForward();
	}
}

void BrowserEngine::Reload(bool bIgnoreCache)
{
	if (!Browser)
	{
		return;
	}
	if (bIgnoreCache)
	{
		Browser->ReloadIgnoreCache();
	}
	else
	{
		Browser->Reload();
	}
}

void BrowserEngine::ExecuteJavaScript(const char* Script)
{
	if (Browser && Browser->GetMainFrame())
	{
		Browser->GetMainFrame()->ExecuteJavaScript(
			std::string(Script ? Script : ""),
			Browser->GetMainFrame()->GetURL(),
			0);
	}
}

const char* BrowserEngine::GetCurrentURL()
{
	// 线程局部缓存：跨线程安全，指针在本线程下次调用前有效
	static thread_local std::string Cache;
	{
		std::lock_guard<std::mutex> Lock(URLLock);
		Cache = CurrentPageURL.empty() ? InitialURL : CurrentPageURL;
	}
	return Cache.c_str();
}

bool BrowserEngine::CreateBrowser()
{
	// 对应 UE 侧 FImpl::CreateBrowser 的 CEF 部分（RHI 检测/GPU 互斥在 UE 层决定
	// 后通过 Params.bUseGpuAcceleratedRendering 传入，库内不再重复判断）。
	CefWindowInfo WindowInfo;
#ifdef _WIN32
	WindowInfo.SetAsWindowless(::GetDesktopWindow());
#else
	WindowInfo.SetAsWindowless(kNullWindowHandle);
#endif

	bAcceleratedPaintEnabled = false;
	// 授权降级能力已移除：授权状态不再影响渲染路径，始终允许 GPU 加速。
	// 未授权仅由 UE 层 Slate 水印提示（RenderDeviceDiagnostics），不降级性能。
	if (bWantsAcceleratedPaint)
	{
		WindowInfo.shared_texture_enabled = 1;
		bAcceleratedPaintEnabled = true;
	}
#ifdef __linux__
	WindowInfo.external_begin_frame_enabled = 1;
#endif

	CefBrowserSettings BrowserSettings;
	BrowserSettings.windowless_frame_rate = FrameRate;
	BrowserSettings.background_color = bTransparentBackground
		? CefColorSetARGB(0, 0, 0, 0)
		: CefColorSetARGB(255, 255, 255, 255);

	return CefBrowserHost::CreateBrowser(
		WindowInfo,
		this,
		NormalizeURL(InitialURL),
		BrowserSettings,
		nullptr,
		nullptr);
}

void BrowserEngine::Close()
{
	// 对应 UE 侧 FImpl::Close
	CefRefPtr<CefBrowser> BrowserSnapshot;
	{
		std::lock_guard<std::mutex> RenderingStateGuard(RenderingStateLock);
		bClosing.store(true);
		++RenderingStateSerial;
		BrowserSnapshot = Browser;
	}
	if (BrowserSnapshot)
	{
		BrowserSnapshot->GetHost()->CloseBrowser(true);
	}
}

bool BrowserEngine::ShouldDropPaintCallbacks() const
{
	// UE 侧：控件隐藏/挂起/关闭时丢弃帧。库内基于 bClosing 与挂起状态。
	if (bClosing.load())
	{
		return true;
	}
	return bDesiredPaintSuspended.load();
}

// ============================================================
// 以下为 CEF handler 回调（本轮先建立可编译骨架；真实逻辑
// 按 UE 侧 FImpl 逐方法移植，TODO 标记）。
// ============================================================

bool BrowserEngine::OnFileDialog(CefRefPtr<CefBrowser> InBrowser, FileDialogMode Mode,
	const CefString& Title, const CefString& DefaultFilePath,
	const std::vector<CefString>& AcceptFilters,
	const std::vector<CefString>& AcceptExtensions,
	const std::vector<CefString>& AcceptDescriptions,
	CefRefPtr<CefFileDialogCallback> Callback)
{
#ifdef _WIN32
	// Windows: 返回 false 让 CEF 自己弹原生对话框
	// 避免 OnFileDialog 返回 true 触发 CEF 138 bad_message 问题
	return false;
#else
	// Linux: multi_threaded_message_loop 下 CEF 的 GTK 对话框不可用
	// （见 CefFileDialogManager::RunSelectFile 的 Linux 检查），必须由 UE 层
	// 弹 UE Slate 对话框。异步处理：保存 Callback 后回调 UE 层，UE 层
	// 弹完对话框后调用 WNBFileDialogComplete 回传结果（不阻塞 CEF UI 线程）。
	if (Cbs.OnFileDialogRequest)
	{
		const uint64_t RequestId = g_NextFileDialogRequestId.fetch_add(1);
		{
			std::lock_guard<std::mutex> Lock(g_FileDialogLock);
			g_PendingFileDialogs[RequestId] = WNBFileDialogEntry{ InBrowser, Callback };
		}

		std::vector<std::string> Extensions;
		Extensions.reserve(AcceptExtensions.size());
		for (const CefString& E : AcceptExtensions) { Extensions.push_back(E.ToString()); }
		std::vector<std::string> Filters;
		Filters.reserve(AcceptFilters.size());
		for (const CefString& F : AcceptFilters) { Filters.push_back(F.ToString()); }
		std::vector<std::string> Descriptions;
		Descriptions.reserve(AcceptDescriptions.size());
		for (const CefString& D : AcceptDescriptions) { Descriptions.push_back(D.ToString()); }

		const bool bAccepted = Cbs.OnFileDialogRequest(Cbs.UserData, RequestId,
			static_cast<int32_t>(Mode), Title.ToString().c_str(),
			DefaultFilePath.ToString().c_str(), &Extensions, &Filters, &Descriptions);
		if (!bAccepted)
		{
			// 实现方拒绝处理：按取消处理（投递回 CEF UI 线程执行 Cancel）。
			CefPostTask(TID_UI, new WNBFileDialogCompletionTask(RequestId, {}, false));
		}
		return true;
	}

	// 未注册处理器：CEF 默认行为（Linux 下 GTK 对话框，multi_threaded_message_loop 时不可用）
	return false;
#endif
}

bool BrowserEngine::OnJSDialog(CefRefPtr<CefBrowser> InBrowser, const CefString& OriginUrl,
	JSDialogType DialogType, const CefString& MessageText, const CefString& DefaultPromptText,
	CefRefPtr<CefJSDialogCallback> Callback, bool& SuppressMessage)
{
	// alert/confirm/prompt 由 renderer 进程的 JS 注入处理。这里返回 false，
	// 并抑制 CEF 默认对话框，避免风格不一致（与 UE 侧一致）。
	SuppressMessage = true;
	return false;
}

bool BrowserEngine::CanDownload(CefRefPtr<CefBrowser> InBrowser, const CefString& Url,
	const CefString& RequestMethod)
{
	return true;
}

bool BrowserEngine::OnBeforeDownload(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefDownloadItem> DownloadItem,
	const CefString& SuggestedName, CefRefPtr<CefBeforeDownloadCallback> Callback)
{
	// 标记此下载已处理 OnBeforeDownload，允许 OnDownloadUpdated 显示进度条。
	// 在此之前 OnDownloadUpdated 收到的事件（通常是 blob 下载的"假 100%"）会被忽略。
	if (DownloadItem && DownloadItem->IsValid())
	{
		DownloadIdsBeforeDownloadHandled.push_back(DownloadItem->GetId());
	}

	// 用 CEF 内置的"Save As"对话框（show_dialog=true）：传空路径 + show_dialog=true，
	// CEF 会弹保存对话框；用户取消时 CEF 正确取消下载。
	if (Callback)
	{
		Callback->Continue(CefString(), true);
	}
	return true;
}

void BrowserEngine::OnDownloadUpdated(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefDownloadItem> DownloadItem,
	CefRefPtr<CefDownloadItemCallback> Callback)
{
	if (!DownloadItem || !DownloadItem->IsValid())
	{
		return;
	}

	const std::string FullPath = DownloadItem->GetFullPath().ToString();
	const std::string Filename = DownloadItem->GetFullPath().ToString();
	const int64_t Received = DownloadItem->GetReceivedBytes();
	const int64_t Total = DownloadItem->GetTotalBytes();
	const int32_t Percent = DownloadItem->GetPercentComplete();
	const bool bComplete = DownloadItem->IsComplete();
	const bool bCanceled = DownloadItem->IsCanceled();
	const bool bInterrupted = DownloadItem->IsInterrupted();
	const bool bInProgress = DownloadItem->IsInProgress();
	const uint32_t DownloadId = DownloadItem->GetId();

	// 下载结束（完成/取消/中断）时清理跟踪集合，避免内存增长
	if (bComplete || bCanceled || bInterrupted)
	{
		DownloadIdsBeforeDownloadHandled.erase(
			std::remove(DownloadIdsBeforeDownloadHandled.begin(),
				DownloadIdsBeforeDownloadHandled.end(),
				static_cast<int32_t>(DownloadId)),
			DownloadIdsBeforeDownloadHandled.end());
		DownloadLastPercentMap.erase(DownloadId);
	}

	// 下载事件通过回调通知 UE 层（UI 展示/JS 业务由 UE 层处理）。
	if (Cbs.OnDownloadStateChanged)
	{
		const int32_t InterruptReason = static_cast<int32_t>(DownloadItem->GetInterruptReason());
		if (bComplete)
		{
			Cbs.OnDownloadStateChanged(Cbs.UserData, FullPath.c_str(), true, false, 100,
				Received, Total, InterruptReason, bInterrupted);
		}
		else if (bCanceled || bInterrupted)
		{
			Cbs.OnDownloadStateChanged(Cbs.UserData, FullPath.c_str(), false, true, Percent,
				Received, Total, InterruptReason, bInterrupted);
		}
		else if (bInProgress && Total > 0)
		{
			// 只有 OnBeforeDownload 已被处理（用户已选保存路径或已取消）才上报进度。
			const bool bBeforeDownloadHandled =
				std::find(DownloadIdsBeforeDownloadHandled.begin(),
					DownloadIdsBeforeDownloadHandled.end(),
					static_cast<int32_t>(DownloadId))
				!= DownloadIdsBeforeDownloadHandled.end();
			if (!bBeforeDownloadHandled)
			{
				return;
			}
			// FullPath 为空说明保存路径还没确定，不显示进度条
			if (FullPath.empty())
			{
				return;
			}
			// 节流：仅在每个整数百分点变化时上报
			const auto LastPercentIt = DownloadLastPercentMap.find(DownloadId);
			if (LastPercentIt == DownloadLastPercentMap.end() || LastPercentIt->second != Percent)
			{
				DownloadLastPercentMap[DownloadId] = Percent;
				Cbs.OnDownloadStateChanged(Cbs.UserData, FullPath.c_str(), false, false, Percent,
					Received, Total, InterruptReason, bInterrupted);
				if (Percent >= 100)
				{
					DownloadLastPercentMap.erase(DownloadId);
				}
			}
		}
	}
}

void BrowserEngine::OnBeforeContextMenu(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefFrame> Frame,
	CefRefPtr<CefContextMenuParams> Params, CefRefPtr<CefMenuModel> Model)
{
	if (Model)
	{
		Model->Clear();
	}
}

bool BrowserEngine::RunContextMenu(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefFrame> Frame,
	CefRefPtr<CefContextMenuParams> Params, CefRefPtr<CefMenuModel> Model,
	CefRefPtr<CefRunContextMenuCallback> Callback)
{
	if (Callback)
	{
		Callback->Cancel();
	}
	return true;
}

bool BrowserEngine::OnRequestMediaAccessPermission(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefFrame> Frame,
	const CefString& RequestingOrigin, uint32_t RequestedPermissions,
	CefRefPtr<CefMediaAccessCallback> Callback)
{
	// 权限策略由 UE 层 RuntimeOptions 配置，库内保持 CEF 默认行为（返回 false）。
	// UE 层接入时可注册回调/参数覆盖此默认。
	return false;
}

bool BrowserEngine::OnShowPermissionPrompt(CefRefPtr<CefBrowser> InBrowser, uint64_t PromptId,
	const CefString& RequestingOrigin, uint32_t RequestedPermissions,
	CefRefPtr<CefPermissionPromptCallback> Callback)
{
	// 权限策略由 UE 层 RuntimeOptions 配置，库内保持 CEF 默认行为（返回 false）。
	return false;
}

void BrowserEngine::OnDismissPermissionPrompt(CefRefPtr<CefBrowser> InBrowser, uint64_t PromptId,
	cef_permission_request_result_t Result)
{
}

void BrowserEngine::OnAfterCreated(CefRefPtr<CefBrowser> InBrowser)
{
	// 对应 UE 侧 FImpl::OnAfterCreated
	TrackCefBrowser(InBrowser);
	bool bCloseImmediately = false;
	{
		std::lock_guard<std::mutex> RenderingStateGuard(RenderingStateLock);
		Browser = InBrowser;
		bCloseImmediately = bClosing.load();
	}
	if (bCloseImmediately)
	{
		// CefBrowserHost::CreateBrowser is asynchronous. The Slate widget
		// may already have been released before this callback arrives.
		// Never register or expose such a late browser; close it immediately.
		InBrowser->GetHost()->CloseBrowser(true);
		return;
	}
	// 单进程路由表（Linux --single-process V8 flush 直连用）
	RegisterEngineByBrowserId(InBrowser->GetIdentifier(), this);
	if (Cbs.OnBrowserCreated)
	{
		Cbs.OnBrowserCreated(Cbs.UserData, InBrowser->GetIdentifier());
	}
	// If LoadURL was called before the browser was ready (async creation),
	// the new URL is stored in InitialURL. Navigate to it now so the
	// browser doesn't stay on the original URL passed to CreateBrowser.
	{
		std::lock_guard<std::mutex> Lock(URLLock);
		if (!InitialURL.empty() && Browser && Browser->GetMainFrame())
		{
			Browser->GetMainFrame()->LoadURL(InitialURL);
		}
	}
	// CRITICAL: CEF's windowless rendering requires WasHidden(false) to
	// start producing frames. Apply the newest state.
	ApplyWindowlessRenderingStateOnCefUI(RenderingStateSerial.load());
}

void BrowserEngine::OnBeforeClose(CefRefPtr<CefBrowser> InBrowser)
{
	// 对应 UE 侧 FImpl::OnBeforeClose
	bool bOwnedBrowser = false;
	{
		std::lock_guard<std::mutex> RenderingStateGuard(RenderingStateLock);
		bClosing.store(true);
		++RenderingStateSerial;
		bOwnedBrowser = Browser && Browser->IsSame(InBrowser);
		if (bOwnedBrowser)
		{
			Browser = nullptr;
		}
	}
	UntrackCefBrowser(InBrowser);
	// 单进程路由表（与 RegisterEngineByBrowserId 对称）
	UnregisterEngineByBrowserId(InBrowser->GetIdentifier());
	if (bOwnedBrowser)
	{
		InBrowser->GetHost()->WasHidden(true);
		CancelDragging();
		if (Cbs.OnBrowserClosed)
		{
			Cbs.OnBrowserClosed(Cbs.UserData);
		}
	}
}

bool BrowserEngine::OnBeforePopup(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefFrame> Frame,
	int PopupId, const CefString& TargetURL, const CefString& TargetFrameName,
	WindowOpenDisposition TargetDisposition, bool bUserGesture,
	const CefPopupFeatures& PopupFeatures, CefWindowInfo& WindowInfo,
	CefRefPtr<CefClient>& Client, CefBrowserSettings& Settings,
	CefRefPtr<CefDictionaryValue>& ExtraInfo, bool* bNoJavascriptAccess)
{
	const std::string TargetUrlText = TargetURL.ToString();
	if (Cbs.OnBeforePopup)
	{
		Cbs.OnBeforePopup(Cbs.UserData, TargetUrlText.c_str(), TargetFrameName.ToString().c_str());
	}

	if (!TargetUrlText.empty() && TargetUrlText.rfind("javascript:", 0) != 0)
	{
		if (InBrowser && InBrowser->GetMainFrame())
		{
			InBrowser->GetMainFrame()->LoadURL(TargetURL);
		}
		else if (Frame)
		{
			Frame->LoadURL(TargetURL);
		}
	}

	return true;
}

bool BrowserEngine::DoClose(CefRefPtr<CefBrowser> InBrowser)
{
	// UE 侧 FImpl::DoClose 返回 false（无自定义行为）
	return false;
}

void BrowserEngine::OnLoadingStateChange(CefRefPtr<CefBrowser> InBrowser, bool bIsLoading,
	bool bCanGoBack, bool bCanGoForward)
{
	if (Cbs.OnLoadStateChanged)
	{
		Cbs.OnLoadStateChanged(Cbs.UserData, bIsLoading, bCanGoBack, bCanGoForward);
	}
}

void BrowserEngine::OnAddressChange(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefFrame> Frame,
	const CefString& URL)
{
	if (Frame && Frame->IsMain())
	{
		const std::string URLText = URL.ToString();
		SetCurrentPageURL(URLText);
		if (Cbs.OnUrlChanged)
		{
			Cbs.OnUrlChanged(Cbs.UserData, URLText.c_str());
		}
	}
}

// [暂禁用] 打包且未授权时注入的页面角标脚本（DOM 注入水印）。
// 混淆命名 + 幂等（按 id 判重）+ pointer-events:none（不拦截页面交互）。
// 每次主帧导航重新注入；页面脚本即便删除，下次导航自动恢复。
// 当前仅保留 UE 层 Slate 水印；恢复本功能时取消 OnLoadEnd 里的注入调用。
constexpr char kPageMarkupScript[] = R"JS(
(() => {
  const k = '__x7k2wm';
  if (document.getElementById(k)) { return; }
  const d = document;
  const o = d.createElement('div');
  o.id = k;
  o.setAttribute('aria-hidden', 'true');
  o.style.cssText = 'position:fixed;left:0;top:0;width:100vw;height:100vh;overflow:hidden;pointer-events:none;user-select:none;z-index:2147483647;opacity:0.22;';
  const t = 'WEBNATIVE';
  for (let y = -8; y < 118; y += 21) {
    for (let x = -8; x < 118; x += 33) {
      const s = d.createElement('div');
      s.textContent = t;
      s.style.cssText = 'position:absolute;left:' + x + 'vw;top:' + y + 'vh;font-size:2.6vh;font-weight:700;color:#f00;white-space:nowrap;transform:rotate(-30deg);font-family:Arial,sans-serif;letter-spacing:2px;text-shadow:1px 1px 2px rgba(0,0,0,0.55);';
      o.appendChild(s);
    }
  }
  d.documentElement.appendChild(o);
})();
)JS";

void BrowserEngine::OnLoadEnd(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefFrame> Frame,
	int HttpStatusCode)
{
	if (Frame && Frame->IsMain())
	{
		// [DISABLED] DOM 角标注入已停用：用户可一句 document.getElementById 摘掉，
		// 且与 Slate 层水印重复。当前只保留 SWebNativeBrowser::RenderDeviceDiagnostics
		// 在渲染层合成的水印。如需恢复：取消下面 if 块的注释即可。
		/*
		if (!IsEditorProcess())
		{
			const LicenseStatus LicenseState = LicenseGetStatus();
			if (LicenseState != LicenseStatus::Valid
				&& LicenseState != LicenseStatus::NotChecked)
			{
				Frame->ExecuteJavaScript(kPageMarkupScript, Frame->GetURL(), 0);
			}
		}
		*/

		const std::string FrameUrl = Frame->GetURL().ToString();
		if (Cbs.OnLoadEnd)
		{
			Cbs.OnLoadEnd(Cbs.UserData, FrameUrl.c_str(), HttpStatusCode);
		}
	}
}

bool BrowserEngine::OnProcessMessageReceived(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefFrame> Frame,
	CefProcessId SourceProcess, CefRefPtr<CefProcessMessage> Message)
{
	if (!Message || bClosing.load())
	{
		return false;
	}

	const std::string MessageName = Message->GetName().ToString();

	if (MessageName == kMsgJsToUEShared)
	{
		return HandleSharedBatchMessage(Message);
	}

	if (MessageName != kMsgJsToUE)
	{
		return false;
	}

	CefRefPtr<CefListValue> Arguments = Message->GetArgumentList();
	const std::string FunctionNameUtf8 = Arguments && Arguments->GetSize() > 0
		? Arguments->GetString(0).ToString()
		: std::string();
	const std::string MessageBodyUtf8 = Arguments && Arguments->GetSize() > 1
		? Arguments->GetString(1).ToString()
		: std::string();

	EnqueueMessage(FunctionNameUtf8, MessageBodyUtf8);
	return true;
}

void BrowserEngine::GetViewRect(CefRefPtr<CefBrowser> InBrowser, CefRect& Rect)
{
	Rect = CefRect(0, 0, std::max(1, ViewSize.Width), std::max(1, ViewSize.Height));
}

void BrowserEngine::OnPopupShow(CefRefPtr<CefBrowser> InBrowser, bool bShow)
{
	std::lock_guard<std::mutex> Lock(FrameLock);
	const WNIntRect PreviousPopupRect(
		CpuPopupRect.x,
		CpuPopupRect.y,
		CpuPopupRect.x + CpuPopupWidth,
		CpuPopupRect.y + CpuPopupHeight);
	bCpuPopupVisible = bShow;
	if (!bShow)
	{
		CpuPopupFrame.clear();
		CpuPopupWidth = 0;
		CpuPopupHeight = 0;
		std::vector<WNBRect> PopupDirtyRects;
		if (!PreviousPopupRect.IsEmpty())
		{
			WNBRect Rect;
			Rect.X = PreviousPopupRect.MinX;
			Rect.Y = PreviousPopupRect.MinY;
			Rect.Width = PreviousPopupRect.MaxX - PreviousPopupRect.MinX;
			Rect.Height = PreviousPopupRect.MaxY - PreviousPopupRect.MinY;
			PopupDirtyRects.push_back(Rect);
		}
		QueueCompositedCpuFrameLocked(PopupDirtyRects, false);
	}
}

void BrowserEngine::OnPopupSize(CefRefPtr<CefBrowser> InBrowser, const CefRect& Rect)
{
	std::lock_guard<std::mutex> Lock(FrameLock);
	const WNIntRect PreviousPopupRect(
		CpuPopupRect.x,
		CpuPopupRect.y,
		CpuPopupRect.x + CpuPopupWidth,
		CpuPopupRect.y + CpuPopupHeight);
	CpuPopupRect = Rect;
	if (bCpuPopupVisible && CpuPopupFrame.size() > 0)
	{
		std::vector<WNBRect> PopupDirtyRects;
		if (!PreviousPopupRect.IsEmpty())
		{
			WNBRect Prev;
			Prev.X = PreviousPopupRect.MinX;
			Prev.Y = PreviousPopupRect.MinY;
			Prev.Width = PreviousPopupRect.MaxX - PreviousPopupRect.MinX;
			Prev.Height = PreviousPopupRect.MaxY - PreviousPopupRect.MinY;
			PopupDirtyRects.push_back(Prev);
		}
		WNBRect Cur;
		Cur.X = CpuPopupRect.x;
		Cur.Y = CpuPopupRect.y;
		Cur.Width = CpuPopupRect.width;
		Cur.Height = CpuPopupRect.height;
		PopupDirtyRects.push_back(Cur);
		QueueCompositedCpuFrameLocked(PopupDirtyRects, false);
	}
}

void BrowserEngine::CompositeCpuPopupLocked(std::vector<uint8_t>& InOutFrame) const
{
	if (!bCpuPopupVisible || CpuPopupWidth <= 0 || CpuPopupHeight <= 0
		|| CpuPopupFrame.size() != static_cast<size_t>(CpuPopupWidth) * static_cast<size_t>(CpuPopupHeight) * 4
		|| InOutFrame.size() != static_cast<size_t>(CpuViewWidth) * static_cast<size_t>(CpuViewHeight) * 4)
	{
		return;
	}

	const int32_t DestMinX = std::max(0, CpuPopupRect.x);
	const int32_t DestMinY = std::max(0, CpuPopupRect.y);
	const int32_t DestMaxX = std::min(CpuViewWidth, CpuPopupRect.x + CpuPopupWidth);
	const int32_t DestMaxY = std::min(CpuViewHeight, CpuPopupRect.y + CpuPopupHeight);
	for (int32_t DestY = DestMinY; DestY < DestMaxY; ++DestY)
	{
		const int32_t SrcY = DestY - CpuPopupRect.y;
		for (int32_t DestX = DestMinX; DestX < DestMaxX; ++DestX)
		{
			const int32_t SrcX = DestX - CpuPopupRect.x;
			const uint8_t* Src = CpuPopupFrame.data() + (SrcY * CpuPopupWidth + SrcX) * 4;
			uint8_t* Dst = InOutFrame.data() + (DestY * CpuViewWidth + DestX) * 4;
			const uint32_t Alpha = Src[3];
			if (Alpha == 255)
			{
				std::memcpy(Dst, Src, 4);
			}
			else if (Alpha != 0)
			{
				// CEF supplies premultiplied BGRA pixels.
				const uint32_t InvAlpha = 255 - Alpha;
				Dst[0] = static_cast<uint8_t>(std::min<uint32_t>(255, Src[0] + (Dst[0] * InvAlpha + 127) / 255));
				Dst[1] = static_cast<uint8_t>(std::min<uint32_t>(255, Src[1] + (Dst[1] * InvAlpha + 127) / 255));
				Dst[2] = static_cast<uint8_t>(std::min<uint32_t>(255, Src[2] + (Dst[2] * InvAlpha + 127) / 255));
				Dst[3] = static_cast<uint8_t>(std::min<uint32_t>(255, Alpha + (Dst[3] * InvAlpha + 127) / 255));
			}
		}
	}
}

void BrowserEngine::QueueCompositedCpuFrameLocked(const std::vector<WNBRect>& NewDirtyRects, bool bForceFullUpload)
{
	if (CpuViewWidth <= 0 || CpuViewHeight <= 0
		|| CpuViewFrame.size() != static_cast<size_t>(CpuViewWidth) * static_cast<size_t>(CpuViewHeight) * 4)
	{
		return;
	}

	const bool bSizeChanged = PendingWidth != CpuViewWidth || PendingHeight != CpuViewHeight;
	PendingFrame = CpuViewFrame;
	CompositeCpuPopupLocked(PendingFrame);
	PendingWidth = CpuViewWidth;
	PendingHeight = CpuViewHeight;

	if (bForceFullUpload || bSizeChanged)
	{
		PendingDirtyRects.clear();
		WNBRect FullRect;
		FullRect.X = 0;
		FullRect.Y = 0;
		FullRect.Width = CpuViewWidth;
		FullRect.Height = CpuViewHeight;
		PendingDirtyRects.push_back(FullRect);
	}
	else
	{
		// If a newer complete CEF buffer replaces a frame that the game thread
		// has not consumed yet, retain both callbacks' dirty regions.
		for (const WNBRect& DirtyRect : NewDirtyRects)
		{
			const WNIntRect Clamped(
				std::max(0, DirtyRect.X),
				std::max(0, DirtyRect.Y),
				std::min(CpuViewWidth, DirtyRect.X + DirtyRect.Width),
				std::min(CpuViewHeight, DirtyRect.Y + DirtyRect.Height));
			if (!Clamped.IsEmpty())
			{
				WNBRect Rect;
				Rect.X = Clamped.MinX;
				Rect.Y = Clamped.MinY;
				Rect.Width = Clamped.MaxX - Clamped.MinX;
				Rect.Height = Clamped.MaxY - Clamped.MinY;
				PendingDirtyRects.push_back(Rect);
			}
		}
	}
	bHasPendingFrame = true;
	bEverPainted = true;
}

void BrowserEngine::OnPaint(CefRefPtr<CefBrowser> InBrowser, PaintElementType Type,
	const RectList& DirtyRects, const void* Buffer, int Width, int Height)
{
	// 对应 UE 侧 FImpl::OnPaint
	if (bClosing.load() || ShouldDropPaintCallbacks()
		|| !Buffer || Width <= 0 || Height <= 0)
	{
		return;
	}

	if (Type == PET_VIEW && !bAcceleratedPaintEnabled)
	{
		++PerfMonitorFrameCount;
	}

	std::vector<WNIntRect> FrameDirtyRects;
	FrameDirtyRects.reserve(DirtyRects.size());
	for (const CefRect& DirtyRect : DirtyRects)
	{
		FrameDirtyRects.push_back(MakeClampedRect(DirtyRect, Width, Height));
	}

	std::lock_guard<std::mutex> Lock(FrameLock);
	if (Type == PET_POPUP)
	{
		CpuPopupWidth = Width;
		CpuPopupHeight = Height;
		CpuPopupFrame.resize(static_cast<size_t>(Width) * static_cast<size_t>(Height) * 4);
		std::memcpy(CpuPopupFrame.data(), Buffer, CpuPopupFrame.size());
		bCpuPopupVisible = true;

		std::vector<WNBRect> PopupDirtyRects;
		PopupDirtyRects.reserve(FrameDirtyRects.size());
		for (const WNIntRect& DirtyRect : FrameDirtyRects)
		{
			WNBRect Rect;
			Rect.X = DirtyRect.MinX + CpuPopupRect.x;
			Rect.Y = DirtyRect.MinY + CpuPopupRect.y;
			Rect.Width = DirtyRect.MaxX - DirtyRect.MinX;
			Rect.Height = DirtyRect.MaxY - DirtyRect.MinY;
			PopupDirtyRects.push_back(Rect);
		}
		QueueCompositedCpuFrameLocked(PopupDirtyRects, false);
		return;
	}

	CpuViewWidth = Width;
	CpuViewHeight = Height;
	CpuViewFrame.resize(static_cast<size_t>(Width) * static_cast<size_t>(Height) * 4);
	std::memcpy(CpuViewFrame.data(), Buffer, CpuViewFrame.size());

	std::vector<WNBRect> ViewDirtyRects;
	ViewDirtyRects.reserve(FrameDirtyRects.size() + (bCpuPopupVisible ? 1 : 0));
	for (const WNIntRect& DirtyRect : FrameDirtyRects)
	{
		WNBRect Rect;
		Rect.X = DirtyRect.MinX;
		Rect.Y = DirtyRect.MinY;
		Rect.Width = DirtyRect.MaxX - DirtyRect.MinX;
		Rect.Height = DirtyRect.MaxY - DirtyRect.MinY;
		ViewDirtyRects.push_back(Rect);
	}
	if (bCpuPopupVisible)
	{
		WNBRect PopupRect;
		PopupRect.X = CpuPopupRect.x;
		PopupRect.Y = CpuPopupRect.y;
		PopupRect.Width = CpuPopupRect.width;
		PopupRect.Height = CpuPopupRect.height;
		ViewDirtyRects.push_back(PopupRect);
	}
	QueueCompositedCpuFrameLocked(ViewDirtyRects, false);
}

void BrowserEngine::OnAcceleratedPaint(CefRefPtr<CefBrowser> InBrowser, PaintElementType Type,
	const RectList& DirtyRects, const CefAcceleratedPaintInfo& Info)
{
	// 对应 UE 侧 FImpl::OnAcceleratedPaint（GPU 共享帧分发到 UE 层）
	if (bClosing.load() || Type != PET_VIEW || ShouldDropPaintCallbacks())
	{
		return;
	}

	// 授权降级能力已移除：授权失效不再冻结 GPU 帧/请求 CPU 降级，
	// 仅由 UE 层 Slate 水印提示（RenderDeviceDiagnostics），不降级性能。

	++AcceleratedPaintFrameCount;
	++PerfMonitorFrameCount;

	// 平台专有帧描述
	bool bHasFrame = false;
#ifdef _WIN32
	bHasFrame = Info.shared_texture_handle != nullptr;
#else
	bHasFrame = Info.plane_count > 0;
#endif
	if (!bHasFrame)
	{
		// CEF announced accelerated paint but delivered no plane at all. That is
		// a real failed accelerated frame: count it so a browser that otherwise
		// never receives a usable frame can still fall back to CPU OnPaint.
		if (!bLoggedAcceleratedPaintFailure)
		{
			++AcceleratedPaintConsecutiveFailCount;
			if (AcceleratedPaintConsecutiveFailCount >= kAcceleratedPaintFailFallbackThreshold)
			{
				bLoggedAcceleratedPaintFailure = true;
				if (bAllowCpuRenderFallback && Cbs.OnCpuRenderFallbackRequested)
				{
					Cbs.OnCpuRenderFallbackRequested(Cbs.UserData);
				}
			}
		}
		return;
	}

	if (bLoggedAcceleratedPaintFailure)
	{
		return;
	}

	int32_t FrameWidth = ViewSize.Width;
	int32_t FrameHeight = ViewSize.Height;
	if (Info.extra.has_source_size && Info.extra.source_size.width > 0 && Info.extra.source_size.height > 0)
	{
		FrameWidth = Info.extra.source_size.width;
		FrameHeight = Info.extra.source_size.height;
	}

	std::vector<WNBRect> FrameDirtyRects;
	FrameDirtyRects.reserve(DirtyRects.size());
	for (const CefRect& DirtyRect : DirtyRects)
	{
		const WNIntRect Clamped = MakeClampedRect(DirtyRect, FrameWidth, FrameHeight);
		if (!Clamped.IsEmpty())
		{
			WNBRect Rect;
			Rect.X = Clamped.MinX;
			Rect.Y = Clamped.MinY;
			Rect.Width = Clamped.MaxX - Clamped.MinX;
			Rect.Height = Clamped.MaxY - Clamped.MinY;
			FrameDirtyRects.push_back(Rect);
		}
	}

	if (FrameDirtyRects.empty())
	{
		WNBRect FullRect;
		FullRect.X = 0;
		FullRect.Y = 0;
		FullRect.Width = FrameWidth;
		FullRect.Height = FrameHeight;
		FrameDirtyRects.push_back(FullRect);
	}

	bool bRetryLater = false;
	bool bCopied = false;
#ifdef _WIN32
	if (Cbs.OnSharedFrame)
	{
		bCopied = Cbs.OnSharedFrame(Cbs.UserData, Info.shared_texture_handle,
			FrameWidth, FrameHeight,
			FrameDirtyRects.empty() ? nullptr : FrameDirtyRects.data(),
			static_cast<int>(FrameDirtyRects.size()),
			&bRetryLater);
	}
#else
	WNBDmaBufFrame Frame;
	Frame.Modifier = Info.modifier;
	Frame.bBGRA = Info.format == CEF_COLOR_TYPE_BGRA_8888;
	Frame.SourceSize.Width = FrameWidth;
	Frame.SourceSize.Height = FrameHeight;
	Frame.PlaneCount = Info.plane_count > 4 ? 4 : Info.plane_count;
	for (int32_t PlaneIndex = 0; PlaneIndex < Frame.PlaneCount; ++PlaneIndex)
	{
		const cef_accelerated_paint_native_pixmap_plane_t& CefPlane = Info.planes[PlaneIndex];
		WNBDmaBufPlane& Plane = Frame.Planes[PlaneIndex];
		Plane.FileDescriptor = CefPlane.fd;
		Plane.Stride = static_cast<int32_t>(CefPlane.stride);
		Plane.Offset = CefPlane.offset;
		Plane.Size = CefPlane.size;
	}
	if (Cbs.OnDmaBufFrame)
	{
		bCopied = Cbs.OnDmaBufFrame(Cbs.UserData, &Frame,
			FrameDirtyRects.empty() ? nullptr : FrameDirtyRects.data(),
			static_cast<int>(FrameDirtyRects.size()),
			&bRetryLater);
	}
#endif

	if (bCopied)
	{
		std::lock_guard<std::mutex> Lock(FrameLock);
		bEverPainted = true;
		bAccelPaintEverSucceeded = true;
		// 成功 → 把之前的连续失败计数清零
		AcceleratedPaintConsecutiveFailCount = 0;
		return;
	}

	if (bRetryLater)
	{
		// bRetryLater=true 表示 UE 层希望稍后重试，不是真正的失败
		return;
	}

	if (!bLoggedAcceleratedPaintFailure)
	{
		// 全版本健壮性：累计连续真正失败次数，达到阈值才触发 CPU fallback
		++AcceleratedPaintConsecutiveFailCount;
		const bool bOverThreshold = AcceleratedPaintConsecutiveFailCount >= kAcceleratedPaintFailFallbackThreshold;
		if (!bOverThreshold)
		{
			return;
		}
		bLoggedAcceleratedPaintFailure = true;
		if (bAllowCpuRenderFallback && Cbs.OnCpuRenderFallbackRequested)
		{
			Cbs.OnCpuRenderFallbackRequested(Cbs.UserData);
		}
	}
}

void BrowserEngine::OnImeCompositionRangeChanged(CefRefPtr<CefBrowser> InBrowser, const CefRange& SelectedRange,
	const RectList& CharacterBounds)
{
	// 通知 UE 层 Slate IME 上下文更新组合范围
	if (Cbs.OnImeCompositionRangeChanged)
	{
		std::vector<WNBRect> Bounds;
		Bounds.reserve(CharacterBounds.size());
		for (const CefRect& r : CharacterBounds)
		{
			WNBRect Rect;
			Rect.X = r.x;
			Rect.Y = r.y;
			Rect.Width = r.width;
			Rect.Height = r.height;
			Bounds.push_back(Rect);
		}
		Cbs.OnImeCompositionRangeChanged(Cbs.UserData,
			static_cast<int>(SelectedRange.from),
			static_cast<int>(SelectedRange.to),
			Bounds.empty() ? nullptr : Bounds.data(),
			static_cast<int>(Bounds.size()));
	}
}

void BrowserEngine::OnTextSelectionChanged(CefRefPtr<CefBrowser> InBrowser, const CefString& SelectedText,
	const CefRange& SelectedRange)
{
	if (Cbs.OnTextSelectionChanged)
	{
		const std::string Text = SelectedText.ToString();
		Cbs.OnTextSelectionChanged(Cbs.UserData, Text.c_str(),
			static_cast<int>(SelectedRange.from),
			static_cast<int>(SelectedRange.to));
	}
}

bool BrowserEngine::StartDragging(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefDragData> DragData,
	CefRenderHandler::DragOperationsMask AllowedOps, int X, int Y)
{
	// 对应 UE 侧 FImpl::StartDragging：克隆数据、提取图像，然后交给 UE 层
	// 启动 Slate 拖拽会话（库内不依赖 Slate）。
	if (!InBrowser || !DragData || AllowedOps == DRAG_OPERATION_NONE)
	{
		return false;
	}

	CefRefPtr<CefDragData> SafeDragData = DragData->Clone();
	if (!SafeDragData)
	{
		return false;
	}

	SafeDragData->ResetFileContents();

	// 提取拖拽图像（BGRA8 预乘）
	std::vector<uint8_t> DragImagePixels;
	int PixelWidth = 0;
	int PixelHeight = 0;
	int DisplayWidth = 0;
	int DisplayHeight = 0;
	int HotspotX = 0;
	int HotspotY = 0;
	if (SafeDragData->HasImage())
	{
		CefRefPtr<CefImage> DragImage = SafeDragData->GetImage();
		if (DragImage && !DragImage->IsEmpty())
		{
			CefRefPtr<CefBinaryValue> Bitmap = DragImage->GetAsBitmap(
				1.0f,
				CEF_COLOR_TYPE_BGRA_8888,
				CEF_ALPHA_TYPE_PREMULTIPLIED,
				PixelWidth,
				PixelHeight);
			const int64_t ByteCount = static_cast<int64_t>(PixelWidth) * static_cast<int64_t>(PixelHeight) * 4;
			if (Bitmap && PixelWidth > 0 && PixelHeight > 0 && ByteCount > 0
				&& ByteCount <= kFAMaxDragImageBytes
				&& Bitmap->GetSize() >= static_cast<size_t>(ByteCount))
			{
				DragImagePixels.resize(static_cast<size_t>(ByteCount));
				if (Bitmap->GetData(DragImagePixels.data(), static_cast<size_t>(ByteCount), 0) == static_cast<size_t>(ByteCount))
				{
					DisplayWidth = static_cast<int32_t>(DragImage->GetWidth());
					DisplayHeight = static_cast<int32_t>(DragImage->GetHeight());
					const CefPoint Hotspot = SafeDragData->GetImageHotspot();
					HotspotX = Hotspot.x;
					HotspotY = Hotspot.y;
				}
				else
				{
					DragImagePixels.clear();
					PixelWidth = 0;
					PixelHeight = 0;
				}
			}
		}
	}

	if (!Cbs.OnStartDragging)
	{
		return false;
	}

	WNBDragData Data;
	Data.Url = SafeDragData->GetLinkURL().ToString().c_str();
	Data.Title = SafeDragData->GetLinkTitle().ToString().c_str();
	Data.bHasImage = !DragImagePixels.empty();
	Data.ImagePixelWidth = PixelWidth;
	Data.ImagePixelHeight = PixelHeight;
	Data.ImageDisplayWidth = DisplayWidth;
	Data.ImageDisplayHeight = DisplayHeight;
	Data.ImageHotspotX = HotspotX;
	Data.ImageHotspotY = HotspotY;
	Data.ImagePixels = DragImagePixels.data();
	Data.ImagePixelsSize = static_cast<int>(DragImagePixels.size());

	const bool bAccepted = Cbs.OnStartDragging(Cbs.UserData, &Data,
		static_cast<int>(AllowedOps), X, Y);
	if (!bAccepted)
	{
		return false;
	}

	{
		std::lock_guard<std::mutex> Lock(DragStateLock);
		ActiveDragData = SafeDragData;
		ActiveDragAllowedOps = static_cast<CefRenderHandler::DragOperationsMask>(AllowedOps);
		ActiveDragOperation = DRAG_OPERATION_NONE;
		bDragSourceActive = true;
		bDragTargetEntered = false;
		LastMouseX = X;
		LastMouseY = Y;
	}
	return true;
}

void BrowserEngine::UpdateDragCursor(CefRefPtr<CefBrowser> InBrowser,
	CefRenderHandler::DragOperation Operation)
{
	std::lock_guard<std::mutex> Lock(DragStateLock);
	if (bDragSourceActive)
	{
		ActiveDragOperation = Operation;
		++DragCursorUpdateSerial;
		// 通知 UE 层拖拽光标更新（UE 侧 HandleDragCursorUpdated 维护 drop 确认门控）
		if (Cbs.OnDragCursorUpdated)
		{
			Cbs.OnDragCursorUpdated(Cbs.UserData, static_cast<int>(Operation));
		}
	}
}

void BrowserEngine::DragTargetDragEnter(int X, int Y, uint32_t Modifiers)
{
	std::lock_guard<std::mutex> Lock(DragStateLock);
	if (!bDragSourceActive || !ActiveDragData)
	{
		return;
	}
	if (bDragTargetEntered)
	{
		return;
	}
	CefMouseEvent Event = MakeCefMouseEvent(X, Y, Modifiers);
	Event.modifiers |= EVENTFLAG_LEFT_MOUSE_BUTTON;
	bDragTargetEntered = true;
	if (Browser)
	{
		Browser->GetHost()->DragTargetDragEnter(ActiveDragData, Event, ActiveDragAllowedOps);
	}
}

void BrowserEngine::DragTargetDragOver(int X, int Y, uint32_t Modifiers)
{
	std::lock_guard<std::mutex> Lock(DragStateLock);
	if (!bDragSourceActive || !ActiveDragData)
	{
		return;
	}
	if (!bDragTargetEntered)
	{
		return;
	}
	CefMouseEvent Event = MakeCefMouseEvent(X, Y, Modifiers);
	Event.modifiers |= EVENTFLAG_LEFT_MOUSE_BUTTON;
	if (Browser)
	{
		Browser->GetHost()->DragTargetDragOver(Event, ActiveDragAllowedOps);
	}
}

void BrowserEngine::DragTargetDragLeave()
{
	std::lock_guard<std::mutex> Lock(DragStateLock);
	if (!bDragSourceActive)
	{
		return;
	}
	if (!bDragTargetEntered)
	{
		return;
	}
	bDragTargetEntered = false;
	if (Browser)
	{
		Browser->GetHost()->DragTargetDragLeave();
	}
}

void BrowserEngine::DragTargetDrop(int X, int Y, uint32_t Modifiers)
{
	std::lock_guard<std::mutex> Lock(DragStateLock);
	if (!bDragSourceActive)
	{
		return;
	}
	const CefRenderHandler::DragOperation EndOperation = ActiveDragOperation;
	ActiveDragData = nullptr;
	ActiveDragAllowedOps = DRAG_OPERATION_NONE;
	ActiveDragOperation = DRAG_OPERATION_NONE;
	bDragSourceActive = false;
	bDragTargetEntered = false;
	if (Browser)
	{
		CefMouseEvent Event = MakeCefMouseEvent(X, Y, Modifiers);
		Event.modifiers |= EVENTFLAG_LEFT_MOUSE_BUTTON;
		Browser->GetHost()->DragTargetDrop(Event);
		Browser->GetHost()->DragSourceEndedAt(X, Y, EndOperation);
		Browser->GetHost()->DragSourceSystemDragEnded();
	}
}

void BrowserEngine::DragSourceEndedAt(int X, int Y, int Operation)
{
	std::lock_guard<std::mutex> Lock(DragStateLock);
	if (!bDragSourceActive)
	{
		return;
	}
	ActiveDragData = nullptr;
	ActiveDragAllowedOps = DRAG_OPERATION_NONE;
	ActiveDragOperation = DRAG_OPERATION_NONE;
	bDragSourceActive = false;
	bDragTargetEntered = false;
	if (Browser)
	{
		Browser->GetHost()->DragSourceEndedAt(X, Y,
			static_cast<CefRenderHandler::DragOperation>(Operation));
		Browser->GetHost()->DragSourceSystemDragEnded();
	}
}

void BrowserEngine::DragSourceSystemDragEnded()
{
	std::lock_guard<std::mutex> Lock(DragStateLock);
	if (!bDragSourceActive)
	{
		return;
	}
	ActiveDragData = nullptr;
	ActiveDragAllowedOps = DRAG_OPERATION_NONE;
	ActiveDragOperation = DRAG_OPERATION_NONE;
	bDragSourceActive = false;
	bDragTargetEntered = false;
	if (Browser)
	{
		Browser->GetHost()->DragSourceSystemDragEnded();
	}
}

void BrowserEngine::SetLastMousePosition(int X, int Y)
{
	std::lock_guard<std::mutex> Lock(DragStateLock);
	LastMouseX = X;
	LastMouseY = Y;
}

bool BrowserEngine::OnDragEnter(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefDragData> DragData,
	CefDragHandler::DragOperationsMask Mask)
{
	// Return false for default handling: CEF forwards the drag event to the
	// renderer process so the page can handle it (e.g. file drops, in-page
	// HTML5 drag-and-drop). Returning true would cancel the drag.
	return false;
}

void BrowserEngine::OnDraggableRegionsChanged(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefFrame> Frame,
	const std::vector<CefDraggableRegion>& Regions)
{
	std::lock_guard<std::mutex> Lock(DragStateLock);
	DraggableRegions = Regions;
}

bool BrowserEngine::OnCursorChange(CefRefPtr<CefBrowser> InBrowser, CefCursorHandle InCursorHandle,
	cef_cursor_type_t Type, const CefCursorInfo& CustomCursorInfo)
{
	CurrentCursorType.store(static_cast<int32_t>(Type));
	// 通知 UE 层（UE 侧 HandleCursorChanged 更新 Slate 光标状态）
	if (Cbs.OnCursorChanged)
	{
		Cbs.OnCursorChanged(Cbs.UserData, static_cast<int>(Type));
	}
	return true; // We handle it ourselves
}

// ---- 未移植的引擎 API（下一轮按 FImpl 真实移植）----

void BrowserEngine::SetCurrentPageURL(const std::string& URL)
{
	// Address change notifications (OnAddressChange) only track the actual
	// page URL. They must NOT touch InitialURL, which remains the desired
	// pending URL until OnAfterCreated consumes it.
	std::lock_guard<std::mutex> Lock(URLLock);
	CurrentPageURL = URL;
}

std::string BrowserEngine::GetCurrentPageURLSnapshot() const
{
	std::lock_guard<std::mutex> Lock(URLLock);
	return CurrentPageURL.empty() ? InitialURL : CurrentPageURL;
}

bool BrowserEngine::HandleSharedBatchMessage(CefRefPtr<CefProcessMessage> Message)
{
	if (!Message || bClosing.load())
	{
		return true;
	}

	CefRefPtr<CefSharedMemoryRegion> Region = Message->GetSharedMemoryRegion();
	if (!Region || !Region->IsValid() || !Region->Memory()
		|| Region->Size() < sizeof(uint32_t) * 3
		|| Region->Size() > kUEToJSMaxBatchBytes)
	{
		return true;
	}

	const uint8_t* ReadPtr = static_cast<const uint8_t*>(Region->Memory());
	const uint8_t* const End = ReadPtr + Region->Size();

	uint32_t Magic = 0;
	uint32_t Version = 0;
	uint32_t Count = 0;
	if (!ReadUInt32FromBytes(ReadPtr, End, Magic)
		|| !ReadUInt32FromBytes(ReadPtr, End, Version)
		|| !ReadUInt32FromBytes(ReadPtr, End, Count)
		|| Magic != kSharedBatchMagic
		|| Version != kSharedBatchVersion)
	{
		return true;
	}

	// Decode the complete batch before taking MessageQueueLock.
	const size_t RemainingBytes = static_cast<size_t>(End - ReadPtr);
	if (Count > static_cast<uint32_t>(INT32_MAX)
		|| static_cast<size_t>(Count) > RemainingBytes / (sizeof(uint32_t) * 2))
	{
		return true;
	}

	std::vector<PendingMessage> DecodedMessages;
	DecodedMessages.reserve(Count);
	for (uint32_t Index = 0; Index < Count; ++Index)
	{
		uint32_t NameLength = 0;
		uint32_t BodyLength = 0;
		if (!ReadUInt32FromBytes(ReadPtr, End, NameLength)
			|| !ReadUInt32FromBytes(ReadPtr, End, BodyLength)
			|| static_cast<size_t>(NameLength) > static_cast<size_t>(End - ReadPtr))
		{
			return true;
		}

		const uint8_t* const NameData = ReadPtr;
		ReadPtr += NameLength;
		if (static_cast<size_t>(BodyLength) > static_cast<size_t>(End - ReadPtr))
		{
			return true;
		}

		const uint8_t* const BodyData = ReadPtr;
		ReadPtr += BodyLength;

		PendingMessage Decoded;
		Decoded.FunctionName.assign(reinterpret_cast<const char*>(NameData), NameLength);
		Decoded.MessageBody.assign(reinterpret_cast<const char*>(BodyData), BodyLength);
		DecodedMessages.push_back(std::move(Decoded));
	}

	if (!DecodedMessages.empty())
	{
		// 与单条消息一致：若注册了 OnMessage 回调则直接逐条回调分发，
		// 否则按解码顺序入队（保留精确的 JavaScript 发送顺序）。
		if (Cbs.OnMessage)
		{
			for (const PendingMessage& Decoded : DecodedMessages)
			{
				Cbs.OnMessage(Cbs.UserData, Decoded.FunctionName.c_str(), Decoded.MessageBody.c_str());
			}
			return true;
		}

		std::lock_guard<std::mutex> Lock(MessageQueueLock);
		if (bClosing.load())
		{
			return true;
		}
		PendingMessages.reserve(PendingMessages.size() + DecodedMessages.size());
		for (PendingMessage& Decoded : DecodedMessages)
		{
			PendingMessages.push_back(std::move(Decoded));
		}
	}

	return true;
}

void BrowserEngine::EnqueueMessage(std::string FunctionName, std::string MessageBody)
{
	if (bClosing.load())
	{
		return;
	}

	// 若注册了 OnMessage 回调，则直接回调分发（UE 层在回调内入队游戏线程队列），
	// 避免消息同时进入库内队列与 UE 层队列造成重复/堆积。
	if (Cbs.OnMessage)
	{
		Cbs.OnMessage(Cbs.UserData, FunctionName.c_str(), MessageBody.c_str());
		return;
	}

	std::lock_guard<std::mutex> Lock(MessageQueueLock);
	if (bClosing.load())
	{
		return;
	}
	PendingMessage Entry;
	Entry.FunctionName = std::move(FunctionName);
	Entry.MessageBody = std::move(MessageBody);
	PendingMessages.push_back(std::move(Entry));
}

void BrowserEngine::SendMessageToJavaScript(const char* FunctionName, const char* MessageBody)
{
	if (bClosing.load())
	{
		return;
	}
	std::lock_guard<std::mutex> Lock(OutgoingMessageLock);
	if (bClosing.load())
	{
		return;
	}
	OutgoingMessages.emplace_back(
		FunctionName ? FunctionName : "",
		MessageBody ? MessageBody : "");
}

void BrowserEngine::FlushMessagesToJS()
{
	if (bClosing.load())
	{
		return;
	}

	std::vector<std::pair<std::string, std::string>> Messages;
	{
		std::lock_guard<std::mutex> Lock(OutgoingMessageLock);
		if (bClosing.load() || OutgoingMessages.empty())
		{
			return;
		}
		Messages = std::move(OutgoingMessages);
		OutgoingMessages.clear();
	}

	CefRefPtr<CefFrame> MainFrame = Browser ? Browser->GetMainFrame() : nullptr;
	if (!MainFrame)
	{
		// Browser creation is asynchronous. Keep messages queued until its
		// main frame exists, and prepend them ahead of messages produced
		// concurrently after the snapshot above.
		std::lock_guard<std::mutex> Lock(OutgoingMessageLock);
		if (bClosing.load())
		{
			return;
		}
		std::vector<std::pair<std::string, std::string>> NewerMessages = std::move(OutgoingMessages);
		OutgoingMessages = std::move(Messages);
		OutgoingMessages.reserve(OutgoingMessages.size() + NewerMessages.size());
		for (auto& NewerMessage : NewerMessages)
		{
			OutgoingMessages.push_back(std::move(NewerMessage));
		}
		return;
	}

	if (Messages.size() == 1)
	{
		// 单条消息走简单 IPC，避免共享内存开销
		CefRefPtr<CefProcessMessage> Message = CefProcessMessage::Create(kMsgUEToJs);
		CefRefPtr<CefListValue> Arguments = Message->GetArgumentList();
		Arguments->SetString(0, Messages[0].first);
		Arguments->SetString(1, Messages[0].second);
		MainFrame->SendProcessMessage(PID_RENDERER, Message);
	}
	else
	{
		// 多条消息走共享内存批量路径
		SendMessageToJavaScriptBatch(MainFrame, Messages);
	}
}

void BrowserEngine::SendMessageToJavaScriptBatch(const CefRefPtr<CefFrame>& MainFrame,
	const std::vector<std::pair<std::string, std::string>>& Messages)
{
	if (!MainFrame || Messages.empty())
	{
		return;
	}

	constexpr size_t HeaderBytes = sizeof(uint32_t) * 3;
	constexpr size_t EntryHeaderBytes = sizeof(uint32_t) * 2;
	std::vector<std::string> ChunkNames;
	std::vector<std::string> ChunkBodies;
	ChunkNames.reserve(std::min(Messages.size(), static_cast<size_t>(kUEToJSMaxBatchMessages)));
	ChunkBodies.reserve(std::min(Messages.size(), static_cast<size_t>(kUEToJSMaxBatchMessages)));
	size_t ChunkBytes = HeaderBytes;

	auto SendSingleFallback = [&MainFrame](const std::string& Name, const std::string& Body)
	{
		CefRefPtr<CefProcessMessage> Message = CefProcessMessage::Create(kMsgUEToJs);
		CefRefPtr<CefListValue> Arguments = Message->GetArgumentList();
		Arguments->SetString(0, Name);
		Arguments->SetString(1, Body);
		MainFrame->SendProcessMessage(PID_RENDERER, Message);
	};

	auto SendChunk = [&]()
	{
		const int32_t Count = static_cast<int32_t>(ChunkNames.size());
		if (Count == 0)
		{
			return;
		}

		CefRefPtr<CefSharedProcessMessageBuilder> Builder =
			CefSharedProcessMessageBuilder::Create(kMsgUEToJsBatch, ChunkBytes);
		if (!Builder || !Builder->IsValid() || Builder->Size() != ChunkBytes || !Builder->Memory())
		{
			for (int32_t Index = 0; Index < Count; ++Index)
			{
				SendSingleFallback(ChunkNames[Index], ChunkBodies[Index]);
			}
			ChunkNames.clear();
			ChunkBodies.clear();
			ChunkBytes = HeaderBytes;
			return;
		}

		uint8_t* DataPtr = static_cast<uint8_t*>(Builder->Memory());
		WriteUInt32ToBytes(DataPtr, kUEToJSBatchMagic);
		WriteUInt32ToBytes(DataPtr, kUEToJSBatchVersion);
		WriteUInt32ToBytes(DataPtr, static_cast<uint32_t>(Count));

		for (int32_t Index = 0; Index < Count; ++Index)
		{
			const std::string& Name = ChunkNames[Index];
			const std::string& Body = ChunkBodies[Index];
			WriteUInt32ToBytes(DataPtr, static_cast<uint32_t>(Name.size()));
			WriteUInt32ToBytes(DataPtr, static_cast<uint32_t>(Body.size()));
			if (!Name.empty())
			{
				std::memcpy(DataPtr, Name.data(), Name.size());
				DataPtr += Name.size();
			}
			if (!Body.empty())
			{
				std::memcpy(DataPtr, Body.data(), Body.size());
				DataPtr += Body.size();
			}
		}

		CefRefPtr<CefProcessMessage> OutMessage = Builder->Build();
		if (!OutMessage)
		{
			// Shared-memory finalization can fail under memory pressure.
			for (int32_t Index = 0; Index < Count; ++Index)
			{
				SendSingleFallback(ChunkNames[Index], ChunkBodies[Index]);
			}
		}
		else
		{
			MainFrame->SendProcessMessage(PID_RENDERER, OutMessage);
		}

		ChunkNames.clear();
		ChunkBodies.clear();
		ChunkBytes = HeaderBytes;
	};

	for (const auto& Message : Messages)
	{
		const std::string& NameUtf8 = Message.first;
		const std::string& BodyUtf8 = Message.second;

		const bool bLengthsFitWireFormat =
			NameUtf8.size() <= static_cast<size_t>(UINT32_MAX)
			&& BodyUtf8.size() <= static_cast<size_t>(UINT32_MAX);
		const size_t EntryBytes = bLengthsFitWireFormat
			? EntryHeaderBytes + NameUtf8.size() + BodyUtf8.size()
			: kUEToJSMaxBatchBytes + 1;

		if (!bLengthsFitWireFormat || EntryBytes > kUEToJSMaxBatchBytes - HeaderBytes)
		{
			SendChunk();
			SendSingleFallback(NameUtf8, BodyUtf8);
			continue;
		}

		if (ChunkNames.size() >= static_cast<size_t>(kUEToJSMaxBatchMessages)
			|| EntryBytes > kUEToJSMaxBatchBytes - ChunkBytes)
		{
			SendChunk();
		}

		ChunkBytes += EntryBytes;
		ChunkNames.push_back(NameUtf8);
		ChunkBodies.push_back(BodyUtf8);
	}

	SendChunk();
}

void BrowserEngine::ShowDevTools()
{
	// TODO: 移植 UE 侧 FImpl::ShowDevTools
}

void BrowserEngine::CloseDevTools()
{
	// TODO: 移植 UE 侧 FImpl::CloseDevTools
}

void BrowserEngine::ToggleDevTools()
{
	// TODO: 移植 UE 侧 FImpl::ToggleDevTools
}

void BrowserEngine::SetViewSize(int Width, int Height)
{
	Resize(Width, Height);
}

void BrowserEngine::Resize(int Width, int Height)
{
	Width = std::max(1, Width);
	Height = std::max(1, Height);
	if (ViewSize.Width == Width && ViewSize.Height == Height)
	{
		return;
	}

	ViewSize.Width = Width;
	ViewSize.Height = Height;
	if (Browser)
	{
		Browser->GetHost()->WasResized();
	}
}

// 静态转发：在 CEF UI 线程执行窗口渲染状态应用
static void ApplyWindowlessRenderingStateOnCefUIStatic(BrowserEngine* Engine, uint64_t RequestSerial)
{
	if (Engine)
	{
		Engine->ApplyWindowlessRenderingStateOnCefUI(RequestSerial);
	}
}

void BrowserEngine::SetWindowlessRenderingSuspended(bool bSuspended)
{
	if (bClosing.load())
	{
		return;
	}

	bDesiredPaintSuspended.store(bSuspended);
	DesiredWindowlessFrameRate.store(bSuspended ? 1 : FrameRate);
	const uint64_t RequestSerial = ++RenderingStateSerial;

	// Browser is owned by the CEF UI thread. Keep this engine alive until the
	// task runs and validate the serial again there.
	CefRefPtr<CefTask> Task = new WNBCefClosureTask(
		this, &ApplyWindowlessRenderingStateOnCefUIStatic, RequestSerial);

	if (CefCurrentlyOn(TID_UI))
	{
		Task->Execute();
	}
	else
	{
		CefPostTask(TID_UI, Task);
	}
}

void BrowserEngine::ApplyWindowlessRenderingStateOnCefUI(uint64_t RequestSerial)
{
	std::lock_guard<std::mutex> RenderingStateGuard(RenderingStateLock);
	if (bClosing.load() || RenderingStateSerial.load() != RequestSerial)
	{
		return;
	}

	CefRefPtr<CefBrowser> BrowserSnapshot = Browser;
	if (!BrowserSnapshot || !BrowserSnapshot->IsValid())
	{
		return;
	}

	CefRefPtr<CefBrowserHost> Host = BrowserSnapshot->GetHost();
	if (!Host)
	{
		return;
	}

	const bool bSuspended = bDesiredPaintSuspended.load();
	Host->WasHidden(false);
	Host->SetWindowlessFrameRate(DesiredWindowlessFrameRate.load());
	if (!bSuspended)
	{
		// Request a fresh view frame after all minimized frames were dropped.
		Host->Invalidate(PET_VIEW);
	}
}

void BrowserEngine::RequestCpuRenderingFallback()
{
	// UE 层通过 OnCpuRenderFallbackRequested 回调决定是否降级重建。
	if (Cbs.OnCpuRenderFallbackRequested)
	{
		Cbs.OnCpuRenderFallbackRequested(Cbs.UserData);
	}
}

void BrowserEngine::RequestClose()
{
	if (Browser)
	{
		// CEF 138: CloseBrowser 位于 CefBrowserHost 上
		Browser->GetHost()->CloseBrowser(true);
	}
}

void BrowserEngine::CancelDragging()
{
	// 对应 UE 侧 FImpl::CancelDragging 的 CEF 侧职责：
	// 拖拽源会话的实际取消由 UE 层 Slate 拖拽系统处理，这里只通知 CEF
	// 结束拖拽源（若浏览器仍有效）。
	if (bDragSourceActive && Browser)
	{
		Browser->GetHost()->DragSourceEndedAt(-1, -1, DRAG_OPERATION_NONE);
		Browser->GetHost()->DragSourceSystemDragEnded();
	}
	{
		std::lock_guard<std::mutex> Lock(DragStateLock);
		bDragSourceActive = false;
	}
}

// ---- 输入转发（对应 UE 侧 SendMouseMove/SendMouseClick/SendMouseWheel/SendKey/SendChar）----

void BrowserEngine::ForwardMouseMove(int X, int Y, uint32_t Modifiers, bool bLeaving)
{
	if (!Browser)
	{
		return;
	}
	const CefMouseEvent Event = MakeCefMouseEvent(X, Y, Modifiers);
	Browser->GetHost()->SendMouseMoveEvent(Event, bLeaving);
}

void BrowserEngine::ForwardMouseButton(int X, int Y, int Button, bool bMouseUp, int ClickCount, uint32_t Modifiers)
{
	if (!Browser)
	{
		return;
	}

	CefBrowserHost::MouseButtonType ButtonType = MBT_LEFT;
	if (Button == 1)
	{
		ButtonType = MBT_RIGHT;
	}
	else if (Button == 2)
	{
		ButtonType = MBT_MIDDLE;
	}

	const CefMouseEvent Event = MakeCefMouseEvent(X, Y, Modifiers);
	Browser->GetHost()->SendMouseClickEvent(Event, ButtonType, bMouseUp, std::max(1, ClickCount));
}

void BrowserEngine::ForwardMouseWheel(int X, int Y, float DeltaX, float DeltaY, uint32_t Modifiers)
{
	if (!Browser)
	{
		return;
	}
	const CefMouseEvent Event = MakeCefMouseEvent(X, Y, Modifiers);
	Browser->GetHost()->SendMouseWheelEvent(Event, 0,
		static_cast<int>(std::lround(DeltaY * 120.0f)));
}

void BrowserEngine::ForwardKeyDown(int NativeKeyCode, const char* Key, uint32_t Modifiers, bool bSystemKey, uint16_t CharCode)
{
	if (!Browser)
	{
		return;
	}

	CefKeyEvent Event = {};
	Event.type = KEYEVENT_RAWKEYDOWN;
	Event.windows_key_code = NativeKeyCode;
	Event.native_key_code = NativeKeyCode;
	Event.modifiers = static_cast<uint32_t>(Modifiers);
	Event.is_system_key = bSystemKey ? 1 : 0;
	if (CharCode != 0)
	{
		Event.character = static_cast<char16_t>(CharCode);
		Event.unmodified_character = static_cast<char16_t>(CharCode);
	}
	Browser->GetHost()->SendKeyEvent(Event);
}

void BrowserEngine::ForwardKeyUp(int NativeKeyCode, const char* Key, uint32_t Modifiers)
{
	if (!Browser)
	{
		return;
	}

	CefKeyEvent Event = {};
	Event.type = KEYEVENT_KEYUP;
	Event.windows_key_code = NativeKeyCode;
	Event.native_key_code = NativeKeyCode;
	Event.modifiers = static_cast<uint32_t>(Modifiers);
	Browser->GetHost()->SendKeyEvent(Event);
}

void BrowserEngine::ForwardKeyChar(uint16_t CharCode, uint32_t Modifiers)
{
	if (!Browser)
	{
		return;
	}

	CefKeyEvent Event = {};
	Event.type = KEYEVENT_CHAR;
	Event.windows_key_code = static_cast<int>(CharCode);
	Event.native_key_code = static_cast<int>(CharCode);
	Event.character = static_cast<char16_t>(CharCode);
	Event.unmodified_character = static_cast<char16_t>(CharCode);
	Event.modifiers = static_cast<uint32_t>(Modifiers);
	Browser->GetHost()->SendKeyEvent(Event);
}

void BrowserEngine::SendFocus(bool bFocused)
{
	// 对应 UE 侧 FImpl::SendFocus 的 CEF 部分（IME 激活/失活在 UE 层处理）
	if (Browser)
	{
		Browser->GetHost()->SetFocus(bFocused);
	}
}

void BrowserEngine::SendTouchEvent(int X, int Y, int Id, float Pressure, int Type, uint32_t Modifiers)
{
	if (!Browser)
	{
		return;
	}

	CefTouchEvent Event = {};
	Event.id = Id;
	Event.x = static_cast<float>(X);
	Event.y = static_cast<float>(Y);
	Event.radius_x = 1.0f;
	Event.radius_y = 1.0f;
	Event.rotation_angle = 0.0f;
	Event.pressure = std::max(0.0f, std::min(1.0f, Pressure));
	Event.type = static_cast<cef_touch_event_type_t>(Type);
	Event.modifiers = static_cast<uint32_t>(Modifiers);
	Event.pointer_type = CEF_POINTER_TYPE_TOUCH;
	Browser->GetHost()->SendTouchEvent(Event);
}

int BrowserEngine::GetCursorType() const
{
	return CurrentCursorType.load();
}

void BrowserEngine::SetHidden(bool bHidden)
{
	// 对应 UE 侧 FImpl::SetHidden
	if (Browser)
	{
		Browser->GetHost()->WasHidden(bHidden);
	}
}

void BrowserEngine::ImeSetComposition(const char* Text)
{
	if (!Browser)
	{
		return;
	}
	// 与 UE 侧 FImpl::ImeSetComposition 一致：UTF-8 → CefString（CEF 内部为 UTF-16）
	const CefString CefText(Text ? Text : "");
	const size_t TextLength = Text ? strlen(Text) : 0;
	Browser->GetHost()->ImeSetComposition(
		CefText,
		{},
		CefRange(UINT32_MAX, UINT32_MAX),
		CefRange(0, static_cast<int>(TextLength)));
}

void BrowserEngine::ImeCancelComposition()
{
	if (Browser)
	{
		Browser->GetHost()->ImeCancelComposition();
	}
}

void BrowserEngine::SendExternalBeginFrame()
{
	if (Browser)
	{
		Browser->GetHost()->SendExternalBeginFrame();
	}
}

bool BrowserEngine::ConsumeCpuFrame(std::vector<uint8_t>& OutFrame, int& OutWidth, int& OutHeight,
	std::vector<WNBRect>& OutDirtyRects)
{
	// 低频周期授权重检（过期/时间篡改），30 秒一次，开销可忽略
	const double NowSeconds = std::chrono::duration<double>(
		std::chrono::steady_clock::now().time_since_epoch()).count();
	if (NowSeconds - LastLicenseRecheckSeconds >= 30.0)
	{
		LastLicenseRecheckSeconds = NowSeconds;
		LicensePeriodicCheck();
	}

	std::lock_guard<std::mutex> Lock(FrameLock);
	if (!bHasPendingFrame || PendingFrame.empty())
	{
		return false;
	}
	OutFrame = std::move(PendingFrame);
	OutWidth = PendingWidth;
	OutHeight = PendingHeight;
	OutDirtyRects = std::move(PendingDirtyRects);
	PendingWidth = 0;
	PendingHeight = 0;
	bHasPendingFrame = false;
	return true;
}

int BrowserEngine::DrainQueuedMessages(int MaxMessages,
	std::vector<std::pair<std::string, std::string>>& OutMessages)
{
	MaxMessages = std::max(1, MaxMessages);
	std::lock_guard<std::mutex> Lock(MessageQueueLock);
	if (bClosing.load() || PendingMessages.empty())
	{
		return 0;
	}

	const int32_t AvailableMessages = static_cast<int32_t>(PendingMessages.size()) - PendingMessageReadIndex;
	const int32_t DispatchCount = std::min(MaxMessages, AvailableMessages);
	if (DispatchCount <= 0)
	{
		return 0;
	}

	OutMessages.reserve(OutMessages.size() + DispatchCount);
	for (int32_t Index = 0; Index < DispatchCount; ++Index)
	{
		const int32_t MessageIndex = PendingMessageReadIndex + Index;
		OutMessages.emplace_back(
			std::move(PendingMessages[MessageIndex].FunctionName),
			std::move(PendingMessages[MessageIndex].MessageBody));
	}
	PendingMessageReadIndex += DispatchCount;
	if (PendingMessageReadIndex >= static_cast<int32_t>(PendingMessages.size()))
	{
		PendingMessages.clear();
		PendingMessageReadIndex = 0;
	}
	else if (PendingMessageReadIndex > 4096 && PendingMessageReadIndex * 2 > static_cast<int32_t>(PendingMessages.size()))
	{
		PendingMessages.erase(PendingMessages.begin(), PendingMessages.begin() + PendingMessageReadIndex);
		PendingMessageReadIndex = 0;
	}
	return DispatchCount;
}

// ============================================================
// WNB* 全局 API（UE 层薄封装入口）
// ============================================================

struct WNBBrowserImpl
{
	CefRefPtr<BrowserEngine> Engine;
};

WNBBrowserHandle WNBCreateBrowser(const WNBBrowserCreateParams& Params, const WNBBrowserCallbacks& Cbs)
{
	CefRefPtr<BrowserEngine> Engine = new BrowserEngine(Params, Cbs);
	if (!Engine->CreateBrowser())
	{
		return WNB_INVALID_BROWSER;
	}
	WNBBrowserImpl* Impl = new WNBBrowserImpl;
	Impl->Engine = Engine;
	return Impl;
}

void WNBDestroyBrowser(WNBBrowserHandle H)
{
	if (!H)
	{
		return;
	}
	H->Engine->Close();
	delete H;
}

bool WNBIsValid(WNBBrowserHandle H)
{
	return H != nullptr && H->Engine && H->Engine->IsValid();
}

void WNBLoadURL(WNBBrowserHandle H, const char* URL)
{
	if (H)
	{
		H->Engine->LoadURL(URL);
	}
}

void WNBGoBack(WNBBrowserHandle H)
{
	if (H)
	{
		H->Engine->GoBack();
	}
}

void WNBGoForward(WNBBrowserHandle H)
{
	if (H)
	{
		H->Engine->GoForward();
	}
}

void WNBReload(WNBBrowserHandle H, bool bIgnoreCache)
{
	if (H)
	{
		H->Engine->Reload(bIgnoreCache);
	}
}

const char* WNBGetCurrentURL(WNBBrowserHandle H)
{
	if (!H)
	{
		return "";
	}
	return H->Engine->GetCurrentURL();
}

void WNBExecuteJavaScript(WNBBrowserHandle H, const char* Script)
{
	if (H)
	{
		H->Engine->ExecuteJavaScript(Script);
	}
}

void WNBSendMessageToJavaScript(WNBBrowserHandle H, const char* FunctionName, const char* MessageBody)
{
	if (H)
	{
		H->Engine->SendMessageToJavaScript(FunctionName, MessageBody);
	}
}

void WNBFlushMessagesToJS(WNBBrowserHandle H)
{
	if (H)
	{
		H->Engine->FlushMessagesToJS();
	}
}

void WNBShowDevTools(WNBBrowserHandle H)
{
	if (H)
	{
		H->Engine->ShowDevTools();
	}
}

void WNBCloseDevTools(WNBBrowserHandle H)
{
	if (H)
	{
		H->Engine->CloseDevTools();
	}
}

void WNBToggleDevTools(WNBBrowserHandle H)
{
	if (H)
	{
		H->Engine->ToggleDevTools();
	}
}

void WNBSetViewSize(WNBBrowserHandle H, int Width, int Height)
{
	if (H)
	{
		H->Engine->SetViewSize(Width, Height);
	}
}

void WNBSetWindowlessRenderingSuspended(WNBBrowserHandle H, bool bSuspended)
{
	if (H)
	{
		H->Engine->SetWindowlessRenderingSuspended(bSuspended);
	}
}

void WNBRequestCpuRenderingFallback(WNBBrowserHandle H)
{
	if (H)
	{
		H->Engine->RequestCpuRenderingFallback();
	}
}

void WNBForwardMouseMove(WNBBrowserHandle H, int X, int Y, uint32_t Modifiers, bool bLeaving)
{
	if (H)
	{
		H->Engine->ForwardMouseMove(X, Y, Modifiers, bLeaving);
	}
}

void WNBForwardMouseButton(WNBBrowserHandle H, int X, int Y, int Button, bool bMouseUp, int ClickCount, uint32_t Modifiers)
{
	if (H)
	{
		H->Engine->ForwardMouseButton(X, Y, Button, bMouseUp, ClickCount, Modifiers);
	}
}

void WNBForwardMouseWheel(WNBBrowserHandle H, int X, int Y, float DeltaX, float DeltaY, uint32_t Modifiers)
{
	if (H)
	{
		H->Engine->ForwardMouseWheel(X, Y, DeltaX, DeltaY, Modifiers);
	}
}

void WNBForwardKeyDown(WNBBrowserHandle H, int NativeKeyCode, const char* Key, uint32_t Modifiers, bool bSystemKey, uint16_t CharCode)
{
	if (H)
	{
		H->Engine->ForwardKeyDown(NativeKeyCode, Key, Modifiers, bSystemKey, CharCode);
	}
}

void WNBForwardKeyUp(WNBBrowserHandle H, int NativeKeyCode, const char* Key, uint32_t Modifiers)
{
	if (H)
	{
		H->Engine->ForwardKeyUp(NativeKeyCode, Key, Modifiers);
	}
}

void WNBForwardKeyChar(WNBBrowserHandle H, uint16_t CharCode, uint32_t Modifiers)
{
	if (H)
	{
		H->Engine->ForwardKeyChar(CharCode, Modifiers);
	}
}

void WNBSendFocus(WNBBrowserHandle H, bool bFocused)
{
	if (H)
	{
		H->Engine->SendFocus(bFocused);
	}
}

void WNBSendTouchEvent(WNBBrowserHandle H, int X, int Y, int Id, float Pressure, int Type, uint32_t Modifiers)
{
	if (H)
	{
		H->Engine->SendTouchEvent(X, Y, Id, Pressure, Type, Modifiers);
	}
}

int WNBGetCursorType(WNBBrowserHandle H)
{
	return H ? H->Engine->GetCursorType() : 0;
}

void WNBSetHidden(WNBBrowserHandle H, bool bHidden)
{
	if (H)
	{
		H->Engine->SetHidden(bHidden);
	}
}

void WNBImeSetComposition(WNBBrowserHandle H, const char* Text)
{
	if (H)
	{
		H->Engine->ImeSetComposition(Text);
	}
}

void WNBImeCancelComposition(WNBBrowserHandle H)
{
	if (H)
	{
		H->Engine->ImeCancelComposition();
	}
}

void WNBSendExternalBeginFrame(WNBBrowserHandle H)
{
	if (H)
	{
		H->Engine->SendExternalBeginFrame();
	}
}

void WNBDragTargetDragEnter(WNBBrowserHandle H, int X, int Y, uint32_t Modifiers)
{
	if (H)
	{
		H->Engine->DragTargetDragEnter(X, Y, Modifiers);
	}
}

void WNBDragTargetDragOver(WNBBrowserHandle H, int X, int Y, uint32_t Modifiers)
{
	if (H)
	{
		H->Engine->DragTargetDragOver(X, Y, Modifiers);
	}
}

void WNBDragTargetDragLeave(WNBBrowserHandle H)
{
	if (H)
	{
		H->Engine->DragTargetDragLeave();
	}
}

void WNBDragTargetDrop(WNBBrowserHandle H, int X, int Y, uint32_t Modifiers)
{
	if (H)
	{
		H->Engine->DragTargetDrop(X, Y, Modifiers);
	}
}

void WNBDragSourceEndedAt(WNBBrowserHandle H, int X, int Y, int Operation)
{
	if (H)
	{
		H->Engine->DragSourceEndedAt(X, Y, Operation);
	}
}

void WNBDragSourceSystemDragEnded(WNBBrowserHandle H)
{
	if (H)
	{
		H->Engine->DragSourceSystemDragEnded();
	}
}

void WNBSetLastMousePosition(WNBBrowserHandle H, int X, int Y)
{
	if (H)
	{
		H->Engine->SetLastMousePosition(X, Y);
	}
}

bool WNBConsumeCpuFrame(WNBBrowserHandle H, std::vector<uint8_t>& OutFrame,
	int& OutWidth, int& OutHeight, std::vector<WNBRect>& OutDirtyRects)
{
	if (!H)
	{
		return false;
	}
	return H->Engine->ConsumeCpuFrame(OutFrame, OutWidth, OutHeight, OutDirtyRects);
}

int WNBDrainQueuedMessages(WNBBrowserHandle H, int MaxMessages,
	std::vector<std::pair<std::string, std::string>>& OutMessages)
{
	if (!H)
	{
		return 0;
	}
	return H->Engine->DrainQueuedMessages(MaxMessages, OutMessages);
}

int WNBGetIdentifier(WNBBrowserHandle H)
{
	if (!H)
	{
		return -1;
	}
	return H->Engine->GetIdentifier();
}

int WNBRequestCloseAllBrowsers()
{
	std::vector<CefRefPtr<CefBrowser>> Browsers;
	{
		std::lock_guard<std::mutex> Lock(GTrackedCefBrowsersLock);
		GClosingAllCefBrowsers = true;
		Browsers = GTrackedCefBrowsers;
	}
	for (const CefRefPtr<CefBrowser>& Browser : Browsers)
	{
		if (Browser && Browser->IsValid())
		{
			Browser->GetHost()->CloseBrowser(true);
		}
	}
	return static_cast<int>(Browsers.size());
}

int WNBGetTrackedBrowserCount()
{
	std::lock_guard<std::mutex> Lock(GTrackedCefBrowsersLock);
	return static_cast<int>(GTrackedCefBrowsers.size());
}

void WNBClearTrackedBrowsersForShutdown()
{
	std::lock_guard<std::mutex> Lock(GTrackedCefBrowsersLock);
	GTrackedCefBrowsers.clear();
}

// ---- 文件对话框结果回传（UE 层弹完对话框后调用，任意线程安全）----
void WNBFileDialogComplete(uint64_t RequestId, const std::vector<std::string>& Files, bool bSuccess)
{
	// 投递回 CEF UI 线程执行 Callback->Continue/Cancel。
	// UE 层可能在 CEF UI 线程被回调后（FTSTicker GameThread）调用本函数，
	// 不能直接操作 Callback，必须经 CefTask 跨线程。
	if (!CefCurrentlyOn(TID_UI))
	{
		CefPostTask(TID_UI, new WNBFileDialogCompletionTask(RequestId, Files, bSuccess));
	}
	else
	{
		WNBFileDialogCompletionTask(RequestId, Files, bSuccess).Execute();
	}
}

} // namespace wnb
