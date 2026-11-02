// Copyright (c) 2026 StarTechnology. All rights reserved.
//
// 浏览器引擎（CEF 集成）—— 零 UE 依赖。
// 从 UE 侧 SWebNativeBrowser.cpp 的 FImpl 逐步移植，行为保持一致。
// UE 侧专属职责（IME Slate 系统、DevTools 窗口、下载 UI、纹理上传）通过
// WNBBrowserCallbacks 回调给 UE 层。

#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "include/cef_client.h"
#include "include/cef_context_menu_handler.h"
#include "include/cef_dialog_handler.h"
#include "include/cef_display_handler.h"
#include "include/cef_download_handler.h"
#include "include/cef_drag_handler.h"
#include "include/cef_jsdialog_handler.h"
#include "include/cef_life_span_handler.h"
#include "include/cef_load_handler.h"
#include "include/cef_permission_handler.h"
#include "include/cef_render_handler.h"
#include "include/cef_shared_process_message_builder.h"
#include "include/cef_task.h"

#include "WNBEngine.h"

namespace wnb
{

class BrowserEngine;

// 单进程模式（Linux --single-process）下 V8 flush 处理器按浏览器标识
// 直接路由到对应 BrowserEngine，绕过不可用的 Mojo IPC。
// 由 OnAfterCreated/OnBeforeClose 维护，仅同进程内有效。
void RegisterEngineByBrowserId(int32_t BrowserId, BrowserEngine* Engine);
BrowserEngine* FindEngineByBrowserId(int32_t BrowserId);
void UnregisterEngineByBrowserId(int32_t BrowserId);

// 待分发消息（JS -> UE）
struct PendingMessage
{
	std::string FunctionName;
	std::string MessageBody;
};

class BrowserEngine
	: public CefClient
	, public CefRenderHandler
	, public CefLifeSpanHandler
	, public CefLoadHandler
	, public CefDisplayHandler
	, public CefDragHandler
	, public CefContextMenuHandler
	, public CefPermissionHandler
	, public CefDialogHandler
	, public CefDownloadHandler
	, public CefJSDialogHandler
{
public:
	BrowserEngine(const WNBBrowserCreateParams& Params, const WNBBrowserCallbacks& Callbacks);
	~BrowserEngine();

	// ---- CefClient ----
	virtual CefRefPtr<CefRenderHandler> GetRenderHandler() override { return this; }
	virtual CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
	virtual CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
	virtual CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
	virtual CefRefPtr<CefDragHandler> GetDragHandler() override { return this; }
	virtual CefRefPtr<CefContextMenuHandler> GetContextMenuHandler() override { return this; }
	virtual CefRefPtr<CefPermissionHandler> GetPermissionHandler() override { return this; }
	virtual CefRefPtr<CefDialogHandler> GetDialogHandler() override { return this; }
	virtual CefRefPtr<CefDownloadHandler> GetDownloadHandler() override { return this; }
	virtual CefRefPtr<CefJSDialogHandler> GetJSDialogHandler() override { return this; }

	// ---- 引擎 API（由 WNBCreateBrowser 等入口调用）----
	// 创建 CEF 浏览器（异步）。对应 UE 侧 FImpl::CreateBrowser 的 CEF 部分。
	bool CreateBrowser();
	void LoadURL(const char* URL);
	void GoBack();
	void GoForward();
	void Reload(bool bIgnoreCache);
	void ExecuteJavaScript(const char* Script);
	void SendMessageToJavaScript(const char* FunctionName, const char* MessageBody);
	void FlushMessagesToJS();
	// 注入 JS->UE 消息（注册了 Cbs.OnMessage 时直接回调分发，否则入队）。
	// 单进程模式下由渲染进程处理器（wnb_renderer.cpp）直接调用。
	void EnqueueMessage(std::string FunctionName, std::string MessageBody);
	void ShowDevTools();
	void CloseDevTools();
	void ToggleDevTools();
	void SetViewSize(int Width, int Height);
	void SetWindowlessRenderingSuspended(bool bSuspended);
	void RequestCpuRenderingFallback();
	const char* GetCurrentURL();

	// ---- 输入（由 UE 层转发）----
	void ForwardMouseMove(int X, int Y, uint32_t Modifiers, bool bLeaving);
	void ForwardMouseButton(int X, int Y, int Button, bool bMouseUp, int ClickCount, uint32_t Modifiers);
	void ForwardMouseWheel(int X, int Y, float DeltaX, float DeltaY, uint32_t Modifiers);
	void ForwardKeyDown(int NativeKeyCode, const char* Key, uint32_t Modifiers, bool bSystemKey, uint16_t CharCode);
	void ForwardKeyUp(int NativeKeyCode, const char* Key, uint32_t Modifiers);
	void ForwardKeyChar(uint16_t CharCode, uint32_t Modifiers);

	// ---- 焦点/触摸/光标/隐藏（UE 层 Slate 事件转发）----
	void SendFocus(bool bFocused);
	void SendTouchEvent(int X, int Y, int Id, float Pressure, int Type, uint32_t Modifiers);
	int GetCursorType() const;
	void SetHidden(bool bHidden);

	// ---- IME（UE 层 Slate IME 上下文 → CEF）----
	void ImeSetComposition(const char* Text);
	void ImeCancelComposition();
	void SendExternalBeginFrame();

	// ---- 帧/消息消费（游戏线程轮询）----
	bool ConsumeCpuFrame(std::vector<uint8_t>& OutFrame, int& OutWidth, int& OutHeight,
		std::vector<WNBRect>& OutDirtyRects);
	// 提取鼠标穿透 alpha 掩码（基于 popup 合成后、水印前的原始帧，不受水印影响）。
	// BlockSize 1-16；DirtyRects 为空 → 全量重建。命中检测用。
	bool ExtractHitTestAlpha(int BlockSize, std::vector<uint8_t>& OutMask,
		int& OutWidth, int& OutHeight, const std::vector<WNBRect>& DirtyRects);
	int DrainQueuedMessages(int MaxMessages,
		std::vector<std::pair<std::string, std::string>>& OutMessages);

	// 生命周期（CloseBrowser）
	void RequestClose();
	// 对应 UE 侧 FImpl::Close：标记关闭 + 通知 CEF UI 线程关闭浏览器
	void Close();

	// ---- 拖拽目标/源操作（UE 层 Slate 拖拽会话期间调用）----
	// 对应 UE 侧 FImpl::FinishDragging 的 CEF 侧调用
	void DragTargetDrop(int X, int Y, uint32_t Modifiers);
	void DragTargetDragEnter(int X, int Y, uint32_t Modifiers);
	void DragTargetDragOver(int X, int Y, uint32_t Modifiers);
	void DragTargetDragLeave();
	void DragSourceEndedAt(int X, int Y, int Operation);
	void DragSourceSystemDragEnded();
	// 记录鼠标位置（UE 层 Slate 转发）
	void SetLastMousePosition(int X, int Y);

	// ---- 窗口渲染状态（CEF UI 线程应用；SetWindowlessRenderingSuspended 使用）----
	void ApplyWindowlessRenderingStateOnCefUI(uint64_t RequestSerial);

	int GetIdentifier() const { return bBrowserCreated ? Browser->GetIdentifier() : -1; }

	// ---- 状态查询（供 UE 层/回调）----
	bool IsValid() const { return bBrowserCreated; }
	bool ShouldDropPaintCallbacks() const;

private:
	// ---- CefDialogHandler ----
	virtual bool OnFileDialog(CefRefPtr<CefBrowser> InBrowser, FileDialogMode Mode,
		const CefString& Title, const CefString& DefaultFilePath,
		const std::vector<CefString>& AcceptFilters,
		const std::vector<CefString>& AcceptExtensions,
		const std::vector<CefString>& AcceptDescriptions,
		CefRefPtr<CefFileDialogCallback> Callback) override;

	// ---- CefJSDialogHandler ----
	virtual bool OnJSDialog(CefRefPtr<CefBrowser> InBrowser, const CefString& OriginUrl,
		JSDialogType DialogType, const CefString& MessageText, const CefString& DefaultPromptText,
		CefRefPtr<CefJSDialogCallback> Callback, bool& SuppressMessage) override;
	virtual void OnResetDialogState(CefRefPtr<CefBrowser> InBrowser) override {}
	virtual void OnDialogClosed(CefRefPtr<CefBrowser> InBrowser) override {}

	// ---- CefDownloadHandler ----
	virtual bool CanDownload(CefRefPtr<CefBrowser> InBrowser, const CefString& Url,
		const CefString& RequestMethod) override;
	virtual bool OnBeforeDownload(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefDownloadItem> DownloadItem,
		const CefString& SuggestedName, CefRefPtr<CefBeforeDownloadCallback> Callback) override;
	virtual void OnDownloadUpdated(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefDownloadItem> DownloadItem,
		CefRefPtr<CefDownloadItemCallback> Callback) override;

	// ---- CefContextMenuHandler ----
	virtual void OnBeforeContextMenu(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefFrame> Frame,
		CefRefPtr<CefContextMenuParams> Params, CefRefPtr<CefMenuModel> Model) override;
	virtual bool RunContextMenu(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefFrame> Frame,
		CefRefPtr<CefContextMenuParams> Params, CefRefPtr<CefMenuModel> Model,
		CefRefPtr<CefRunContextMenuCallback> Callback) override;

	// ---- CefPermissionHandler ----
	virtual bool OnRequestMediaAccessPermission(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefFrame> Frame,
		const CefString& RequestingOrigin, uint32_t RequestedPermissions,
		CefRefPtr<CefMediaAccessCallback> Callback) override;
	virtual bool OnShowPermissionPrompt(CefRefPtr<CefBrowser> InBrowser, uint64_t PromptId,
		const CefString& RequestingOrigin, uint32_t RequestedPermissions,
		CefRefPtr<CefPermissionPromptCallback> Callback) override;
	virtual void OnDismissPermissionPrompt(CefRefPtr<CefBrowser> InBrowser, uint64_t PromptId,
		cef_permission_request_result_t Result) override;

	// ---- CefLifeSpanHandler ----
	virtual void OnAfterCreated(CefRefPtr<CefBrowser> InBrowser) override;
	virtual void OnBeforeClose(CefRefPtr<CefBrowser> InBrowser) override;
	virtual bool OnBeforePopup(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefFrame> Frame,
		int PopupId, const CefString& TargetURL, const CefString& TargetFrameName,
		WindowOpenDisposition TargetDisposition, bool bUserGesture,
		const CefPopupFeatures& PopupFeatures, CefWindowInfo& WindowInfo,
		CefRefPtr<CefClient>& Client, CefBrowserSettings& Settings,
		CefRefPtr<CefDictionaryValue>& ExtraInfo, bool* bNoJavascriptAccess) override;
	virtual bool DoClose(CefRefPtr<CefBrowser> InBrowser) override;

	// ---- CefLoadHandler ----
	virtual void OnLoadingStateChange(CefRefPtr<CefBrowser> InBrowser, bool bIsLoading,
		bool bCanGoBack, bool bCanGoForward) override;
	virtual void OnAddressChange(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefFrame> Frame,
		const CefString& URL) override;
	virtual void OnLoadEnd(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefFrame> Frame,
		int HttpStatusCode) override;
	virtual bool OnProcessMessageReceived(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefFrame> Frame,
		CefProcessId SourceProcess, CefRefPtr<CefProcessMessage> Message) override;

	// ---- CefRenderHandler ----
	virtual void GetViewRect(CefRefPtr<CefBrowser> InBrowser, CefRect& Rect) override;
	virtual void OnPopupShow(CefRefPtr<CefBrowser> InBrowser, bool bShow) override;
	virtual void OnPopupSize(CefRefPtr<CefBrowser> InBrowser, const CefRect& Rect) override;
	virtual void OnPaint(CefRefPtr<CefBrowser> InBrowser, PaintElementType Type,
		const RectList& DirtyRects, const void* Buffer, int Width, int Height) override;
	virtual void OnAcceleratedPaint(CefRefPtr<CefBrowser> InBrowser, PaintElementType Type,
		const RectList& DirtyRects, const CefAcceleratedPaintInfo& Info) override;
	virtual void OnImeCompositionRangeChanged(CefRefPtr<CefBrowser> InBrowser, const CefRange& SelectedRange,
		const RectList& CharacterBounds) override;
	virtual void OnTextSelectionChanged(CefRefPtr<CefBrowser> InBrowser, const CefString& SelectedText,
		const CefRange& SelectedRange) override;
	// CEF 138: StartDragging/UpdateDragCursor 属于 CefRenderHandler
	virtual bool StartDragging(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefDragData> DragData,
		CefRenderHandler::DragOperationsMask AllowedOps, int X, int Y) override;
	virtual void UpdateDragCursor(CefRefPtr<CefBrowser> InBrowser,
		CefRenderHandler::DragOperation Operation) override;

	// ---- CefDragHandler ----
	virtual bool OnDragEnter(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefDragData> DragData,
		CefDragHandler::DragOperationsMask Mask) override;
	virtual void OnDraggableRegionsChanged(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefFrame> Frame,
		const std::vector<CefDraggableRegion>& Regions) override;

	// ---- CefDisplayHandler ----
	virtual bool OnCursorChange(CefRefPtr<CefBrowser> InBrowser, CefCursorHandle InCursorHandle,
		cef_cursor_type_t Type, const CefCursorInfo& CustomCursorInfo) override;

	// ---- 帧处理（CEF 回调线程）----
	// 与 UE 侧 FImpl::QueueCompositedCpuFrameLocked 语义一致（锁内调用）
	void QueueCompositedCpuFrameLocked(const std::vector<WNBRect>& NewDirtyRects, bool bForceFullUpload);
	void CompositeCpuPopupLocked(std::vector<uint8_t>& InOutFrame) const;

	// ---- 消息处理辅助（与 UE 侧 FImpl 逐行一致）----
	bool HandleSharedBatchMessage(CefRefPtr<CefProcessMessage> Message);
	void SendMessageToJavaScriptBatch(const CefRefPtr<CefFrame>& MainFrame,
		const std::vector<std::pair<std::string, std::string>>& Messages);
	void SetCurrentPageURL(const std::string& URL);
	std::string GetCurrentPageURLSnapshot() const;
	void Resize(int Width, int Height);

	// ---- 拖拽源取消（对应 UE 侧 FImpl::CancelDragging 的 CEF 侧职责）----
	void CancelDragging();

	// ---- 状态 ----
	WNBBrowserCallbacks Cbs;

	mutable std::mutex OwnerLock;
	mutable std::mutex RenderingStateLock;

	std::atomic<bool> bClosing{ false };
	std::atomic<bool> bBrowserCreated{ false };
	std::string InitialURL;
	std::string CurrentPageURL;
	WNBSize ViewSize;
	int FrameRate = 60;
	std::atomic<int32_t> DesiredWindowlessFrameRate{ 30 };
	std::atomic<bool> bDesiredPaintSuspended{ false };
	std::atomic<uint64_t> RenderingStateSerial{ 1 };
	CefRefPtr<CefBrowser> Browser;
	bool bWantsAcceleratedPaint = true;
	bool bAllowCpuRenderFallback = true;
	bool bTransparentBackground = true;
	int32_t MessageDispatchBudgetPerFrame = 5000;
	bool bAcceleratedPaintEnabled = false;
	bool bShowPerformanceMonitor = false;
	bool bShowDownloadNotification = true;

	// GPU accelerated paint 健壮性（与 UE 侧一致）：连续 3 次真正失败才降级，
	// 避免起动期/尺寸切换的瞬时失败导致整机切到 CPU 后不再回切。
	static constexpr int32_t kAcceleratedPaintFailFallbackThreshold = 3;
	int32_t AcceleratedPaintConsecutiveFailCount = 0;
	bool bLoggedAcceleratedPaintFailure = false;
	bool bAccelPaintEverSucceeded = false;
	int32_t AcceleratedPaintFrameCount = 0;
	double LastAcceleratedPaintLogSeconds = 0.0;

	// 消息队列（JS -> UE 待分发）
	std::mutex MessageQueueLock;
	std::vector<PendingMessage> PendingMessages;
	int32_t PendingMessageReadIndex = 0;
	mutable std::mutex URLLock;

	// 出站消息批处理（UE -> JS）
	std::mutex OutgoingMessageLock;
	std::vector<std::pair<std::string, std::string>> OutgoingMessages;

	// 帧数据
	std::mutex FrameLock;
	std::vector<uint8_t> PendingFrame;
	std::vector<WNBRect> PendingDirtyRects;
	int32_t PendingWidth = 0;
	int32_t PendingHeight = 0;
	std::vector<uint8_t> CpuViewFrame;
	int32_t CpuViewWidth = 0;
	int32_t CpuViewHeight = 0;
	std::vector<uint8_t> CpuPopupFrame;
	int32_t CpuPopupWidth = 0;
	int32_t CpuPopupHeight = 0;
	CefRect CpuPopupRect = CefRect(0, 0, 0, 0);
	bool bCpuPopupVisible = false;
	bool bHasPendingFrame = false;
	bool bEverPainted = false;

	// 周期授权重检节流（秒）
	double LastLicenseRecheckSeconds = 0.0;

	// 下载状态（与 UE 侧一致：OnBeforeDownload 之前不显示进度）
	std::vector<int32_t> DownloadIdsBeforeDownloadHandled;
	std::map<uint32_t, int32_t> DownloadLastPercentMap;

	// CEF performance monitor FPS tracking（UE 层 overlay 只读；库内计数）
	double PerfMonitorLastLogTime = 0.0;
	int32_t PerfMonitorFrameCount = 0;

	// 拖拽状态（拖拽源会话由 UE 层 Slate 处理；库内记录 CEF 侧状态）
	std::mutex DragStateLock;
	std::vector<CefDraggableRegion> DraggableRegions;
	std::atomic<int32_t> CurrentCursorType{ static_cast<int32_t>(CT_POINTER) };
	bool bDragSourceActive = false;
	CefRefPtr<CefDragData> ActiveDragData;
	CefRenderHandler::DragOperationsMask ActiveDragAllowedOps = DRAG_OPERATION_NONE;
	CefRenderHandler::DragOperation ActiveDragOperation = DRAG_OPERATION_NONE;
	bool bDragTargetEntered = false;
	bool bDropPending = false;
	uint64_t DragCursorUpdateSerial = 0;
	int32_t LastMouseX = 0;
	int32_t LastMouseY = 0;

	IMPLEMENT_REFCOUNTING(BrowserEngine);
};

} // namespace wnb
