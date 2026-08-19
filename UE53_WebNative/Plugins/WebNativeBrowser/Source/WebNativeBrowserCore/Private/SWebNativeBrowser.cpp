// Copyright (c) 2026 StarTechnology. All rights reserved.

#include "SWebNativeBrowser.h"
#include "WebNativeVersionCompatibility.h"
#include "LicenseManager.h"

#include "RHI.h"
#include "RHICommandList.h"
#include "DynamicRHI.h"
#include "RenderingThread.h"

#include "Async/Async.h"
#include "Containers/Ticker.h"
#include "WebNativeBrowserCoreModule.h"
#include "WebNativeLog.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Components/PrimitiveComponent.h"
#include "Components/WidgetComponent.h"
#include "Layout/WidgetPath.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Framework/Application/IInputProcessor.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Application/SlateUser.h"
#include "GenericPlatform/GenericPlatformInput.h"
#include "Misc/ScopeExit.h"
#include "GenericPlatform/ITextInputMethodSystem.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "HttpModule.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"
#include "HAL/PlatformMemory.h"
#include "HAL/PlatformTime.h"
#include "InputCoreTypes.h"
#include "Fonts/SlateFontInfo.h"
#include "Rendering/DrawElements.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Styling/CoreStyle.h"
#include "Slate/SlateTextures.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SViewport.h"
#include "Widgets/SWindow.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/SOverlay.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SBorder.h"
#if PLATFORM_LINUX && WITH_WEBNATIVE_FILE_DIALOG
#include "IWebNativeBrowserFileDialog.h"
#endif
#include "Framework/Application/SlateApplication.h"
#include "Misc/MessageDialog.h"
#include "Modules/ModuleManager.h"

#if PLATFORM_LINUX
#include <unistd.h>  // dup(), close()
#endif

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
#include "cef_browser.h"
#include "cef_client.h"
#include "cef_context_menu_handler.h"
#include "cef_display_handler.h"
#include "cef_drag_handler.h"
#include "cef_dialog_handler.h"
#include "cef_download_handler.h"
#include "cef_life_span_handler.h"
#include "cef_load_handler.h"
#include "cef_permission_handler.h"
#include "cef_task.h"
#include "cef_process_message.h"
#include "cef_shared_process_message_builder.h"
#include "cef_render_handler.h"
#include "cef_values.h"
THIRD_PARTY_INCLUDES_END
#ifdef UpdateResource
#undef UpdateResource
#endif
#endif

#include "WebNativeBrowserRHIHelper.h"

#if WITH_WN
// Track the actual CEF browser lifetime instead of only the Slate widget
// lifetime. CloseBrowser() is asynchronous, and CefShutdown() must not run
// until every browser has completed OnBeforeClose().
static TMap<int32, CefRefPtr<CefBrowser>> GTrackedCefBrowsers;
static FCriticalSection GTrackedCefBrowsersLock;
static bool GClosingAllCefBrowsers = false;

static void TrackCefBrowser(const CefRefPtr<CefBrowser>& Browser)
{
	if (!Browser)
	{
		return;
	}

	bool bCloseImmediately = false;
	{
		FScopeLock Lock(&GTrackedCefBrowsersLock);
		GTrackedCefBrowsers.Add(Browser->GetIdentifier(), Browser);
		bCloseImmediately = GClosingAllCefBrowsers;
	}

	// A CreateBrowser request may complete asynchronously after UE has already
	// started its exit sequence. Close such a late browser immediately so it
	// cannot keep CefShutdown waiting.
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

	FScopeLock Lock(&GTrackedCefBrowsersLock);
	GTrackedCefBrowsers.Remove(Browser->GetIdentifier());
}
#endif

#if PLATFORM_LINUX
// ---- In-process message bridge (single-process mode) ----
// Defined OUTSIDE the anonymous namespace so they have external linkage
// and can be called from WebNativeBrowserModule.cpp via WNBMessageBridge.h.

using WNBImplHandle = void*;

static TMap<int32, WNBImplHandle> GBrowserToImplMap;
static FCriticalSection GBrowserToImplMapLock;

void WNBRegisterBrowserImpl(int32 BrowserIdentifier, WNBImplHandle Impl)
{
	FScopeLock Lock(&GBrowserToImplMapLock);
	GBrowserToImplMap.Add(BrowserIdentifier, Impl);
}

void WNBUnregisterBrowserImpl(int32 BrowserIdentifier)
{
	FScopeLock Lock(&GBrowserToImplMapLock);
	GBrowserToImplMap.Remove(BrowserIdentifier);
}

#endif // PLATFORM_LINUX

#if WITH_WN
namespace
{
constexpr char WNNativeMessageJsToUE[] = "WN::JS_TO_UE";
constexpr char WNNativeMessageJsToUEShared[] = "WN::JS_TO_UE_SHARED";
constexpr char WNNativeMessageUEToJs[] = "WN::UE_TO_JS";
constexpr char WNNativeMessageUEToJsBatch[] = "WN::UE_TO_JS_BATCH";
constexpr uint32 WNSharedBatchMagic = 0x42464346; // FACB
constexpr uint32 WNSharedBatchVersion = 1;
constexpr uint32 WNUEToJSBatchMagic = 0x4A534255; // UBJS
constexpr uint32 WNUEToJSBatchVersion = 1;
constexpr size_t WNUEToJSMaxBatchBytes = 64ull * 1024ull * 1024ull;
constexpr int32 WNUEToJSMaxBatchMessages = 20000;

static std::string WNBFStringToUtf8(const FString& Value)
{
	const FTCHARToUTF8 Converter(*Value, Value.Len());
	return std::string(Converter.Get(), static_cast<size_t>(Converter.Length()));
}

static FString WNBSerializeJsonObject(const TSharedRef<FJsonObject>& Object)
{
	FString Json;
	const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Json);
	FJsonSerializer::Serialize(Object, Writer);
	Writer->Close();
	return Json;
}

constexpr int32 FAMaxPartialUploadRects = 64;
constexpr double FAMaxPartialUploadAreaRatio = 0.65;
constexpr double FADragDropMinSettleSeconds = 1.0 / 120.0;
	constexpr double FADragDropCursorUpdateTimeoutSeconds = 1.0 / 30.0;
	constexpr int64 FAMaxDragImageBytes = 64ll * 1024ll * 1024ll;

#if PLATFORM_LINUX
// ---- In-process message bridge (single-process mode) ----
// Maps CefBrowser* to FImpl* so the V8 handler can directly enqueue
// JS->UE messages without going through SendProcessMessage (which is
// broken in single-process mode due to Mojo IPC not being established).

// Opaque handle to FImpl - matches WNBMessageBridge.h definition.
using WNBImplHandle = void*;

// Linux single-process helper: build JS dispatch script for UE->JS.
// Self-contained to avoid cross-translation-unit linkage issues with
// the anonymous-namespace version in WebNativeBrowserModule.cpp.
static std::string WNBMakeDispatchScriptLocal(const std::string& FunctionName, const std::string& MessageBody)
{
	auto JsonEscape = [](const std::string& S, std::string& Out)
	{
		Out += '"';
		for (char c : S)
		{
			switch (c)
			{
			case '"': Out += "\\\""; break;
			case '\\': Out += "\\\\"; break;
			case '\n': Out += "\\n"; break;
			case '\r': Out += "\\r"; break;
			case '\t': Out += "\\t"; break;
			default:
				if (static_cast<unsigned char>(c) < 0x20)
				{
					char Buf[8];
					snprintf(Buf, sizeof(Buf), "\\u%04x", c);
					Out += Buf;
				}
				else { Out += c; }
				break;
			}
		}
		Out += '"';
	};

	std::string Script;
	Script.reserve(FunctionName.size() + MessageBody.size() + 512);
	Script += "(() => { const payload = { functionName: ";
	JsonEscape(FunctionName, Script);
	Script += ", messageBody: ";
	JsonEscape(MessageBody, Script);
	Script += " }; if (window.WebNative && typeof window.WebNative.__receive === 'function') {";
	Script += " window.WebNative.__receive(payload); return; } })();";
	return Script;
}

constexpr size_t WNBLinuxUEToJSBatchChunkSize = 20000;
constexpr size_t WNBLinuxMaxBatchScriptBytes = 16ull * 1024ull * 1024ull;

static size_t WNBLinuxJsonQuoteSize(const std::string& Value)
{
	size_t Size = 2;
	for (const unsigned char Character : Value)
	{
		switch (Character)
		{
		case '\\':
		case '"':
		case '\b':
		case '\f':
		case '\n':
		case '\r':
		case '\t':
			Size += 2;
			break;
		default:
			Size += Character < 0x20 ? 6 : 1;
			break;
		}
	}
	return Size;
}

static void WNBLinuxJsonQuoteAppend(std::string& Out, const std::string& Value)
{
	static constexpr char Hex[] = "0123456789abcdef";
	Out.push_back('"');
	for (const unsigned char Character : Value)
	{
		switch (Character)
		{
		case '\\': Out += "\\\\"; break;
		case '"': Out += "\\\""; break;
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
			else
			{
				Out.push_back(static_cast<char>(Character));
			}
			break;
		}
	}
	Out.push_back('"');
}

static bool WNBBuildLinuxBatchScriptChunks(
	const TArray<TPair<FString, FString>>& Messages,
	std::vector<std::string>& OutChunks)
{
	OutChunks.clear();
	if (Messages.Num() == 0)
	{
		return true;
	}

	const size_t MessageCount = static_cast<size_t>(Messages.Num());
	const size_t NumChunks =
		(MessageCount + WNBLinuxUEToJSBatchChunkSize - 1) / WNBLinuxUEToJSBatchChunkSize;
	OutChunks.reserve(NumChunks);

	for (size_t ChunkIndex = 0; ChunkIndex < NumChunks; ++ChunkIndex)
	{
		const size_t Start = ChunkIndex * WNBLinuxUEToJSBatchChunkSize;
		const size_t End = (std::min)(Start + WNBLinuxUEToJSBatchChunkSize, MessageCount);

		std::vector<std::pair<std::string, std::string>> Utf8Messages;
		Utf8Messages.reserve(End - Start);
		size_t JsonEstimate = 2;

		for (size_t Index = Start; Index < End; ++Index)
		{
			const TPair<FString, FString>& Message = Messages[static_cast<int32>(Index)];
			std::string NameUtf8 = WNBFStringToUtf8(Message.Key);
			std::string BodyUtf8 = WNBFStringToUtf8(Message.Value);

			const size_t EntrySize =
				WNBLinuxJsonQuoteSize(NameUtf8) + WNBLinuxJsonQuoteSize(BodyUtf8) + 3;
			if (JsonEstimate > WNBLinuxMaxBatchScriptBytes
				|| EntrySize > WNBLinuxMaxBatchScriptBytes - JsonEstimate)
			{
				OutChunks.clear();
				return false;
			}

			JsonEstimate += EntrySize;
			Utf8Messages.emplace_back(std::move(NameUtf8), std::move(BodyUtf8));
		}

		std::string Json;
		Json.reserve(JsonEstimate);
		Json.push_back('[');
		for (size_t Index = 0; Index < Utf8Messages.size(); ++Index)
		{
			if (Index > 0)
			{
				Json.push_back(',');
			}
			Json.push_back('[');
			WNBLinuxJsonQuoteAppend(Json, Utf8Messages[Index].first);
			Json.push_back(',');
			WNBLinuxJsonQuoteAppend(Json, Utf8Messages[Index].second);
			Json.push_back(']');
		}
		Json.push_back(']');

		std::string Script;
		Script.reserve(Json.size() * 2 + 80);
		Script += "window.WebNative&&window.WebNative.__receiveBatch(JSON.parse('";
		for (const char Character : Json)
		{
			if (Character == '\\')
			{
				Script += "\\\\";
			}
			else if (Character == '\'')
			{
				Script += "\\'";
			}
			else
			{
				Script.push_back(Character);
			}
		}
		Script += "'))";

		if (Script.size() > WNBLinuxMaxBatchScriptBytes)
		{
			OutChunks.clear();
			return false;
		}
		OutChunks.emplace_back(std::move(Script));
	}

	return true;
}

// WNBTryEnqueueMessagesBatchForBrowser is implemented after FImpl is defined.
#endif // PLATFORM_LINUX

	// CEF 138's CefFileDialogCallbackImpl posts a raw `this` pointer when
	// Continue/Cancel is called off the CEF UI thread. Keep the callback alive
	// ourselves and invoke it only on CEF UI, so the renderer-initiated file
	// chooser can reliably reach Chromium's normal GrantReadFile path.
	class FWebNativeFileDialogCompletionTask final : public CefTask
	{
	public:
		FWebNativeFileDialogCompletionTask(CefRefPtr<CefFileDialogCallback> InCallback,
			std::vector<CefString> InFiles,
			bool bInContinue)
			: Callback(std::move(InCallback))
			, Files(std::move(InFiles))
			, bContinue(bInContinue)
		{
		}

		void Execute() override
		{
			if (bContinue)
			{
				Callback->Continue(Files);
			}
			else
			{
				Callback->Cancel();
			}
		}

	private:
		CefRefPtr<CefFileDialogCallback> Callback;
		std::vector<CefString> Files;
		bool bContinue = false;

		IMPLEMENT_REFCOUNTING(FWebNativeFileDialogCompletionTask);
	};

	// Small ref-counted closure used for state changes that CEF requires on its
	// UI thread. The closure owns every captured CefRefPtr until execution (or
	// task cancellation during shutdown), avoiding raw-pointer UI tasks.
	class FWebNativeCefClosureTask final : public CefTask
	{
	public:
		explicit FWebNativeCefClosureTask(TFunction<void()>&& InCallback)
			: Callback(MoveTemp(InCallback))
		{
		}

		void Execute() override
		{
			if (Callback)
			{
				TFunction<void()> LocalCallback = MoveTemp(Callback);
				LocalCallback();
			}
		}

	private:
		TFunction<void()> Callback;
		IMPLEMENT_REFCOUNTING(FWebNativeCefClosureTask);
	};

	static FString GetRemoteDebuggingBaseURL()
{
	return FString::Printf(TEXT("http://127.0.0.1:%d"), FWebNativeBrowserCoreModule::Get().GetRemoteDebuggingPort());
}
TWeakPtr<SWebNativeBrowser> GActiveWebView;
TSharedPtr<IInputProcessor> GInputPreProcessor;
// The bridge temporarily owns PlayerController-wide Primitive event flags.
// Only one WebView may own that global policy at a time; a second opt-in view
// waits until the active owner releases it instead of corrupting saved flags.
static TWeakPtr<SWebNativeBrowser> GTransparentScenePrimitiveBridgeOwner;
// A close/disable issued from an Actor Clicked callback must keep the click
// suppression lease alive through the matching physical ButtonUp. Otherwise
// PlayerController would dispatch a duplicate native Released event.
static TSharedPtr<SWebNativeBrowser> GTransparentScenePrimitiveBridgeDrainOwner;

// 追踪所有存活的 WebView 实例,用于窗口失焦时批量停止/恢复 CEF 渲染
static TArray<TWeakPtr<SWebNativeBrowser>> GAllWebViews;
static FCriticalSection GAllWebViewsLock;

// UE失去焦点时通知CEF网页清空按键状态
// 优先直接调用 window.clearAllInputState(), 同时派发blur/focusout作为兜底
static const TCHAR* GResetInputJS = TEXT(
	"if(window.clearAllInputState)window.clearAllInputState();"
	"window.dispatchEvent(new Event('blur'));"
	"document.dispatchEvent(new Event('focusout'));"
);

enum class EWebNativePermissionPolicy : uint8
{
	Default,
	Allow,
	Deny
};

EWebNativePermissionPolicy ParsePermissionPolicy(const FString& Policy)
{
	if (Policy.Equals(TEXT("allow"), ESearchCase::IgnoreCase))
	{
		return EWebNativePermissionPolicy::Allow;
	}
	if (Policy.Equals(TEXT("deny"), ESearchCase::IgnoreCase))
	{
		return EWebNativePermissionPolicy::Deny;
	}
	return EWebNativePermissionPolicy::Default;
}

uint32 GetAllowedMediaPermissions(const FWebNativeBrowserRuntimeOptions& Options)
{
	uint32 AllowedPermissions = CEF_MEDIA_PERMISSION_NONE;
	if (Options.bAllowMicrophone)
	{
		AllowedPermissions |= CEF_MEDIA_PERMISSION_DEVICE_AUDIO_CAPTURE;
	}
	if (Options.bAllowCamera)
	{
		AllowedPermissions |= CEF_MEDIA_PERMISSION_DEVICE_VIDEO_CAPTURE;
	}
	if (Options.bAllowDesktopCapture)
	{
		AllowedPermissions |= CEF_MEDIA_PERMISSION_DESKTOP_AUDIO_CAPTURE;
		AllowedPermissions |= CEF_MEDIA_PERMISSION_DESKTOP_VIDEO_CAPTURE;
	}
	return AllowedPermissions;
}

uint32 GetAllowedPromptPermissions(const FWebNativeBrowserRuntimeOptions& Options)
{
	uint32 AllowedPermissions = CEF_PERMISSION_TYPE_NONE;
	if (Options.bAllowCamera)
	{
		AllowedPermissions |= CEF_PERMISSION_TYPE_CAMERA_STREAM;
		AllowedPermissions |= CEF_PERMISSION_TYPE_CAMERA_PAN_TILT_ZOOM;
	}
	if (Options.bAllowMicrophone)
	{
		AllowedPermissions |= CEF_PERMISSION_TYPE_MIC_STREAM;
	}
	if (Options.bAllowDesktopCapture)
	{
		AllowedPermissions |= CEF_PERMISSION_TYPE_CAPTURED_SURFACE_CONTROL;
	}
	if (Options.bAllowClipboard)
	{
		AllowedPermissions |= CEF_PERMISSION_TYPE_CLIPBOARD;
	}
	if (Options.bAllowGeolocation)
	{
		AllowedPermissions |= CEF_PERMISSION_TYPE_GEOLOCATION;
	}
	if (Options.bAllowNotifications)
	{
		AllowedPermissions |= CEF_PERMISSION_TYPE_NOTIFICATIONS;
	}
	if (Options.bAllowFileSystemAccess)
	{
		AllowedPermissions |= CEF_PERMISSION_TYPE_FILE_SYSTEM_ACCESS;
		AllowedPermissions |= CEF_PERMISSION_TYPE_DISK_QUOTA;
	}
	if (Options.bAllowPointerLock)
	{
		AllowedPermissions |= CEF_PERMISSION_TYPE_POINTER_LOCK;
	}
	if (Options.bAllowKeyboardLock)
	{
		AllowedPermissions |= CEF_PERMISSION_TYPE_KEYBOARD_LOCK;
	}
	if (Options.bAllowStorageAccess)
	{
		AllowedPermissions |= CEF_PERMISSION_TYPE_TOP_LEVEL_STORAGE_ACCESS;
		AllowedPermissions |= CEF_PERMISSION_TYPE_STORAGE_ACCESS;
	}
	if (Options.bAllowProtectedMedia)
	{
		AllowedPermissions |= CEF_PERMISSION_TYPE_PROTECTED_MEDIA_IDENTIFIER;
	}
	if (Options.bAllowLocalFonts)
	{
		AllowedPermissions |= CEF_PERMISSION_TYPE_LOCAL_FONTS;
	}
	if (Options.bAllowMidiSysex)
	{
		AllowedPermissions |= CEF_PERMISSION_TYPE_MIDI_SYSEX;
	}
	if (Options.bAllowMultipleDownloads)
	{
		AllowedPermissions |= CEF_PERMISSION_TYPE_MULTIPLE_DOWNLOADS;
	}
	if (Options.bAllowWindowManagement)
	{
		AllowedPermissions |= CEF_PERMISSION_TYPE_WINDOW_MANAGEMENT;
	}
	if (Options.bAllowExtendedReality)
	{
		AllowedPermissions |= CEF_PERMISSION_TYPE_AR_SESSION;
		AllowedPermissions |= CEF_PERMISSION_TYPE_VR_SESSION;
		AllowedPermissions |= CEF_PERMISSION_TYPE_HAND_TRACKING;
	}
#if CEF_API_ADDED(13600)
	if (Options.bAllowLocalNetworkAccess)
	{
		AllowedPermissions |= CEF_PERMISSION_TYPE_LOCAL_NETWORK_ACCESS;
	}
#endif
	return AllowedPermissions;
}

bool AreRequestedPermissionsAllowed(uint32 RequestedPermissions, uint32 AllowedPermissions, bool bAllowOtherPermissions)
{
	return bAllowOtherPermissions || (RequestedPermissions & ~AllowedPermissions) == 0;
}

FString MakeRemoteDevToolsURL(const FString& DevToolsFrontendURL)
{
	const FString InspectorPath(TEXT("/inspector.html"));
	const int32 InspectorPathIndex = DevToolsFrontendURL.Find(InspectorPath, ESearchCase::IgnoreCase);
	if (InspectorPathIndex != INDEX_NONE)
	{
		const FString InspectorSuffix = DevToolsFrontendURL.Mid(InspectorPathIndex + InspectorPath.Len());
		if (InspectorSuffix.StartsWith(TEXT("?")))
		{
			return GetRemoteDebuggingBaseURL() + TEXT("/devtools/inspector.html") + InspectorSuffix;
		}
	}

	if (DevToolsFrontendURL.StartsWith(TEXT("http://"), ESearchCase::IgnoreCase) ||
		DevToolsFrontendURL.StartsWith(TEXT("https://"), ESearchCase::IgnoreCase))
	{
		return DevToolsFrontendURL;
	}

	if (DevToolsFrontendURL.StartsWith(TEXT("/")))
	{
		return GetRemoteDebuggingBaseURL() + DevToolsFrontendURL;
	}

	return FString::Printf(TEXT("%s/%s"), *GetRemoteDebuggingBaseURL(), *DevToolsFrontendURL);
}

bool IsDevToolsTargetURL(const FString& PageURL)
{
	return PageURL.StartsWith(TEXT("devtools://"), ESearchCase::IgnoreCase) ||
		PageURL.Contains(TEXT("/devtools/inspector.html"), ESearchCase::IgnoreCase);
}

bool FindDevToolsFrontendURL(const FString& TargetListJson, const FString& PreferredPageURL, FString& OutDevToolsURL)
{
	TArray<TSharedPtr<FJsonValue>> Targets;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(TargetListJson);
	if (!FJsonSerializer::Deserialize(Reader, Targets))
	{
		return false;
	}

	FString FirstPageDevToolsURL;
	FString FuzzyMatchedDevToolsURL;
	for (const TSharedPtr<FJsonValue>& TargetValue : Targets)
	{
		const TSharedPtr<FJsonObject> TargetObject = TargetValue.IsValid() ? TargetValue->AsObject() : nullptr;
		if (!TargetObject.IsValid())
		{
			continue;
		}

		FString TargetType;
		TargetObject->TryGetStringField(TEXT("type"), TargetType);
		if (!TargetType.Equals(TEXT("page"), ESearchCase::IgnoreCase))
		{
			continue;
		}

		FString DevToolsFrontendURL;
		if (!TargetObject->TryGetStringField(TEXT("devtoolsFrontendUrl"), DevToolsFrontendURL) || DevToolsFrontendURL.IsEmpty())
		{
			continue;
		}

		FString PageURL;
		TargetObject->TryGetStringField(TEXT("url"), PageURL);
		if (IsDevToolsTargetURL(PageURL))
		{
			continue;
		}

		if (FirstPageDevToolsURL.IsEmpty())
		{
			FirstPageDevToolsURL = DevToolsFrontendURL;
		}

		if (!PreferredPageURL.IsEmpty() && PageURL.Equals(PreferredPageURL, ESearchCase::IgnoreCase))
		{
			OutDevToolsURL = MakeRemoteDevToolsURL(DevToolsFrontendURL);
			return true;
		}

		if (FuzzyMatchedDevToolsURL.IsEmpty() && !PreferredPageURL.IsEmpty() &&
			(PageURL.StartsWith(PreferredPageURL, ESearchCase::IgnoreCase) ||
			 PreferredPageURL.StartsWith(PageURL, ESearchCase::IgnoreCase)))
		{
			FuzzyMatchedDevToolsURL = DevToolsFrontendURL;
		}
	}

	if (!FuzzyMatchedDevToolsURL.IsEmpty())
	{
		OutDevToolsURL = MakeRemoteDevToolsURL(FuzzyMatchedDevToolsURL);
		return true;
	}

	if (!FirstPageDevToolsURL.IsEmpty())
	{
		OutDevToolsURL = MakeRemoteDevToolsURL(FirstPageDevToolsURL);
		return true;
	}

	return false;
}

void LaunchURLOnGameThread(FString URL)
{
	AsyncTask(ENamedThreads::GameThread, [URL = MoveTemp(URL)]()
	{
		FPlatformProcess::LaunchURL(*URL, nullptr, nullptr);
	});
}

int32 GetMouseModifiers(const FPointerEvent& MouseEvent);
int32 GetKeyboardModifiers(const FInputEvent& InputEvent, FKey EventKey = EKeys::Invalid);
void GetKeyAndCharacterCodes(const FKey& Key, uint32& OutKeyCode, uint32& OutCharacterCode);
#if PLATFORM_LINUX
void PopulateLinuxCefKeyEvent(const FKeyEvent& KeyEvent, CefKeyEvent& OutEvent, bool bKeyUp);
void PopulateLinuxCefCharEvent(uint32 CharacterCode, int32 Modifiers, CefKeyEvent& OutEvent);
#endif

class SWebNativeDevToolsView final : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SWebNativeDevToolsView)
		: _ViewSize(FIntPoint(1500, 950))
	{
	}
		SLATE_ARGUMENT(FIntPoint, ViewSize)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		SetCanTick(true);
		ViewSize.X = FMath::Max(1, InArgs._ViewSize.X);
		ViewSize.Y = FMath::Max(1, InArgs._ViewSize.Y);
		Brush.ImageSize = FVector2D(ViewSize);
	}

	virtual ~SWebNativeDevToolsView() override
	{
		CloseBrowser();
		ReleaseTexture();
	}

	void AttachBrowser(CefRefPtr<CefBrowser> InBrowser)
	{
		FScopeLock Lock(&BrowserLock);
		Browser = InBrowser;
	}

	void DetachBrowser(CefRefPtr<CefBrowser> InBrowser)
	{
		FScopeLock Lock(&BrowserLock);
		if (!InBrowser || (Browser && Browser->IsSame(InBrowser)))
		{
			Browser = nullptr;
		}
	}

	void CloseBrowser()
	{
		CefRefPtr<CefBrowser> BrowserSnapshot;
		{
			FScopeLock Lock(&BrowserLock);
			BrowserSnapshot = Browser;
			Browser = nullptr;
		}

		if (BrowserSnapshot)
		{
			BrowserSnapshot->GetHost()->CloseBrowser(true);
		}
	}

	CefRefPtr<CefBrowser> GetBrowserSnapshot() const
	{
		FScopeLock Lock(&BrowserLock);
		return Browser;
	}

	void QueueFrame(TArray<uint8>&& FrameData, int32 InWidth, int32 InHeight)
	{
		if (FrameData.Num() != InWidth * InHeight * 4 || InWidth <= 0 || InHeight <= 0)
		{
			return;
		}

		FScopeLock Lock(&PendingFrameLock);
		PendingFrame = MoveTemp(FrameData);
		PendingFrameWidth = InWidth;
		PendingFrameHeight = InHeight;
		bHasPendingFrame = true;
	}

	void GetCefViewRect(CefRect& OutRect) const
	{
		FScopeLock Lock(&GeometryLock);
		OutRect = CefRect(0, 0, FMath::Max(1, ViewSize.X), FMath::Max(1, ViewSize.Y));
	}

	bool GetCefScreenPoint(int ViewX, int ViewY, int& OutScreenX, int& OutScreenY) const
	{
		FScopeLock Lock(&GeometryLock);
		OutScreenX = FMath::RoundToInt(ScreenPosition.X + ViewX);
		OutScreenY = FMath::RoundToInt(ScreenPosition.Y + ViewY);
		return true;
	}

	bool GetCefScreenInfo(CefScreenInfo& OutScreenInfo) const
	{
		CefRect Rect;
		GetCefViewRect(Rect);
		OutScreenInfo.device_scale_factor = 1.0f;
		OutScreenInfo.rect = Rect;
		OutScreenInfo.available_rect = Rect;
		return true;
	}

	virtual bool SupportsKeyboardFocus() const override
	{
		return true;
	}

	virtual FReply OnFocusReceived(const FGeometry& MyGeometry, const FFocusEvent& InFocusEvent) override
	{
		if (CefRefPtr<CefBrowser> BrowserSnapshot = GetBrowserSnapshot())
		{
			BrowserSnapshot->GetHost()->SetFocus(true);
		}
		return FReply::Handled();
	}

	virtual void OnFocusLost(const FFocusEvent& InFocusEvent) override
	{
		if (CefRefPtr<CefBrowser> BrowserSnapshot = GetBrowserSnapshot())
		{
			BrowserSnapshot->GetHost()->SetFocus(false);
		}
	}

	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override
	{
		if (Texture)
		{
			FSlateDrawElement::MakeBox(
				OutDrawElements,
				LayerId,
				AllottedGeometry.ToPaintGeometry(),
				&Brush,
				ESlateDrawEffect::None,
				FLinearColor::White);
			return LayerId + 1;
		}

		return LayerId;
	}

	virtual FVector2D ComputeDesiredSize(float LayoutScaleMultiplier) const override
	{
		return FVector2D(ViewSize);
	}

	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override
	{
		SLeafWidget::Tick(AllottedGeometry, InCurrentTime, InDeltaTime);

		const FIntPoint NewSize(
			FMath::Max(1, FMath::RoundToInt(AllottedGeometry.GetLocalSize().X)),
			FMath::Max(1, FMath::RoundToInt(AllottedGeometry.GetLocalSize().Y)));

		{
			FScopeLock Lock(&GeometryLock);
			ScreenPosition = AllottedGeometry.GetAccumulatedRenderTransform().GetTranslation();
			if (ViewSize != NewSize)
			{
				ViewSize = NewSize;
				Brush.ImageSize = FVector2D(ViewSize);
				if (CefRefPtr<CefBrowser> BrowserSnapshot = GetBrowserSnapshot())
				{
					BrowserSnapshot->GetHost()->WasResized();
					
				}
			}
		}

		TArray<uint8> FrameData;
		int32 FrameWidth = 0;
		int32 FrameHeight = 0;
		{
			FScopeLock Lock(&PendingFrameLock);
			if (bHasPendingFrame)
			{
				FrameData = MoveTemp(PendingFrame);
				FrameWidth = PendingFrameWidth;
				FrameHeight = PendingFrameHeight;
				PendingFrameWidth = 0;
				PendingFrameHeight = 0;
				bHasPendingFrame = false;
			}
		}

		if (FrameData.Num() > 0)
		{
			UpdateTexture(MoveTemp(FrameData), FrameWidth, FrameHeight);
			Invalidate(EInvalidateWidgetReason::Paint);
		}
	}

	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override
	{
		if (CefRefPtr<CefBrowser> BrowserSnapshot = GetBrowserSnapshot())
		{
			BrowserSnapshot->GetHost()->SetFocus(true);
			SendMouseClick(BrowserSnapshot, MyGeometry, MouseEvent, false, 1);
		}

		return FReply::Handled()
			.CaptureMouse(AsShared())
			.SetUserFocus(AsShared(), EFocusCause::Mouse);
	}

	virtual FReply OnMouseButtonDoubleClick(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override
	{
		if (CefRefPtr<CefBrowser> BrowserSnapshot = GetBrowserSnapshot())
		{
			SendMouseClick(BrowserSnapshot, MyGeometry, MouseEvent, false, 2);
		}
		return FReply::Handled().CaptureMouse(AsShared());
	}

	virtual FReply OnMouseButtonUp(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override
	{
		if (CefRefPtr<CefBrowser> BrowserSnapshot = GetBrowserSnapshot())
		{
			SendMouseClick(BrowserSnapshot, MyGeometry, MouseEvent, true, 1);
		}
		return FReply::Handled().ReleaseMouseCapture();
	}

	virtual FReply OnMouseMove(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override
	{
		if (CefRefPtr<CefBrowser> BrowserSnapshot = GetBrowserSnapshot())
		{
			const FIntPoint Position = GetBrowserPoint(MyGeometry, MouseEvent.GetScreenSpacePosition());
			CefMouseEvent Event = {};
			Event.x = Position.X;
			Event.y = Position.Y;
			Event.modifiers = GetMouseModifiers(MouseEvent);
			BrowserSnapshot->GetHost()->SendMouseMoveEvent(Event, false);
		}
		return FReply::Handled();
	}

	virtual void OnMouseLeave(const FPointerEvent& MouseEvent) override
	{
		if (CefRefPtr<CefBrowser> BrowserSnapshot = GetBrowserSnapshot())
		{
			CefMouseEvent Event = {};
			Event.x = -1;
			Event.y = -1;
			Event.modifiers = GetMouseModifiers(MouseEvent);
			BrowserSnapshot->GetHost()->SendMouseMoveEvent(Event, true);
		}
		SLeafWidget::OnMouseLeave(MouseEvent);
	}

	virtual FReply OnMouseWheel(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override
	{
		if (CefRefPtr<CefBrowser> BrowserSnapshot = GetBrowserSnapshot())
		{
			const FIntPoint Position = GetBrowserPoint(MyGeometry, MouseEvent.GetScreenSpacePosition());
			CefMouseEvent Event = {};
			Event.x = Position.X;
			Event.y = Position.Y;
			Event.modifiers = GetMouseModifiers(MouseEvent);
			BrowserSnapshot->GetHost()->SendMouseWheelEvent(Event, 0, FMath::RoundToInt(MouseEvent.GetWheelDelta() * 120.0f));
		}
		return FReply::Handled();
	}

	virtual FReply OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent) override
	{
		SendKey(InKeyEvent, false);
		return FReply::Handled();
	}

	virtual FReply OnKeyUp(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent) override
	{
		SendKey(InKeyEvent, true);
		return FReply::Handled();
	}

	virtual FReply OnKeyChar(const FGeometry& MyGeometry, const FCharacterEvent& InCharacterEvent) override
	{
		if (CefRefPtr<CefBrowser> BrowserSnapshot = GetBrowserSnapshot())
		{
			CefKeyEvent Event = {};
#if PLATFORM_LINUX
			PopulateLinuxCefCharEvent(InCharacterEvent.GetCharacter(), GetKeyboardModifiers(InCharacterEvent), Event);
#else
			Event.type = KEYEVENT_CHAR;
			Event.windows_key_code = static_cast<int>(InCharacterEvent.GetCharacter());
			Event.native_key_code = static_cast<int>(InCharacterEvent.GetCharacter());
			Event.character = static_cast<char16_t>(InCharacterEvent.GetCharacter());
			Event.unmodified_character = static_cast<char16_t>(InCharacterEvent.GetCharacter());
			Event.modifiers = GetKeyboardModifiers(InCharacterEvent);
#endif
			BrowserSnapshot->GetHost()->SendKeyEvent(Event);
		}
		return FReply::Handled();
	}

private:
	void ReleaseTexture()
	{
		if (Texture)
		{
			Texture->RemoveFromRoot();
			Texture = nullptr;
			TextureSize = FIntPoint::ZeroValue;
			Brush.SetResourceObject(nullptr);
		}
	}

	void CreateTexture(int32 InWidth, int32 InHeight)
	{
		ReleaseTexture();

		Texture = UTexture2D::CreateTransient(InWidth, InHeight, PF_B8G8R8A8);
		Texture->NeverStream = true;
		Texture->SRGB = true;
		Texture->AddToRoot();
		Texture->UpdateResource();

		TextureSize = FIntPoint(InWidth, InHeight);
		Brush.SetResourceObject(Texture);
		Brush.ImageSize = FVector2D(TextureSize);
	}

	void UpdateTexture(TArray<uint8>&& FrameData, int32 InWidth, int32 InHeight)
	{
		if (FrameData.Num() != InWidth * InHeight * 4 || InWidth <= 0 || InHeight <= 0)
		{
			return;
		}

		if (!Texture || TextureSize.X != InWidth || TextureSize.Y != InHeight)
		{
			CreateTexture(InWidth, InHeight);
		}

		uint8* UploadData = static_cast<uint8*>(FMemory::Malloc(FrameData.Num()));
		FMemory::Memcpy(UploadData, FrameData.GetData(), FrameData.Num());

		FUpdateTextureRegion2D* Region = new FUpdateTextureRegion2D(0, 0, 0, 0, InWidth, InHeight);
		Texture->UpdateTextureRegions(
			0,
			1,
			Region,
			InWidth * 4,
			4,
			UploadData,
			[](uint8* SrcData, const FUpdateTextureRegion2D* Regions)
			{
				FMemory::Free(SrcData);
				delete Regions;
			});
	}

	FIntPoint GetBrowserPoint(const FGeometry& MyGeometry, const FVector2D& ScreenPositionValue) const
	{
		const FVector2D LocalPosition = MyGeometry.AbsoluteToLocal(ScreenPositionValue);
		return FIntPoint(
			FMath::Clamp(FMath::RoundToInt(LocalPosition.X), 0, FMath::Max(0, ViewSize.X - 1)),
			FMath::Clamp(FMath::RoundToInt(LocalPosition.Y), 0, FMath::Max(0, ViewSize.Y - 1)));
	}

	void SendMouseClick(CefRefPtr<CefBrowser> BrowserSnapshot, const FGeometry& MyGeometry, const FPointerEvent& MouseEvent, bool bMouseUp, int32 ClickCount)
	{
		CefBrowserHost::MouseButtonType ButtonType = MBT_LEFT;
		if (MouseEvent.GetEffectingButton() == EKeys::RightMouseButton)
		{
			ButtonType = MBT_RIGHT;
		}
		else if (MouseEvent.GetEffectingButton() == EKeys::MiddleMouseButton)
		{
			ButtonType = MBT_MIDDLE;
		}

		const FIntPoint Position = GetBrowserPoint(MyGeometry, MouseEvent.GetScreenSpacePosition());
		CefMouseEvent Event = {};
		Event.x = Position.X;
		Event.y = Position.Y;
		Event.modifiers = GetMouseModifiers(MouseEvent);
		BrowserSnapshot->GetHost()->SendMouseClickEvent(Event, ButtonType, bMouseUp, FMath::Max(1, ClickCount));
	}

	void SendKey(const FKeyEvent& KeyEvent, bool bKeyUp)
	{
		if (CefRefPtr<CefBrowser> BrowserSnapshot = GetBrowserSnapshot())
		{
			CefKeyEvent Event = {};
#if PLATFORM_LINUX
			PopulateLinuxCefKeyEvent(KeyEvent, Event, bKeyUp);
#else
			uint32 MappedKeyCode = 0;
			uint32 MappedCharacterCode = 0;
			GetKeyAndCharacterCodes(KeyEvent.GetKey(), MappedKeyCode, MappedCharacterCode);

			const uint32 KeyCode = KeyEvent.GetKeyCode() != 0 ? KeyEvent.GetKeyCode() : MappedKeyCode;
			const uint32 CharacterCode = KeyEvent.GetCharacter() != 0 ? KeyEvent.GetCharacter() : MappedCharacterCode;

			Event.type = bKeyUp ? KEYEVENT_KEYUP : KEYEVENT_RAWKEYDOWN;
			Event.windows_key_code = static_cast<int>(KeyCode != 0 ? KeyCode : CharacterCode);
			Event.native_key_code = static_cast<int>(KeyCode != 0 ? KeyCode : CharacterCode);
			Event.modifiers = GetKeyboardModifiers(KeyEvent, KeyEvent.GetKey());
			Event.is_system_key = KeyEvent.IsAltDown() ? 1 : 0;
#endif
			BrowserSnapshot->GetHost()->SendKeyEvent(Event);
		}
	}

	mutable FSlateBrush Brush;
	UTexture2D* Texture = nullptr;
	FIntPoint TextureSize = FIntPoint::ZeroValue;
	mutable FCriticalSection BrowserLock;
	mutable FCriticalSection GeometryLock;
	FCriticalSection PendingFrameLock;
	CefRefPtr<CefBrowser> Browser;
	TArray<uint8> PendingFrame;
	int32 PendingFrameWidth = 0;
	int32 PendingFrameHeight = 0;
	bool bHasPendingFrame = false;
	FIntPoint ViewSize = FIntPoint(1500, 950);
	FVector2D ScreenPosition = FVector2D::ZeroVector;
};

class FWebNativeDevToolsClient final
	: public CefClient
	, public CefRenderHandler
	, public CefLifeSpanHandler
	, public CefDisplayHandler
{
public:
	explicit FWebNativeDevToolsClient(SWebNativeDevToolsView* InOwner)
		: Owner(InOwner)
	{
	}

	void DetachOwner()
	{
		FScopeLock Lock(&OwnerLock);
		Owner = nullptr;
	}

	void SetOnTitleChanged(TFunction<void(FString)> InOnTitleChanged)
	{
		OnTitleChanged = MoveTemp(InOnTitleChanged);
	}

	virtual CefRefPtr<CefRenderHandler> GetRenderHandler() override { return this; }
	virtual CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
	virtual CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }

	virtual void GetViewRect(CefRefPtr<CefBrowser> InBrowser, CefRect& Rect) override
	{
		FScopeLock Lock(&OwnerLock);
		if (Owner)
		{
			Owner->GetCefViewRect(Rect);
		}
		else
		{
			Rect = CefRect(0, 0, 1500, 950);
		}
	}

	virtual bool GetScreenPoint(CefRefPtr<CefBrowser> InBrowser, int ViewX, int ViewY, int& ScreenX, int& ScreenY) override
	{
		FScopeLock Lock(&OwnerLock);
		return Owner ? Owner->GetCefScreenPoint(ViewX, ViewY, ScreenX, ScreenY) : false;
	}

	virtual bool GetScreenInfo(CefRefPtr<CefBrowser> InBrowser, CefScreenInfo& ScreenInfo) override
	{
		FScopeLock Lock(&OwnerLock);
		return Owner ? Owner->GetCefScreenInfo(ScreenInfo) : false;
	}

	virtual void OnPaint(CefRefPtr<CefBrowser> InBrowser, PaintElementType Type, const RectList& DirtyRects, const void* Buffer, int Width, int Height) override
	{
		if (Type != PET_VIEW || !Buffer || Width <= 0 || Height <= 0)
		{
			return;
		}

		TArray<uint8> FrameData;
		FrameData.AddUninitialized(Width * Height * 4);
		FMemory::Memcpy(FrameData.GetData(), Buffer, FrameData.Num());

		FScopeLock Lock(&OwnerLock);
		if (Owner)
		{
			Owner->QueueFrame(MoveTemp(FrameData), Width, Height);
		}
	}

	virtual void OnAfterCreated(CefRefPtr<CefBrowser> InBrowser) override
	{
		TrackCefBrowser(InBrowser);
		FScopeLock Lock(&OwnerLock);
		if (Owner)
		{
			Owner->AttachBrowser(InBrowser);
		}
	}

	virtual void OnBeforeClose(CefRefPtr<CefBrowser> InBrowser) override
	{
		UntrackCefBrowser(InBrowser);
		FScopeLock Lock(&OwnerLock);
		if (Owner)
		{
			Owner->DetachBrowser(InBrowser);
		}
	}

	virtual void OnTitleChange(CefRefPtr<CefBrowser> InBrowser, const CefString& Title) override
	{
		if (!OnTitleChanged)
		{
			return;
		}

		const std::string TitleUtf8 = Title.ToString();
		FString TitleText(UTF8_TO_TCHAR(TitleUtf8.c_str()));
		AsyncTask(ENamedThreads::GameThread, [Callback = OnTitleChanged, TitleText = MoveTemp(TitleText)]() mutable
		{
			Callback(MoveTemp(TitleText));
		});
	}

private:
	FCriticalSection OwnerLock;
	SWebNativeDevToolsView* Owner = nullptr;
	TFunction<void(FString)> OnTitleChanged;

	IMPLEMENT_REFCOUNTING(FWebNativeDevToolsClient);
};

class SWebNativeDevToolsHost final : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SWebNativeDevToolsHost)
		: _ViewSize(FIntPoint(1500, 950))
	{
	}
		SLATE_ARGUMENT(FIntPoint, ViewSize)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		SetCanTick(true);
		ViewSize.X = FMath::Max(1, InArgs._ViewSize.X);
		ViewSize.Y = FMath::Max(1, InArgs._ViewSize.Y);
	}

	void SetNativeWindow(CefWindowHandle InNativeWindow)
	{
		NativeWindow = InNativeWindow;
		ResizeNativeWindow();
	}

	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override
	{
		return LayerId;
	}

	virtual FVector2D ComputeDesiredSize(float LayoutScaleMultiplier) const override
	{
		return FVector2D(ViewSize);
	}

	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override
	{
		SLeafWidget::Tick(AllottedGeometry, InCurrentTime, InDeltaTime);

		const FIntPoint NewSize(
			FMath::Max(1, FMath::RoundToInt(AllottedGeometry.GetLocalSize().X)),
			FMath::Max(1, FMath::RoundToInt(AllottedGeometry.GetLocalSize().Y)));
		if (ViewSize != NewSize)
		{
			ViewSize = NewSize;
			ResizeNativeWindow();
		}
	}

private:
	void ResizeNativeWindow()
	{
#if PLATFORM_WINDOWS
		if (NativeWindow)
		{
			::SetWindowPos(
				NativeWindow,
				nullptr,
				0,
				0,
				FMath::Max(1, ViewSize.X),
				FMath::Max(1, ViewSize.Y),
				SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
		}
#endif
	}

	CefWindowHandle NativeWindow = CefWindowHandle();
	FIntPoint ViewSize = FIntPoint(1500, 950);
};

class FWebNativeWindowedDevToolsClient final
	: public CefClient
	, public CefLifeSpanHandler
	, public CefDisplayHandler
{
public:
	explicit FWebNativeWindowedDevToolsClient(TWeakPtr<SWebNativeDevToolsHost> InHost)
		: Host(MoveTemp(InHost))
	{
	}

	void SetOnTitleChanged(TFunction<void(FString)> InOnTitleChanged)
	{
		OnTitleChanged = MoveTemp(InOnTitleChanged);
	}

	void CloseBrowser()
	{
		CefRefPtr<CefBrowser> BrowserSnapshot;
		{
			FScopeLock Lock(&BrowserLock);
			BrowserSnapshot = Browser;
			Browser = nullptr;
		}

		if (BrowserSnapshot)
		{
			BrowserSnapshot->GetHost()->CloseBrowser(true);
		}
	}

	virtual CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
	virtual CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }

	virtual void OnAfterCreated(CefRefPtr<CefBrowser> InBrowser) override
	{
		TrackCefBrowser(InBrowser);
		{
			FScopeLock Lock(&BrowserLock);
			Browser = InBrowser;
		}

		const CefWindowHandle NativeWindow = InBrowser ? InBrowser->GetHost()->GetWindowHandle() : CefWindowHandle();
		const TWeakPtr<SWebNativeDevToolsHost> WeakHost = Host;
		AsyncTask(ENamedThreads::GameThread, [WeakHost, NativeWindow]()
		{
			if (TSharedPtr<SWebNativeDevToolsHost> HostWidget = WeakHost.Pin())
			{
				HostWidget->SetNativeWindow(NativeWindow);
			}
		});
	}

	virtual void OnBeforeClose(CefRefPtr<CefBrowser> InBrowser) override
	{
		UntrackCefBrowser(InBrowser);
		{
			FScopeLock Lock(&BrowserLock);
			if (Browser && Browser->IsSame(InBrowser))
			{
				Browser = nullptr;
			}
		}

		const TWeakPtr<SWebNativeDevToolsHost> WeakHost = Host;
		AsyncTask(ENamedThreads::GameThread, [WeakHost]()
		{
			if (TSharedPtr<SWebNativeDevToolsHost> HostWidget = WeakHost.Pin())
			{
				HostWidget->SetNativeWindow(CefWindowHandle());
			}
		});
	}

	virtual void OnTitleChange(CefRefPtr<CefBrowser> InBrowser, const CefString& Title) override
	{
		if (!OnTitleChanged)
		{
			return;
		}

		const std::string TitleUtf8 = Title.ToString();
		FString TitleText(UTF8_TO_TCHAR(TitleUtf8.c_str()));
		AsyncTask(ENamedThreads::GameThread, [Callback = OnTitleChanged, TitleText = MoveTemp(TitleText)]() mutable
		{
			Callback(MoveTemp(TitleText));
		});
	}

private:
	TWeakPtr<SWebNativeDevToolsHost> Host;
	FCriticalSection BrowserLock;
	CefRefPtr<CefBrowser> Browser;
	TFunction<void(FString)> OnTitleChanged;

	IMPLEMENT_REFCOUNTING(FWebNativeWindowedDevToolsClient);
};

struct FWebNativeDevToolsWindow final : public TSharedFromThis<FWebNativeDevToolsWindow>
{
	void Open(CefRefPtr<CefBrowser> InSourceBrowser, const FString& Title)
	{
		if (!InSourceBrowser || !FSlateApplication::IsInitialized())
		{
			return;
		}

		SourceBrowser = InSourceBrowser;

		TSharedPtr<SWindow> ExistingWindow = Window.Pin();
		if (ExistingWindow.IsValid())
		{
			ExistingWindow->BringToFront(true);
			if (InSourceBrowser->GetHost()->HasDevTools())
			{
				return;
			}
		}

		if (!ExistingWindow.IsValid())
		{
			TSharedRef<SWindow> NewWindow = SNew(SWindow)
				.Title(FText::FromString(Title))
				.ClientSize(FVector2D(1500.0f, 950.0f))
				.SupportsMaximize(true)
				.SupportsMinimize(true)
				.SizingRule(ESizingRule::UserSized)
				.AutoCenter(EAutoCenter::PreferredWorkArea);

			TSharedRef<SWebNativeDevToolsHost> NewHost = SNew(SWebNativeDevToolsHost)
				.ViewSize(FIntPoint(1500, 950));

			NativeHost = NewHost;
			Window = NewWindow;
			NativeClient = new FWebNativeWindowedDevToolsClient(NewHost);

			const TWeakPtr<FWebNativeDevToolsWindow> WeakSelf = AsShared();
			NativeClient->SetOnTitleChanged([WeakSelf](FString InTitle)
			{
				if (TSharedPtr<FWebNativeDevToolsWindow> State = WeakSelf.Pin())
				{
					if (TSharedPtr<SWindow> Existing = State->Window.Pin())
					{
						Existing->SetTitle(FText::FromString(FString::Printf(TEXT("WebNative DevTools - %s"), *InTitle)));
					}
				}
			});

			NewWindow->SetOnWindowClosed(FOnWindowClosed::CreateLambda(
				[WeakSelf](const TSharedRef<SWindow>& ClosedWindow)
				{
					if (TSharedPtr<FWebNativeDevToolsWindow> State = WeakSelf.Pin())
					{
						State->Close(false);
					}
				}));

			NewWindow->SetContent(NewHost);
			FSlateApplication::Get().AddWindow(NewWindow);
			FSlateApplication::Get().SetKeyboardFocus(NewHost, EFocusCause::SetDirectly);

			if (TSharedPtr<FGenericWindow> NativeWindow = NewWindow->GetNativeWindow())
			{
#if PLATFORM_WINDOWS
				ParentWindowHandle = static_cast<CefWindowHandle>(NativeWindow->GetOSWindowHandle());
#else
				ParentWindowHandle = reinterpret_cast<CefWindowHandle>(NativeWindow->GetOSWindowHandle());
#endif
			}
		}

		CefWindowInfo WindowInfo;
		CefBrowserSettings Settings;
		CefRefPtr<CefClient> PopupClient;
		ConfigurePopup(WindowInfo, PopupClient, Settings, nullptr);
		InSourceBrowser->GetHost()->ShowDevTools(WindowInfo, PopupClient, Settings, CefPoint());
	}

	void ConfigurePopup(CefWindowInfo& WindowInfo, CefRefPtr<CefClient>& OutClient, CefBrowserSettings& Settings, bool* bUseDefaultWindow)
	{
#if PLATFORM_WINDOWS
		if (ParentWindowHandle)
		{
			WindowInfo.SetAsChild(ParentWindowHandle, CefRect(0, 0, 1500, 950));
		}
		else
		{
			WindowInfo.SetAsPopup(nullptr, "WebNative DevTools");
		}
#else
		WindowInfo.parent_window = kNullWindowHandle;
		WindowInfo.bounds = CefRect(0, 0, 1500, 950);
		CefString(&WindowInfo.window_name) = "WebNative DevTools";
#endif
		OutClient = NativeClient;
		Settings.background_color = CefColorSetARGB(255, 32, 33, 36);
		if (bUseDefaultWindow)
		{
			*bUseDefaultWindow = false;
		}
	}

	void Close(bool bRequestWindowDestroy = true)
	{
		if (!IsInGameThread())
		{
			const TSharedRef<FWebNativeDevToolsWindow> Self = AsShared();
			AsyncTask(ENamedThreads::GameThread, [Self, bRequestWindowDestroy]()
			{
				Self->Close(bRequestWindowDestroy);
			});
			return;
		}

		if (bClosing)
		{
			return;
		}
		bClosing = true;

		if (SourceBrowser)
		{
			SourceBrowser->GetHost()->CloseDevTools();
			SourceBrowser = nullptr;
		}

		if (NativeClient)
		{
			NativeClient->CloseBrowser();
		}

		if (NativeHost.IsValid())
		{
			NativeHost->SetNativeWindow(CefWindowHandle());
			NativeHost.Reset();
		}

		TSharedPtr<SWindow> ExistingWindow = Window.Pin();
		if (ExistingWindow.IsValid() && bRequestWindowDestroy)
		{
			ExistingWindow->SetOnWindowClosed(FOnWindowClosed());
			ExistingWindow->RequestDestroyWindow();
		}
		Window.Reset();
		NativeClient = nullptr;
		ParentWindowHandle = CefWindowHandle();
		bClosing = false;
	}

	bool IsOpen() const
	{
		return Window.IsValid();
	}

	bool HasClient() const
	{
		return NativeClient != nullptr;
	}

	TWeakPtr<SWindow> Window;
	TSharedPtr<SWebNativeDevToolsHost> NativeHost;
	CefRefPtr<FWebNativeWindowedDevToolsClient> NativeClient;
	CefRefPtr<CefBrowser> SourceBrowser;
	CefWindowHandle ParentWindowHandle = CefWindowHandle();
	bool bClosing = false;
};

bool ReadUInt32FromBytes(const uint8*& Cursor, const uint8* End, uint32& OutValue)
{
	if (!Cursor || !End || Cursor > End
		|| static_cast<size_t>(End - Cursor) < sizeof(uint32))
	{
		return false;
	}

	FMemory::Memcpy(&OutValue, Cursor, sizeof(uint32));
	Cursor += sizeof(uint32);
	return true;
}

void WriteUInt32ToBytes(uint8*& Cursor, uint32 Value)
{
	FMemory::Memcpy(Cursor, &Value, sizeof(uint32));
	Cursor += sizeof(uint32);
}

FString Utf8BytesToString(const uint8* Data, size_t NumBytes)
{
	if (!Data || NumBytes == 0)
	{
		return FString();
	}
	if (NumBytes > static_cast<size_t>(MAX_int32))
	{
		return FString();
	}

	// 直接从共享内存转换，避免先构造 std::string 再构造 FString 的双重拷贝
	// data + size 和显式长度 FString 构造可保留中间的 U+0000。
	const FUTF8ToTCHAR Conv(
		reinterpret_cast<const ANSICHAR*>(Data),
		static_cast<int32>(NumBytes));
	return FString(Conv.Length(), Conv.Get());
}

int32 GetMouseModifiers(const FPointerEvent& MouseEvent)
{
	int32 Modifiers = EVENTFLAG_NONE;
	if (MouseEvent.IsShiftDown())
	{
		Modifiers |= EVENTFLAG_SHIFT_DOWN;
	}
	if (MouseEvent.IsControlDown())
	{
		Modifiers |= EVENTFLAG_CONTROL_DOWN;
	}
	if (MouseEvent.IsAltDown())
	{
		Modifiers |= EVENTFLAG_ALT_DOWN;
	}
	if (MouseEvent.IsCommandDown())
	{
		Modifiers |= EVENTFLAG_COMMAND_DOWN;
	}
	if (MouseEvent.IsMouseButtonDown(EKeys::LeftMouseButton))
	{
		Modifiers |= EVENTFLAG_LEFT_MOUSE_BUTTON;
	}
	if (MouseEvent.IsMouseButtonDown(EKeys::MiddleMouseButton))
	{
		Modifiers |= EVENTFLAG_MIDDLE_MOUSE_BUTTON;
	}
	if (MouseEvent.IsMouseButtonDown(EKeys::RightMouseButton))
	{
		Modifiers |= EVENTFLAG_RIGHT_MOUSE_BUTTON;
	}
	return Modifiers;
}

uint8 GetMouseButtonCaptureMask(const FKey& Button)
{
	if (Button == EKeys::LeftMouseButton)
	{
		return 1 << 0;
	}
	if (Button == EKeys::RightMouseButton)
	{
		return 1 << 1;
	}
	if (Button == EKeys::MiddleMouseButton)
	{
		return 1 << 2;
	}
	return 0;
}

EMouseCursor::Type MapCefCursorTypeToSlateCursor(cef_cursor_type_t CefType)
{
	switch (CefType)
	{
	case CT_POINTER:  return EMouseCursor::Default;
	case CT_CROSS:    return EMouseCursor::Crosshairs;
	case CT_HAND:     return EMouseCursor::Hand;
	case CT_IBEAM:    return EMouseCursor::TextEditBeam;
	case CT_WAIT:     return EMouseCursor::Default; // No wait cursor in Slate
	case CT_HELP:     return EMouseCursor::Default;
	case CT_EASTRESIZE:       return EMouseCursor::ResizeLeftRight;
	case CT_NORTHRESIZE:      return EMouseCursor::ResizeUpDown;
	case CT_NORTHEASTRESIZE:  return EMouseCursor::ResizeSouthEast;
	case CT_NORTHWESTRESIZE:  return EMouseCursor::ResizeSouthWest;
	case CT_SOUTHRESIZE:      return EMouseCursor::ResizeUpDown;
	case CT_SOUTHEASTRESIZE:  return EMouseCursor::ResizeSouthEast;
	case CT_SOUTHWESTRESIZE:  return EMouseCursor::ResizeSouthWest;
	case CT_WESTRESIZE:       return EMouseCursor::ResizeLeftRight;
	case CT_NORTHSOUTHRESIZE: return EMouseCursor::ResizeUpDown;
	case CT_EASTWESTRESIZE:   return EMouseCursor::ResizeLeftRight;
	case CT_NORTHEASTSOUTHWESTRESIZE: return EMouseCursor::ResizeSouthWest;
	case CT_NORTHWESTSOUTHEASTRESIZE: return EMouseCursor::ResizeSouthEast;
	case CT_COLUMNRESIZE: return EMouseCursor::ResizeLeftRight;
	case CT_ROWRESIZE:    return EMouseCursor::ResizeUpDown;
	case CT_MOVE:         return EMouseCursor::CardinalCross;
	case CT_VERTICALTEXT: return EMouseCursor::TextEditBeam;
	case CT_CONTEXTMENU:  return EMouseCursor::Default;
	case CT_PROGRESS:     return EMouseCursor::Default;
	case CT_NODROP:       return EMouseCursor::SlashedCircle;
	case CT_NOTALLOWED:   return EMouseCursor::SlashedCircle;
	case CT_ZOOMIN:       return EMouseCursor::Default;
	case CT_ZOOMOUT:      return EMouseCursor::Default;
	case CT_GRAB:         return EMouseCursor::GrabHand;
	case CT_GRABBING:     return EMouseCursor::GrabHandClosed;
	case CT_DND_NONE:     return EMouseCursor::SlashedCircle;
	case CT_DND_MOVE:     return EMouseCursor::GrabHandClosed;
	case CT_DND_COPY:     return EMouseCursor::GrabHandClosed;
	case CT_DND_LINK:     return EMouseCursor::GrabHandClosed;
	case CT_NONE:         return EMouseCursor::None;
	case CT_CUSTOM:       return EMouseCursor::Default;
	default:              return EMouseCursor::Default;
	}
}

int32 GetKeyboardModifiers(const FInputEvent& InputEvent, FKey EventKey)
{
	int32 Modifiers = EVENTFLAG_NONE;
	if (InputEvent.IsShiftDown())
	{
		Modifiers |= EVENTFLAG_SHIFT_DOWN;
	}
	if (InputEvent.IsControlDown())
	{
		Modifiers |= EVENTFLAG_CONTROL_DOWN;
	}
	if (InputEvent.IsAltDown())
	{
		Modifiers |= EVENTFLAG_ALT_DOWN;
	}
	if (InputEvent.IsCommandDown())
	{
		Modifiers |= EVENTFLAG_COMMAND_DOWN;
	}
	if (InputEvent.AreCapsLocked())
	{
		Modifiers |= EVENTFLAG_CAPS_LOCK_ON;
	}

	if (EventKey.IsValid())
	{
		if (EventKey == EKeys::LeftShift || EventKey == EKeys::LeftControl
			|| EventKey == EKeys::LeftAlt || EventKey == EKeys::LeftCommand)
		{
			Modifiers |= EVENTFLAG_IS_LEFT;
		}
		else if (EventKey == EKeys::RightShift || EventKey == EKeys::RightControl
			|| EventKey == EKeys::RightAlt || EventKey == EKeys::RightCommand)
		{
			Modifiers |= EVENTFLAG_IS_RIGHT;
		}

		if (EventKey == EKeys::NumPadZero || EventKey == EKeys::NumPadOne
			|| EventKey == EKeys::NumPadTwo || EventKey == EKeys::NumPadThree
			|| EventKey == EKeys::NumPadFour || EventKey == EKeys::NumPadFive
			|| EventKey == EKeys::NumPadSix || EventKey == EKeys::NumPadSeven
			|| EventKey == EKeys::NumPadEight || EventKey == EKeys::NumPadNine
			|| EventKey == EKeys::Decimal || EventKey == EKeys::Divide
			|| EventKey == EKeys::Multiply || EventKey == EKeys::Subtract
			|| EventKey == EKeys::Add)
		{
			Modifiers |= EVENTFLAG_IS_KEY_PAD;
		}
	}
	return Modifiers;
}

void GetKeyAndCharacterCodes(const FKey& Key, uint32& OutKeyCode, uint32& OutCharacterCode)
{
	const uint32* KeyCodePtr = nullptr;
	const uint32* CharacterCodePtr = nullptr;
	FInputKeyManager::Get().GetCodesFromKey(Key, KeyCodePtr, CharacterCodePtr);

	OutKeyCode = KeyCodePtr ? *KeyCodePtr : 0;
	OutCharacterCode = CharacterCodePtr ? *CharacterCodePtr : 0;

	if (!CharacterCodePtr)
	{
		if (Key == EKeys::Tab)
		{
			OutCharacterCode = static_cast<uint32>('\t');
		}
		else if (Key == EKeys::BackSpace)
		{
			OutCharacterCode = static_cast<uint32>('\b');
		}
		else if (Key == EKeys::Enter)
		{
			OutCharacterCode = static_cast<uint32>('\n');
		}
	}
}

#if PLATFORM_LINUX
namespace
{
// CEF's windows_key_code is the DOM virtual-key code on every platform. It is
// not the SDL/ASCII code that UE reports on Linux (for example, 'q' is 113,
// which CEF interprets as VK_F2). Keep this table explicit so OSR and
// Pixel Streaming input use the same browser-visible key values as desktop UE.
struct FWebNativeLinuxKeyCodeMapping
{
	const FKey* Key;
	uint32 WindowsKeyCode;
	int32 XkbKeyCode;
};

const FWebNativeLinuxKeyCodeMapping* FindLinuxCefKeyCodeMapping(const FKey& Key)
{
	// windows_key_code values come from Chromium keyboard_codes_posix.h. The
	// XKB codes are the X11 physical key codes CEF's NativeKeycodeToDomCode()
	// consumes. They are deliberately not UE's SDL KeySym values.
	static const FWebNativeLinuxKeyCodeMapping KeyMappings[] = {
		{ &EKeys::BackSpace, 0x08, 22 }, { &EKeys::Tab, 0x09, 23 }, { &EKeys::Enter, 0x0D, 36 },
		{ &EKeys::Pause, 0x13, 127 }, { &EKeys::CapsLock, 0x14, 66 }, { &EKeys::Escape, 0x1B, 9 },
		{ &EKeys::SpaceBar, 0x20, 65 }, { &EKeys::PageUp, 0x21, 112 }, { &EKeys::PageDown, 0x22, 117 },
		{ &EKeys::End, 0x23, 115 }, { &EKeys::Home, 0x24, 110 }, { &EKeys::Left, 0x25, 113 },
		{ &EKeys::Up, 0x26, 111 }, { &EKeys::Right, 0x27, 114 }, { &EKeys::Down, 0x28, 116 },
		{ &EKeys::Insert, 0x2D, 118 }, { &EKeys::Delete, 0x2E, 119 },

		{ &EKeys::Zero, 0x30, 19 }, { &EKeys::One, 0x31, 10 }, { &EKeys::Two, 0x32, 11 },
		{ &EKeys::Three, 0x33, 12 }, { &EKeys::Four, 0x34, 13 }, { &EKeys::Five, 0x35, 14 },
		{ &EKeys::Six, 0x36, 15 }, { &EKeys::Seven, 0x37, 16 }, { &EKeys::Eight, 0x38, 17 },
		{ &EKeys::Nine, 0x39, 18 },

		{ &EKeys::A, 0x41, 38 }, { &EKeys::B, 0x42, 56 }, { &EKeys::C, 0x43, 54 },
		{ &EKeys::D, 0x44, 40 }, { &EKeys::E, 0x45, 26 }, { &EKeys::F, 0x46, 41 },
		{ &EKeys::G, 0x47, 42 }, { &EKeys::H, 0x48, 43 }, { &EKeys::I, 0x49, 31 },
		{ &EKeys::J, 0x4A, 44 }, { &EKeys::K, 0x4B, 45 }, { &EKeys::L, 0x4C, 46 },
		{ &EKeys::M, 0x4D, 58 }, { &EKeys::N, 0x4E, 57 }, { &EKeys::O, 0x4F, 32 },
		{ &EKeys::P, 0x50, 33 }, { &EKeys::Q, 0x51, 24 }, { &EKeys::R, 0x52, 27 },
		{ &EKeys::S, 0x53, 39 }, { &EKeys::T, 0x54, 28 }, { &EKeys::U, 0x55, 30 },
		{ &EKeys::V, 0x56, 55 }, { &EKeys::W, 0x57, 25 }, { &EKeys::X, 0x58, 53 },
		{ &EKeys::Y, 0x59, 29 }, { &EKeys::Z, 0x5A, 52 },

		{ &EKeys::LeftCommand, 0x5B, 133 }, { &EKeys::RightCommand, 0x5C, 134 },
		{ &EKeys::NumPadZero, 0x60, 90 }, { &EKeys::NumPadOne, 0x61, 87 }, { &EKeys::NumPadTwo, 0x62, 88 },
		{ &EKeys::NumPadThree, 0x63, 89 }, { &EKeys::NumPadFour, 0x64, 83 }, { &EKeys::NumPadFive, 0x65, 84 },
		{ &EKeys::NumPadSix, 0x66, 85 }, { &EKeys::NumPadSeven, 0x67, 79 }, { &EKeys::NumPadEight, 0x68, 80 },
		{ &EKeys::NumPadNine, 0x69, 81 }, { &EKeys::Multiply, 0x6A, 63 }, { &EKeys::Add, 0x6B, 86 },
		{ &EKeys::Subtract, 0x6D, 82 }, { &EKeys::Decimal, 0x6E, 91 }, { &EKeys::Divide, 0x6F, 106 },

		{ &EKeys::F1, 0x70, 67 }, { &EKeys::F2, 0x71, 68 }, { &EKeys::F3, 0x72, 69 },
		{ &EKeys::F4, 0x73, 70 }, { &EKeys::F5, 0x74, 71 }, { &EKeys::F6, 0x75, 72 },
		{ &EKeys::F7, 0x76, 73 }, { &EKeys::F8, 0x77, 74 }, { &EKeys::F9, 0x78, 75 },
		{ &EKeys::F10, 0x79, 76 }, { &EKeys::F11, 0x7A, 95 }, { &EKeys::F12, 0x7B, 96 },
		{ &EKeys::NumLock, 0x90, 77 }, { &EKeys::ScrollLock, 0x91, 78 },

		// DOM keyCode deliberately uses the generic modifier value. The
		// left/right state is conveyed separately by CEF modifier flags.
		{ &EKeys::LeftShift, 0x10, 50 }, { &EKeys::RightShift, 0x10, 62 },
		{ &EKeys::LeftControl, 0x11, 37 }, { &EKeys::RightControl, 0x11, 105 },
		{ &EKeys::LeftAlt, 0x12, 64 }, { &EKeys::RightAlt, 0x12, 108 },

		{ &EKeys::Semicolon, 0xBA, 47 }, { &EKeys::Equals, 0xBB, 21 }, { &EKeys::Comma, 0xBC, 59 },
		{ &EKeys::Hyphen, 0xBD, 20 }, { &EKeys::Underscore, 0xBD, 20 }, { &EKeys::Period, 0xBE, 60 },
		{ &EKeys::Slash, 0xBF, 61 }, { &EKeys::Tilde, 0xC0, 49 }, { &EKeys::LeftBracket, 0xDB, 34 },
		{ &EKeys::Backslash, 0xDC, 51 }, { &EKeys::RightBracket, 0xDD, 35 },
		{ &EKeys::Apostrophe, 0xDE, 48 }, { &EKeys::Quote, 0xDE, 48 },
	};

	for (const FWebNativeLinuxKeyCodeMapping& Mapping : KeyMappings)
	{
		if (Key == *Mapping.Key)
		{
			return &Mapping;
		}
	}

	return nullptr;
}
}

void PopulateLinuxCefKeyEvent(const FKeyEvent& KeyEvent, CefKeyEvent& OutEvent, bool bKeyUp)
{
	OutEvent.type = bKeyUp ? KEYEVENT_KEYUP : KEYEVENT_RAWKEYDOWN;
	if (const FWebNativeLinuxKeyCodeMapping* Mapping = FindLinuxCefKeyCodeMapping(KeyEvent.GetKey()))
	{
		OutEvent.windows_key_code = static_cast<int>(Mapping->WindowsKeyCode);
		OutEvent.native_key_code = Mapping->XkbKeyCode;
	}
	// Keep both fields at zero for unmapped keys. Passing UE's SDL KeySym here
	// is invalid for CEF/X11 and can be misread as a different physical key.
	OutEvent.unmodified_character = static_cast<char16_t>(KeyEvent.GetCharacter());
	OutEvent.modifiers = GetKeyboardModifiers(KeyEvent, KeyEvent.GetKey());
	// CEF documents is_system_key as always false on non-Windows platforms.
	OutEvent.is_system_key = 0;
}

void PopulateLinuxCefCharEvent(uint32 CharacterCode, int32 Modifiers, CefKeyEvent& OutEvent)
{
	OutEvent.type = KEYEVENT_CHAR;
	OutEvent.windows_key_code = static_cast<int>(CharacterCode);
	OutEvent.character = static_cast<char16_t>(CharacterCode);
	OutEvent.modifiers = Modifiers;
	// native_key_code stays 0. A Unicode character (for example '.') is not an
	// X11/SDL scancode; passing it as one makes Chromium misclassify symbols.
}
#endif

class FWebNativeBrowserTextInputMethodContext final : public ITextInputMethodContext
{
public:
	FWebNativeBrowserTextInputMethodContext(
		const TSharedRef<SWidget>& InOwnerWidget,
		TFunction<void(const FString&)> InSetComposition,
		TFunction<void(const FString&)> InCommitText,
		TFunction<void()> InCancelComposition)
		: OwnerWidget(InOwnerWidget)
		, SetComposition(MoveTemp(InSetComposition))
		, CommitText(MoveTemp(InCommitText))
		, CancelComposition(MoveTemp(InCancelComposition))
	{
	}

	void SetOwnerWidget(const TSharedRef<SWidget>& InOwnerWidget)
	{
		OwnerWidget = InOwnerWidget;
		CachedSlateWindow.Reset();
	}

	void AbortComposition()
	{
		bIsComposing = false;
		CancelComposition();
		ResetComposition();
	}

	bool HasCachedGeometry() const
    {
        return bHasCachedGeometry && CachedGeometry.GetLocalSize().Size() > 0.0f;
    }

    bool UpdateCachedGeometry(const FGeometry& InGeometry)
    {
        const bool bChanged = !bHasCachedGeometry || CachedGeometry != InGeometry;
        CachedGeometry = InGeometry;
        bHasCachedGeometry = true;
        return bChanged;
    }

	bool UpdateCompositionBounds(const CefRange& InSelectedRange, const CefRenderHandler::RectList& InCharacterBounds)
	{
		SelectionRangeBeginIndex = InSelectedRange.from;
		SelectionRangeLength = InSelectedRange.to >= InSelectedRange.from ? InSelectedRange.to - InSelectedRange.from : 0;

		if (CompositionBounds != InCharacterBounds)
		{
			CompositionBounds = InCharacterBounds;
			return true;
		}

		return false;
	}

	void SetFallbackBounds(const CefRect& InBounds)
	{
		FallbackBounds = InBounds;
		bHasFallbackBounds = true;
	}

	bool UpdateTextSelection(const CefString& SelectedText, const CefRange& InSelectedRange)
	{
		SelectionRangeBeginIndex = InSelectedRange.from;
		SelectionRangeLength = InSelectedRange.to >= InSelectedRange.from ? InSelectedRange.to - InSelectedRange.from : 0;
		CompositionBeginIndex = SelectionRangeBeginIndex;
		CompositionSequence.Empty();
		return bIsComposing;
	}

	virtual bool IsComposing() override
	{
		return bIsComposing;
	}

	virtual bool IsReadOnly() override
	{
		return false;
	}

	virtual uint32 GetTextLength() override
	{
		return CompositionSequence.Len();
	}

	virtual void GetSelectionRange(uint32& OutBeginIndex, uint32& OutLength, ECaretPosition& OutCaretPosition) override
	{
		OutBeginIndex = SelectionRangeBeginIndex >= static_cast<uint32>(CompositionBeginIndex)
			? SelectionRangeBeginIndex - CompositionBeginIndex
			: 0;
		OutLength = SelectionRangeLength;
		OutCaretPosition = SelectionCaretPosition;
	}

	virtual void SetSelectionRange(const uint32 InBeginIndex, const uint32 InLength, const ECaretPosition InCaretPosition) override
	{
		SelectionRangeBeginIndex = InBeginIndex + CompositionBeginIndex;
		SelectionRangeLength = InLength;
		SelectionCaretPosition = InCaretPosition;
	}

	virtual void GetTextInRange(const uint32 InBeginIndex, const uint32 InLength, FString& OutString) override
	{
		OutString = CompositionSequence.Mid(InBeginIndex, InLength);
	}

	virtual void SetTextInRange(const uint32 InBeginIndex, const uint32 InLength, const FString& InString) override
	{
		const int32 BeginIndex = FMath::Clamp<int32>(InBeginIndex, 0, CompositionSequence.Len());
		const int32 ReplaceLength = FMath::Clamp<int32>(InLength, 0, CompositionSequence.Len() - BeginIndex);

		FString NewCompositionSequence = CompositionSequence.Left(BeginIndex);
		NewCompositionSequence += InString;
		NewCompositionSequence += CompositionSequence.Mid(BeginIndex + ReplaceLength);

		CompositionSequence = MoveTemp(NewCompositionSequence);
		CompositionString = InString;
		SelectionRangeBeginIndex = CompositionBeginIndex + BeginIndex + InString.Len();
		SelectionRangeLength = 0;
		SelectionCaretPosition = ECaretPosition::Ending;

		SetComposition(CompositionString);
	}

	virtual int32 GetCharacterIndexFromPoint(const FVector2D& InPoint) override
	{
		if (!bHasCachedGeometry)
		{
			return INDEX_NONE;
		}

		const FVector2D LocalPoint = CachedGeometry.AbsoluteToLocal(InPoint);
		const CefPoint CefLocalPoint(FMath::RoundToInt(LocalPoint.X), FMath::RoundToInt(LocalPoint.Y));

		for (uint32 CharacterIndex = 0; CharacterIndex < CompositionBounds.size(); ++CharacterIndex)
		{
			if (CompositionBounds[CharacterIndex].Contains(CefLocalPoint))
			{
				return static_cast<int32>(CharacterIndex);
			}
		}

		return INDEX_NONE;
	}

	virtual bool GetTextBounds(const uint32 InBeginIndex, const uint32 InLength, FVector2D& OutPosition, FVector2D& OutSize) override
	{
		const uint32 BoundsCount = static_cast<uint32>(CompositionBounds.size());
		UE_LOG(LogWebNative, Verbose, TEXT("GetTextBounds: InBegin=%d InLen=%d boundsCount=%d bComposing=%d fallback=%d"), InBeginIndex, InLength, BoundsCount, bIsComposing ? 1 : 0, bHasFallbackBounds ? 1 : 0);
		if (!bHasCachedGeometry)
		{
			UE_LOG(LogWebNative, Warning, TEXT("GetTextBounds: returning false (no cached geometry)"));
			return false;
		}

		FVector2D LocalMin(FLT_MAX, FLT_MAX);
		FVector2D LocalMax(-FLT_MAX, -FLT_MAX);

		if (BoundsCount > 0)
		{
			const uint32 BeginIndex = FMath::Min(InBeginIndex, BoundsCount - 1);
			const uint32 EndIndex = FMath::Min(BeginIndex + FMath::Max<uint32>(InLength, 1), BoundsCount);

			for (uint32 CharacterIndex = BeginIndex; CharacterIndex < EndIndex; ++CharacterIndex)
			{
				const CefRect& Bound = CompositionBounds[CharacterIndex];
				LocalMin.X = FMath::Min(LocalMin.X, static_cast<float>(Bound.x));
				LocalMin.Y = FMath::Min(LocalMin.Y, static_cast<float>(Bound.y));
				LocalMax.X = FMath::Max(LocalMax.X, static_cast<float>(Bound.x + Bound.width));
				LocalMax.Y = FMath::Max(LocalMax.Y, static_cast<float>(Bound.y + Bound.height));
			}
		}
		else if (bHasFallbackBounds)
		{
			UE_LOG(LogWebNative, Verbose, TEXT("GetTextBounds: using fallback bounds (%d,%d %dx%d)"), FallbackBounds.x, FallbackBounds.y, FallbackBounds.width, FallbackBounds.height);
			LocalMin.X = static_cast<float>(FallbackBounds.x);
			LocalMin.Y = static_cast<float>(FallbackBounds.y);
			LocalMax.X = static_cast<float>(FallbackBounds.x + FallbackBounds.width);
			LocalMax.Y = static_cast<float>(FallbackBounds.y + FallbackBounds.height);
		}
		else
		{
			UE_LOG(LogWebNative, Warning, TEXT("GetTextBounds: returning false (no bounds and no fallback)"));
			return false;
		}

		OutPosition = CachedGeometry.LocalToAbsolute(FVector2D::ZeroVector) + LocalMin;
		OutSize = LocalMax - LocalMin;
		return true;
	}

	virtual void GetScreenBounds(FVector2D& OutPosition, FVector2D& OutSize) override
	{
		if (!bHasCachedGeometry)
		{
			if (const TSharedPtr<SWidget> Widget = OwnerWidget.Pin())
			{
				CachedGeometry = Widget->GetTickSpaceGeometry();
				bHasCachedGeometry = true;
			}
		}

		OutPosition = CachedGeometry.GetAccumulatedRenderTransform().GetTranslation();
		OutSize = TransformVector(CachedGeometry.GetAccumulatedRenderTransform(), CachedGeometry.GetLocalSize());
	}

	virtual TSharedPtr<FGenericWindow> GetWindow() override
	{
		if (!FSlateApplication::IsInitialized())
		{
			return nullptr;
		}

		// Resolve the owning Slate window. In 2D this is a real OS window; in 3D
		// UWidgetComponent it is an SVirtualWindow, whose native window is an empty
		// FGenericWindow with a null OS handle that cannot host an IME context.
		const TSharedPtr<SWidget> Widget = OwnerWidget.Pin();
		if (Widget.IsValid())
		{
			if (!CachedSlateWindow.IsValid())
			{
				CachedSlateWindow = FSlateApplication::Get().FindWidgetWindow(Widget.ToSharedRef());
			}
			if (const TSharedPtr<SWindow> SlateWindow = CachedSlateWindow.Pin())
			{
				const TSharedPtr<FGenericWindow> NativeWindow = SlateWindow->GetNativeWindow();
				if (NativeWindow.IsValid() && NativeWindow->GetOSWindowHandle())
				{
					return NativeWindow;
				}
			}
		}

		// Fallback: bind the IME to the game viewport's real OS window so that
		// Chinese IME activation works inside 3D widgets.
		if (GEngine && GEngine->GameViewport)
		{
			const TSharedPtr<SWindow> ViewportWindow = GEngine->GameViewport->GetWindow();
			if (ViewportWindow.IsValid())
			{
				return ViewportWindow->GetNativeWindow();
			}
		}

		return nullptr;
	}

	virtual void BeginComposition() override
	{
		bIsComposing = true;
	}

	virtual void UpdateCompositionRange(const int32 InBeginIndex, const uint32 InLength) override
	{
		CompositionBeginIndex = InBeginIndex;
	}

	virtual void EndComposition() override
	{
		if (!bIsComposing)
		{
			return;
		}

		bIsComposing = false;
		if (!CompositionString.IsEmpty())
		{
			CommitText(CompositionString);
		}
		else
		{
			CancelComposition();
		}
		ResetComposition();
	}

private:
	void ResetComposition()
	{
		CompositionString.Empty();
		CompositionBounds.clear();
	}

	TWeakPtr<SWidget> OwnerWidget;
	TWeakPtr<SWindow> CachedSlateWindow;
	TFunction<void(const FString&)> SetComposition;
	TFunction<void(const FString&)> CommitText;
	TFunction<void()> CancelComposition;
	FGeometry CachedGeometry;
	bool bHasCachedGeometry = false;
	bool bIsComposing = false;
	int32 CompositionBeginIndex = 0;
	uint32 SelectionRangeBeginIndex = 0;
	uint32 SelectionRangeLength = 0;
	ECaretPosition SelectionCaretPosition = ECaretPosition::Ending;
	CefRenderHandler::RectList CompositionBounds;
	CefRect FallbackBounds = {0, 0, 0, 0};
	bool bHasFallbackBounds = false;
	FString CompositionSequence;
	FString CompositionString;
};

// ---------------------------------------------------------------------------
// UMG overlay detection — determines whether another UMG widget (Button,
// EditableText, etc.) is layered ON TOP of a webview at a given screen
// position.  When true, IInputProcessor must let normal Slate hit-testing
// run so the UMG widget receives the event first.
//
// Visibility rules follow Slate's EVisibility exactly:
//   Visible              → widget + children can receive hits
//   Collapsed / Hidden   → skip entirely (not in layout)
//   HitTestInvisible     → skip entire subtree (no hit for widget or children)
//   SelfHitTestInvisible → children can hit, widget itself cannot
//
// All UMG widget types (Button, EditableText, ComboBox, Slider, Image,
// Border, etc.) are treated uniformly — no type-specific code.
// ---------------------------------------------------------------------------

/** Recursively walk the widget tree rooted at Widget looking for any
 *  hit-testable widget that covers ScreenPosition.
 *  Aligns with Slate's EVisibility hit-test rules exactly.
 */
static bool DoesWidgetTreeCoverPosition(TSharedRef<SWidget> Widget, const FVector2D& ScreenPosition)
{
	const EVisibility Visibility = Widget->GetVisibility();

	// Collapsed / Hidden: not in layout.
	// HitTestInvisible: widget and ALL children skip hit-testing.
	if (Visibility == EVisibility::Collapsed ||
		Visibility == EVisibility::Hidden ||
		Visibility == EVisibility::HitTestInvisible)
	{
		return false;
	}

	const FGeometry Geometry = Widget->GetTickSpaceGeometry();
	if (!Geometry.IsUnderLocation(ScreenPosition))
	{
		return false;
	}

	// Check children first — deeper/more-specific hit wins.
	FChildren* Children = Widget->GetChildren();
	if (Children)
	{
		for (int32 i = 0; i < Children->Num(); ++i)
		{
			if (DoesWidgetTreeCoverPosition(Children->GetChildAt(i), ScreenPosition))
			{
				return true;
			}
		}
	}

	// SelfHitTestInvisible: children can receive hits, but the widget
	// itself acts as transparent — events pass through it.
	if (Visibility == EVisibility::SelfHitTestInvisible)
	{
		return false;
	}

	// Visible (and only Visible reaches here): widget covers the point.
	return true;
}

/**
 * Check whether any UMG widget painted ON TOP of the webview (i.e. a
 * sibling with higher Z-order in the same parent panel) covers
 * ScreenPosition.
 *
 * Slate children are painted in array order (index 0 = bottom, highest
 * index = top), so siblings after the webview are "on top".
 */
static bool HasOverlayWidgetAtPosition(TSharedRef<SWebNativeBrowser> WebView, const FVector2D& ScreenPosition)
{
	TSharedPtr<SWidget> Parent = WebView->GetParentWidget();
	if (!Parent.IsValid())
	{
		return false;
	}

	FChildren* Siblings = Parent->GetChildren();
	if (!Siblings || Siblings->Num() <= 1)
	{
		return false;
	}

	// Walk top-to-bottom in paint order (last child = topmost).
	for (int32 i = Siblings->Num() - 1; i >= 0; --i)
	{
		TSharedRef<SWidget> Child = Siblings->GetChildAt(i);

		if (&Child.Get() == &WebView.Get())
		{
			return false; // Reached the webview — nothing above it.
		}

		if (DoesWidgetTreeCoverPosition(Child, ScreenPosition))
		{
			return true;
		}
	}

	return false;
}

class FWebNativeBrowserInputPreProcessor final : public IInputProcessor
{
public:
	virtual void Tick(const float DeltaTime, FSlateApplication& SlateApp, TSharedRef<ICursor> Cursor) override
	{
		TSharedPtr<SWebNativeBrowser> DrainOwner = GTransparentScenePrimitiveBridgeDrainOwner;
		if (DrainOwner.IsValid())
		{
			DrainOwner->FlushDeferredTransparentScenePrimitivePlayerFlags();
		}
	}

	// Helper: transfer keyboard focus to the game viewport so WASD and other
	// keys route to the scene after a pass-through or outer-bounds click.
	static void TryFocusGameViewport(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent)
	{
		if (GEngine && GEngine->GameViewport)
		{
			if (TSharedPtr<SViewport> VP = GEngine->GameViewport->GetGameViewportWidget())
			{
				SlateApp.SetKeyboardFocus(VP, EFocusCause::SetDirectly);
				SlateApp.SetUserFocus(MouseEvent.GetUserIndex(), VP, EFocusCause::SetDirectly);
			}
		}
	}

	static bool IsWebViewInPointerPath(FSlateApplication& SlateApp, const TSharedRef<SWebNativeBrowser>& WebView, const FPointerEvent& MouseEvent)
	{
		const FWidgetPath WidgetsUnderPointer = SlateApp.LocateWindowUnderMouse(
			MouseEvent.GetScreenSpacePosition(),
			SlateApp.GetInteractiveTopLevelWindows(),
			false,
			MouseEvent.GetUserIndex());
		return WidgetsUnderPointer.ContainsWidget(&WebView.Get());
	}

	virtual bool HandleKeyDownEvent(FSlateApplication& SlateApp, const FKeyEvent& InKeyEvent) override
	{
		TSharedPtr<SWebNativeBrowser> WebView = GActiveWebView.Pin();
		return WebView.IsValid() && WebView->ForwardKeyDownFromInputPreProcessor(InKeyEvent);
	}

	virtual bool HandleKeyUpEvent(FSlateApplication& SlateApp, const FKeyEvent& InKeyEvent) override
	{
		TSharedPtr<SWebNativeBrowser> WebView = GActiveWebView.Pin();
		return WebView.IsValid() && WebView->ForwardKeyUpFromInputPreProcessor(InKeyEvent);
	}

	virtual bool HandleMouseMoveEvent(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent) override
	{
		return false;
	}

	virtual bool HandleMouseButtonDownEvent(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent) override
	{
		TSharedPtr<SWebNativeBrowser> WebView = GActiveWebView.Pin();
		if (WebView.IsValid())
		{
			if (WebView->IsWidgetComponentMode())
			{
				// FWidget3DHitTester owns the virtual pointer path. Let Slate
				// route clicks that still hit this browser (or belong to its
				// active capture) without applying any 2D screen-rectangle test.
				if (WebView->HasMouseCaptureByUser(MouseEvent.GetUserIndex(), MouseEvent.GetPointerIndex()) ||
					IsWebViewInPointerPath(SlateApp, WebView.ToSharedRef(), MouseEvent))
				{
					return false;
				}

				// An outer click must still release browser keyboard ownership;
				// otherwise GActiveWebView would keep forwarding keys to CEF.
				GActiveWebView.Reset();
				TryFocusGameViewport(SlateApp, MouseEvent);
				return false;
			}

			const bool bInside = WebView->ContainsScreenPosition(MouseEvent.GetScreenSpacePosition());
			if (bInside)
			{
				if (HasOverlayWidgetAtPosition(WebView.ToSharedRef(), MouseEvent.GetScreenSpacePosition()))
				{
					GActiveWebView.Reset();
					SlateApp.ReleaseAllPointerCapture();
					TryFocusGameViewport(SlateApp, MouseEvent);
					return false;
				}

				if (WebView->ShouldMouseEventPassThrough(WebView->GetTickSpaceGeometry(), MouseEvent, true))
				{
					GActiveWebView.Reset();
					SlateApp.ReleaseAllPointerCapture();
					TryFocusGameViewport(SlateApp, MouseEvent);
					return false;
				}

				if (WebView->ForwardMouseButtonDownFromInputPreProcessor(MouseEvent))
				{
					return true;
				}

				GActiveWebView.Reset();
			}
			else
			{
				GActiveWebView.Reset();
				SlateApp.ReleaseAllPointerCapture();
				TryFocusGameViewport(SlateApp, MouseEvent);
			}
		}
		return false;
	}

	virtual bool HandleMouseButtonUpEvent(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent) override
	{
		TSharedPtr<SWebNativeBrowser> WebView = GActiveWebView.Pin();
		if (WebView.IsValid())
		{
			if (WebView->IsWidgetComponentMode())
			{
				if (WebView->HasMouseCaptureByUser(MouseEvent.GetUserIndex(), MouseEvent.GetPointerIndex()) ||
					IsWebViewInPointerPath(SlateApp, WebView.ToSharedRef(), MouseEvent))
				{
					// The 3D mouse-down captures immediately, so normal Slate
					// routing delivers the matching mouse-up even outside the quad.
					return false;
				}

				// Defensive fallback for capture loss between Down and Up. CEF
				// must receive the release, while Slate still continues normal
				// processing to finish its platform-level button state.
				if (WebView->OwnsMouseButtonSequence(MouseEvent.GetEffectingButton()))
				{
					WebView->ForwardMouseButtonUpFromInputPreProcessor(MouseEvent);
				}
				return false;
			}

			// A web-owned Down must always receive its matching Up, even if the
			// cursor moved onto a transparent pixel/overlay before Slate established
			// capture. Re-evaluating alpha first can strand CEF's pressed state and
			// break HTML sliders or drag operations.
			if (WebView->OwnsMouseButtonSequence(MouseEvent.GetEffectingButton()))
			{
				if (WebView->ForwardMouseButtonUpFromInputPreProcessor(MouseEvent))
				{
					SlateApp.ReleaseAllPointerCapture();
					return true;
				}
			}

			if (WebView->ContainsScreenPosition(MouseEvent.GetScreenSpacePosition()))
			{
				if (HasOverlayWidgetAtPosition(WebView.ToSharedRef(), MouseEvent.GetScreenSpacePosition()))
				{
					GActiveWebView.Reset();
					SlateApp.ReleaseAllPointerCapture();
					TryFocusGameViewport(SlateApp, MouseEvent);
					return false;
				}

				if (WebView->ShouldMouseEventPassThrough(WebView->GetTickSpaceGeometry(), MouseEvent, false))
				{
					GActiveWebView.Reset();
					SlateApp.ReleaseAllPointerCapture();
					TryFocusGameViewport(SlateApp, MouseEvent);
					return false;
				}

				if (WebView->ForwardMouseButtonUpFromInputPreProcessor(MouseEvent))
				{
					// ForwardMouseButtonUp discards the FReply returned by
					// OnMouseButtonUp (which may contain ReleaseMouseCapture).
					// We must release capture here so that subsequent
					// ShouldMouseEventPassThrough calls are not blocked by
					// HasMouseCapture() returning true.
					SlateApp.ReleaseAllPointerCapture();
					return true;
				}
			}
			else
			{
				GActiveWebView.Reset();
				SlateApp.ReleaseAllPointerCapture();
				TryFocusGameViewport(SlateApp, MouseEvent);
			}
		}
		return false;
	}

	virtual const TCHAR* GetDebugName() const override
	{
		return TEXT("WebNativeBrowserInput");
	}
};

void EnsureInputPreProcessorRegistered()
{
	if (!GInputPreProcessor.IsValid() && FSlateApplication::IsInitialized())
	{
		GInputPreProcessor = MakeShared<FWebNativeBrowserInputPreProcessor>();
		FSlateApplication::Get().RegisterInputPreProcessor(GInputPreProcessor);
	}
}
}

struct SWebNativeBrowser::FImpl final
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
	// Resolve DragOperationsMask ambiguity between CefRenderHandler and CefDragHandler
	using CefRenderHandler::DragOperationsMask;
	struct FQueuedMessage
	{
		FQueuedMessage(FString&& InFunctionName, FString&& InMessageBody)
			: FunctionName(MoveTemp(InFunctionName))
			, MessageBody(MoveTemp(InMessageBody))
		{
		}

		FString FunctionName;
		FString MessageBody;
	};

	FImpl(SWebNativeBrowser* InOwner, FString InInitialURL, FIntPoint InViewSize, int32 InFrameRate, bool bInUseAcceleratedPaint, bool bInAllowCpuRenderFallback, bool bInTransparentBackground, int32 InMessageDispatchBudgetPerFrame, bool bInShowPerformanceMonitor, bool bInShowDownloadNotification, FWebNativeBrowserNativeMessageDelegate InOnMessage, FWebNativeBrowserLoadStateDelegate InOnLoadStateChanged, FWebNativeBrowserUrlChangedDelegate InOnUrlChanged, FWebNativeBrowserBeforePopupDelegate InOnBeforePopup, FWebNativeBrowserLoadEndDelegate InOnLoadEnd)
		: Owner(InOwner)
		, InitialURL(MoveTemp(InInitialURL))
		, ViewSize(InViewSize)
		, FrameRate(FMath::Clamp(InFrameRate, 1, 120))
		, bWantsAcceleratedPaint(bInUseAcceleratedPaint)
		, bAllowCpuRenderFallback(bInAllowCpuRenderFallback)
		, bTransparentBackground(bInTransparentBackground)
		, MessageDispatchBudgetPerFrame(FMath::Max(1, InMessageDispatchBudgetPerFrame))
		, bShowPerformanceMonitor(bInShowPerformanceMonitor)
		, bShowDownloadNotification(bInShowDownloadNotification)
		, OnMessage(MoveTemp(InOnMessage))
		, OnLoadStateChanged(MoveTemp(InOnLoadStateChanged))
		, OnUrlChanged(MoveTemp(InOnUrlChanged))
		, OnBeforePopupDelegate(MoveTemp(InOnBeforePopup))
		, OnLoadEndDelegate(MoveTemp(InOnLoadEnd))
	{
		DesiredWindowlessFrameRate.Store(FrameRate);
		FScopeLock Lock(&URLLock);
		CurrentPageURL = InitialURL;
	}

	~FImpl()
	{
		CloseDevTools();
		Close();
		DestroyTextInputContext();
#if PLATFORM_WINDOWS
		if (GpuSharedTextureMutex)
		{
			ReleaseMutex(GpuSharedTextureMutex);
			CloseHandle(GpuSharedTextureMutex);
			GpuSharedTextureMutex = NULL;
		}
#endif
	}

	void DetachOwner()
	{
		// Stop every producer before releasing the widget-owned render
		// resources. Producers check this flag again while holding their queue
		// lock, so no message/frame can be appended after the reset below.
		{
			FScopeLock RenderingStateGuard(&RenderingStateLock);
			bClosing.Store(true);
			// Invalidate any queued CEF-UI rendering-state task before detaching the
			// widget. A late "restore" task must never revive painting during close.
			++RenderingStateSerial;
		}
		{
			FScopeLock Lock(&OwnerLock);
			Owner = nullptr;
		}

		OnMessage.Unbind();
		OnLoadStateChanged.Unbind();
		OnUrlChanged.Unbind();
		OnBeforePopupDelegate.Unbind();
		OnLoadEndDelegate.Unbind();

		{
			FScopeLock Lock(&MessageQueueLock);
			PendingMessages.Reset();
			PendingMessageReadIndex = 0;
		}
		{
			FScopeLock Lock(&OutgoingMessageLock);
			OutgoingMessages.Reset();
		}
		{
			FScopeLock Lock(&FrameLock);
			PendingFrame.Reset();
			PendingDirtyRects.Reset();
			PendingWidth = 0;
			PendingHeight = 0;
			CpuViewFrame.Reset();
			CpuViewWidth = 0;
			CpuViewHeight = 0;
			CpuPopupFrame.Reset();
			CpuPopupWidth = 0;
			CpuPopupHeight = 0;
			bCpuPopupVisible = false;
			bHasPendingFrame = false;
		}
		DestroyTextInputContext();
	}

	void CreateBrowser()
	{
		FWebNativeBrowserCoreModule& CefModule = FWebNativeBrowserCoreModule::Get();
		UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: CreateBrowser() called, URL='%s', bExisting=%d, bCefInitialized=%d, accelerated_paint=%d"),
			*InitialURL,
			Browser ? 1 : 0,
			CefModule.EnsureCefInitialized() ? 1 : 0,
			bAcceleratedPaintEnabled ? 1 : 0);
		if (Browser || !CefModule.EnsureCefInitialized())
		{
			UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: CreateBrowser() early-out: Browser=%p, CefInitialized=%d"),
				(CefBrowser*)Browser.get(),
				CefModule.IsCefInitialized() ? 1 : 0);
			return;
		}

		CefWindowInfo WindowInfo;
#if PLATFORM_WINDOWS
		WindowInfo.SetAsWindowless(GetDesktopWindow());
#else
		WindowInfo.SetAsWindowless(kNullWindowHandle);
#endif

		bAcceleratedPaintEnabled = false;
		UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: CreateBrowser accelerated-paint check: bWantsAcceleratedPaint=%d, RHI_supported=%d, bAllowCpuFallback=%d"),
			bWantsAcceleratedPaint ? 1 : 0,
			FWebNativeBrowserRHIHelper::IsSupported() ? 1 : 0,
			bAllowCpuRenderFallback ? 1 : 0);
#if PLATFORM_WINDOWS
		if (bWantsAcceleratedPaint && FWebNativeBrowserRHIHelper::IsSupported())
		{
			const bool bUseMutex = FWebNativeBrowserCoreModule::Get().GetRuntimeOptions().bGpuSharedMutexPerAdapter;
			if (bUseMutex)
			{
				// 多实例 GPU 共享纹理互斥：按 Adapter LUID 分区
				// 每个物理 GPU 只允许一个 CEF 实例启用 shared_texture，
				// 避免同 GPU 上多个进程的 D3D12 共享纹理竞争导致 TDR/GPU 崩溃。
				// 多 GPU 集群（如 8 卡渲染节点）可同时有 8 个 GPU 加速实例。
				// 设置 gpu_shared_mutex_per_adapter=false 可禁用此互斥，
				// 允许所有实例直接使用 GPU（等 NVIDIA 修复驱动 Bug 后用）。
				{
					const uint64 AdapterLuid = FWebNativeBrowserRHIHelper::GetRHIAdapterLuid();
					const FString MutexName = FString::Printf(
						TEXT("Global\\WebNativeBrowser_GPU_SharedTexture_%X_%X"),
						static_cast<uint32>(AdapterLuid >> 32),
						static_cast<uint32>(AdapterLuid & 0xFFFFFFFF));
					GpuSharedTextureMutex = CreateMutexW(NULL, false, *MutexName);
				}
				if (GpuSharedTextureMutex)
				{
					DWORD WaitResult = WaitForSingleObject(GpuSharedTextureMutex, 0);
					if (WaitResult == WAIT_OBJECT_0 || WaitResult == WAIT_ABANDONED)
					{
						WindowInfo.shared_texture_enabled = 1;
						bAcceleratedPaintEnabled = true;
						UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: GPU shared texture mutex acquired, accelerated paint ENABLED."));
					}
					else
					{
						// 互斥锁被其他实例持有，释放句柄，降级到 CPU 渲染
						CloseHandle(GpuSharedTextureMutex);
						GpuSharedTextureMutex = NULL;
						UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: GPU shared texture mutex held by another instance, falling back to CPU rendering."));
					}
				}
				else
				{
					UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: Failed to create GPU shared texture mutex (err=%lu), falling back to CPU rendering."), GetLastError());
				}
			}
			else
			{
				// 互斥锁被配置关闭，所有实例直接启用 GPU 加速
				// （适用于 NVIDIA 已修复 D3D12 共享纹理 Bug 的场景）
				WindowInfo.shared_texture_enabled = 1;
				bAcceleratedPaintEnabled = true;
				UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: GPU shared texture mutex DISABLED by config, accelerated paint ENABLED for all instances."));
			}
		}
		else if (bWantsAcceleratedPaint && !bAllowCpuRenderFallback)
		{
			UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: GPU rendering was requested but the active RHI cannot use CEF shared textures. Creating a CPU-rendered browser anyway."));
		}

#elif PLATFORM_LINUX
		if (bWantsAcceleratedPaint && FWebNativeBrowserRHIHelper::IsSupported())
		{
			bAcceleratedPaintEnabled = true;
			WindowInfo.shared_texture_enabled = 1;
			UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: Linux accelerated paint ENABLED"));
		}
		else
		{
			UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: Linux accelerated paint DISABLED. Reasons: wants=%d, rhi=%d, fallback=%d"),
				bWantsAcceleratedPaint ? 1 : 0,
				FWebNativeBrowserRHIHelper::IsSupported() ? 1 : 0,
				bAllowCpuRenderFallback ? 1 : 0);
		}
		WindowInfo.external_begin_frame_enabled = 1;
#endif

		CefBrowserSettings BrowserSettings;
		BrowserSettings.windowless_frame_rate = FrameRate;
		BrowserSettings.background_color = bTransparentBackground
			? CefColorSetARGB(0, 0, 0, 0)
			: CefColorSetARGB(255, 255, 255, 255);

		CefBrowserHost::CreateBrowser(
			WindowInfo,
			this,
			std::string(TCHAR_TO_UTF8(*NormalizeURL(InitialURL))),
			BrowserSettings,
			nullptr,
			nullptr);
	}

	void Close()
	{
		CefRefPtr<CefBrowser> BrowserSnapshot;
		{
			FScopeLock RenderingStateGuard(&RenderingStateLock);
			bClosing.Store(true);
			++RenderingStateSerial;
			BrowserSnapshot = Browser;
		}
		if (BrowserSnapshot)
		{
#if PLATFORM_LINUX
			// Unregister from the bridge BEFORE CloseBrowser to guarantee
			// no V8 handler can access this FImpl after it starts shutting down.
			// OnBeforeClose may fire asynchronously on the CEF UI thread, which
			// is too late — the renderer thread could still call EnqueueMessage
			// in the gap between CloseBrowser() and OnBeforeClose().
			WNBUnregisterBrowserImpl(BrowserSnapshot->GetIdentifier());
#endif
			BrowserSnapshot->GetHost()->CloseBrowser(true);
			// Browser is assigned and cleared on CEF UI. Keeping ownership on one
			// thread prevents a queued UI state task from racing a game-thread write.
		}
	}

	// Convert a local file path to a file:// URL if needed.
	// If the input already has a "://" scheme (http://, file://, etc.) it is returned as-is.
	static FString NormalizeURL(const FString& URL)
	{
		if (URL.IsEmpty() || URL.Contains(TEXT("://")))
		{
			return URL;
		}
		// Detect local file paths:
		//   Linux:   /home/user/file.html
		//   Windows: C:\path\to\file.html or \\server\share\file.html
		if (URL.StartsWith(TEXT("/")) || URL.StartsWith(TEXT("\\")) ||
			(URL.Len() >= 2 && FChar::IsAlpha(URL[0]) && URL[1] == ':'))
		{
			FString FilePath = URL;
			FilePath.ReplaceInline(TEXT("\\"), TEXT("/"));
			return FString::Printf(TEXT("file:///%s"), *FilePath);
		}
		// Detect host:port patterns (e.g. 127.0.0.1:8080, localhost:3000)
		// CEF treats these as search queries without a scheme, so prepend http://
		// Match: digits/dots/word-chars followed by colon and digits
		int32 ColonPos = URL.Find(TEXT(":"), ESearchCase::CaseSensitive);
		if (ColonPos > 0)
		{
			FString HostPart = URL.Left(ColonPos);
			FString PortPart = URL.Mid(ColonPos + 1);
			// Host must be alphanumeric, dots, or hyphens (IP or hostname)
			// Port must be all digits
			bool bValidHost = true;
			for (int32 i = 0; i < HostPart.Len(); ++i)
			{
				TCHAR Ch = HostPart[i];
				if (!FChar::IsAlnum(Ch) && Ch != '.' && Ch != '-')
				{
					bValidHost = false;
					break;
				}
			}
			bool bValidPort = !PortPart.IsEmpty();
			for (int32 i = 0; i < PortPart.Len(); ++i)
			{
				if (!FChar::IsDigit(PortPart[i]))
				{
					bValidPort = false;
					break;
				}
			}
			if (bValidHost && bValidPort)
			{
				return FString::Printf(TEXT("http://%s"), *URL);
			}
		}
		return URL;
	}

	void LoadURL(const FString& URL)
	{
		FString FinalURL = NormalizeURL(URL);
		UE_LOG(LogWebNative, Log, TEXT("CEF LoadURL: %s"), *FinalURL);
		{
			FScopeLock Lock(&URLLock);
			// InitialURL is the desired/pending URL. It is also consumed by
			// OnAfterCreated when the browser finishes asynchronous creation.
			// Keep it distinct from CurrentPageURL so a late OnAddressChange
			// (e.g. the initial page still loading) cannot overwrite it.
			InitialURL = FinalURL;
			CurrentPageURL = FinalURL;
		}
		if (Browser && Browser->GetMainFrame())
		{
			Browser->GetMainFrame()->LoadURL(std::string(TCHAR_TO_UTF8(*FinalURL)));
		}
		// If the browser hasn't been created yet (async), the URL is stored
		// in InitialURL and will be applied in OnAfterCreated.
	}

	void SetCurrentPageURL(const FString& URL)
	{
		// Address change notifications (OnAddressChange) only track the actual
		// page URL. They must NOT touch InitialURL, which remains the desired
		// pending URL until OnAfterCreated consumes it.
		FScopeLock Lock(&URLLock);
		CurrentPageURL = URL;
	}

	FString GetCurrentPageURLSnapshot() const
	{
		FScopeLock Lock(&URLLock);
		return CurrentPageURL.IsEmpty() ? InitialURL : CurrentPageURL;
	}

	void Reload(bool bIgnoreCache)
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

	void GoBack()
	{
		if (Browser && Browser->CanGoBack())
		{
			Browser->GoBack();
		}
	}

	void GoForward()
	{
		if (Browser && Browser->CanGoForward())
		{
			Browser->GoForward();
		}
	}

	void ExecuteJavaScript(const FString& Script)
	{
		if (Browser && Browser->GetMainFrame())
		{
			Browser->GetMainFrame()->ExecuteJavaScript(
				std::string(TCHAR_TO_UTF8(*Script)),
				Browser->GetMainFrame()->GetURL(),
				0);
		}
	}

	void SendMessageToJavaScript(const FString& FunctionName, const FString& MessageBody)
	{
		if (bClosing.Load())
		{
			return;
		}

		FScopeLock Lock(&OutgoingMessageLock);
		if (bClosing.Load())
		{
			return;
		}
		OutgoingMessages.Emplace(FunctionName, MessageBody);
	}

	void FlushMessagesToJS()
	{
		if (bClosing.Load())
		{
			return;
		}

		TArray<TPair<FString, FString>> Messages;
		{
			FScopeLock Lock(&OutgoingMessageLock);
			if (bClosing.Load() || OutgoingMessages.Num() == 0)
			{
				return;
			}
			Messages = MoveTemp(OutgoingMessages);
			OutgoingMessages.Reset();
		}

		CefRefPtr<CefFrame> MainFrame = Browser ? Browser->GetMainFrame() : nullptr;
		if (!MainFrame)
		{
			// Browser creation is asynchronous. Keep messages queued until its
			// main frame exists, and prepend them ahead of messages produced
			// concurrently after the snapshot above.
			FScopeLock Lock(&OutgoingMessageLock);
			if (bClosing.Load())
			{
				return;
			}
			TArray<TPair<FString, FString>> NewerMessages = MoveTemp(OutgoingMessages);
			OutgoingMessages = MoveTemp(Messages);
			OutgoingMessages.Reserve(OutgoingMessages.Num() + NewerMessages.Num());
			for (TPair<FString, FString>& NewerMessage : NewerMessages)
			{
				OutgoingMessages.Add(MoveTemp(NewerMessage));
			}
			return;
		}

		if (Messages.Num() == 1)
		{
			// 单条消息走简单 IPC，避免共享内存开销
#if PLATFORM_LINUX
			if (FWebNativeBrowserCoreModule::Get().GetRuntimeOptions().bLinuxSingleProcess)
			{
				// 单进程：绕过 SendProcessMessage（Mojo IPC 不可用），直接执行 JS
				const std::string NameUtf8 = WNBFStringToUtf8(Messages[0].Key);
				const std::string BodyUtf8 = WNBFStringToUtf8(Messages[0].Value);
				const std::string Script = WNBMakeDispatchScriptLocal(NameUtf8, BodyUtf8);
				MainFrame->ExecuteJavaScript(Script, MainFrame->GetURL(), 0);
			}
			else
			{
				// 多进程：走 IPC 发送到 Helper 子进程
				CefRefPtr<CefProcessMessage> Message = CefProcessMessage::Create(WNNativeMessageUEToJs);
				CefRefPtr<CefListValue> Arguments = Message->GetArgumentList();
				Arguments->SetString(0, WNBFStringToUtf8(Messages[0].Key));
				Arguments->SetString(1, WNBFStringToUtf8(Messages[0].Value));
				MainFrame->SendProcessMessage(PID_RENDERER, Message);
			}
#else
			CefRefPtr<CefProcessMessage> Message = CefProcessMessage::Create(WNNativeMessageUEToJs);
			CefRefPtr<CefListValue> Arguments = Message->GetArgumentList();
			Arguments->SetString(0, WNBFStringToUtf8(Messages[0].Key));
			Arguments->SetString(1, WNBFStringToUtf8(Messages[0].Value));
			MainFrame->SendProcessMessage(PID_RENDERER, Message);
#endif
		}
		else
		{
#if PLATFORM_LINUX
			if (FWebNativeBrowserCoreModule::Get().GetRuntimeOptions().bLinuxSingleProcess)
			{
				// 单进程：直接在主帧上执行批量 JS 脚本
				const std::string FrameUrl = MainFrame->GetURL();
				std::vector<std::string> BatchScripts;
				if (WNBBuildLinuxBatchScriptChunks(Messages, BatchScripts))
				{
					for (const std::string& Script : BatchScripts)
					{
						MainFrame->ExecuteJavaScript(Script, FrameUrl, 0);
					}
				}
				else
				{
					// Oversized payload fallback: preserve every message and its
					// ordering rather than dropping the batch.
					for (const TPair<FString, FString>& Message : Messages)
					{
						const std::string NameUtf8 = WNBFStringToUtf8(Message.Key);
						const std::string BodyUtf8 = WNBFStringToUtf8(Message.Value);
						const std::string Script = WNBMakeDispatchScriptLocal(NameUtf8, BodyUtf8);
						MainFrame->ExecuteJavaScript(Script, FrameUrl, 0);
					}
				}
			}
			else
			{
				// 多进程：走共享内存批量路径
				SendMessageToJavaScriptBatch(MainFrame, Messages);
			}
#else
			// 多条消息走共享内存批量路径
			SendMessageToJavaScriptBatch(MainFrame, Messages);
#endif
		}
	}

	void SendMessageToJavaScriptBatch(
		const CefRefPtr<CefFrame>& MainFrame,
		const TArray<TPair<FString, FString>>& Messages)
	{
		if (!MainFrame || Messages.Num() == 0)
		{
			return;
		}

		constexpr size_t HeaderBytes = sizeof(uint32) * 3;
		constexpr size_t EntryHeaderBytes = sizeof(uint32) * 2;
		TArray<std::string> ChunkNames;
		TArray<std::string> ChunkBodies;
		ChunkNames.Reserve(FMath::Min(Messages.Num(), WNUEToJSMaxBatchMessages));
		ChunkBodies.Reserve(FMath::Min(Messages.Num(), WNUEToJSMaxBatchMessages));
		size_t ChunkBytes = HeaderBytes;

		auto SendSingleFallback = [&MainFrame](const std::string& Name, const std::string& Body)
		{
			CefRefPtr<CefProcessMessage> Message = CefProcessMessage::Create(WNNativeMessageUEToJs);
			CefRefPtr<CefListValue> Arguments = Message->GetArgumentList();
			Arguments->SetString(0, Name);
			Arguments->SetString(1, Body);
			MainFrame->SendProcessMessage(PID_RENDERER, Message);
		};

		auto SendChunk = [&]()
		{
			const int32 Count = ChunkNames.Num();
			if (Count == 0)
			{
				return;
			}

			CefRefPtr<CefSharedProcessMessageBuilder> Builder =
				CefSharedProcessMessageBuilder::Create(WNNativeMessageUEToJsBatch, ChunkBytes);
			if (!Builder || !Builder->IsValid() || Builder->Size() != ChunkBytes || !Builder->Memory())
			{
				for (int32 Index = 0; Index < Count; ++Index)
				{
					SendSingleFallback(ChunkNames[Index], ChunkBodies[Index]);
				}
				ChunkNames.Reset();
				ChunkBodies.Reset();
				ChunkBytes = HeaderBytes;
				return;
			}

			uint8* DataPtr = static_cast<uint8*>(Builder->Memory());
			WriteUInt32ToBytes(DataPtr, WNUEToJSBatchMagic);
			WriteUInt32ToBytes(DataPtr, WNUEToJSBatchVersion);
			WriteUInt32ToBytes(DataPtr, static_cast<uint32>(Count));

			for (int32 Index = 0; Index < Count; ++Index)
			{
				const std::string& Name = ChunkNames[Index];
				const std::string& Body = ChunkBodies[Index];
				WriteUInt32ToBytes(DataPtr, static_cast<uint32>(Name.size()));
				WriteUInt32ToBytes(DataPtr, static_cast<uint32>(Body.size()));
				if (!Name.empty())
				{
					FMemory::Memcpy(DataPtr, Name.data(), Name.size());
					DataPtr += Name.size();
				}
				if (!Body.empty())
				{
					FMemory::Memcpy(DataPtr, Body.data(), Body.size());
					DataPtr += Body.size();
				}
			}

			CefRefPtr<CefProcessMessage> OutMessage = Builder->Build();
			if (!OutMessage)
			{
				// Shared-memory finalization can fail under memory pressure.
				// Preserve the exact order by retrying this chunk on the
				// established single-message IPC path.
				for (int32 Index = 0; Index < Count; ++Index)
				{
					SendSingleFallback(ChunkNames[Index], ChunkBodies[Index]);
				}
			}
			else
			{
				MainFrame->SendProcessMessage(PID_RENDERER, OutMessage);
			}

			ChunkNames.Reset();
			ChunkBodies.Reset();
			ChunkBytes = HeaderBytes;
		};

		for (const TPair<FString, FString>& Message : Messages)
		{
			std::string NameUtf8 = WNBFStringToUtf8(Message.Key);
			std::string BodyUtf8 = WNBFStringToUtf8(Message.Value);

			const bool bLengthsFitWireFormat =
				NameUtf8.size() <= static_cast<size_t>(MAX_uint32)
				&& BodyUtf8.size() <= static_cast<size_t>(MAX_uint32);
			const size_t EntryBytes = bLengthsFitWireFormat
				? EntryHeaderBytes + NameUtf8.size() + BodyUtf8.size()
				: WNUEToJSMaxBatchBytes + 1;

			if (!bLengthsFitWireFormat || EntryBytes > WNUEToJSMaxBatchBytes - HeaderBytes)
			{
				SendChunk();
				SendSingleFallback(NameUtf8, BodyUtf8);
				continue;
			}

			if (ChunkNames.Num() >= WNUEToJSMaxBatchMessages
				|| EntryBytes > WNUEToJSMaxBatchBytes - ChunkBytes)
			{
				SendChunk();
			}

			ChunkBytes += EntryBytes;
			ChunkNames.Add(MoveTemp(NameUtf8));
			ChunkBodies.Add(MoveTemp(BodyUtf8));
		}

		SendChunk();
	}

	void SendMessageToJavaScriptOnGameThread(FString FunctionName, FString MessageBody)
	{
		AddRef();
		AsyncTask(ENamedThreads::GameThread, [this, FunctionName = MoveTemp(FunctionName), MessageBody = MoveTemp(MessageBody)]() mutable
		{
			SendMessageToJavaScript(FunctionName, MessageBody);
			Release();
		});
	}

	int32 GetBrowserIdentifier() const
	{
		return Browser ? Browser->GetIdentifier() : -1;
	}

	void OpenRemoteDevTools()
	{
		if (!Browser)
		{
			return;
		}

		const FString PreferredURL = GetCurrentPageURLSnapshot();
		const FString TargetListURL = GetRemoteDebuggingBaseURL() + TEXT("/json/list");
		TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
		Request->SetURL(TargetListURL);
		Request->SetVerb(TEXT("GET"));
		Request->SetTimeout(2.0f);

		AddRef();
		Request->OnProcessRequestComplete().BindLambda(
			[this, PreferredURL](FHttpRequestPtr RequestPtr, FHttpResponsePtr Response, bool bSucceeded)
			{
				FString LaunchURL = GetRemoteDebuggingBaseURL();
				if (bSucceeded && Response.IsValid() && EHttpResponseCodes::IsOk(Response->GetResponseCode()))
				{
					FString DevToolsURL;
					if (FindDevToolsFrontendURL(Response->GetContentAsString(), PreferredURL, DevToolsURL))
					{
						LaunchURL = DevToolsURL;
					}
				}

				UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: opening DevTools for page=\"%s\" url=\"%s\""), *PreferredURL, *LaunchURL);
				OpenDevToolsWindowOnGameThread(MoveTemp(LaunchURL));
				Release();
			});

		if (!Request->ProcessRequest())
		{
			OpenDevToolsWindowOnGameThread(GetRemoteDebuggingBaseURL());
			Release();
		}
	}

	void OpenDevToolsWindowOnGameThread(FString DevToolsURL)
	{
		AddRef();
		AsyncTask(ENamedThreads::GameThread, [this, DevToolsURL = MoveTemp(DevToolsURL)]() mutable
		{
			if (!Owner || !Browser)
			{
				Release();
				return;
			}

			FPlatformProcess::LaunchURL(*DevToolsURL, nullptr, nullptr);
			Release();
		});
	}

	void ShowDevTools()
	{
		OpenRemoteDevTools();
	}

	void CloseDevTools()
	{
		if (DevToolsWindowState.IsValid())
		{
			TSharedPtr<FWebNativeDevToolsWindow> WindowState = DevToolsWindowState;
			DevToolsWindowState.Reset();
			WindowState->Close();
		}
	}

	void ToggleDevTools()
	{
		ShowDevTools();
	}

	void SetOnMessage(FWebNativeBrowserNativeMessageDelegate InOnMessage)
	{
		OnMessage = MoveTemp(InOnMessage);
	}

	void SetMessageDispatchBudgetPerFrame(int32 InMessageDispatchBudgetPerFrame)
	{
		MessageDispatchBudgetPerFrame = FMath::Max(1, InMessageDispatchBudgetPerFrame);
	}

	int32 GetMessageDispatchBudgetPerFrame() const
	{
		return MessageDispatchBudgetPerFrame;
	}

	void SetOnLoadStateChanged(FWebNativeBrowserLoadStateDelegate InOnLoadStateChanged)
	{
		OnLoadStateChanged = MoveTemp(InOnLoadStateChanged);
	}

	void SetOnUrlChanged(FWebNativeBrowserUrlChangedDelegate InOnUrlChanged)
	{
		OnUrlChanged = MoveTemp(InOnUrlChanged);
	}

	void SetOnBeforePopup(FWebNativeBrowserBeforePopupDelegate InOnBeforePopup)
	{
		OnBeforePopupDelegate = MoveTemp(InOnBeforePopup);
	}

	void SetOnLoadEnd(FWebNativeBrowserLoadEndDelegate InOnLoadEnd)
	{
		OnLoadEndDelegate = MoveTemp(InOnLoadEnd);
	}

	bool HandleSharedBatchMessage(CefRefPtr<CefProcessMessage> Message)
	{
		if (!Message || bClosing.Load())
		{
			return true;
		}

		CefRefPtr<CefSharedMemoryRegion> Region = Message->GetSharedMemoryRegion();
		if (!Region || !Region->IsValid() || !Region->Memory()
			|| Region->Size() < sizeof(uint32) * 3
			|| Region->Size() > WNUEToJSMaxBatchBytes)
		{
			return true;
		}

		const uint8* ReadPtr = static_cast<const uint8*>(Region->Memory());
		const uint8* const End = ReadPtr + Region->Size();

		uint32 Magic = 0;
		uint32 Version = 0;
		uint32 Count = 0;
		if (!ReadUInt32FromBytes(ReadPtr, End, Magic)
			|| !ReadUInt32FromBytes(ReadPtr, End, Version)
			|| !ReadUInt32FromBytes(ReadPtr, End, Count)
			|| Magic != WNSharedBatchMagic
			|| Version != WNSharedBatchVersion)
		{
			return true;
		}

		// Decode the complete batch before taking MessageQueueLock. The shared
		// memory format needs at least two uint32 lengths per message, so reject
		// impossible counts before reserving from untrusted input.
		const size_t RemainingBytes = static_cast<size_t>(End - ReadPtr);
		if (Count > static_cast<uint32>(MAX_int32)
			|| static_cast<size_t>(Count) > RemainingBytes / (sizeof(uint32) * 2))
		{
			return true;
		}

		TArray<FQueuedMessage> DecodedMessages;
		DecodedMessages.Reserve(static_cast<int32>(Count));
		for (uint32 Index = 0; Index < Count; ++Index)
		{
			uint32 NameLength = 0;
			uint32 BodyLength = 0;
			if (!ReadUInt32FromBytes(ReadPtr, End, NameLength)
				|| !ReadUInt32FromBytes(ReadPtr, End, BodyLength)
				|| static_cast<size_t>(NameLength) > static_cast<size_t>(End - ReadPtr))
			{
				return true;
			}

			const uint8* const NameData = ReadPtr;
			ReadPtr += NameLength;
			if (static_cast<size_t>(BodyLength) > static_cast<size_t>(End - ReadPtr))
			{
				return true;
			}

			const uint8* const BodyData = ReadPtr;
			ReadPtr += BodyLength;

			FString FunctionName = Utf8BytesToString(NameData, NameLength);
			FString MessageBody = Utf8BytesToString(BodyData, BodyLength);

			DecodedMessages.Emplace(MoveTemp(FunctionName), MoveTemp(MessageBody));
		}

		if (DecodedMessages.Num() > 0)
		{
			// Normal Windows JS→UE batches now acquire the queue lock once.
			// Appending in decoded order preserves the exact JavaScript send
			// order, while game-thread dispatch remains unchanged.
			FScopeLock Lock(&MessageQueueLock);
			if (bClosing.Load())
			{
				return true;
			}
			PendingMessages.Reserve(PendingMessages.Num() + DecodedMessages.Num());
			for (FQueuedMessage& DecodedMessage : DecodedMessages)
			{
				PendingMessages.Emplace(
					MoveTemp(DecodedMessage.FunctionName),
					MoveTemp(DecodedMessage.MessageBody));
			}
		}

		return true;
	}

	void EnqueueMessage(FString&& FunctionName, FString&& MessageBody)
	{
		if (bClosing.Load())
		{
			return;
		}

		FScopeLock Lock(&MessageQueueLock);
		if (bClosing.Load())
		{
			return;
		}
		PendingMessages.Emplace(MoveTemp(FunctionName), MoveTemp(MessageBody));
	}

#if PLATFORM_LINUX
	// Static helper: performs batch enqueue with a single lock acquisition.
	// Called by the external WNBTryEnqueueMessagesBatchForBrowser bridge.
	static void StaticBatchEnqueue(WNBImplHandle InImpl,
		const std::vector<std::pair<std::string, std::string>>& Messages)
	{
		FImpl* P = static_cast<FImpl*>(InImpl);
		if (!P || P->bClosing.Load()) return;
		TArray<FString> Names, Bodies;
		Names.Reserve(static_cast<int32>(Messages.size()));
		Bodies.Reserve(static_cast<int32>(Messages.size()));
		for (const auto& Pair : Messages)
		{
			Names.Emplace(Utf8BytesToString(
				reinterpret_cast<const uint8*>(Pair.first.data()),
				Pair.first.size()));
			Bodies.Emplace(Utf8BytesToString(
				reinterpret_cast<const uint8*>(Pair.second.data()),
				Pair.second.size()));
		}
		FScopeLock Lock(&P->MessageQueueLock);
		if (P->bClosing.Load()) return;
		for (int32 i = 0; i < Names.Num(); ++i)
		{
			P->PendingMessages.Emplace(MoveTemp(Names[i]), MoveTemp(Bodies[i]));
		}
	}
#endif

	void DrainQueuedMessages(int32 MaxMessages)
	{
		if (bClosing.Load())
		{
			return;
		}

		MaxMessages = FMath::Max(1, MaxMessages);
		TArray<FQueuedMessage> MessagesToDispatch;
		{
			FScopeLock Lock(&MessageQueueLock);
			if (bClosing.Load())
			{
				return;
			}
			const int32 AvailableMessages = PendingMessages.Num() - PendingMessageReadIndex;
			const int32 DispatchCount = FMath::Min(MaxMessages, AvailableMessages);
			if (DispatchCount <= 0)
			{
				return;
			}

			MessagesToDispatch.Reserve(DispatchCount);
			for (int32 Index = 0; Index < DispatchCount; ++Index)
			{
				const int32 MessageIndex = PendingMessageReadIndex + Index;
				MessagesToDispatch.Emplace(MoveTemp(PendingMessages[MessageIndex].FunctionName), MoveTemp(PendingMessages[MessageIndex].MessageBody));
			}
			PendingMessageReadIndex += DispatchCount;
			if (PendingMessageReadIndex >= PendingMessages.Num())
			{
				PendingMessages.Reset();
				PendingMessageReadIndex = 0;
			}
			else if (PendingMessageReadIndex > 4096 && PendingMessageReadIndex * 2 > PendingMessages.Num())
			{
				WN_REMOVE_AT_SHRINK(PendingMessages, 0, PendingMessageReadIndex, false);
				PendingMessageReadIndex = 0;
			}
		}

		const FWebNativeBrowserNativeMessageDelegate MessageDelegate = OnMessage;
		for (const FQueuedMessage& QueuedMessage : MessagesToDispatch)
		{
			MessageDelegate.ExecuteIfBound(QueuedMessage.FunctionName, QueuedMessage.MessageBody);
		}
	}

	void BindTextInputWidget(const TSharedRef<SWidget>& InWidget)
	{
		if (!TextInputMethodContext.IsValid())
		{
			TextInputMethodContext = MakeShared<FWebNativeBrowserTextInputMethodContext>(
				InWidget,
				[this](const FString& Text) { ImeSetComposition(Text); },
				[this](const FString& Text) { ImeCommitText(Text); },
				[this]() { ImeCancelComposition(); });
		}
		else
		{
			TextInputMethodContext->SetOwnerWidget(InWidget);
		}

		RegisterTextInputContext();
	}

	void UpdateTextInputGeometry(const FGeometry& AllottedGeometry)
	{
		if (TextInputMethodContext.IsValid() && TextInputMethodContext->UpdateCachedGeometry(AllottedGeometry))
		{
			if (TextInputMethodChangeNotifier.IsValid())
			{
				TextInputMethodChangeNotifier->NotifyLayoutChanged(ITextInputMethodChangeNotifier::ELayoutChangeType::Changed);
			}
			// If IME activation was deferred (OS default IME was already Chinese
			// when focus arrived, but geometry wasn't ready yet), activate now.
			if (bDeferredActivateIME && TextInputMethodContext->HasCachedGeometry())
			{
				bDeferredActivateIME = false;
				ActivateTextInputContext();
			}
		}
	}

	void RegisterTextInputContext()
	{
		if (bTextInputContextRegistered || !TextInputMethodContext.IsValid() || !IsInGameThread() || !FSlateApplication::IsInitialized())
		{
			return;
		}

		TextInputMethodSystem = FSlateApplication::Get().GetTextInputMethodSystem();
		if (!TextInputMethodSystem)
		{
			return;
		}

		TextInputMethodChangeNotifier = TextInputMethodSystem->RegisterContext(TextInputMethodContext.ToSharedRef());
		bTextInputContextRegistered = true;
		if (TextInputMethodChangeNotifier.IsValid())
		{
			TextInputMethodChangeNotifier->NotifyLayoutChanged(ITextInputMethodChangeNotifier::ELayoutChangeType::Created);
		}
	}

	void ActivateTextInputContext()
	{
		RegisterTextInputContext();
		if (!CanUseTextInputMethodSystem() || !TextInputMethodContext.IsValid())
		{
			return;
		}

		TSharedRef<FWebNativeBrowserTextInputMethodContext> ContextRef = TextInputMethodContext.ToSharedRef();
		if (!TextInputMethodSystem->IsActiveContext(ContextRef))
		{
			TextInputMethodSystem->ActivateContext(ContextRef);
		}
	}

	void DeactivateTextInputContext()
	{
		if (!CanUseTextInputMethodSystem() || !TextInputMethodContext.IsValid())
		{
			return;
		}

		TSharedRef<FWebNativeBrowserTextInputMethodContext> ContextRef = TextInputMethodContext.ToSharedRef();
		if (TextInputMethodSystem->IsActiveContext(ContextRef))
		{
			if (ContextRef->IsComposing())
			{
				ContextRef->AbortComposition();
				if (TextInputMethodChangeNotifier.IsValid())
				{
					TextInputMethodChangeNotifier->CancelComposition();
				}
			}
			TextInputMethodSystem->DeactivateContext(ContextRef);
		}
	}

	void DestroyTextInputContext()
	{
		if (!TextInputMethodContext.IsValid())
		{
			return;
		}

		if (bTextInputContextRegistered && CanUseTextInputMethodSystem())
		{
			DeactivateTextInputContext();
			TextInputMethodSystem->UnregisterContext(TextInputMethodContext.ToSharedRef());
		}

		TextInputMethodChangeNotifier.Reset();
		TextInputMethodContext.Reset();
		TextInputMethodSystem = nullptr;
		bTextInputContextRegistered = false;
	}

	bool CanUseTextInputMethodSystem() const
	{
		if (!TextInputMethodSystem || !IsInGameThread() || !FSlateApplication::IsInitialized())
		{
			return false;
		}

		return TextInputMethodSystem == FSlateApplication::Get().GetTextInputMethodSystem();
	}

	void ImeSetComposition(const FString& Text)
	{
		if (!Browser)
		{
			return;
		}

		CefString CefText(TCHAR_TO_WCHAR(*Text));
		Browser->GetHost()->ImeSetComposition(
			CefText,
			{},
			CefRange(UINT32_MAX, UINT32_MAX),
			CefRange(0, Text.Len()));
	}

	void ImeCommitText(const FString& Text)
	{
		if (!Browser)
		{
			return;
		}

		// In CEF OSR mode, ImeCommitText does not reliably route committed text to
		// cross-origin child frames (iframes). Composition preview (ImeSetComposition)
		// works because it's a visual overlay, but the actual text insertion via
		// ImeCommitText fails for iframe input fields.
		//
		// Workaround: cancel the composition (clears the visual underline), then send
		// individual KEYEVENT_CHAR events for each character. KEYEVENT_CHAR uses the
		// same keyboard event routing path as English input, which correctly delivers
		// characters to the focused element in both main frame and iframes.
		Browser->GetHost()->ImeCancelComposition();

		for (int32 i = 0; i < Text.Len(); ++i)
		{
			uint32 CharCode = static_cast<uint32>(Text[i]);

			CefKeyEvent Event = {};
#if PLATFORM_LINUX
			PopulateLinuxCefCharEvent(CharCode, EVENTFLAG_NONE, Event);
#else
			Event.type = KEYEVENT_CHAR;
			Event.windows_key_code = static_cast<int>(CharCode);
			Event.native_key_code = static_cast<int>(CharCode);
			Event.character = static_cast<char16_t>(CharCode);
			Event.unmodified_character = static_cast<char16_t>(CharCode);
			Event.modifiers = 0;
#endif

			Browser->GetHost()->SendKeyEvent(Event);
		}
	}

	void ImeCancelComposition()
	{
		if (Browser)
		{
			Browser->GetHost()->ImeCancelComposition();
		}
	}

	void CancelImeCompositionOnMouseClick()
	{
		if (TextInputMethodContext.IsValid() && TextInputMethodContext->IsComposing())
		{
			TextInputMethodContext->AbortComposition();
			if (TextInputMethodChangeNotifier.IsValid())
			{
				TextInputMethodChangeNotifier->NotifyLayoutChanged(ITextInputMethodChangeNotifier::ELayoutChangeType::Changed);
			}
		}
	}

	bool ConsumeFrame(TArray<uint8>& OutFrame, int32& OutWidth, int32& OutHeight, TArray<FIntRect>& OutDirtyRects)
	{
		FScopeLock Lock(&FrameLock);
		if (!bHasPendingFrame)
		{
			return false;
		}

		OutFrame = MoveTemp(PendingFrame);
		OutWidth = PendingWidth;
		OutHeight = PendingHeight;
		OutDirtyRects = MoveTemp(PendingDirtyRects);
		bHasPendingFrame = false;
		return true;
	}

	bool HasReceivedFrame() const
	{
		FScopeLock Lock(&FrameLock);
		return bEverPainted;
	}

	void PumpExternalBeginFrame()
	{
		if (Browser)
		{
			Browser->GetHost()->SendExternalBeginFrame();
			++ExternalBeginFrameCallCount;
		}
	}
	int32 ExternalBeginFrameCallCount = 0;

	// Shared performance counter for both CPU OnPaint and GPU
	// OnAcceleratedPaint. PET_POPUP is not counted as a separate browser frame.
	void RecordPerfMonitorFrame()
	{
		if (!bShowPerformanceMonitor)
		{
			return;
		}

		const double Now = FPlatformTime::Seconds();
		FScopeLock Lock(&PerfMonitorLock);
		++PerfMonitorFrameCount;
		PerfMonitorFrameTimestamps.Add(Now);
		while (PerfMonitorFrameTimestamps.Num() > 0 && Now - PerfMonitorFrameTimestamps[0] > 2.0)
		{
			PerfMonitorFrameTimestamps.RemoveAt(0);
		}
	}

	void GetPerfMonitorStats(double& OutFps, int32& OutTotalFrames, int32& OutRecentFrames, double& OutDuration) const
	{
		OutFps = 0.0;
		OutRecentFrames = 0;
		OutDuration = 0.0;

		FScopeLock Lock(&PerfMonitorLock);
		OutTotalFrames = PerfMonitorFrameCount;
		const int32 Num = PerfMonitorFrameTimestamps.Num();
		if (Num < 2)
		{
			return;
		}

		const double Now = FPlatformTime::Seconds();
		int32 FirstIdx = 0;
		while (FirstIdx < Num && Now - PerfMonitorFrameTimestamps[FirstIdx] > 1.5)
		{
			++FirstIdx;
		}
		OutRecentFrames = Num - FirstIdx;
		if (OutRecentFrames < 2)
		{
			return;
		}
		OutDuration = PerfMonitorFrameTimestamps.Last() - PerfMonitorFrameTimestamps[FirstIdx];
		OutFps = OutDuration > 0.0
			? static_cast<double>(OutRecentFrames - 1) / OutDuration
			: 0.0;
	}

	double GetPerfMonitorFPS() const
	{
		double Fps = 0.0;
		double Duration = 0.0;
		int32 TotalFrames = 0;
		int32 RecentFrames = 0;
		GetPerfMonitorStats(Fps, TotalFrames, RecentFrames, Duration);
		return Fps;
	}

	int32 GetPerfMonitorFrameCount() const
	{
		FScopeLock Lock(&PerfMonitorLock);
		return PerfMonitorFrameCount;
	}
	FIntPoint GetViewSize() const { return ViewSize; }

	void Resize(FIntPoint InViewSize)
	{
		InViewSize.X = FMath::Max(1, InViewSize.X);
		InViewSize.Y = FMath::Max(1, InViewSize.Y);
		if (ViewSize == InViewSize)
		{
			return;
		}

		ViewSize = InViewSize;
		UE_LOG(LogWebNative, Verbose, TEXT("CEF Resize: %dx%d"), ViewSize.X, ViewSize.Y);
		if (Browser)
		{
			Browser->GetHost()->WasResized();
		}
	}

	static CefMouseEvent MakeCefMouseEvent(const FIntPoint& Position, int32 Modifiers)
	{
		CefMouseEvent Event = {};
		Event.x = Position.X;
		Event.y = Position.Y;
		Event.modifiers = Modifiers;
		return Event;
	}

	bool IsDragging() const
	{
		FScopeLock Lock(&DragStateLock);
		return bDragSourceActive;
	}

	bool GetDragCursorType(EMouseCursor::Type& OutCursorType) const
	{
		FScopeLock Lock(&DragStateLock);
		if (!bDragSourceActive)
		{
			return false;
		}

		OutCursorType = ActiveDragOperation == DRAG_OPERATION_NONE
			? EMouseCursor::SlashedCircle
			: EMouseCursor::GrabHandClosed;
		return true;
	}

	EMouseCursor::Type GetCurrentCursorType() const
	{
		// Drag cursor takes priority over the page-defined cursor.
		EMouseCursor::Type DragCursorType = EMouseCursor::Default;
		if (GetDragCursorType(DragCursorType))
		{
			return DragCursorType;
		}
		return MapCefCursorTypeToSlateCursor(static_cast<cef_cursor_type_t>(CurrentCursorType.Load()));
	}

	bool ConsumeDragVisualState(
		bool& bOutActive,
		FIntPoint& OutPosition,
		FIntPoint& OutHotspot,
		FIntPoint& OutDisplaySize,
		TArray<uint8>& OutNewPixels,
		FIntPoint& OutNewPixelSize)
	{
		FScopeLock Lock(&DragStateLock);
		bOutActive = bDragSourceActive;
		OutPosition = ActiveDragPosition;
		OutHotspot = ActiveDragImageHotspot;
		OutDisplaySize = ActiveDragImageDisplaySize;
		if (!bDragImageChanged)
		{
			return false;
		}

		OutNewPixels = MoveTemp(PendingDragImagePixels);
		OutNewPixelSize = PendingDragImagePixelSize;
		PendingDragImagePixelSize = FIntPoint::ZeroValue;
		bDragImageChanged = false;
		return true;
	}

	void PumpPendingDrop()
	{
		CefMouseEvent DropEvent = {};
		DragOperation EndOperation = DRAG_OPERATION_NONE;
		bool bShouldComplete = false;
		{
			FScopeLock Lock(&DragStateLock);
			if (!bDropPending)
			{
				return;
			}

			const double ElapsedSeconds = FPlatformTime::Seconds() - PendingDropStartSeconds;
			const bool bCursorWasUpdated = DragCursorUpdateSerial != PendingDropCursorUpdateSerial;
			const bool bSettled = ElapsedSeconds >= FADragDropMinSettleSeconds;
			const bool bTimedOut = ElapsedSeconds >= FADragDropCursorUpdateTimeoutSeconds;
			if ((!bCursorWasUpdated || !bSettled) && !bTimedOut)
			{
				return;
			}

			DropEvent = PendingDropEvent;
			EndOperation = PendingDropOperation;
			bDropPending = false;
			PendingDropOperation = DRAG_OPERATION_NONE;
			bShouldComplete = true;
		}

		if (bShouldComplete && Browser)
		{
			Browser->GetHost()->DragTargetDrop(DropEvent);
			Browser->GetHost()->DragSourceEndedAt(DropEvent.x, DropEvent.y, EndOperation);
			Browser->GetHost()->DragSourceSystemDragEnded();
		}
	}

	void SendDragMove(const FIntPoint& Position, int32 Modifiers, bool bLeaving)
	{
		if (!Browser)
		{
			return;
		}

		CefRefPtr<CefDragData> DragData;
		DragOperationsMask AllowedOps = DRAG_OPERATION_NONE;
		bool bShouldEnter = false;
		bool bShouldLeave = false;
		{
			FScopeLock Lock(&DragStateLock);
			if (!bDragSourceActive)
			{
				return;
			}

			if (bLeaving)
			{
				bShouldLeave = bDragTargetEntered;
				bDragTargetEntered = false;
			}
			else
			{
				DragData = ActiveDragData;
				AllowedOps = ActiveDragAllowedOps;
				bShouldEnter = !bDragTargetEntered;
				bDragTargetEntered = true;
			}
		}

		if (bLeaving)
		{
			if (bShouldLeave)
			{
				Browser->GetHost()->DragTargetDragLeave();
			}
			return;
		}

		if (!DragData)
		{
			return;
		}

		CefMouseEvent Event = MakeCefMouseEvent(Position, Modifiers);
		Event.modifiers |= EVENTFLAG_LEFT_MOUSE_BUTTON;
		{
			FScopeLock Lock(&DragStateLock);
			ActiveDragPosition = Position;
		}
		if (bShouldEnter)
		{
			Browser->GetHost()->DragTargetDragEnter(DragData, Event, AllowedOps);
		}
		Browser->GetHost()->SendMouseMoveEvent(Event, false);
		Browser->GetHost()->DragTargetDragOver(Event, AllowedOps);
	}

	bool FinishDragging(const FIntPoint& Position, int32 Modifiers, bool bDrop)
	{
		CefRefPtr<CefDragData> DragData;
		DragOperationsMask AllowedOps = DRAG_OPERATION_NONE;
		bool bWasTargetEntered = false;
		{
			FScopeLock Lock(&DragStateLock);
			if (!bDragSourceActive)
			{
				return false;
			}

			DragData = ActiveDragData;
			AllowedOps = ActiveDragAllowedOps;
			bWasTargetEntered = bDragTargetEntered;
			const DragOperation CurrentOperation = ActiveDragOperation;
			ActiveDragData = nullptr;
			ActiveDragAllowedOps = DRAG_OPERATION_NONE;
			ActiveDragOperation = DRAG_OPERATION_NONE;
			bDragSourceActive = false;
			bDragTargetEntered = false;
			bHasLastLeftMouseRelease = false;
			if (bDrop && DragData)
			{
				PendingDropEvent = MakeCefMouseEvent(Position, Modifiers);
				PendingDropOperation = CurrentOperation;
				PendingDropCursorUpdateSerial = DragCursorUpdateSerial;
				PendingDropStartSeconds = FPlatformTime::Seconds();
				bDropPending = true;
			}
		}

		if (!Browser)
		{
			FScopeLock Lock(&DragStateLock);
			bDropPending = false;
			PendingDropOperation = DRAG_OPERATION_NONE;
			return true;
		}

		CefMouseEvent Event = MakeCefMouseEvent(Position, Modifiers);
		if (bDrop && DragData)
		{
			// Keep the pressed-button state for the final dragover. Drop is delayed
			// until UpdateDragCursor confirms that the renderer processed this point.
			Event.modifiers |= EVENTFLAG_LEFT_MOUSE_BUTTON;
			if (!bWasTargetEntered)
			{
				Browser->GetHost()->DragTargetDragEnter(DragData, Event, AllowedOps);
			}
			Browser->GetHost()->DragTargetDragOver(Event, AllowedOps);
			return true;
		}

		if (bWasTargetEntered)
		{
			Browser->GetHost()->DragTargetDragLeave();
		}

		Browser->GetHost()->DragSourceEndedAt(Position.X, Position.Y, DRAG_OPERATION_NONE);
		Browser->GetHost()->DragSourceSystemDragEnded();
		return true;
	}

	void CancelDragging(bool bPreservePendingDrop = false)
	{
		bool bCancelledPendingDrop = false;
		{
			FScopeLock Lock(&DragStateLock);
			bLeftMouseButtonDown = false;
			bHasLastLeftMouseRelease = false;
			if (!bPreservePendingDrop && bDropPending)
			{
				bDropPending = false;
				PendingDropOperation = DRAG_OPERATION_NONE;
				bCancelledPendingDrop = true;
			}
		}

		const bool bCancelledActiveDrag = FinishDragging(FIntPoint(-1, -1), 0, false);
		if (bCancelledPendingDrop && !bCancelledActiveDrag && Browser)
		{
			Browser->GetHost()->DragTargetDragLeave();
			Browser->GetHost()->DragSourceEndedAt(-1, -1, DRAG_OPERATION_NONE);
			Browser->GetHost()->DragSourceSystemDragEnded();
		}
	}

	void SendMouseMove(const FIntPoint& Position, int32 Modifiers, bool bLeaving)
	{
		if (!Browser)
		{
			return;
		}

		// Log every 60th move to avoid log spam
		static int32 MoveCount = 0;
		if (++MoveCount % 60 == 1)
		{
			UE_LOG(LogWebNative, Verbose, TEXT("WebNativeBrowser: Impl::SendMouseMove #%d pos=(%d,%d) leaving=%d"),
				MoveCount, Position.X, Position.Y, bLeaving ? 1 : 0);
		}

		{
			FScopeLock Lock(&DragStateLock);
			LastMousePosition = Position;
		}

		if (IsDragging())
		{
			SendDragMove(Position, Modifiers, bLeaving);
			return;
		}

		const CefMouseEvent Event = MakeCefMouseEvent(Position, Modifiers);
		Browser->GetHost()->SendMouseMoveEvent(Event, bLeaving);
	}

	FIntPoint GetLastMousePosition() const
	{
		FScopeLock Lock(&DragStateLock);
		return LastMousePosition;
	}

	void SendMouseClick(const FIntPoint& Position, const FKey& Button, int32 Modifiers, bool bMouseUp, int32 ClickCount)
	{
		if (!Browser)
		{
			UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: Impl::SendMouseClick SKIPPED (Browser==null) pos=(%d,%d) btn=%s"),
				Position.X, Position.Y, *Button.ToString());
			return;
		}

		UE_LOG(LogWebNative, Verbose, TEXT("WebNativeBrowser: Impl::SendMouseClick -> CEF pos=(%d,%d) btn=%s up=%d click=%d"),
			Position.X, Position.Y, *Button.ToString(), bMouseUp ? 1 : 0, ClickCount);

		CefBrowserHost::MouseButtonType ButtonType = MBT_LEFT;
		if (Button == EKeys::RightMouseButton)
		{
			ButtonType = MBT_RIGHT;
		}
		else if (Button == EKeys::MiddleMouseButton)
		{
			ButtonType = MBT_MIDDLE;
		}

		if (Button == EKeys::LeftMouseButton)
		{
			FScopeLock Lock(&DragStateLock);
			LastMousePosition = Position;
			bLeftMouseButtonDown = !bMouseUp;
			if (bMouseUp)
			{
				LastLeftMouseReleasePosition = Position;
				LastLeftMouseReleaseModifiers = Modifiers;
				bHasLastLeftMouseRelease = true;
			}
			else
			{
				bHasLastLeftMouseRelease = false;
			}
		}

		const bool bIsCompletingDrag = bMouseUp && Button == EKeys::LeftMouseButton && IsDragging();
		if (bIsCompletingDrag)
		{
			// Queue the final dragover before releasing the source button. Drop will
			// follow after UpdateDragCursor acknowledges the exact release point.
			FinishDragging(Position, Modifiers, true);
		}

		const CefMouseEvent Event = MakeCefMouseEvent(Position, Modifiers);
		Browser->GetHost()->SendMouseClickEvent(Event, ButtonType, bMouseUp, FMath::Max(1, ClickCount));

		// On mouse down (click into input field), cache the click position as
		// fallback IME bounds.  In CEF OSR non-OOPIF mode, composition character
		// bounds are never delivered for iframe input fields, so we use this
		// cached position to place the IME candidate window approximately where
		// the user clicked.
		if (!bMouseUp && ButtonType == MBT_LEFT && TextInputMethodContext.IsValid())
		{
			TextInputMethodContext->SetFallbackBounds(CefRect(Position.X, Position.Y, 1, 1));
		}

		if (bMouseUp && Button == EKeys::LeftMouseButton && !bIsCompletingDrag)
		{
			FinishDragging(Position, Modifiers, true);
		}
	}

	void SendMouseWheel(const FIntPoint& Position, int32 Modifiers, float WheelDelta)
	{
		if (!Browser)
		{
			return;
		}

		const CefMouseEvent Event = MakeCefMouseEvent(Position, Modifiers);
		Browser->GetHost()->SendMouseWheelEvent(Event, 0, FMath::RoundToInt(WheelDelta * 120.0f));
	}

	void SendTouchEvent(const FIntPoint& Position, int32 Id, float Pressure, cef_touch_event_type_t Type, int32 Modifiers)
	{
		if (!Browser)
		{
			return;
		}
		CefTouchEvent Event = {};
		Event.id = Id;
		Event.x = static_cast<float>(Position.X);
		Event.y = static_cast<float>(Position.Y);
		Event.radius_x = 1.0f;
		Event.radius_y = 1.0f;
		Event.rotation_angle = 0.0f;
		Event.pressure = FMath::Clamp(Pressure, 0.0f, 1.0f);
		Event.type = Type;
		Event.modifiers = static_cast<uint32>(Modifiers);
		Event.pointer_type = CEF_POINTER_TYPE_TOUCH;
		Browser->GetHost()->SendTouchEvent(Event);
	}

	void SendFocus(bool bFocused)
	{
		UE_LOG(LogWebNative, Verbose, TEXT("WebNativeBrowser: Impl::SendFocus focused=%d bHasBrowser=%d"),
			bFocused ? 1 : 0, Browser ? 1 : 0);
		if (Browser)
		{
			Browser->GetHost()->SetFocus(bFocused);
		}

		if (bFocused)
		{
			// When the OS default IME is Chinese (or any CJK), the IME system
			// may query GetScreenBounds/GetTextBounds immediately after
			// activation.  If CachedGeometry hasn't been populated by the first
			// OnPaint yet, GetScreenBounds returns (0,0) and GetTextBounds
			// returns false → the candidate window is stuck at the top-left
			// corner and the entire composition pipeline breaks.
			//
			// Defer activation until UpdateTextInputGeometry has a valid
			// (non-zero) geometry from the widget's first paint.
			if (TextInputMethodContext.IsValid() && !TextInputMethodContext->HasCachedGeometry())
			{
				bDeferredActivateIME = true;
				return;
			}
			ActivateTextInputContext();
		}
		else
		{
			bDeferredActivateIME = false;
			DeactivateTextInputContext();
		}
	}

	void SetHidden(bool bHidden)
	{
		UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: Impl::SetHidden hidden=%d bHasBrowser=%d"),
			bHidden ? 1 : 0, Browser ? 1 : 0);
		if (Browser)
		{
			Browser->GetHost()->WasHidden(bHidden);
		}
	}

	void SetWindowlessRenderingSuspended(bool bSuspended)
	{
		if (bClosing.Load())
		{
			return;
		}

		bDesiredPaintSuspended.Store(bSuspended);
		DesiredWindowlessFrameRate.Store(bSuspended ? 1 : FrameRate);
		const uint64 RequestSerial = ++RenderingStateSerial;

		// Browser is owned by the CEF UI thread. Keep this FImpl alive until the
		// task runs and validate the serial again there, so an older restore task
		// cannot overtake a newer minimize/close transition.
		CefRefPtr<FImpl> Self(this);
		CefRefPtr<CefTask> Task = new FWebNativeCefClosureTask(
			[Self, RequestSerial]()
			{
				Self->ApplyWindowlessRenderingStateOnCefUI(RequestSerial);
			});

		if (CefCurrentlyOn(TID_UI))
		{
			Task->Execute();
		}
		else if (!CefPostTask(TID_UI, Task))
		{
			UE_LOG(LogWebNative, Verbose, TEXT("WebNativeBrowser: unable to post windowless rendering state to the CEF UI thread during shutdown."));
		}
	}

	void ApplyWindowlessRenderingStateOnCefUI(uint64 RequestSerial)
	{
		FScopeLock RenderingStateGuard(&RenderingStateLock);
		if (bClosing.Load() || RenderingStateSerial.Load() != RequestSerial)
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

		const bool bSuspended = bDesiredPaintSuspended.Load();
		Host->WasHidden(false);
		Host->SetWindowlessFrameRate(DesiredWindowlessFrameRate.Load());
		if (!bSuspended)
		{
			// Request a fresh view frame after all minimized frames were dropped.
			Host->Invalidate(PET_VIEW);
		}
	}

	void SendKey(const FKeyEvent& KeyEvent, bool bKeyUp)
	{
		if (!Browser)
		{
			return;
		}

		CefKeyEvent Event = {};
#if PLATFORM_LINUX
		PopulateLinuxCefKeyEvent(KeyEvent, Event, bKeyUp);
#else
		uint32 MappedKeyCode = 0;
		uint32 MappedCharacterCode = 0;
		GetKeyAndCharacterCodes(KeyEvent.GetKey(), MappedKeyCode, MappedCharacterCode);

		const uint32 KeyCode = KeyEvent.GetKeyCode() != 0 ? KeyEvent.GetKeyCode() : MappedKeyCode;
		const uint32 CharacterCode = KeyEvent.GetCharacter() != 0 ? KeyEvent.GetCharacter() : MappedCharacterCode;

		Event.type = bKeyUp ? KEYEVENT_KEYUP : KEYEVENT_RAWKEYDOWN;
		Event.windows_key_code = static_cast<int>(KeyCode != 0 ? KeyCode : CharacterCode);
		Event.native_key_code = static_cast<int>(KeyCode != 0 ? KeyCode : CharacterCode);
		Event.modifiers = GetKeyboardModifiers(KeyEvent, KeyEvent.GetKey());
		Event.is_system_key = KeyEvent.IsAltDown() ? 1 : 0;
#endif
		Browser->GetHost()->SendKeyEvent(Event);

	}

	void SendChar(const FCharacterEvent& CharacterEvent)
	{
		if (!Browser)
		{
			return;
		}

		SendCharacterCode(CharacterEvent.GetCharacter(), GetKeyboardModifiers(CharacterEvent));
	}

	void SendCharacterCode(uint32 CharacterCode, int32 Modifiers)
	{
		CefKeyEvent Event = {};
#if PLATFORM_LINUX
		PopulateLinuxCefCharEvent(CharacterCode, Modifiers, Event);
#else
		Event.type = KEYEVENT_CHAR;
		Event.windows_key_code = static_cast<int>(CharacterCode);
		Event.native_key_code = static_cast<int>(CharacterCode);
		Event.character = static_cast<char16_t>(CharacterCode);
		Event.unmodified_character = static_cast<char16_t>(CharacterCode);
		Event.modifiers = Modifiers;
#endif
		Browser->GetHost()->SendKeyEvent(Event);
	}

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

	// ====== File Dialog Handler (文件选择) ======
	// 跨平台设计:
	// - Linux: 必须实现 OnFileDialog 返回 true (multi_threaded_message_loop=true 时
	//   CEF 的 GTK 对话框不可用,见 CefFileDialogManager::RunSelectFile 中的 Linux 检查)。
	//   用【异步】模式: 在 GameThread 弹 UE Slate 对话框,拿到结果后直接调
	//   Callback->Continue/Cancel (Callback 内部会自动切到 CEF UI 线程执行)。
	//   不能用 FEvent 同步阻塞 CEF UI 线程,否则会:
	//     1. 触发 "FlushRenderingCommands called recursively" 疯狂告警 + 卡死
	//     2. 可能导致 Callback 在错误的上下文执行,触发 CEF 138 的
	//        "Terminating renderer for bad IPC message, reason 2"
	//        (RFH_CAN_ACCESS_FILES_OF_PAGE_STATE 安全检查失败,renderer 被杀)
	//     3. renderer 被杀后,JS 注入的 alert/confirm/prompt HTML 对话框全部失效
	// - Windows: 返回 false,让 CEF 自己弹原生对话框(GetOpenFileNameW)。
	//   Windows 上 host_window_handle=GetDesktopWindow(),CEF 原生对话框可用。
	virtual bool OnFileDialog(CefRefPtr<CefBrowser> InBrowser,
		CefDialogHandler::FileDialogMode Mode, const CefString& Title,
		const CefString& DefaultFilePath,
		const std::vector<CefString>& AcceptFilters,
		const std::vector<CefString>& AcceptExtensions,
		const std::vector<CefString>& AcceptDescriptions,
		CefRefPtr<CefFileDialogCallback> Callback) override
	{
#if PLATFORM_LINUX && WITH_WEBNATIVE_FILE_DIALOG
		// Linux: 异步弹对话框(CEF 的 GTK 对话框在 multi_threaded_message_loop 下不可用)。
		// 不要从 GameThread 直接调用 Continue/Cancel：CEF 138 会在内部以裸指针
		// 跨线程投递，callback 可能在任务执行前被释放。完成结果必须由持有
		// CefRefPtr 的任务投递回 CEF UI 线程。
		//
		// 用 FTSTicker 延迟到下一帧再弹对话框,而不是用 AsyncTask。
		// AsyncTask 可能在 FlushRenderingCommands 内部的 TaskGraph 泵中执行,
		// 此时 GTK 模态对话框泵事件 → Slate 渲染 → 再次 FlushRenderingCommands → 递归警告。
		// FTSTicker 只在 FEngineLoop::Tick() 正常帧循环中触发,不会嵌套。
		TArray<FString> AllowedExtensions;
		for (size_t Index = 0; Index < AcceptExtensions.size(); ++Index)
		{
			FString Expanded = UTF8_TO_TCHAR(AcceptExtensions[Index].ToString().c_str());
			TArray<FString> Parts;
			Expanded.ParseIntoArray(Parts, TEXT(";"), true);
			for (FString Extension : Parts)
			{
				Extension.TrimStartAndEndInline();
				Extension.RemoveFromStart(TEXT("*."));
				Extension.RemoveFromStart(TEXT("."));
				if (!Extension.IsEmpty() && Extension != TEXT("*"))
				{
					AllowedExtensions.AddUnique(Extension.ToLower());
				}
			}
		}
		// CEF may not provide MIME expansion for a literal extension filter.
		for (size_t Index = 0; Index < AcceptFilters.size(); ++Index)
		{
			FString Filter = UTF8_TO_TCHAR(AcceptFilters[Index].ToString().c_str());
			Filter.TrimStartAndEndInline();
			if (Filter.StartsWith(TEXT(".")))
			{
				Filter.RemoveFromStart(TEXT("."));
				AllowedExtensions.AddUnique(Filter.ToLower());
			}
		}

		const FString DialogTitle = UTF8_TO_TCHAR(Title.ToString().c_str());
		const FString DefaultPathString = UTF8_TO_TCHAR(DefaultFilePath.ToString().c_str());
		const bool bDefaultIsDirectory =
			IFileManager::Get().DirectoryExists(*DefaultPathString);
		const FString DefaultFilename = bDefaultIsDirectory
			? FString()
			: FPaths::GetCleanFilename(DefaultPathString);
		FString DefaultDirectory = bDefaultIsDirectory
			? DefaultPathString
			: FPaths::GetPath(DefaultPathString);
		if (DefaultDirectory.IsEmpty())
		{
			DefaultDirectory = FPaths::ProjectDir();
		}

		// 捕获 Callback (ref-counted, 可跨线程持有) 和纯 UE 请求数据。
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda(
			[Mode, Callback, DialogTitle, DefaultDirectory, DefaultFilename,
			 AllowedExtensions](float DeltaTime) -> bool
		{
			if (!FSlateApplication::IsInitialized())
			{
				UE_LOG(LogWebNative, Warning, TEXT("File dialog canceled: Slate is not initialized."));
				CefPostTask(TID_UI, new FWebNativeFileDialogCompletionTask(
					Callback, {}, false));
				return false;
			}

			IWebNativeBrowserFileDialogModule* FileDialogs =
				FModuleManager::LoadModulePtr<IWebNativeBrowserFileDialogModule>(
					TEXT("WebNativeBrowserFileDialog"));
			if (!FileDialogs)
			{
				UE_LOG(LogWebNative, Error,
					TEXT("File dialog canceled: WebNativeBrowserFileDialog module is unavailable."));
				CefPostTask(TID_UI, new FWebNativeFileDialogCompletionTask(
					Callback, {}, false));
				return false;
			}

			FWebNativeFileDialogRequest Request;
			Request.Title = DialogTitle;
			Request.DefaultPath = DefaultDirectory;
			Request.DefaultFile = DefaultFilename;
			Request.AllowedExtensions = AllowedExtensions;

			switch (Mode)
			{
			case FILE_DIALOG_OPEN:
				Request.Mode = EWebNativeFileDialogMode::OpenFile;
				break;
			case FILE_DIALOG_OPEN_MULTIPLE:
				Request.Mode = EWebNativeFileDialogMode::OpenMultiple;
				break;
			case FILE_DIALOG_SAVE:
				Request.Mode = EWebNativeFileDialogMode::SaveFile;
				break;
			case FILE_DIALOG_OPEN_FOLDER:
				Request.Mode = EWebNativeFileDialogMode::OpenDirectory;
				break;
			default:
				UE_LOG(LogWebNative, Warning, TEXT("File dialog canceled: unsupported mode %d."),
					static_cast<int32>(Mode));
				CefPostTask(TID_UI, new FWebNativeFileDialogCompletionTask(
					Callback, {}, false));
				return false;
			}

			TArray<FString> OutFiles;
			const bool bSuccess = FileDialogs->ShowDialog(Request, OutFiles);

			// 由强引用任务在 CEF UI 线程调用 callback，走 Chromium 官方授权路径。
			if (bSuccess && OutFiles.Num() > 0)
			{
				std::vector<CefString> Files;
				Files.reserve(OutFiles.Num());
				for (const FString& File : OutFiles)
				{
					// Chromium's GrantReadFile only grants canonical absolute paths.
					FString AbsoluteFile = FPaths::ConvertRelativePathToFull(File);
					FPaths::NormalizeFilename(AbsoluteFile);
					FPaths::CollapseRelativeDirectories(AbsoluteFile);
					Files.push_back(CefString(*AbsoluteFile));
				}
				UE_LOG(LogWebNative, Log, TEXT("File dialog: selected %d file(s)"), Files.size());
				CefPostTask(TID_UI, new FWebNativeFileDialogCompletionTask(
					Callback, std::move(Files), true));
			}
			else
			{
				UE_LOG(LogWebNative, Log, TEXT("File dialog: canceled"));
				CefPostTask(TID_UI, new FWebNativeFileDialogCompletionTask(
					Callback, {}, false));
			}

			return false;  // 一次性 ticker,执行后自动注销
		}), 0.0f);

		// 立即返回 true,不阻塞 CEF UI 线程
		return true;
#else
		// Windows: 返回 false 让 CEF 自己弹原生对话框
		// 避免 OnFileDialog 返回 true 触发 CEF 138 bad_message 问题
		return false;
#endif
	}

	// ====== JS Dialog Handler (alert/confirm/prompt 弹窗) ======
	// 用 UE5 Slate 实现跨平台统一的 JS 弹窗。CEF 默认实现依赖平台原生对话框,
	// 在 Linux multi_threaded_message_loop 模式下可能不工作;用 Slate 保证一致性。
	virtual bool OnJSDialog(CefRefPtr<CefBrowser> InBrowser,
		const CefString& OriginUrl,
		CefJSDialogHandler::JSDialogType DialogType,
		const CefString& MessageText,
		const CefString& DefaultPromptText,
		CefRefPtr<CefJSDialogCallback> Callback,
		bool& SuppressMessage) override
	{
		// alert/confirm/prompt 完全由 renderer 进程的 JS 注入(WNNativeBridgeScript)处理,
		// 它会用 Object.defineProperty 覆盖 window.alert/confirm/prompt,显示 Google 风格
		// 的 HTML 对话框。这样:
		//  1. 跨平台风格一致(Windows/Linux 都是 HTML 对话框)
		//  2. 不需要在 GameThread 弹 UE Slate 窗口,避免 FEvent 同步阻塞导致的
		//     "FlushRenderingCommands called recursively" 崩溃(Linux 上断言失败)
		//  3. 不阻塞 CEF UI 线程
		// 这里返回 false 表示不处理。如果 JS 注入因某种原因没生效,SuppressMessage=true
		// 会抑制 CEF 默认的丑陋对话框(静默忽略),避免风格不一致。
		SuppressMessage = true;
		return false;
	}

	virtual bool OnBeforeUnloadDialog(CefRefPtr<CefBrowser> InBrowser,
		const CefString& MessageText,
		bool IsReload,
		CefRefPtr<CefJSDialogCallback> Callback) override
	{
		// beforeunload 也交给 JS 注入处理(window.onbeforeunload),这里不拦截。
		// 返回 false 让 CEF 走默认行为,避免 UE Slate 窗口阻塞导致崩溃。
		return false;
	}

	virtual void OnResetDialogState(CefRefPtr<CefBrowser> InBrowser) override {}
	virtual void OnDialogClosed(CefRefPtr<CefBrowser> InBrowser) override {}

	// ====== Download Handler (文件下载) ======
	virtual bool CanDownload(CefRefPtr<CefBrowser> InBrowser, const CefString& Url, const CefString& RequestMethod) override
	{
		return true;
	}

	virtual bool OnBeforeDownload(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefDownloadItem> DownloadItem,
		const CefString& SuggestedName, CefRefPtr<CefBeforeDownloadCallback> Callback) override
	{
		const FString Filename = UTF8_TO_TCHAR(SuggestedName.ToString().c_str());
		UE_LOG(LogWebNative, Log, TEXT("Download started: %s"), *Filename);

		// 标记此下载已处理 OnBeforeDownload,允许 OnDownloadUpdated 显示进度条。
		// 在此之前 OnDownloadUpdated 收到的事件(通常是 blob 下载的"假 100%")会被忽略。
		if (DownloadItem && DownloadItem->IsValid())
		{
			DownloadIdsBeforeDownloadHandled.Add(DownloadItem->GetId());
		}

		// 关键设计: 用 CEF 内置的"Save As"对话框(show_dialog=true),而不是自己弹。
		// 传空路径 + show_dialog=true, CEF 会调用 RunFileChooserForBrowser 弹保存对话框,
		// 该对话框会触发我们的 OnFileDialog 处理器:
		//   - Windows: OnFileDialog 返回 false, CEF 走原生 Win32 GetSaveFileNameW
		//   - Linux: OnFileDialog 返回 true, 我们弹 UE Slate 对话框
		// 用户选了路径: CEF 用该路径下载, OnDownloadUpdated 报告进度和完成
		// 用户取消: ChooseDownloadPathCallback 收到空 paths, target_path 为空,
		//   OnDownloadTargetDetermined 检测 target_path.empty() 调 Cancel(true),
		//   OnDownloadUpdated 收到 IsCanceled()=true, 不会显示进度条
		//
		// 之前的错误方案及问题:
		// 1. 返回 false: CEF 不取消, 用默认下载目录(C:\Users\...\Downloads)继续下载
		// 2. Continue(空路径, false): CEF 用临时目录 + suggested_name 继续下载
		// 3. 自己弹 ShowNativeSaveDialog: 用户取消时无法正确取消 CEF 下载
		Callback->Continue(CefString(), true);
		return true;
	}

	virtual void OnDownloadUpdated(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefDownloadItem> DownloadItem,
		CefRefPtr<CefDownloadItemCallback> Callback) override
	{
		if (!DownloadItem || !DownloadItem->IsValid())
		{
			return;
		}

		const FString FullPath = UTF8_TO_TCHAR(DownloadItem->GetFullPath().ToString().c_str());
		const FString Filename = FPaths::GetCleanFilename(FullPath);
		const int64 Received = DownloadItem->GetReceivedBytes();
		const int64 Total = DownloadItem->GetTotalBytes();
		const int32 Percent = DownloadItem->GetPercentComplete();
		const bool bComplete = DownloadItem->IsComplete();
		const bool bCanceled = DownloadItem->IsCanceled();
		const bool bInterrupted = DownloadItem->IsInterrupted();
		const bool bInProgress = DownloadItem->IsInProgress();
		const uint32 DownloadId = DownloadItem->GetId();

		// 下载结束(完成/取消/中断)时清理跟踪集合,避免内存增长
		if (bComplete || bCanceled || bInterrupted)
		{
			DownloadIdsBeforeDownloadHandled.Remove(DownloadId);
			DownloadLastPercentMap.Remove(DownloadId);
		}

		// 下载事件统一进入线程安全的 UE->JS 有序队列。使用保留前缀避免
		// 与客户业务函数名冲突；内置 UI 仅在 bShowDownloadNotification=true 时显示。
		if (bComplete)
		{
			UE_LOG(LogWebNative, Log, TEXT("Download complete: %s"), *FullPath);
			const FString SafePath = FullPath.Replace(TEXT("\\"), TEXT("/"));
			const TSharedRef<FJsonObject> Event = MakeShared<FJsonObject>();
			Event->SetStringField(TEXT("filename"), Filename);
			Event->SetStringField(TEXT("path"), SafePath);
			Event->SetNumberField(TEXT("size"), static_cast<double>(Received));
			const FString EventBody = WNBSerializeJsonObject(Event);
			SendMessageToJavaScript(TEXT("webNativeDownloadComplete"), EventBody);
			if (bShowDownloadNotification)
			{
				const FString ToastJS = FString::Printf(TEXT(R"JS(
(function(d){
var bar=document.getElementById('wn-dl-bar');
if(bar&&bar.parentNode)bar.parentNode.removeChild(bar);
var t=document.createElement('div');
t.style.cssText='position:fixed;bottom:40px;left:50%%;transform:translateX(-50%%);min-width:260px;background:#ffffff;border:1px solid #e0e0e0;border-radius:8px;padding:12px 16px;color:#202124;font-size:13px;z-index:99999;box-shadow:0 2px 10px rgba(0,0,0,0.12);transition:opacity 0.3s;';
var title=document.createElement('div');
title.style.cssText='font-weight:600;color:#1e8e3e;margin-bottom:4px;';
title.textContent='Download Complete';
var detail=document.createElement('div');
detail.style.cssText='color:#5f6368;word-break:break-all;';
detail.textContent=d.filename||'';
t.appendChild(title);
t.appendChild(detail);
document.body.appendChild(t);
setTimeout(function(){t.style.opacity='0';},3000);
setTimeout(function(){if(t.parentNode)t.parentNode.removeChild(t);},3500);
})(%s);
)JS"),
					*EventBody);
				ExecuteJavaScript(ToastJS);
			}
		}
		else if (bInterrupted || bCanceled)
		{
			const int32 InterruptReason = static_cast<int32>(DownloadItem->GetInterruptReason());
			UE_LOG(LogWebNative, Warning, TEXT("Download failed: %s (canceled=%d interrupted=%d reason=%d)"),
				*FullPath, bCanceled ? 1 : 0, bInterrupted ? 1 : 0, InterruptReason);
			const TSharedRef<FJsonObject> Event = MakeShared<FJsonObject>();
			Event->SetStringField(TEXT("filename"), Filename);
			Event->SetNumberField(TEXT("reason"), InterruptReason);
			Event->SetBoolField(TEXT("canceled"), bCanceled);
			Event->SetBoolField(TEXT("interrupted"), bInterrupted);
			const FString EventBody = WNBSerializeJsonObject(Event);
			SendMessageToJavaScript(TEXT("webNativeDownloadFailed"), EventBody);
			// 无论是否显示内置 UI，都要移除进度条（避免卡住）
			const FString ClearBarJS = TEXT("(function(){var bar=document.getElementById('wn-dl-bar');if(bar&&bar.parentNode)bar.parentNode.removeChild(bar);})();");
			ExecuteJavaScript(ClearBarJS);
			if (bShowDownloadNotification)
			{
				const FString ToastJS = FString::Printf(TEXT(R"JS(
(function(d){
var t=document.createElement('div');
t.style.cssText='position:fixed;bottom:40px;left:50%%;transform:translateX(-50%%);min-width:260px;background:#ffffff;border:1px solid #e0e0e0;border-radius:8px;padding:12px 16px;color:#202124;font-size:13px;z-index:99999;box-shadow:0 2px 10px rgba(0,0,0,0.12);transition:opacity 0.3s;';
var title=document.createElement('div');
title.style.cssText='font-weight:600;color:#d93025;margin-bottom:4px;';
title.textContent=d.canceled?'Download Canceled':'Download Failed';
var detail=document.createElement('div');
detail.style.cssText='color:#5f6368;word-break:break-all;';
detail.textContent=d.filename||'';
t.appendChild(title);
t.appendChild(detail);
document.body.appendChild(t);
setTimeout(function(){t.style.opacity='0';},3000);
setTimeout(function(){if(t.parentNode)t.parentNode.removeChild(t);},3500);
})(%s);
)JS"),
					*EventBody);
				ExecuteJavaScript(ToastJS);
			}
		}
		else if (bInProgress && Total > 0)
		{
			// 关键修复: 只有 OnBeforeDownload 已被处理(用户已选保存路径或已取消)才显示进度条。
			// CEF 行为: 下载开始时 OnDownloadUpdated 可能先于 OnBeforeDownload 被调用
			// (尤其 blob 下载: 数据先从 renderer IPC 到 browser,瞬间报告 0% 甚至 100%,
			//  然后才弹保存对话框)。如果此时就显示进度条,用户会看到
			// "还没选路径就开始下载"的假象。
			// 通过 DownloadIdsBeforeDownloadHandled 判断 OnBeforeDownload 是否已处理。
			if (!DownloadIdsBeforeDownloadHandled.Contains(DownloadId))
			{
				UE_LOG(LogWebNative, Verbose, TEXT("Download pending (waiting for OnBeforeDownload): %s %d%% (%lld/%lld)"),
					*Filename, Percent, Received, Total);
				return;
			}

			// 额外检查: FullPath 为空说明保存路径还没确定(用户还在选),不显示进度条
			if (FullPath.IsEmpty())
			{
				UE_LOG(LogWebNative, Verbose, TEXT("Download pending (waiting for save path): %s %d%% (%lld/%lld)"),
					*Filename, Percent, Received, Total);
				return;
			}

			// 节流：仅在每个整数百分点变化时注入 JS（避免日志爆炸）
			const int32* LastPercent = DownloadLastPercentMap.Find(DownloadId);
			if (!LastPercent || *LastPercent != Percent)
			{
				DownloadLastPercentMap.Add(DownloadId, Percent);
				UE_LOG(LogWebNative, Log, TEXT("Download progress: %s %d%% (%lld/%lld)"), *Filename, Percent, Received, Total);
				const TSharedRef<FJsonObject> Event = MakeShared<FJsonObject>();
				Event->SetStringField(TEXT("filename"), Filename);
				Event->SetNumberField(TEXT("received"), static_cast<double>(Received));
				Event->SetNumberField(TEXT("total"), static_cast<double>(Total));
				Event->SetNumberField(TEXT("percent"), Percent);
				const FString EventBody = WNBSerializeJsonObject(Event);
				SendMessageToJavaScript(TEXT("webNativeDownloadProgress"), EventBody);
				if (bShowDownloadNotification)
				{
					const FString BarJS = FString::Printf(TEXT(R"JS(
(function(d){
var b=document.getElementById('wn-dl-bar');
if(!b){
b=document.createElement('div');
b.id='wn-dl-bar';
b.style.cssText='position:fixed;bottom:40px;left:50%%;transform:translateX(-50%%);min-width:260px;background:#ffffff;border:1px solid #e0e0e0;border-radius:8px;padding:12px 16px;color:#202124;font-size:13px;z-index:99999;box-shadow:0 2px 10px rgba(0,0,0,0.12);';
var label=document.createElement('div');
label.style.cssText='margin-bottom:6px;color:#202124;';
label.textContent='Downloading '+(d.filename||'');
var track=document.createElement('div');
track.style.cssText='width:100%%;height:6px;background:#f1f3f4;border-radius:3px;overflow:hidden;';
var fill=document.createElement('div');
fill.id='wn-dl-fill';
fill.style.cssText='height:100%%;background:linear-gradient(90deg,#1a73e8,#4285f4);border-radius:3px;transition:width 0.3s;';
fill.style.width=d.percent+'%%';
track.appendChild(fill);
b.appendChild(label);
b.appendChild(track);
document.body.appendChild(b);
}else{
var f=document.getElementById('wn-dl-fill');
if(f)f.style.width=d.percent+'%%';
}
})(%s);
)JS"),
						*EventBody);
					ExecuteJavaScript(BarJS);
				}
			}
			// 下载完成或失败后清理映射
			if (Percent >= 100)
			{
				DownloadLastPercentMap.Remove(DownloadId);
			}
		}
	}

	virtual void OnBeforeContextMenu(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefFrame> Frame, CefRefPtr<CefContextMenuParams> Params, CefRefPtr<CefMenuModel> Model) override
	{
		if (Model)
		{
			Model->Clear();
		}
	}

	virtual bool RunContextMenu(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefFrame> Frame, CefRefPtr<CefContextMenuParams> Params, CefRefPtr<CefMenuModel> Model, CefRefPtr<CefRunContextMenuCallback> Callback) override
	{
		if (Callback)
		{
			Callback->Cancel();
		}
		return true;
	}

	virtual bool OnRequestMediaAccessPermission(
		CefRefPtr<CefBrowser> InBrowser,
		CefRefPtr<CefFrame> Frame,
		const CefString& RequestingOrigin,
		uint32_t RequestedPermissions,
		CefRefPtr<CefMediaAccessCallback> Callback) override
	{
		const FWebNativeBrowserRuntimeOptions& Options = FWebNativeBrowserCoreModule::Get().GetRuntimeOptions();
		const EWebNativePermissionPolicy Policy = ParsePermissionPolicy(Options.MediaPermissionPolicy);
		if (Policy == EWebNativePermissionPolicy::Default)
		{
			return false;
		}

		if (!Callback)
		{
			return true;
		}

		if (Policy == EWebNativePermissionPolicy::Deny)
		{
			Callback->Cancel();
			return true;
		}

		const uint32 AllowedPermissions = GetAllowedMediaPermissions(Options);
		if (AreRequestedPermissionsAllowed(RequestedPermissions, AllowedPermissions, false))
		{
			Callback->Continue(RequestedPermissions);
		}
		else
		{
			Callback->Cancel();
		}
		return true;
	}

	virtual bool OnShowPermissionPrompt(
		CefRefPtr<CefBrowser> InBrowser,
		uint64_t PromptId,
		const CefString& RequestingOrigin,
		uint32_t RequestedPermissions,
		CefRefPtr<CefPermissionPromptCallback> Callback) override
	{
		const FWebNativeBrowserRuntimeOptions& Options = FWebNativeBrowserCoreModule::Get().GetRuntimeOptions();
		const EWebNativePermissionPolicy Policy = ParsePermissionPolicy(Options.PermissionPromptPolicy);
		if (Policy == EWebNativePermissionPolicy::Default)
		{
			return false;
		}

		if (!Callback)
		{
			return true;
		}

		if (Policy == EWebNativePermissionPolicy::Deny)
		{
			Callback->Continue(CEF_PERMISSION_RESULT_DENY);
			return true;
		}

		const uint32 AllowedPermissions = GetAllowedPromptPermissions(Options);
		const bool bAllowed = AreRequestedPermissionsAllowed(
			RequestedPermissions,
			AllowedPermissions,
			Options.bAllowOtherPermissionPrompts);
		Callback->Continue(bAllowed ? CEF_PERMISSION_RESULT_ACCEPT : CEF_PERMISSION_RESULT_DENY);
		return true;
	}

	virtual void OnDismissPermissionPrompt(
		CefRefPtr<CefBrowser> InBrowser,
		uint64_t PromptId,
		cef_permission_request_result_t Result) override
	{
	}

	void BroadcastLoadStateOnGameThread(bool bIsLoading, bool bCanGoBack, bool bCanGoForward)
	{
		AddRef();
		AsyncTask(ENamedThreads::GameThread, [this, bIsLoading, bCanGoBack, bCanGoForward]()
		{
			OnLoadStateChanged.ExecuteIfBound(bIsLoading, bCanGoBack, bCanGoForward);
			Release();
		});
	}

	void BroadcastUrlChangedOnGameThread(FString URL)
	{
		AddRef();
		AsyncTask(ENamedThreads::GameThread, [this, URL = MoveTemp(URL)]()
		{
			OnUrlChanged.ExecuteIfBound(URL);
			Release();
		});
	}

	void BroadcastBeforePopupOnGameThread(FString TargetURL, FString TargetFrameName)
	{
		AddRef();
		AsyncTask(ENamedThreads::GameThread, [this, TargetURL = MoveTemp(TargetURL), TargetFrameName = MoveTemp(TargetFrameName)]()
		{
			OnBeforePopupDelegate.ExecuteIfBound(TargetURL, TargetFrameName);
			Release();
		});
	}

	void BroadcastLoadEndOnGameThread(FString URL, int32 HttpStatusCode)
	{
		AddRef();
		AsyncTask(ENamedThreads::GameThread, [this, URL = MoveTemp(URL), HttpStatusCode]()
		{
			OnLoadEndDelegate.ExecuteIfBound(URL, HttpStatusCode);
			Release();
		});
	}

	virtual void OnAfterCreated(CefRefPtr<CefBrowser> InBrowser) override
	{
		TrackCefBrowser(InBrowser);
		bool bCloseImmediately = false;
		{
			FScopeLock RenderingStateGuard(&RenderingStateLock);
			Browser = InBrowser;
			bCloseImmediately = bClosing.Load();
#if PLATFORM_LINUX
			if (!bCloseImmediately)
			{
				// Serialize registration with Close(), which unregisters under the
				// same lifecycle boundary before releasing the FImpl owner.
				WNBRegisterBrowserImpl(InBrowser->GetIdentifier(), static_cast<WNBImplHandle>(this));
			}
#endif
		}
		if (bCloseImmediately)
		{
			// CefBrowserHost::CreateBrowser is asynchronous. The Slate widget
			// may already have been released before this callback arrives.
			// Never register or expose such a late browser; close it immediately.
			InBrowser->GetHost()->CloseBrowser(true);
			return;
		}
		UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: OnAfterCreated browser=%p mainframe=%p url='%s'"),
			InBrowser.get(),
			(Browser && Browser->GetMainFrame()) ? Browser->GetMainFrame().get() : nullptr,
			(Browser && Browser->GetMainFrame()) ? UTF8_TO_TCHAR(Browser->GetMainFrame()->GetURL().c_str()) : TEXT(""));
		// If LoadURL was called before the browser was ready (async creation),
		// the new URL is stored in InitialURL.  Navigate to it now so the
		// browser doesn't stay on the original URL passed to CreateBrowser.
		{
			FScopeLock Lock(&URLLock);
			// Always apply the latest LoadURL request (if any). InitialURL is
			// only written by LoadURL and never by OnAddressChange, so a
			// non-empty value is the user's most recent desired URL. Do NOT
			// skip navigation when it equals the current URL: during async
			// creation the browser pointer and InitialURL can be observed in
			// mismatched states, and re-applying the same URL is idempotent.
			if (!InitialURL.IsEmpty() && Browser && Browser->GetMainFrame())
			{
				const std::string DesiredUrl(TCHAR_TO_UTF8(*InitialURL));
				UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: OnAfterCreated applying desired URL='%s'"),
					*InitialURL);
				Browser->GetMainFrame()->LoadURL(DesiredUrl);
			}
		}

		// CRITICAL: CEF's windowless rendering requires WasHidden(false) to
		// start producing frames. Without this call, CEF assumes the browser
		// is hidden and stops producing OnAcceleratedPaint after the initial
		// page load — only 1 frame is received and interaction stops working.
		// The browser may have been minimized before asynchronous creation
		// completed. Apply the newest state and keep WasHidden(false), allowing
		// media/decode to continue while display callbacks are dropped.
		ApplyWindowlessRenderingStateOnCefUI(RenderingStateSerial.Load());
	}


	virtual void OnBeforeClose(CefRefPtr<CefBrowser> InBrowser) override
	{
		bool bOwnedBrowser = false;
		{
			FScopeLock RenderingStateGuard(&RenderingStateLock);
			bClosing.Store(true);
			++RenderingStateSerial;
			bOwnedBrowser = Browser && Browser->IsSame(InBrowser);
			if (bOwnedBrowser)
			{
				Browser = nullptr;
			}
		}
		UntrackCefBrowser(InBrowser);
		if (bOwnedBrowser)
		{
#if PLATFORM_LINUX
			WNBUnregisterBrowserImpl(InBrowser->GetIdentifier());
#endif
			InBrowser->GetHost()->WasHidden(true);
			CancelDragging();
		}
	}

	virtual bool OnBeforePopup(
		CefRefPtr<CefBrowser> InBrowser,
		CefRefPtr<CefFrame> Frame,
		int PopupId,
		const CefString& TargetUrl,
		const CefString& TargetFrameName,
		WindowOpenDisposition TargetDisposition,
		bool bUserGesture,
		const CefPopupFeatures& PopupFeatures,
		CefWindowInfo& WindowInfo,
		CefRefPtr<CefClient>& Client,
		CefBrowserSettings& Settings,
		CefRefPtr<CefDictionaryValue>& ExtraInfo,
		bool* bNoJavascriptAccess) override
	{
		const std::string TargetUrlText = TargetUrl.ToString();
		BroadcastBeforePopupOnGameThread(
			FString(UTF8_TO_TCHAR(TargetUrlText.c_str())),
			FString(UTF8_TO_TCHAR(TargetFrameName.ToString().c_str())));

		if (!TargetUrlText.empty() && TargetUrlText.rfind("javascript:", 0) != 0)
		{
			if (InBrowser && InBrowser->GetMainFrame())
			{
				InBrowser->GetMainFrame()->LoadURL(TargetUrl);
			}
			else if (Frame)
			{
				Frame->LoadURL(TargetUrl);
			}
		}

		return true;
	}

	virtual void OnBeforeDevToolsPopup(
		CefRefPtr<CefBrowser> InBrowser,
		CefWindowInfo& WindowInfo,
		CefRefPtr<CefClient>& Client,
		CefBrowserSettings& Settings,
		CefRefPtr<CefDictionaryValue>& ExtraInfo,
		bool* bUseDefaultWindow) override
	{
		if (DevToolsWindowState.IsValid() && DevToolsWindowState->HasClient())
		{
			DevToolsWindowState->ConfigurePopup(WindowInfo, Client, Settings, bUseDefaultWindow);
		}
	}

	virtual void OnLoadingStateChange(CefRefPtr<CefBrowser> InBrowser, bool bIsLoading, bool bCanGoBack, bool bCanGoForward) override
	{
		if (bIsLoading)
		{
			UE_LOG(LogWebNative, Log, TEXT("CEF Loading started"));
		}
		else
		{
			UE_LOG(LogWebNative, Log, TEXT("CEF Loading finished (back=%d forward=%d)"), bCanGoBack, bCanGoForward);
		}
		BroadcastLoadStateOnGameThread(bIsLoading, bCanGoBack, bCanGoForward);
	}

	virtual void OnAddressChange(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefFrame> Frame, const CefString& URL) override
	{
		if (Frame && Frame->IsMain())
		{
			const FString URLText(UTF8_TO_TCHAR(URL.ToString().c_str()));
			UE_LOG(LogWebNative, Log, TEXT("CEF AddressChanged: %s"), *URLText);
			SetCurrentPageURL(URLText);
			BroadcastUrlChangedOnGameThread(URLText);
		}
	}

	virtual void OnLoadEnd(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefFrame> Frame, int HttpStatusCode) override
	{
		if (Frame && Frame->IsMain())
		{
			const FString FrameUrl(UTF8_TO_TCHAR(Frame->GetURL().ToString().c_str()));
			UE_LOG(LogWebNative, Log, TEXT("CEF Page loaded: %s (HTTP %d)"), *FrameUrl, HttpStatusCode);
			BroadcastLoadEndOnGameThread(FrameUrl, HttpStatusCode);
		}
	}

	virtual bool OnProcessMessageReceived(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefFrame> Frame, CefProcessId SourceProcess, CefRefPtr<CefProcessMessage> Message) override
	{
		if (!Message || bClosing.Load())
		{
			return false;
		}

		const std::string MessageName = Message->GetName().ToString();

		if (MessageName == WNNativeMessageJsToUEShared)
		{
			return HandleSharedBatchMessage(Message);
		}

		if (MessageName != WNNativeMessageJsToUE)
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

		FString FunctionName = Utf8BytesToString(
			reinterpret_cast<const uint8*>(FunctionNameUtf8.data()),
			FunctionNameUtf8.size());
		FString MessageBody = Utf8BytesToString(
			reinterpret_cast<const uint8*>(MessageBodyUtf8.data()),
			MessageBodyUtf8.size());

		EnqueueMessage(MoveTemp(FunctionName), MoveTemp(MessageBody));
		return true;
	}

	virtual void GetViewRect(CefRefPtr<CefBrowser> InBrowser, CefRect& Rect) override
	{
		Rect = CefRect(0, 0, FMath::Max(1, ViewSize.X), FMath::Max(1, ViewSize.Y));
	}

	virtual void OnPopupShow(CefRefPtr<CefBrowser> InBrowser, bool bShow) override
	{
		FScopeLock Lock(&FrameLock);
		const FIntRect PreviousPopupRect(
			CpuPopupRect.x,
			CpuPopupRect.y,
			CpuPopupRect.x + CpuPopupWidth,
			CpuPopupRect.y + CpuPopupHeight);
		bCpuPopupVisible = bShow;
		if (!bShow)
		{
			CpuPopupFrame.Reset();
			CpuPopupWidth = 0;
			CpuPopupHeight = 0;
			TArray<FIntRect> PopupDirtyRects;
			PopupDirtyRects.Add(PreviousPopupRect);
			QueueCompositedCpuFrameLocked(PopupDirtyRects, false);
		}
	}

	virtual void OnPopupSize(CefRefPtr<CefBrowser> InBrowser, const CefRect& Rect) override
	{
		FScopeLock Lock(&FrameLock);
		const FIntRect PreviousPopupRect(
			CpuPopupRect.x,
			CpuPopupRect.y,
			CpuPopupRect.x + CpuPopupWidth,
			CpuPopupRect.y + CpuPopupHeight);
		CpuPopupRect = Rect;
		if (bCpuPopupVisible && CpuPopupFrame.Num() > 0)
		{
			TArray<FIntRect> PopupDirtyRects;
			PopupDirtyRects.Add(PreviousPopupRect);
			PopupDirtyRects.Emplace(
				CpuPopupRect.x,
				CpuPopupRect.y,
				CpuPopupRect.x + CpuPopupWidth,
				CpuPopupRect.y + CpuPopupHeight);
			QueueCompositedCpuFrameLocked(PopupDirtyRects, false);
		}
	}

	void CompositeCpuPopupLocked(TArray<uint8>& InOutFrame) const
	{
		if (!bCpuPopupVisible || CpuPopupWidth <= 0 || CpuPopupHeight <= 0
			|| CpuPopupFrame.Num() != CpuPopupWidth * CpuPopupHeight * 4
			|| InOutFrame.Num() != CpuViewWidth * CpuViewHeight * 4)
		{
			return;
		}

		const int32 DestMinX = FMath::Max(0, CpuPopupRect.x);
		const int32 DestMinY = FMath::Max(0, CpuPopupRect.y);
		const int32 DestMaxX = FMath::Min(CpuViewWidth, CpuPopupRect.x + CpuPopupWidth);
		const int32 DestMaxY = FMath::Min(CpuViewHeight, CpuPopupRect.y + CpuPopupHeight);
		for (int32 DestY = DestMinY; DestY < DestMaxY; ++DestY)
		{
			const int32 SrcY = DestY - CpuPopupRect.y;
			for (int32 DestX = DestMinX; DestX < DestMaxX; ++DestX)
			{
				const int32 SrcX = DestX - CpuPopupRect.x;
				const uint8* Src = CpuPopupFrame.GetData() + (SrcY * CpuPopupWidth + SrcX) * 4;
				uint8* Dst = InOutFrame.GetData() + (DestY * CpuViewWidth + DestX) * 4;
				const uint32 Alpha = Src[3];
				if (Alpha == 255)
				{
					FMemory::Memcpy(Dst, Src, 4);
				}
				else if (Alpha != 0)
				{
					// CEF supplies premultiplied BGRA pixels.
					const uint32 InvAlpha = 255 - Alpha;
					Dst[0] = static_cast<uint8>(FMath::Min<uint32>(255, Src[0] + (Dst[0] * InvAlpha + 127) / 255));
					Dst[1] = static_cast<uint8>(FMath::Min<uint32>(255, Src[1] + (Dst[1] * InvAlpha + 127) / 255));
					Dst[2] = static_cast<uint8>(FMath::Min<uint32>(255, Src[2] + (Dst[2] * InvAlpha + 127) / 255));
					Dst[3] = static_cast<uint8>(FMath::Min<uint32>(255, Alpha + (Dst[3] * InvAlpha + 127) / 255));
				}
			}
		}
	}

	void QueueCompositedCpuFrameLocked(const TArray<FIntRect>& NewDirtyRects, bool bForceFullUpload)
	{
		if (CpuViewWidth <= 0 || CpuViewHeight <= 0
			|| CpuViewFrame.Num() != CpuViewWidth * CpuViewHeight * 4)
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
			PendingDirtyRects.Reset();
			PendingDirtyRects.Emplace(0, 0, CpuViewWidth, CpuViewHeight);
		}
		else
		{
			// If a newer complete CEF buffer replaces a frame that the game thread
			// has not consumed yet, retain both callbacks' dirty regions. The final
			// buffer is authoritative, but the texture still needs every skipped
			// region uploaded.
			for (const FIntRect& DirtyRect : NewDirtyRects)
			{
				const FIntRect Clamped(
					FMath::Clamp(DirtyRect.Min.X, 0, CpuViewWidth),
					FMath::Clamp(DirtyRect.Min.Y, 0, CpuViewHeight),
					FMath::Clamp(DirtyRect.Max.X, 0, CpuViewWidth),
					FMath::Clamp(DirtyRect.Max.Y, 0, CpuViewHeight));
				if (!Clamped.IsEmpty())
				{
					PendingDirtyRects.Add(Clamped);
				}
			}
		}
		bHasPendingFrame = true;
		bEverPainted = true;
	}

	virtual void OnPaint(CefRefPtr<CefBrowser> InBrowser, PaintElementType Type, const RectList& DirtyRects, const void* Buffer, int Width, int Height) override
	{
		// DetachOwner waits for this scope before releasing widget-owned state.
		// Check suspension before copying the CEF buffer so minimized video does
		// not allocate or upload display frames; Chromium can immediately recycle
		// the callback buffer when we return.
		FScopeLock OwnerGuard(&OwnerLock);
		if (bClosing.Load() || !Owner || Owner->ShouldDropPaintCallbacks()
			|| !Buffer || Width <= 0 || Height <= 0)
		{
			return;
		}

		if (Type == PET_VIEW && !bAcceleratedPaintEnabled)
		{
			RecordPerfMonitorFrame();
		}

		// Heartbeat log at most once every 60 seconds, mirroring the GPU
		// OnAcceleratedPaint cadence (frame-count based logging spammed
		// ~1 line/sec at 60fps; time-based is stable regardless of FPS).
		static int32 PaintCount = 0;
		static double LastHeartbeatTime = 0.0;
		++PaintCount;
		const double HeartbeatNow = FPlatformTime::Seconds();
		if (HeartbeatNow - LastHeartbeatTime >= 60.0)
		{
			LastHeartbeatTime = HeartbeatNow;
			UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: OnPaint (CPU) %dx%d type=%d, frame#%d"),
				Width, Height, (int32)Type, PaintCount);
		}

		TArray<FIntRect> FrameDirtyRects;
		FrameDirtyRects.Reserve(static_cast<int32>(DirtyRects.size()));
		for (const CefRect& DirtyRect : DirtyRects)
		{
			const int32 MinX = FMath::Clamp(DirtyRect.x, 0, Width);
			const int32 MinY = FMath::Clamp(DirtyRect.y, 0, Height);
			const int32 MaxX = FMath::Clamp(DirtyRect.x + DirtyRect.width, 0, Width);
			const int32 MaxY = FMath::Clamp(DirtyRect.y + DirtyRect.height, 0, Height);
			if (MaxX > MinX && MaxY > MinY)
			{
				FrameDirtyRects.Emplace(MinX, MinY, MaxX, MaxY);
			}
		}

		FScopeLock Lock(&FrameLock);
		if (Type == PET_POPUP)
		{
			CpuPopupWidth = Width;
			CpuPopupHeight = Height;
			CpuPopupFrame.SetNumUninitialized(Width * Height * 4);
			FMemory::Memcpy(CpuPopupFrame.GetData(), Buffer, CpuPopupFrame.Num());
			bCpuPopupVisible = true;

			for (FIntRect& DirtyRect : FrameDirtyRects)
			{
				DirtyRect += FIntPoint(CpuPopupRect.x, CpuPopupRect.y);
			}
			QueueCompositedCpuFrameLocked(FrameDirtyRects, false);
			return;
		}

		CpuViewWidth = Width;
		CpuViewHeight = Height;
		CpuViewFrame.SetNumUninitialized(Width * Height * 4);
		FMemory::Memcpy(CpuViewFrame.GetData(), Buffer, CpuViewFrame.Num());
		if (bCpuPopupVisible)
		{
			FrameDirtyRects.Emplace(
				CpuPopupRect.x,
				CpuPopupRect.y,
				CpuPopupRect.x + CpuPopupWidth,
				CpuPopupRect.y + CpuPopupHeight);
		}
		QueueCompositedCpuFrameLocked(FrameDirtyRects, false);
	}

	virtual void OnAcceleratedPaint(CefRefPtr<CefBrowser> InBrowser, PaintElementType Type, const RectList& DirtyRects, const CefAcceleratedPaintInfo& Info) override
	{
		// DetachOwner waits for an in-flight callback to leave this scope
		// before SWebNativeBrowser releases its RHI textures and RHIHelper.
		FScopeLock OwnerGuard(&OwnerLock);
#if PLATFORM_WINDOWS
		if (bClosing.Load() || Type != PET_VIEW || !Owner)
		{
			return;
		}

		if (Owner->ShouldDropPaintCallbacks())
		{
			return;
		}

		++AcceleratedPaintFrameCount;
		{
			const double Now = FPlatformTime::Seconds();
			if (Now - LastAcceleratedPaintLogSeconds >= 60.0)
			{
				LastAcceleratedPaintLogSeconds = Now;
				UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: OnAcceleratedPaint (Win) type=%d, frame#%d, handle=%p, hasSourceSize=%d"),
					(int32)Type, AcceleratedPaintFrameCount,
					Info.shared_texture_handle,
					Info.extra.has_source_size ? 1 : 0);
			}
		}

		RecordPerfMonitorFrame();

		if (!Info.shared_texture_handle)
		{
			return;
		}

		if (bLoggedAcceleratedPaintFailure)
		{
			return;
		}

		int32 FrameWidth = ViewSize.X;
		int32 FrameHeight = ViewSize.Y;
		if (Info.extra.has_source_size && Info.extra.source_size.width > 0 && Info.extra.source_size.height > 0)
		{
			FrameWidth = Info.extra.source_size.width;
			FrameHeight = Info.extra.source_size.height;
		}

		TArray<FIntRect> FrameDirtyRects;
		FrameDirtyRects.Reserve(static_cast<int32>(DirtyRects.size()));
		for (const CefRect& DirtyRect : DirtyRects)
		{
			const int32 MinX = FMath::Clamp(DirtyRect.x, 0, FrameWidth);
			const int32 MinY = FMath::Clamp(DirtyRect.y, 0, FrameHeight);
			const int32 MaxX = FMath::Clamp(DirtyRect.x + DirtyRect.width, 0, FrameWidth);
			const int32 MaxY = FMath::Clamp(DirtyRect.y + DirtyRect.height, 0, FrameHeight);
			if (MaxX > MinX && MaxY > MinY)
			{
				FrameDirtyRects.Emplace(MinX, MinY, MaxX, MaxY);
			}
		}

		if (FrameDirtyRects.Num() == 0)
		{
			FrameDirtyRects.Emplace(0, 0, FrameWidth, FrameHeight);
		}

		bool bRetryLater = false;
		bool bCopied = false;
		bCopied = Owner->CopyAcceleratedFrame(Info.shared_texture_handle, FrameWidth, FrameHeight, MoveTemp(FrameDirtyRects), bRetryLater);
		if (bCopied)
		{
			FScopeLock Lock(&FrameLock);
			bEverPainted = true;
			bAccelPaintEverSucceeded = true;
			// 成功 → 把之前的连续失败计数清零，防止"前几次失败 + 之后成功"累计误降级
			AcceleratedPaintConsecutiveFailCount = 0;
			return;
		}

		if (bRetryLater)
		{
			// bRetryLater=true 表示 RHIHelper 希望稍后重试（例如纹理还没 ready、
			// 跨线程同步点没到），不是真正的失败 → 不计入连续失败计数
			return;
		}

		if (!bLoggedAcceleratedPaintFailure)
		{
			// 全版本健壮性：累计连续真正失败次数，只有达到阈值才触发 CPU fallback
			// 防止 transient driver 波动（换频、重置、短暂 D3D device query fail）误降级
			++AcceleratedPaintConsecutiveFailCount;
			const bool bOverThreshold = AcceleratedPaintConsecutiveFailCount >= kAcceleratedPaintFailFallbackThreshold;
			if (!bOverThreshold)
			{
				UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: CEF accelerated frame copy failed (consecutive=%d/%d). Transient driver/resource issue; retrying next frame (no fallback yet)."),
					AcceleratedPaintConsecutiveFailCount,
					static_cast<int32>(kAcceleratedPaintFailFallbackThreshold));
				return;
			}
			bLoggedAcceleratedPaintFailure = true;
			if (bAllowCpuRenderFallback)
			{
				UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: CEF accelerated frame copy failed %d consecutive times (>= threshold=%d). Recreating this WebView with CPU rendering (fallback)."),
					AcceleratedPaintConsecutiveFailCount,
					static_cast<int32>(kAcceleratedPaintFailFallbackThreshold));
				Owner->RequestCpuRenderingFallback();
			}
			else
			{
				UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: CEF accelerated frame copy failed %d consecutive times (>= threshold=%d) and CPU fallback is disabled."),
					AcceleratedPaintConsecutiveFailCount,
					static_cast<int32>(kAcceleratedPaintFailFallbackThreshold));
			}
		}
#elif PLATFORM_LINUX
		// Linux CEF 144 — native pixmap (DMA-BUF) path.
		// The CEF process renders each frame into Linux native pixmap buffers and
		// hands us the file descriptors + DRM format modifier via the
		// OnAcceleratedPaint callback. We copy these into the UE5 Slate texture
		// through the Vulkan DMA-BUF import path (see WebNativeBrowserRHIHelper).
		if (bClosing.Load() || Type != PET_VIEW || !Owner)
		{
			return;
		}

		if (Owner->ShouldDropPaintCallbacks())
		{
			return;
		}

		++AcceleratedPaintFrameCount;
		{
			// Heartbeat log at most once every 60 seconds, mirroring the
			// Windows OnAcceleratedPaint cadence (frame-count based logging
			// spammed ~1 line/sec at 60fps; time-based is stable regardless of FPS).
			const double Now = FPlatformTime::Seconds();
			if (Now - LastAcceleratedPaintLogSeconds >= 60.0)
			{
				LastAcceleratedPaintLogSeconds = Now;
				UE_LOG(LogWebNative, Verbose, TEXT("WebNativeBrowser: OnAcceleratedPaint (Linux) type=%d, frame#%d, plane_count=%d, format=%lu, modifier=%llu"),
					(int32)Type, AcceleratedPaintFrameCount,
					(int32)Info.plane_count,
					(unsigned long)Info.format,
					(unsigned long long)Info.modifier);
			}
		}

		RecordPerfMonitorFrame();

		if (Info.plane_count <= 0 || Info.plane_count > kAcceleratedPaintMaxPlanes)
		{
			return;
		}

		if (bLoggedAcceleratedPaintFailure)
		{
			return;
		}

		// Use the actual DMA-BUF content size (Info.extra.source_size) as the
		// frame dimensions. This matches the Windows pattern where CEF's
		// shared texture has a fixed size. The persistent AcceleratedTexture
		// is created at this content size; CopyDmaBufToTexture imports the
		// (possibly stride-padded) DMA-BUF VkImage and clips to content bounds
		// via vkCmdCopyImage, discarding any stride padding on the right.
		int32 FrameWidth = ViewSize.X;
		int32 FrameHeight = ViewSize.Y;
		FIntPoint DmaBufSourceSize = FIntPoint(FrameWidth, FrameHeight);
		if (Info.extra.has_source_size && Info.extra.source_size.width > 0 && Info.extra.source_size.height > 0)
		{
			DmaBufSourceSize = FIntPoint(
				static_cast<int32>(Info.extra.source_size.width),
				static_cast<int32>(Info.extra.source_size.height));
		}
		FrameWidth  = DmaBufSourceSize.X;
		FrameHeight = DmaBufSourceSize.Y;

		TArray<FIntRect> FrameDirtyRects;
		FrameDirtyRects.Reserve(static_cast<int32>(DirtyRects.size()));
		for (const CefRect& DirtyRect : DirtyRects)
		{
			const int32 MinX = FMath::Clamp(DirtyRect.x, 0, FrameWidth);
			const int32 MinY = FMath::Clamp(DirtyRect.y, 0, FrameHeight);
			const int32 MaxX = FMath::Clamp(DirtyRect.x + DirtyRect.width, 0, FrameWidth);
			const int32 MaxY = FMath::Clamp(DirtyRect.y + DirtyRect.height, 0, FrameHeight);
			if (MaxX > MinX && MaxY > MinY)
			{
				FrameDirtyRects.Emplace(MinX, MinY, MaxX, MaxY);
			}
		}

		if (FrameDirtyRects.Num() == 0)
		{
			FrameDirtyRects.Emplace(0, 0, FrameWidth, FrameHeight);
		}

		FWebNativeLinuxDmaBufFrame Frame;
		Frame.Modifier = Info.modifier;
		Frame.bBGRA = Info.format == CEF_COLOR_TYPE_BGRA_8888;
		Frame.SourceSize = DmaBufSourceSize;
		Frame.Planes.Reserve(Info.plane_count);
		for (int32 PlaneIndex = 0; PlaneIndex < Info.plane_count; ++PlaneIndex)
		{
			const cef_accelerated_paint_native_pixmap_plane_t& CefPlane = Info.planes[PlaneIndex];
			FWebNativeLinuxDmaBufPlane& Plane = Frame.Planes.Emplace_GetRef();
			Plane.FileDescriptor = CefPlane.fd;
			Plane.Stride = static_cast<int32>(CefPlane.stride);
			Plane.Offset = CefPlane.offset;
			Plane.Size = CefPlane.size;
		}

		// Persistent texture + GPU copy (mirrors Windows shared-texture path):
		//   CopyDmaBufToTexture imports DMA-BUF fd → vkCmdCopyImage → persistent VkImage.
		//   The persistent AcceleratedTexture is created once via CreateAcceleratedTexture
		//   and only recreated on resize.  This avoids per-frame RHI resource creation
		//   and all associated thread-safety issues.
		bool bRetryLater = false;
		bool bCopied = Owner->CopyAcceleratedFrame(Frame, FrameWidth, FrameHeight, MoveTemp(FrameDirtyRects), bRetryLater);
		if (bCopied)
		{
			FScopeLock Lock(&FrameLock);
			bEverPainted = true;
			bAccelPaintEverSucceeded = true;
			// 成功 → 把之前的连续失败计数清零，防止"前几次失败 + 之后成功"累计误降级
			AcceleratedPaintConsecutiveFailCount = 0;
			// CopyDmaBufToTexture writes the persistent texture through an
			// external vkQueueSubmit that RHI is unaware of.  Schedule a
			// layout re-sync so RHI knows the texture is SRVGraphics again.
			Owner->bNeedsDmaBufLayoutResync = true;
			return;
		}

		if (bRetryLater)
		{
			// bRetryLater=true 表示 RHIHelper 希望稍后重试（例如缓冲同步点未到），
			// 不是真正的失败 → 不计入连续失败计数
			return;
		}

		if (!bLoggedAcceleratedPaintFailure)
		{
			// 全版本健壮性：累计连续真正失败次数，达到阈值才触发 CPU fallback
			++AcceleratedPaintConsecutiveFailCount;
			const bool bOverThreshold = AcceleratedPaintConsecutiveFailCount >= kAcceleratedPaintFailFallbackThreshold;
			if (!bOverThreshold)
			{
				UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: DMA-BUF accelerated frame copy failed (consecutive=%d/%d). Transient driver/resource issue; retrying next frame (no fallback yet)."),
					AcceleratedPaintConsecutiveFailCount,
					static_cast<int32>(kAcceleratedPaintFailFallbackThreshold));
				return;
			}
			bLoggedAcceleratedPaintFailure = true;
			if (bAllowCpuRenderFallback)
			{
				UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: DMA-BUF accelerated frame copy failed %d consecutive times (>= threshold=%d). Recreating this WebView with CPU rendering (fallback)."),
					AcceleratedPaintConsecutiveFailCount,
					static_cast<int32>(kAcceleratedPaintFailFallbackThreshold));
				Owner->RequestCpuRenderingFallback();
			}
			else
			{
				UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: DMA-BUF accelerated frame copy failed %d consecutive times (>= threshold=%d) and CPU fallback is disabled."),
					AcceleratedPaintConsecutiveFailCount,
					static_cast<int32>(kAcceleratedPaintFailFallbackThreshold));
			}
		}
#endif
	}

	virtual void OnImeCompositionRangeChanged(CefRefPtr<CefBrowser> InBrowser, const CefRange& SelectedRange, const RectList& CharacterBounds) override
	{
		UE_LOG(LogWebNative, Verbose, TEXT("OnImeCompositionRangeChanged: range=[%d,%d] bounds_count=%d"), (int32)SelectedRange.from, (int32)SelectedRange.to, (int32)CharacterBounds.size());
		for (size_t i = 0; i < CharacterBounds.size() && i < 3; ++i)
		{
			const auto& r = CharacterBounds[i];
			UE_LOG(LogWebNative, Verbose, TEXT("  bounds[%d]=(%d,%d %dx%d)"), (int32)i, r.x, r.y, r.width, r.height);
		}
		if (TextInputMethodContext.IsValid() && TextInputMethodContext->UpdateCompositionBounds(SelectedRange, CharacterBounds))
		{
			if (TextInputMethodChangeNotifier.IsValid())
			{
				TextInputMethodChangeNotifier->NotifyLayoutChanged(ITextInputMethodChangeNotifier::ELayoutChangeType::Changed);
			}
		}
	}

	virtual void OnTextSelectionChanged(CefRefPtr<CefBrowser> InBrowser, const CefString& SelectedText, const CefRange& SelectedRange) override
	{
		if (TextInputMethodContext.IsValid() && TextInputMethodContext->UpdateTextSelection(SelectedText, SelectedRange))
		{
			if (TextInputMethodChangeNotifier.IsValid())
			{
				TextInputMethodChangeNotifier->NotifySelectionChanged();
			}
		}
	}

	virtual bool StartDragging(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefDragData> DragData, DragOperationsMask AllowedOps, int X, int Y) override
	{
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
		TArray<uint8> DragImagePixels;
		FIntPoint NewDragImagePixelSize = FIntPoint::ZeroValue;
		FIntPoint NewDragImageDisplaySize = FIntPoint::ZeroValue;
		FIntPoint NewDragImageHotspot = FIntPoint::ZeroValue;
		if (SafeDragData->HasImage())
		{
			CefRefPtr<CefImage> DragImage = SafeDragData->GetImage();
			if (DragImage && !DragImage->IsEmpty())
			{
				int PixelWidth = 0;
				int PixelHeight = 0;
				CefRefPtr<CefBinaryValue> Bitmap = DragImage->GetAsBitmap(
					1.0f,
					CEF_COLOR_TYPE_BGRA_8888,
					CEF_ALPHA_TYPE_PREMULTIPLIED,
					PixelWidth,
					PixelHeight);
				const int64 ByteCount = static_cast<int64>(PixelWidth) * static_cast<int64>(PixelHeight) * 4;
				if (Bitmap && PixelWidth > 0 && PixelHeight > 0 && ByteCount > 0
					&& ByteCount <= FAMaxDragImageBytes && Bitmap->GetSize() >= static_cast<size_t>(ByteCount))
				{
					DragImagePixels.SetNumUninitialized(static_cast<int32>(ByteCount));
					if (Bitmap->GetData(DragImagePixels.GetData(), static_cast<size_t>(ByteCount), 0) != static_cast<size_t>(ByteCount))
					{
						DragImagePixels.Reset();
					}
					else
					{
						NewDragImagePixelSize = FIntPoint(PixelWidth, PixelHeight);
						NewDragImageDisplaySize = FIntPoint(
							static_cast<int32>(DragImage->GetWidth()),
							static_cast<int32>(DragImage->GetHeight()));
						const CefPoint Hotspot = SafeDragData->GetImageHotspot();
						NewDragImageHotspot = FIntPoint(Hotspot.x, Hotspot.y);
					}
				}
			}
		}

		bool bCompleteReleasedDrag = false;
		FIntPoint ReleasePosition = FIntPoint::ZeroValue;
		int32 ReleaseModifiers = 0;
		{
			FScopeLock Lock(&DragStateLock);
			ActiveDragData = SafeDragData;
			ActiveDragAllowedOps = AllowedOps;
			ActiveDragOperation = DRAG_OPERATION_NONE;
			bDragSourceActive = true;
			bDragTargetEntered = false;
			ActiveDragPosition = LastMousePosition;
			ActiveDragImageHotspot = NewDragImageHotspot;
			ActiveDragImageDisplaySize = NewDragImageDisplaySize;
			PendingDragImagePixels = MoveTemp(DragImagePixels);
			PendingDragImagePixelSize = NewDragImagePixelSize;
			bDragImageChanged = true;
			// CEF may deliver StartDragging after Slate has already delivered the
			// matching mouse-up. Complete that short drag instead of leaving a late
			// drag source active until focus or capture is lost.
			bCompleteReleasedDrag = !bLeftMouseButtonDown && bHasLastLeftMouseRelease;
			ReleasePosition = LastLeftMouseReleasePosition;
			ReleaseModifiers = LastLeftMouseReleaseModifiers;
		}

		if (bCompleteReleasedDrag)
		{
			FinishDragging(ReleasePosition, ReleaseModifiers, true);
		}

		return true;
	}

	virtual void UpdateDragCursor(CefRefPtr<CefBrowser> InBrowser, DragOperation Operation) override
	{
		FScopeLock Lock(&DragStateLock);
		if (bDragSourceActive)
		{
			ActiveDragOperation = Operation;
		}
		if (bDropPending)
		{
			PendingDropOperation = Operation;
		}
		if (bDragSourceActive || bDropPending)
		{
			++DragCursorUpdateSerial;
		}
	}

	// ---- CefDragHandler ----

	virtual bool OnDragEnter(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefDragData> DragData, DragOperationsMask Mask) override
	{
		// Return false for default handling: CEF forwards the drag event to the
		// renderer process so the page can handle it (e.g. file drops, in-page
		// HTML5 drag-and-drop).  Returning true would cancel the drag.
		return false;
	}

	virtual void OnDraggableRegionsChanged(CefRefPtr<CefBrowser> InBrowser, CefRefPtr<CefFrame> Frame, const std::vector<CefDraggableRegion>& Regions) override
	{
		// Store the regions so the owner widget can expose them for
		// native window dragging (e.g. -webkit-app-region: drag CSS).
		FScopeLock Lock(&DragStateLock);
		DraggableRegions.clear();
		for (const CefDraggableRegion& Region : Regions)
		{
			DraggableRegions.push_back(Region);
		}
	}

	// ---- CefDisplayHandler ----

	virtual bool OnCursorChange(CefRefPtr<CefBrowser> InBrowser, CefCursorHandle InCursorHandle, cef_cursor_type_t Type, const CefCursorInfo& CustomCursorInfo) override
	{
		CurrentCursorType.Store(static_cast<int32>(Type));
		return true; // We handle it ourselves
	}

	SWebNativeBrowser* Owner = nullptr;
	FCriticalSection OwnerLock;
	FCriticalSection RenderingStateLock;
	TAtomic<bool> bClosing{false};
	FString InitialURL;
	FString CurrentPageURL;
	FIntPoint ViewSize;
	int32 FrameRate;
	TAtomic<int32> DesiredWindowlessFrameRate{ 30 };
	TAtomic<bool> bDesiredPaintSuspended{ false };
	TAtomic<uint64> RenderingStateSerial{ 1 };
	CefRefPtr<CefBrowser> Browser;
	bool bWantsAcceleratedPaint = true;
	bool bAllowCpuRenderFallback = true;
	bool bTransparentBackground = true;
	int32 MessageDispatchBudgetPerFrame = 5000;
	bool bAcceleratedPaintEnabled = false;
#if PLATFORM_WINDOWS
	HANDLE GpuSharedTextureMutex = NULL;
#endif
	// 全版本健壮性：GPU accelerated paint 连续失败计数，防止 transient driver 波动
	// （显卡换频、驱动短暂重置）导致单次 CopyAcceleratedFrame 失败就误降级到 CPU。
	// 连续 kAcceleratedPaintFailFallbackThreshold 次真正失败（bRetryLater=false）才
	// 触发 RequestCpuRenderingFallback；任何一次 bCopied=true 都会把计数清零。
	//
	// 阈值设为 1（首次真正失败即触发 fallback）：
	// - RTX 5080 / Blackwell GPU PageFault 后 D3D12 RHI 已被驱动移除，
	//   后续 OpenSharedHandle 调用都会失败 → 把阈值留在 5 帧会让 fallback 延迟到
	//   GPU 设备彻底被移除后，那时 CEF 重建再用同一 GPU 设备就会二次崩溃。
	// - 真正的 transient 故障（1 帧 shader 编译阻塞）由 retry 计数之外的
	//   bRetryLater 路径处理，不会触发 fallback。
	static constexpr int32 kAcceleratedPaintFailFallbackThreshold = 1;
	int32 AcceleratedPaintConsecutiveFailCount = 0;
	bool bLoggedAcceleratedPaintFailure = false;
	bool bAccelPaintEverSucceeded = false;
	int32 AcceleratedPaintFrameCount = 0;
	double LastAcceleratedPaintLogSeconds = 0.0;
	bool bShowPerformanceMonitor = false;
	bool bShowDownloadNotification = true;
	// 记录已经处理过 OnBeforeDownload 的下载 ID。
	// CEF 行为: OnDownloadUpdated 可能在 OnBeforeDownload 之前被调用(尤其 blob 下载,
	// 数据先从 renderer IPC 到 browser, 然后才弹保存对话框)。
	// 如果不区分, 会在用户还没选保存路径时就显示进度条(给用户"已经开始下载"的假象)。
	// 只有 OnBeforeDownload 被调用且用户选了路径后, 才应该显示进度条。
	TSet<int32> DownloadIdsBeforeDownloadHandled;
	// 每个下载只在整数百分比变化时通知；所有终态都会清理，避免取消/
	// 中断下载留下永久记录。CEF 下载回调均在 browser UI 线程访问。
	TMap<uint32, int32> DownloadLastPercentMap;
	// CEF performance monitor FPS tracking, written by CEF callbacks and read
	// by the game thread overlay/logging.
	double PerfMonitorLastLogTime = 0.0;
	mutable FCriticalSection PerfMonitorLock;
	int32 PerfMonitorFrameCount = 0;
	TArray<double> PerfMonitorFrameTimestamps;
	FWebNativeBrowserNativeMessageDelegate OnMessage;
	FWebNativeBrowserLoadStateDelegate OnLoadStateChanged;
	FWebNativeBrowserUrlChangedDelegate OnUrlChanged;
	FWebNativeBrowserBeforePopupDelegate OnBeforePopupDelegate;
	FWebNativeBrowserLoadEndDelegate OnLoadEndDelegate;
	FCriticalSection MessageQueueLock;
	mutable FCriticalSection URLLock;
	TArray<FQueuedMessage> PendingMessages;
	int32 PendingMessageReadIndex = 0;
	// Outgoing message batching (UE→JS): SendMessageToJS 排队，FlushMessagesToJS 批量发送
	FCriticalSection OutgoingMessageLock;
	TArray<TPair<FString, FString>> OutgoingMessages;
	mutable FCriticalSection FrameLock;
	TArray<uint8> PendingFrame;
	TArray<FIntRect> PendingDirtyRects;
	int32 PendingWidth = 0;
	int32 PendingHeight = 0;
	TArray<uint8> CpuViewFrame;
	int32 CpuViewWidth = 0;
	int32 CpuViewHeight = 0;
	TArray<uint8> CpuPopupFrame;
	int32 CpuPopupWidth = 0;
	int32 CpuPopupHeight = 0;
	CefRect CpuPopupRect = CefRect(0, 0, 0, 0);
	bool bCpuPopupVisible = false;
	bool bHasPendingFrame = false;
	bool bEverPainted = false;
	mutable FCriticalSection DragStateLock;
	CefRefPtr<CefDragData> ActiveDragData;
	DragOperationsMask ActiveDragAllowedOps = DRAG_OPERATION_NONE;
	std::vector<CefDraggableRegion> DraggableRegions;
	TAtomic<int32> CurrentCursorType{static_cast<int32>(CT_POINTER)};
	DragOperation ActiveDragOperation = DRAG_OPERATION_NONE;
	bool bDragSourceActive = false;
	bool bDragTargetEntered = false;
	bool bDropPending = false;
	bool bLeftMouseButtonDown = false;
	bool bHasLastLeftMouseRelease = false;
	bool bDragImageChanged = false;
	uint64 DragCursorUpdateSerial = 0;
	uint64 PendingDropCursorUpdateSerial = 0;
	double PendingDropStartSeconds = 0.0;
	CefMouseEvent PendingDropEvent = {};
	DragOperation PendingDropOperation = DRAG_OPERATION_NONE;
	FIntPoint LastMousePosition = FIntPoint::ZeroValue;
	FIntPoint ActiveDragPosition = FIntPoint::ZeroValue;
	FIntPoint ActiveDragImageHotspot = FIntPoint::ZeroValue;
	FIntPoint ActiveDragImageDisplaySize = FIntPoint::ZeroValue;
	FIntPoint PendingDragImagePixelSize = FIntPoint::ZeroValue;
	TArray<uint8> PendingDragImagePixels;
	FIntPoint LastLeftMouseReleasePosition = FIntPoint::ZeroValue;
	int32 LastLeftMouseReleaseModifiers = 0;
	ITextInputMethodSystem* TextInputMethodSystem = nullptr;
	TSharedPtr<FWebNativeBrowserTextInputMethodContext> TextInputMethodContext;
	TSharedPtr<ITextInputMethodChangeNotifier> TextInputMethodChangeNotifier;
	TSharedPtr<FWebNativeDevToolsWindow> DevToolsWindowState;
	bool bTextInputContextRegistered = false;
	bool bDeferredActivateIME = false;

	IMPLEMENT_REFCOUNTING(FImpl);
};

#if PLATFORM_LINUX
// Keep the browser-to-implementation lock across both lookup and enqueue.
// Widget teardown unregisters the browser under the same lock before its last
// FImpl reference can be released, eliminating the raw-pointer lifetime gap.
bool WNBTryEnqueueMessagesBatchForBrowser(
	int32 BrowserIdentifier,
	const std::vector<std::pair<std::string, std::string>>& Messages)
{
	FScopeLock Lock(&GBrowserToImplMapLock);
	const WNBImplHandle* Found = GBrowserToImplMap.Find(BrowserIdentifier);
	if (!Found || !*Found)
	{
		return false;
	}

	SWebNativeBrowser::FImpl::StaticBatchEnqueue(*Found, Messages);
	return true;
}
#endif

#endif

void SWebNativeBrowser::Construct(const FArguments& InArgs)
{
	const ERHIInterfaceType RHIType = GDynamicRHI ? GDynamicRHI->GetInterfaceType() : ERHIInterfaceType::Hidden;
	const bool bRHISupported = FWebNativeBrowserRHIHelper::IsSupported();
	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: SWebNativeBrowser::Construct URL='%s' Size=%dx%d FR=%d RequestGPU=%d RHISupported=%d RHI=%s"),
		*InArgs._InitialURL,
		InArgs._ViewSize.X, InArgs._ViewSize.Y,
		InArgs._FrameRate,
		InArgs._UseGpuAcceleratedRendering ? 1 : 0,
		bRHISupported ? 1 : 0,
		RHIInterfaceTypeToString(RHIType));
	CurrentURL = InArgs._InitialURL;
	BrowserFrameRate = FMath::Clamp(InArgs._FrameRate, 1, 120);
	OnMessage = InArgs._OnMessage;
	OnLoadStateChanged = InArgs._OnLoadStateChanged;
	OnUrlChanged = InArgs._OnUrlChanged;
	OnBeforePopup = InArgs._OnBeforePopup;
	OnLoadEnd = InArgs._OnLoadEnd;
	ViewSize = InArgs._ViewSize;
	ViewSize.X = FMath::Max(1, ViewSize.X);
	ViewSize.Y = FMath::Max(1, ViewSize.Y);
	PendingViewSize = ViewSize;
	LastResizeRequestTime = 0.0;
	bAcceptsInput = InArgs._AcceptsInput;
	bAutoFocusOnMouseDown = InArgs._AutoFocusOnMouseDown;
	bUse3DWidgetComponentMode = InArgs._Use3DWidgetComponentMode;
	bEnableMouseTransparency = InArgs._EnableMouseTransparency;
	bAutoResizeToWidget = InArgs._AutoResizeToWidget;
	bKeyboardF5 = InArgs._KeyboardF5;
	bCtrlScale = InArgs._CtrlScale;
	bTransparentBackground = InArgs._TransparentBackground;
	MessageDispatchBudgetPerFrame = FMath::Max(1, InArgs._MessageDispatchBudgetPerFrame);
	bUseGpuAcceleratedRendering = InArgs._UseGpuAcceleratedRendering;
	bAllowCpuRenderFallback = InArgs._AllowCpuRenderFallback;
	bShowCefPerformanceMonitor = InArgs._ShowCefPerformanceMonitor;
	bShowDownloadNotification = InArgs._ShowDownloadNotification;
	MouseTransparencyAlphaThreshold = FMath::Clamp(InArgs._MouseTransparencyAlphaThreshold, 0, 255);
	HitTestAlphaBlockSize = FMath::Clamp(InArgs._MouseTransparencyMaskBlockSize, 1, 16);
	EnsureInputPreProcessorRegistered();

	SetCanTick(true);

	Brush.DrawAs = ESlateBrushDrawType::Image;
	Brush.Tiling = ESlateBrushTileType::NoTile;
	Brush.ImageSize = FVector2D(ViewSize);
	DragImageBrush.DrawAs = ESlateBrushDrawType::Image;
	DragImageBrush.Tiling = ESlateBrushTileType::NoTile;

	if (bUseGpuAcceleratedRendering && FWebNativeBrowserRHIHelper::IsSupported())
	{
		RHIHelper = new FWebNativeBrowserRHIHelper();
		if (!RHIHelper->IsReady() || !CreateAcceleratedTexture(ViewSize.X, ViewSize.Y))
		{
			UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: unable to create the GPU WebView texture. Browser will fall back to CPU rendering when possible."));
			ReleaseAcceleratedTexture();
			delete RHIHelper;
			RHIHelper = nullptr;
			bUseGpuAcceleratedRendering = false;
		}
	}

	CreateBrowserInstance(bUseGpuAcceleratedRendering);

	// 注册到全局实例列表
	{
		FScopeLock Lock(&GAllWebViewsLock);
		GAllWebViews.Add(StaticCastSharedRef<SWebNativeBrowser>(AsShared()));
	}
}

SWebNativeBrowser::~SWebNativeBrowser()
{
	bSlateWidgetDestructing = true;
	ClearTransparentScenePrimitiveEventState(false);
	if (GActiveWebView.Pin().Get() == this)
	{
		GActiveWebView.Reset();
	}

	CloseDevTools();
	CloseBrowser();
	if (Texture)
	{
		Texture->RemoveFromRoot();
		Texture = nullptr;
	}
	ReleaseDragTexture();
	ReleaseAcceleratedTexture();
	// Close any pending duplicated CEF handle to avoid a kernel handle leak.
	{
		FScopeLock FrameLock(&PendingFrameMutex);
		if (LatestPendingFrame.IsValid() && LatestPendingFrame->SharedHandle)
		{
			FWebNativeBrowserRHIHelper::CloseSharedHandle(LatestPendingFrame->SharedHandle);
			LatestPendingFrame->SharedHandle = nullptr;
		}
		LatestPendingFrame.Reset();
	}
	delete RHIHelper;
	RHIHelper = nullptr;
}

void SWebNativeBrowser::LoadURL(const FString& URL)
{
	CurrentURL = URL;
	ResetHitTestAlphaCache();
#if WITH_WN
	if (Impl)
	{
		Impl->LoadURL(URL);
	}
#endif
}

void SWebNativeBrowser::GoBack()
{
#if WITH_WN
	if (Impl)
	{
		Impl->GoBack();
	}
#endif
}

void SWebNativeBrowser::GoForward()
{
#if WITH_WN
	if (Impl)
	{
		Impl->GoForward();
	}
#endif
}

void SWebNativeBrowser::Reload(bool bIgnoreCache)
{
#if WITH_WN
	if (Impl)
	{
		Impl->Reload(bIgnoreCache);
	}
#endif
}

void SWebNativeBrowser::ExecuteJavaScript(const FString& Script)
{
#if WITH_WN
	if (Impl)
	{
		Impl->ExecuteJavaScript(Script);
	}
#endif
}

void SWebNativeBrowser::SendMessageToJavaScript(const FString& FunctionName, const FString& MessageBody)
{
#if WITH_WN
	if (Impl)
	{
		Impl->SendMessageToJavaScript(FunctionName, MessageBody);
	}
#endif
}

void SWebNativeBrowser::FlushMessagesToJS()
{
#if WITH_WN
	if (Impl)
	{
		Impl->FlushMessagesToJS();
	}
#endif
}

void SWebNativeBrowser::ShowDevTools()
{
#if WITH_WN
	if (Impl)
	{
		Impl->ShowDevTools();
	}
#endif
}

void SWebNativeBrowser::CloseDevTools()
{
#if WITH_WN
	if (Impl)
	{
		Impl->CloseDevTools();
	}
#endif
}

void SWebNativeBrowser::ToggleDevTools()
{
#if WITH_WN
	if (Impl)
	{
		Impl->ToggleDevTools();
	}
#endif
}

void SWebNativeBrowser::CloseBrowser()
{
	TSharedPtr<SWebNativeBrowser> KeepAlive;
	if (!bSlateWidgetDestructing)
	{
		KeepAlive = StaticCastSharedRef<SWebNativeBrowser>(AsShared());
	}
	// Publish shutdown before balanced gameplay callbacks. Those callbacks may
	// re-enter CloseBrowser; no nested dispatch is allowed to reactivate the
	// PlayerController flag lease after this point.
	bBrowserClosing.Store(true);
	bSuspendPaint.Store(true);
	ClearTransparentScenePrimitiveEventState(!bSlateWidgetDestructing && !IsEngineExitRequested());
	RestoreTransparentScenePrimitivePlayerFlags();
	CloseBrowserInstance();
	// Explicit Close may leave the Slate widget alive. Drop stale alpha state
	// and release a retained dense CPU mask after DetachOwner has waited out any
	// in-flight paint callback.
	{
		FScopeLock AlphaGuard(&HitTestAlphaLock);
		ResetHitTestAlphaCacheLocked();
		HitTestAlpha.Empty();
	}
}

void SWebNativeBrowser::CloseBrowserInstance()
{
#if WITH_WN
	if (Impl)
	{
		Impl->DetachOwner();
		Impl->Close();
		Impl->Release();
		Impl = nullptr;
	}
#endif
}

void SWebNativeBrowser::RequestCpuRenderingFallback()
{
	if (!bBrowserClosing.Load())
	{
		bCpuRenderingFallbackRequested = true;
	}
}

void SWebNativeBrowser::InjectInputResetToActiveBrowser()
{
#if WITH_WN
	TSharedPtr<SWebNativeBrowser> ActiveView = GActiveWebView.Pin();
	if (ActiveView.IsValid() && ActiveView->Impl)
	{
		ActiveView->Impl->ExecuteJavaScript(GResetInputJS);
	}
#endif
}

void SWebNativeBrowser::SetActiveBrowserHidden(bool bHidden)
{
#if WITH_WN
	// 遍历所有存活的 WebView 实例,而不只是 GActiveWebView
	// 确保多实例场景下窗口失焦时全部停止渲染
	TArray<TSharedPtr<SWebNativeBrowser>> Snapshots;
	{
		FScopeLock Lock(&GAllWebViewsLock);
		Snapshots.Reserve(GAllWebViews.Num());
		for (const TWeakPtr<SWebNativeBrowser>& WeakPtr : GAllWebViews)
		{
			TSharedPtr<SWebNativeBrowser> Pinned = WeakPtr.Pin();
			if (Pinned.IsValid())
			{
				Snapshots.Add(MoveTemp(Pinned));
			}
		}
		// 清理已失效的弱引用
		GAllWebViews.RemoveAll([](const TWeakPtr<SWebNativeBrowser>& WeakPtr) { return !WeakPtr.IsValid(); });
	}
	for (const TSharedPtr<SWebNativeBrowser>& WebView : Snapshots)
	{
		// Route legacy application-level visibility changes through the same
		// per-widget state machine used by minimize/restore. This keeps media
		// active, drops display frames at the callback boundary and avoids an
		// Impl lifetime race between snapshot collection and dispatch.
		WebView->SetSuspendPaint(bHidden);
	}
#endif
}

int32 SWebNativeBrowser::RequestCloseAllBrowsersForShutdown()
{
#if WITH_WN
	// First detach every live Slate view. This closes both message directions,
	// clears their pending queues, and waits for any in-flight accelerated
	// paint callback before the widget may release its render resources.
	TArray<TSharedPtr<SWebNativeBrowser>> WebViews;
	{
		FScopeLock Lock(&GAllWebViewsLock);
		WebViews.Reserve(GAllWebViews.Num());
		for (const TWeakPtr<SWebNativeBrowser>& WeakView : GAllWebViews)
		{
			if (TSharedPtr<SWebNativeBrowser> View = WeakView.Pin())
			{
				WebViews.Add(MoveTemp(View));
			}
		}
		GAllWebViews.RemoveAll(
			[](const TWeakPtr<SWebNativeBrowser>& WeakView)
			{
				return !WeakView.IsValid();
			});
	}
	for (const TSharedPtr<SWebNativeBrowser>& View : WebViews)
	{
		View->CloseBrowser();
	}
	WebViews.Reset();

	TArray<CefRefPtr<CefBrowser>> Browsers;
	{
		FScopeLock Lock(&GTrackedCefBrowsersLock);
		GClosingAllCefBrowsers = true;
		GTrackedCefBrowsers.GenerateValueArray(Browsers);
	}

	for (const CefRefPtr<CefBrowser>& Browser : Browsers)
	{
		if (Browser && Browser->IsValid())
		{
			Browser->GetHost()->CloseBrowser(true);
		}
	}
	return Browsers.Num();
#else
	return 0;
#endif
}

int32 SWebNativeBrowser::GetTrackedBrowserCount()
{
#if WITH_WN
	FScopeLock Lock(&GTrackedCefBrowsersLock);
	return GTrackedCefBrowsers.Num();
#else
	return 0;
#endif
}

void SWebNativeBrowser::ClearTrackedBrowsersForShutdown()
{
#if WITH_WN
	TArray<CefRefPtr<CefBrowser>> ReferencesToRelease;
	{
		FScopeLock Lock(&GTrackedCefBrowsersLock);
		GTrackedCefBrowsers.GenerateValueArray(ReferencesToRelease);
		GTrackedCefBrowsers.Empty();
	}
	// Keep copies while clearing the map so the last reference, if any, is
	// never released while the tracking lock is held.
	ReferencesToRelease.Empty();
#endif
}

void SWebNativeBrowser::CreateBrowserInstance(bool bInUseGpuAcceleratedRendering)
{
#if WITH_WN
	if (bBrowserClosing.Load())
	{
		UE_LOG(LogWebNative, Verbose, TEXT("WebNativeBrowser: CreateBrowserInstance skipped during permanent close."));
		return;
	}

	if (Impl)
	{
		UE_LOG(LogWebNative, Verbose, TEXT("WebNativeBrowser: CreateBrowserInstance skipped, browser already exists."));
		return;
	}

	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: CreateBrowserInstance GPU=%d."), bInUseGpuAcceleratedRendering ? 1 : 0);
	Impl = new FImpl(this, CurrentURL, ViewSize, BrowserFrameRate, bInUseGpuAcceleratedRendering, bAllowCpuRenderFallback, bTransparentBackground, MessageDispatchBudgetPerFrame, bShowCefPerformanceMonitor, bShowDownloadNotification, OnMessage, OnLoadStateChanged, OnUrlChanged, OnBeforePopup, OnLoadEnd);
	Impl->AddRef();
	Impl->BindTextInputWidget(AsShared());
	Impl->CreateBrowser();
	Impl->SetWindowlessRenderingSuspended(ShouldDropPaintCallbacks());
#endif
}

void SWebNativeBrowser::RecreateBrowserInstance(bool bInUseGpuAcceleratedRendering)
{
	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: RecreateBrowserInstance GPU=%d."), bInUseGpuAcceleratedRendering ? 1 : 0);
	if (bBrowserClosing.Load())
	{
		return;
	}
	// This is a browser replacement, not permanent widget shutdown. Detach the
	// old FImpl without setting bBrowserClosing so the new instance can attach.
	CloseBrowserInstance();
	// An in-flight callback from the detached GPU browser may have requested the
	// same fallback once more before DetachOwner acquired OwnerLock. Consume that
	// stale request before the CPU browser is created so it cannot be recreated
	// again on the following Tick.
	bCpuRenderingFallbackRequested.Store(false);

	bUseGpuAcceleratedRendering = bInUseGpuAcceleratedRendering;
	if (!bUseGpuAcceleratedRendering)
	{
		ReleaseAcceleratedTexture();
		delete RHIHelper;
		RHIHelper = nullptr;
	}

	CreateBrowserInstance(bUseGpuAcceleratedRendering);
}

void SWebNativeBrowser::SetViewSize(FIntPoint InViewSize)
{
	InViewSize.X = FMath::Max(1, InViewSize.X);
	InViewSize.Y = FMath::Max(1, InViewSize.Y);
	if (ViewSize == InViewSize)
	{
		PendingViewSize = ViewSize;
		return;
	}

	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: SetViewSize %dx%d -> %dx%d."), ViewSize.X, ViewSize.Y, InViewSize.X, InViewSize.Y);
	ViewSize = InViewSize;
	PendingViewSize = ViewSize;
	Brush.ImageSize = FVector2D(ViewSize);
	if (RHIHelper)
	{
		CreateAcceleratedTexture(ViewSize.X, ViewSize.Y);
	}
#if WITH_WN
	if (Impl)
	{
		Impl->Resize(ViewSize);
	}
#endif
}

void SWebNativeBrowser::SetRenderOptions(bool bInUseGpuAcceleratedRendering, bool bInAllowCpuRenderFallback)
{
	bUseGpuAcceleratedRendering = bInUseGpuAcceleratedRendering;
	bAllowCpuRenderFallback = bInAllowCpuRenderFallback;
}

void SWebNativeBrowser::SetAcceptsInput(bool bInAcceptsInput)
{
	const uint64 RequestSerial = ++AcceptsInputConfigurationSerial;
	TSharedPtr<SWebNativeBrowser> KeepAlive;
	if (bAcceptsInput && !bInAcceptsInput)
	{
		KeepAlive = StaticCastSharedRef<SWebNativeBrowser>(AsShared());
		ClearTransparentScenePrimitiveEventState(!IsEngineExitRequested());
		// A balanced Actor/Component callback may synchronously issue a newer
		// input request. The latest request must own the final state.
		if (RequestSerial != AcceptsInputConfigurationSerial)
		{
			return;
		}
		RestoreTransparentScenePrimitivePlayerFlags();
	}
	bAcceptsInput = bInAcceptsInput;
	if (bAcceptsInput && bEnableTransparentScenePrimitiveEvents)
	{
		TransparentScenePrimitiveActivationFrame = GFrameCounter;
	}
#if WITH_WN
	if (!bAcceptsInput && Impl)
	{
		Impl->DeactivateTextInputContext();
	}
#endif
}

void SWebNativeBrowser::SetSuspendPaint(bool bInSuspendPaint)
{
	bSuspendPaint.Store(bInSuspendPaint);
}

void SWebNativeBrowser::SetAutoFocusOnMouseDown(bool bInAutoFocusOnMouseDown)
{
	bAutoFocusOnMouseDown = bInAutoFocusOnMouseDown;
}

bool SWebNativeBrowser::IsInputSequenceActive() const
{
	if (CapturedMouseButtonMask != 0
		|| PressedTransparentScenePrimitives.Num() != 0
		|| TransparentSceneViewportRoutes.Num() != 0
		|| TransparentSceneWidgetComponentRoutes.Num() != 0
		|| HasMouseCapture())
	{
		return true;
	}
#if WITH_WN
	return Impl && Impl->IsDragging();
#else
	return false;
#endif
}

void SWebNativeBrowser::SetUse3DWidgetComponentMode(bool bEnabled)
{
	const uint64 RequestSerial = ++Use3DWidgetComponentModeConfigurationSerial;
	TSharedPtr<SWebNativeBrowser> KeepAlive;
	if (bUse3DWidgetComponentMode == bEnabled)
	{
		PendingUse3DWidgetComponentMode.Reset();
		return;
	}

	// Never move a Down/Move/Up sequence between the 2D and 3D routers.
	// SynchronizeProperties or Blueprint may request a runtime change while a
	// drag is active; apply only after Slate/CEF have completed that sequence.
	if (IsInputSequenceActive())
	{
		PendingUse3DWidgetComponentMode = bEnabled;
		return;
	}

	PendingUse3DWidgetComponentMode.Reset();
	if (bEnabled)
	{
		KeepAlive = StaticCastSharedRef<SWebNativeBrowser>(AsShared());
		ClearTransparentScenePrimitiveEventState(!IsEngineExitRequested());
		if (RequestSerial != Use3DWidgetComponentModeConfigurationSerial)
		{
			return;
		}
		RestoreTransparentScenePrimitivePlayerFlags();
	}
	bUse3DWidgetComponentMode = bEnabled;
	if (!bEnabled && bEnableTransparentScenePrimitiveEvents)
	{
		TransparentScenePrimitiveActivationFrame = GFrameCounter;
	}
	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: 3D WidgetComponent input mode %s."), bEnabled ? TEXT("enabled") : TEXT("disabled"));
}

void SWebNativeBrowser::ApplyPending3DWidgetComponentMode()
{
	if (!PendingUse3DWidgetComponentMode.IsSet() || IsInputSequenceActive())
	{
		return;
	}

	const uint64 RequestSerial = Use3DWidgetComponentModeConfigurationSerial;
	const bool bEnabled = PendingUse3DWidgetComponentMode.GetValue();
	PendingUse3DWidgetComponentMode.Reset();
	if (bUse3DWidgetComponentMode != bEnabled)
	{
		if (bEnabled)
		{
			ClearTransparentScenePrimitiveEventState(!IsEngineExitRequested());
			if (RequestSerial != Use3DWidgetComponentModeConfigurationSerial)
			{
				return;
			}
			RestoreTransparentScenePrimitivePlayerFlags();
		}
		bUse3DWidgetComponentMode = bEnabled;
		if (!bEnabled && bEnableTransparentScenePrimitiveEvents)
		{
			TransparentScenePrimitiveActivationFrame = GFrameCounter;
		}
		UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: deferred 3D WidgetComponent input mode %s."), bEnabled ? TEXT("enabled") : TEXT("disabled"));
	}
}

void SWebNativeBrowser::SetTransparentScenePrimitiveEvents(bool bEnabled, APlayerController* OwningPlayer)
{
	TSharedRef<SWebNativeBrowser> KeepAlive = StaticCastSharedRef<SWebNativeBrowser>(AsShared());
	const uint64 RequestSerial = ++TransparentScenePrimitiveConfigurationSerial;
	APlayerController* EffectivePlayer = bEnabled ? OwningPlayer : nullptr;
	const bool bPlayerChanged = TransparentScenePrimitivePlayer.Get() != EffectivePlayer;
	if (bEnableTransparentScenePrimitiveEvents == bEnabled && !bPlayerChanged)
	{
		return;
	}

	// The previous PlayerController owns the balanced Begin/End and
	// Clicked/Released pairs. Clear those pairs before changing owners.
	ClearTransparentScenePrimitiveEventState(!IsEngineExitRequested());
	// A gameplay callback can synchronously issue a newer enable/disable
	// request. The newest request owns the final state.
	if (RequestSerial != TransparentScenePrimitiveConfigurationSerial)
	{
		return;
	}
	RestoreTransparentScenePrimitivePlayerFlags();
	bEnableTransparentScenePrimitiveEvents = bEnabled;
	TransparentScenePrimitivePlayer = EffectivePlayer;
	TransparentScenePrimitiveActivationFrame = GFrameCounter;
	bTransparentScenePrimitiveConflictLogged = false;

	// The bridge deliberately keeps the WebView in Slate's hit path. The
	// existing transparent mouse handlers still forward input to SViewport,
	// while this bridge supplies only the scene Primitive callbacks.
	UE_LOG(LogWebNative, Display,
		TEXT("WebNativeBrowser: transparent scene Primitive event bridge %s (player=%s)."),
		bEnabled ? TEXT("enabled") : TEXT("disabled"),
		*GetNameSafe(EffectivePlayer));
}

void SWebNativeBrowser::Release3DWidgetPressedButtons()
{
	const uint8 ButtonsToRelease = CapturedMouseButtonMask;
	if (ButtonsToRelease == 0)
	{
		return;
	}

#if WITH_WN
	if (Impl)
	{
		// Capture loss must cancel a drag, never synthesize a drop.
		Impl->CancelDragging(true);
		const FIntPoint Position = Impl->GetLastMousePosition();
		if ((ButtonsToRelease & GetMouseButtonCaptureMask(EKeys::LeftMouseButton)) != 0)
		{
			Impl->SendMouseClick(Position, EKeys::LeftMouseButton, 0, true, 1);
		}
		if ((ButtonsToRelease & GetMouseButtonCaptureMask(EKeys::RightMouseButton)) != 0)
		{
			Impl->SendMouseClick(Position, EKeys::RightMouseButton, 0, true, 1);
		}
		if ((ButtonsToRelease & GetMouseButtonCaptureMask(EKeys::MiddleMouseButton)) != 0)
		{
			Impl->SendMouseClick(Position, EKeys::MiddleMouseButton, 0, true, 1);
		}
	}
#endif

	CapturedMouseButtonMask = 0;
}

bool SWebNativeBrowser::CanDispatchTransparentScenePrimitiveEvents() const
{
	APlayerController* PlayerController = TransparentScenePrimitivePlayer.Get();
	UWorld* World = PlayerController ? PlayerController->GetWorld() : nullptr;
	const TSharedPtr<SWebNativeBrowser> LeaseOwner = GTransparentScenePrimitiveBridgeOwner.Pin();
	return bEnableTransparentScenePrimitiveEvents
		&& bOwnsTransparentScenePrimitivePlayerFlags
		&& LeaseOwner.Get() == this
		&& TransparentScenePrimitiveLeasePlayer.Get() == PlayerController
		&& bEnableMouseTransparency
		&& bAcceptsInput
		&& !bUse3DWidgetComponentMode
		&& !bBrowserClosing.Load()
		&& !ShouldDropPaintCallbacks()
		&& IsValid(PlayerController)
		&& PlayerController->IsLocalController()
		&& World
		&& !World->bIsTearingDown
		&& !IsEngineExitRequested();
}

void SWebNativeBrowser::TryActivateTransparentScenePrimitiveEventBridge()
{
	APlayerController* PlayerController = TransparentScenePrimitivePlayer.Get();
	UWorld* World = PlayerController ? PlayerController->GetWorld() : nullptr;
	const bool bCanOwnPlayerFlags = bEnableTransparentScenePrimitiveEvents
		&& bEnableMouseTransparency
		&& bAcceptsInput
		&& !bUse3DWidgetComponentMode
		&& !bSlateWidgetDestructing
		&& !bBrowserClosing.Load()
		&& !ShouldDropPaintCallbacks()
		&& !IsEngineExitRequested()
		&& IsValid(PlayerController)
		&& PlayerController->IsLocalController()
		&& World
		&& !World->bIsTearingDown;
	if (!bCanOwnPlayerFlags)
	{
		if (bEnableTransparentScenePrimitiveEvents && !bTransparentScenePrimitiveConflictLogged)
		{
			// One-shot activation diagnosis. If the Blueprint switch appears
			// to do nothing, this log names the exact gate that blocks the
			// bridge (usually an invalid OwningPlayer or a stale "Use 3D
			// Widget Component Mode" checkbox).
			bTransparentScenePrimitiveConflictLogged = true;
			UE_LOG(LogWebNative, Warning,
				TEXT("WebNativeBrowser: transparent scene Primitive bridge cannot activate: mouseTransparency=%d acceptsInput=%d use3DWidgetComponent=%d destructing=%d closing=%d dropPaintCallbacks=%d engineExit=%d validOwningPlayer=%d localPlayer=%d worldOk=%d (player=%s)"),
				bEnableMouseTransparency ? 1 : 0,
				bAcceptsInput ? 1 : 0,
				bUse3DWidgetComponentMode ? 1 : 0,
				bSlateWidgetDestructing ? 1 : 0,
				bBrowserClosing.Load() ? 1 : 0,
				ShouldDropPaintCallbacks() ? 1 : 0,
				IsEngineExitRequested() ? 1 : 0,
				IsValid(PlayerController) ? 1 : 0,
				(PlayerController && PlayerController->IsLocalController()) ? 1 : 0,
				(World && !World->bIsTearingDown) ? 1 : 0,
				*GetNameSafe(PlayerController));
		}
		if (bOwnsTransparentScenePrimitivePlayerFlags)
		{
			RestoreTransparentScenePrimitivePlayerFlags();
			TransparentScenePrimitiveActivationFrame = GFrameCounter;
		}
		return;
	}

	if (bOwnsTransparentScenePrimitivePlayerFlags
		&& TransparentScenePrimitiveLeasePlayer.Get() != PlayerController)
	{
		// A player change cannot reuse the previous controller's flag snapshot.
		// Drain/restore that lease first, then a later Tick may activate the new one.
		RestoreTransparentScenePrimitivePlayerFlags();
		return;
	}

	if (bOwnsTransparentScenePrimitivePlayerFlags)
	{
		bTransparentScenePrimitivePlayerFlagsRestorePending = false;
		if (GTransparentScenePrimitiveBridgeDrainOwner.Get() == this)
		{
			GTransparentScenePrimitiveBridgeDrainOwner.Reset();
		}
		// The bridge is the sole Primitive-event dispatcher while active.
		// PlayerInput/Enhanced Input still run through SViewport; only the
		// PlayerController's duplicate Primitive/HUD dispatch is suppressed.
		PlayerController->bEnableMouseOverEvents = false;
		PlayerController->bEnableClickEvents = false;
		return;
	}

	if (GFrameCounter <= TransparentScenePrimitiveActivationFrame)
	{
		return;
	}
	// Never take ownership halfway through an existing mouse sequence. Doing so
	// could suppress the native Up for a Down that PlayerController already saw.
	if (!FSlateApplication::IsInitialized()
		|| !FSlateApplication::Get().IsActive()
		|| FSlateApplication::Get().GetPressedMouseButtons().Num() > 0
		|| IsInputSequenceActive())
	{
		return;
	}

	const TSharedPtr<SWebNativeBrowser> ExistingOwner = GTransparentScenePrimitiveBridgeOwner.Pin();
	if (ExistingOwner.IsValid() && ExistingOwner.Get() != this)
	{
		if (!bTransparentScenePrimitiveConflictLogged)
		{
			bTransparentScenePrimitiveConflictLogged = true;
			UE_LOG(LogWebNative, Warning,
				TEXT("WebNativeBrowser: transparent scene Primitive bridge is already owned by another WebView; this instance will wait."));
		}
		return;
	}

	// Wait at least one full frame after enabling. With the WebView restored to
	// Visible, this gives PlayerController an opportunity to retire a stale
	// native CurrentClickablePrimitive before the bridge becomes authoritative.
	bSavedEnableMouseOverEvents = PlayerController->bEnableMouseOverEvents;
	bSavedEnableClickEvents = PlayerController->bEnableClickEvents;
	PlayerController->bEnableMouseOverEvents = false;
	PlayerController->bEnableClickEvents = false;
	bOwnsTransparentScenePrimitivePlayerFlags = true;
	TransparentScenePrimitiveLeasePlayer = PlayerController;
	bTransparentScenePrimitivePlayerFlagsRestorePending = false;
	bTransparentScenePrimitiveConflictLogged = false;
	GTransparentScenePrimitiveBridgeOwner = StaticCastSharedRef<SWebNativeBrowser>(AsShared());
}

void SWebNativeBrowser::RestoreTransparentScenePrimitivePlayerFlags()
{
	if (!bOwnsTransparentScenePrimitivePlayerFlags)
	{
		bTransparentScenePrimitivePlayerFlagsRestorePending = false;
		if (!bSlateWidgetDestructing && GTransparentScenePrimitiveBridgeDrainOwner.Get() == this)
		{
			GTransparentScenePrimitiveBridgeDrainOwner.Reset();
		}
		return;
	}

	// When disable/close is requested from a Clicked callback, Slate has already
	// registered the physical Down but SViewport has not processed it yet. Keep
	// native click dispatch suppressed through the matching ButtonUp to prevent
	// a duplicate Clicked/Released pair. The always-on input preprocessor drains
	// this lease even if the UMG widget becomes Hidden or is removed.
	const bool bPhysicalButtonStillDown = FSlateApplication::IsInitialized()
		&& FSlateApplication::Get().IsActive()
		&& FSlateApplication::Get().GetPressedMouseButtons().Num() > 0;
	if (!bSlateWidgetDestructing
		&& !IsEngineExitRequested()
		&& (TransparentScenePrimitiveViewportRouteDepth > 0
			|| bPhysicalButtonStillDown
			|| TransparentSceneViewportRoutes.Num() > 0
			|| TransparentSceneWidgetComponentRoutes.Num() > 0))
	{
		bTransparentScenePrimitivePlayerFlagsRestorePending = true;
		GTransparentScenePrimitiveBridgeDrainOwner = StaticCastSharedRef<SWebNativeBrowser>(AsShared());
		return;
	}

	if (APlayerController* PlayerController = TransparentScenePrimitiveLeasePlayer.Get())
	{
		PlayerController->bEnableMouseOverEvents = bSavedEnableMouseOverEvents;
		PlayerController->bEnableClickEvents = bSavedEnableClickEvents;
	}

	bOwnsTransparentScenePrimitivePlayerFlags = false;
	bTransparentScenePrimitivePlayerFlagsRestorePending = false;
	TransparentScenePrimitiveLeasePlayer.Reset();
	bSavedEnableMouseOverEvents = false;
	bSavedEnableClickEvents = false;

	const TSharedPtr<SWebNativeBrowser> LeaseOwner = GTransparentScenePrimitiveBridgeOwner.Pin();
	if (LeaseOwner.Get() == this)
	{
		GTransparentScenePrimitiveBridgeOwner.Reset();
	}
	// During static shutdown this object's destructor may itself be running as
	// the global strong drain owner releases its last reference. Do not reset
	// that same TSharedPtr re-entrantly; its destructor will finish the release.
	if (!bSlateWidgetDestructing && GTransparentScenePrimitiveBridgeDrainOwner.Get() == this)
	{
		GTransparentScenePrimitiveBridgeDrainOwner.Reset();
	}
}

void SWebNativeBrowser::FlushDeferredTransparentScenePrimitivePlayerFlags()
{
	if (TransparentScenePrimitiveViewportRouteDepth > 0)
	{
		return;
	}

	// This function is also driven by the always-on input preprocessor after
	// Slate input. It must retire route/callback owners even when the widget was
	// removed or hidden and therefore no longer receives Tick or ButtonUp.
	ReleaseCompletedTransparentSceneViewportRoutes();
	ReleaseCompletedTransparentScenePrimitiveButtons();
	ReleaseCompletedTransparentSceneWidgetComponentRoutes();
	if (!bTransparentScenePrimitivePlayerFlagsRestorePending)
	{
		return;
	}

	const bool bPhysicalButtonStillDown = FSlateApplication::IsInitialized()
		&& FSlateApplication::Get().IsActive()
		&& FSlateApplication::Get().GetPressedMouseButtons().Num() > 0;
	if (!bPhysicalButtonStillDown
		&& TransparentSceneViewportRoutes.Num() == 0
		&& TransparentSceneWidgetComponentRoutes.Num() == 0)
	{
		RestoreTransparentScenePrimitivePlayerFlags();
	}
}

bool SWebNativeBrowser::TryTraceScenePrimitive(const FVector2D& ScreenPosition, UPrimitiveComponent*& OutComponent, FHitResult* OutHitResult) const
{
	OutComponent = nullptr;
	if (OutHitResult)
	{
		*OutHitResult = FHitResult();
	}
	APlayerController* PlayerController = TransparentScenePrimitivePlayer.Get();
	if (!CanDispatchTransparentScenePrimitiveEvents() || !PlayerController)
	{
		return false;
	}

	ULocalPlayer* LocalPlayer = PlayerController->GetLocalPlayer();
	UGameViewportClient* ViewportClient = LocalPlayer ? LocalPlayer->ViewportClient : nullptr;
	TSharedPtr<SViewport> ViewportWidget = ViewportClient ? ViewportClient->GetGameViewportWidget() : nullptr;
	if (!ViewportWidget.IsValid())
	{
		return false;
	}

	const FGeometry& ViewportGeometry = ViewportWidget->GetCachedGeometry();
	if (!ViewportGeometry.IsUnderLocation(ScreenPosition))
	{
		return false;
	}

	const FVector2D ViewportLocalSize = ViewportGeometry.GetLocalSize();
	const FIntPoint ViewportPixelSize = ViewportClient->Viewport
		? ViewportClient->Viewport->GetSizeXY()
		: FIntPoint::ZeroValue;
	if (ViewportLocalSize.X <= 0.0f
		|| ViewportLocalSize.Y <= 0.0f
		|| ViewportPixelSize.X <= 0
		|| ViewportPixelSize.Y <= 0)
	{
		return false;
	}

	// GetHitResultAtScreenPosition expects physical pixels relative to the
	// game viewport. Deriving the non-uniform scale from the real FViewport
	// size matches UE5.8's GetViewportLocalToPixelScale and remains correct on
	// UE5.1-5.7, PIE scaled viewports and non-1:1 render resolutions.
	const FVector2D LocalPosition = ViewportGeometry.AbsoluteToLocal(ScreenPosition);
	const FVector2D ViewportPosition(
		LocalPosition.X * static_cast<double>(ViewportPixelSize.X) / ViewportLocalSize.X,
		LocalPosition.Y * static_cast<double>(ViewportPixelSize.Y) / ViewportLocalSize.Y);
	FHitResult HitResult;
	if (!PlayerController->GetHitResultAtScreenPosition(
		ViewportPosition,
		PlayerController->CurrentClickTraceChannel,
		true,
		HitResult))
	{
		return false;
	}

	OutComponent = HitResult.Component.Get();
	if (OutHitResult)
	{
		*OutHitResult = HitResult;
	}
	return IsValid(OutComponent);
}

void SWebNativeBrowser::FlushDeferredTransparentScenePrimitiveClear()
{
	if (TransparentScenePrimitiveDispatchDepth != 0 || !bTransparentScenePrimitiveClearPending)
	{
		return;
	}

	const bool bDispatchBalancedEvents = bTransparentScenePrimitiveBalancedClearPending;
	bTransparentScenePrimitiveClearPending = false;
	bTransparentScenePrimitiveBalancedClearPending = false;
	ClearTransparentScenePrimitiveEventState(bDispatchBalancedEvents);
}

void SWebNativeBrowser::DispatchTransparentScenePrimitiveHover(
	UPrimitiveComponent* PreviousComponent,
	UPrimitiveComponent* NewComponent)
{
	TSharedRef<SWebNativeBrowser> KeepAlive = StaticCastSharedRef<SWebNativeBrowser>(AsShared());
	++TransparentScenePrimitiveDispatchDepth;
	UPrimitiveComponent::DispatchMouseOverEvents(PreviousComponent, NewComponent);
	--TransparentScenePrimitiveDispatchDepth;
	TryActivateTransparentScenePrimitiveEventBridge();
	FlushDeferredTransparentScenePrimitiveClear();
}

void SWebNativeBrowser::DispatchTransparentScenePrimitiveClicked(UPrimitiveComponent* Component, const FKey& Button)
{
	if (!IsValid(Component))
	{
		return;
	}

	TSharedRef<SWebNativeBrowser> KeepAlive = StaticCastSharedRef<SWebNativeBrowser>(AsShared());
	++TransparentScenePrimitiveDispatchDepth;
	Component->DispatchOnClicked(Button);
	--TransparentScenePrimitiveDispatchDepth;
	TryActivateTransparentScenePrimitiveEventBridge();
	FlushDeferredTransparentScenePrimitiveClear();
}

void SWebNativeBrowser::DispatchTransparentScenePrimitiveReleased(UPrimitiveComponent* Component, const FKey& Button)
{
	if (!IsValid(Component))
	{
		return;
	}

	TSharedRef<SWebNativeBrowser> KeepAlive = StaticCastSharedRef<SWebNativeBrowser>(AsShared());
	++TransparentScenePrimitiveDispatchDepth;
	Component->DispatchOnReleased(Button);
	--TransparentScenePrimitiveDispatchDepth;
	TryActivateTransparentScenePrimitiveEventBridge();
	FlushDeferredTransparentScenePrimitiveClear();
}

void SWebNativeBrowser::TransitionTransparentScenePrimitiveHover(UPrimitiveComponent* NewComponent)
{
	UPrimitiveComponent* PreviousComponent = HoveredTransparentScenePrimitive.Get();
	if (PreviousComponent == NewComponent)
	{
		return;
	}

	// Store the new state before invoking gameplay callbacks. A Blueprint
	// callback may synchronously disable/remove/close this WebView.
	HoveredTransparentScenePrimitive = NewComponent;
	APlayerController* PlayerController = TransparentScenePrimitivePlayer.Get();
	UWorld* World = PlayerController ? PlayerController->GetWorld() : nullptr;
	if (IsValid(PlayerController) && World && !World->bIsTearingDown && !IsEngineExitRequested())
	{
		DispatchTransparentScenePrimitiveHover(PreviousComponent, NewComponent);
	}
}

void SWebNativeBrowser::UpdateTransparentScenePrimitiveHover(
	const FGeometry& MyGeometry,
	const FVector2D& ScreenPosition,
	bool bTransparencyAlreadyConfirmed)
{
	APlayerController* PlayerController = TransparentScenePrimitivePlayer.Get();
	if (!CanDispatchTransparentScenePrimitiveEvents()
		|| !PlayerController
		|| !MyGeometry.IsUnderLocation(ScreenPosition)
		|| HasOverlayWidgetAtPosition(StaticCastSharedRef<SWebNativeBrowser>(AsShared()), ScreenPosition))
	{
		TransitionTransparentScenePrimitiveHover(nullptr);
		return;
	}

	if (!bTransparencyAlreadyConfirmed)
	{
		// Alpha-confirmation path (per-Tick). Treat the alpha as a three-state
		// signal: transparent, opaque or unknown. A GPU tile miss means the
		// async prefetch is still filling the tile, so the alpha is unknown.
		// Unknown must keep the previous hover state instead of ending it,
		// otherwise fast cursor motion across tile boundaries inside a Cube
		// would ping-pong End/Begin Cursor Over on every tile miss.
		const FIntPoint BrowserPoint = GetBrowserPoint(MyGeometry, ScreenPosition);
		uint8 AcceleratedAlpha = 255;
		if (ReadAcceleratedHitTestAlpha(BrowserPoint, AcceleratedAlpha, true, false))
		{
			if (AcceleratedAlpha > MouseTransparencyAlphaThreshold)
			{
				TransitionTransparentScenePrimitiveHover(nullptr);
				return;
			}
		}
		else
		{
			// The dense CPU mask remains authoritative only before the first
			// GPU tile readback completes. Only a confirmed opaque pixel may
			// end the hover; anything unknown sticks to the previous state.
			FScopeLock Lock(&HitTestAlphaLock);
			if (bHitTestAlphaUsesGpu
				|| HitTestAlpha.Num() == 0
				|| HitTestAlphaSize.X <= 0
				|| HitTestAlphaSize.Y <= 0)
			{
				return;
			}
			const int32 BlockSize = FMath::Max(1, CachedHitTestAlphaBlockSize);
			const int32 X = FMath::Clamp(BrowserPoint.X / BlockSize, 0, HitTestAlphaSize.X - 1);
			const int32 Y = FMath::Clamp(BrowserPoint.Y / BlockSize, 0, HitTestAlphaSize.Y - 1);
			const uint8 CpuAlpha = HitTestAlpha[Y * HitTestAlphaSize.X + X];
			if (CpuAlpha > MouseTransparencyAlphaThreshold)
			{
				TransitionTransparentScenePrimitiveHover(nullptr);
				return;
			}
		}
	}

	UPrimitiveComponent* NewComponent = nullptr;
	TryTraceScenePrimitive(ScreenPosition, NewComponent);
	TransitionTransparentScenePrimitiveHover(NewComponent);
}

bool SWebNativeBrowser::HandleTransparentScenePrimitiveButtonDown(
	const FGeometry& MyGeometry,
	const FPointerEvent& MouseEvent)
{
	APlayerController* PlayerController = TransparentScenePrimitivePlayer.Get();
	const FKey Button = MouseEvent.GetEffectingButton();
	if (MouseEvent.IsTouchEvent()
		|| !CanDispatchTransparentScenePrimitiveEvents()
		|| !PlayerController
		|| (!PlayerController->ClickEventKeys.Contains(Button)
			&& !PlayerController->ClickEventKeys.Contains(EKeys::AnyKey)))
	{
		return false;
	}

	const FScenePrimitivePointerKey Key{
		static_cast<int32>(MouseEvent.GetUserIndex()),
		static_cast<int32>(MouseEvent.GetPointerIndex()),
		Button
	};
	TWeakObjectPtr<UPrimitiveComponent> PreviousPressOwner;
	if (PressedTransparentScenePrimitives.RemoveAndCopyValue(Key, PreviousPressOwner))
	{
		// A Viewport capture may consume the physical Up before SWeb sees it.
		// Complete that stale cycle before accepting a DoubleClick/next Down in
		// the same Slate input batch.
		DispatchTransparentScenePrimitiveReleased(PreviousPressOwner.Get(), Button);
		PlayerController = TransparentScenePrimitivePlayer.Get();
		if (!CanDispatchTransparentScenePrimitiveEvents()
			|| !PlayerController
			|| (!PlayerController->ClickEventKeys.Contains(Button)
				&& !PlayerController->ClickEventKeys.Contains(EKeys::AnyKey)))
		{
			return false;
		}
	}

	// The caller has already confirmed the current Web pixel is transparent.
	// Refresh synchronously so the first click does not depend on a previous
	// PlayerController hover tick.
	UpdateTransparentScenePrimitiveHover(MyGeometry, MouseEvent.GetScreenSpacePosition(), true);
	UPrimitiveComponent* ClickedComponent = HoveredTransparentScenePrimitive.Get();
	if (!IsValid(ClickedComponent))
	{
		return false;
	}
	constexpr int32 MaxTransparentScenePrimitiveRoutes = 64;
	if (PressedTransparentScenePrimitives.Num() >= MaxTransparentScenePrimitiveRoutes)
	{
		if (!bTransparentScenePrimitiveRouteLimitLogged)
		{
			bTransparentScenePrimitiveRouteLimitLogged = true;
			UE_LOG(LogWebNative, Warning,
				TEXT("WebNativeBrowser: transparent scene Primitive route limit (%d) reached; ignoring additional pointer Down."),
				MaxTransparentScenePrimitiveRoutes);
		}
		return false;
	}
	bTransparentScenePrimitiveRouteLimitLogged = false;

	// Save the Down owner before dispatch. Released is paired with this exact
	// component even if the cursor moves to another object before ButtonUp.
	PressedTransparentScenePrimitives.Add(Key, ClickedComponent);
	DispatchTransparentScenePrimitiveClicked(ClickedComponent, Button);
	return true;
}

void SWebNativeBrowser::HandleTransparentScenePrimitiveButtonUp(const FPointerEvent& MouseEvent)
{
	const FScenePrimitivePointerKey Key{
		static_cast<int32>(MouseEvent.GetUserIndex()),
		static_cast<int32>(MouseEvent.GetPointerIndex()),
		MouseEvent.GetEffectingButton()
	};
	TWeakObjectPtr<UPrimitiveComponent> ReleasedComponent;
	if (!PressedTransparentScenePrimitives.RemoveAndCopyValue(Key, ReleasedComponent))
	{
		return;
	}

	// Remove the owner before broadcasting to make re-entrant disable/close
	// calls idempotent.
	UPrimitiveComponent* Component = ReleasedComponent.Get();
	UWorld* World = Component ? Component->GetWorld() : nullptr;
	if (IsValid(Component) && World && !World->bIsTearingDown && !IsEngineExitRequested())
	{
		DispatchTransparentScenePrimitiveReleased(Component, Key.Button);
	}
}

void SWebNativeBrowser::ReleaseStaleTransparentSceneButtonBeforeDown(const FPointerEvent& MouseEvent)
{
	const FScenePrimitivePointerKey Key{
		static_cast<int32>(MouseEvent.GetUserIndex()),
		static_cast<int32>(MouseEvent.GetPointerIndex()),
		MouseEvent.GetEffectingButton()
	};
	// Retire any completed 3D UWidgetComponent route before classifying the new
	// pixel, mirroring the stale primitive/viewport cleanup below.
	ReleaseCompletedTransparentSceneWidgetComponentRoutes();
	// A captured SViewport can consume Up without calling this SWidget. If a
	// second Down/DoubleClick for the same key arrives before the next Tick,
	// retire the previous physical and Primitive owners before classifying the
	// new pixel. Otherwise a stale transparent route could force an opaque HTML
	// control into the scene and swallow its new Down.
	TransparentSceneViewportRoutes.Remove(Key);
	TWeakObjectPtr<UPrimitiveComponent> PreviousPressOwner;
	if (PressedTransparentScenePrimitives.RemoveAndCopyValue(Key, PreviousPressOwner))
	{
		UPrimitiveComponent* Component = PreviousPressOwner.Get();
		UWorld* World = Component ? Component->GetWorld() : nullptr;
		if (IsValid(Component) && World && !World->bIsTearingDown && !IsEngineExitRequested())
		{
			DispatchTransparentScenePrimitiveReleased(Component, Key.Button);
		}
	}
}

bool SWebNativeBrowser::OwnsTransparentScenePrimitivePointer(const FPointerEvent& MouseEvent) const
{
	for (const FScenePrimitivePointerKey& Route : TransparentSceneViewportRoutes)
	{
		if (Route.UserIndex == MouseEvent.GetUserIndex()
			&& Route.PointerIndex == static_cast<int32>(MouseEvent.GetPointerIndex()))
		{
			return true;
		}
	}
	return false;
}

bool SWebNativeBrowser::OwnsTransparentScenePrimitiveButton(const FPointerEvent& MouseEvent) const
{
	return TransparentSceneViewportRoutes.Contains(FScenePrimitivePointerKey{
		static_cast<int32>(MouseEvent.GetUserIndex()),
		static_cast<int32>(MouseEvent.GetPointerIndex()),
		MouseEvent.GetEffectingButton()
	});
}

bool SWebNativeBrowser::AddTransparentSceneViewportRoute(const FPointerEvent& MouseEvent)
{
	const FScenePrimitivePointerKey Key{
		static_cast<int32>(MouseEvent.GetUserIndex()),
		static_cast<int32>(MouseEvent.GetPointerIndex()),
		MouseEvent.GetEffectingButton()
	};
	if (TransparentSceneViewportRoutes.Contains(Key))
	{
		return true;
	}

	constexpr int32 MaxTransparentSceneViewportRoutes = 64;
	if (TransparentSceneViewportRoutes.Num() >= MaxTransparentSceneViewportRoutes)
	{
		if (!bTransparentScenePrimitiveRouteLimitLogged)
		{
			bTransparentScenePrimitiveRouteLimitLogged = true;
			UE_LOG(LogWebNative, Warning,
				TEXT("WebNativeBrowser: transparent scene viewport route limit (%d) reached; ignoring additional pointer Down."),
				MaxTransparentSceneViewportRoutes);
		}
		return false;
	}

	TransparentSceneViewportRoutes.Add(Key);
	bTransparentScenePrimitiveRouteLimitLogged = false;
	return true;
}

void SWebNativeBrowser::ReleaseCompletedTransparentSceneViewportRoutes()
{
	if (TransparentSceneViewportRoutes.Num() == 0 || !FSlateApplication::IsInitialized())
	{
		return;
	}

	const TSet<FKey>& PressedButtons = FSlateApplication::Get().GetPressedMouseButtons();
	for (auto It = TransparentSceneViewportRoutes.CreateIterator(); It; ++It)
	{
		if (!PressedButtons.Contains(It->Button))
		{
			It.RemoveCurrent();
		}
	}
}

bool SWebNativeBrowser::BuildSceneWidgetComponentPath(const FVector2D& ScreenPosition, FWidgetPath& OutPath, UWidgetComponent*& OutWidgetComponent) const
{
	OutWidgetComponent = nullptr;
	OutPath = FWidgetPath();

	UPrimitiveComponent* HitComponent = nullptr;
	FHitResult HitResult;
	if (!TryTraceScenePrimitive(ScreenPosition, HitComponent, &HitResult))
	{
		return false;
	}

	UWidgetComponent* WidgetComponent = Cast<UWidgetComponent>(HitComponent);
	if (!IsValid(WidgetComponent) || !WidgetComponent->GetReceiveHardwareInput())
	{
		return false;
	}

	const FVector2D DrawSize = WidgetComponent->GetCurrentDrawSize();
	if (DrawSize.X <= 0.0f || DrawSize.Y <= 0.0f)
	{
		return false;
	}

	// This mirrors FWidget3DHitTester::GetBubblePathAndVirtualCursors. The
	// returned path starts at the widget's SVirtualWindow and every entry
	// carries the FVirtualPointerPosition required by FEventRouter::Translate.
	TArray<FWidgetAndPointer> HitPath = WidgetComponent->GetHitWidgetPath(HitResult.Location, false, 0.0f);
	if (HitPath.Num() == 0 || !HitPath[0].Widget->Advanced_IsWindow())
	{
		return false;
	}

	// Match FHittestGrid's canonical 3D-widget path: the real application
	// window hierarchy must lead to SViewport, followed by the virtual
	// SVirtualWindow -> leaf extension returned by UWidgetComponent. Keeping
	// the physical prefix is essential after mouse capture: FWeakWidgetPath
	// uses SViewport::TranslateMouseCoordinateForCustomHitTestChild to rebuild
	// the virtual pointer position for every subsequent Move and Up.
	TSharedPtr<SViewport> SceneViewport;
	if (APlayerController* PlayerController = TransparentScenePrimitivePlayer.Get())
	{
		if (ULocalPlayer* LocalPlayer = PlayerController->GetLocalPlayer())
		{
			if (UGameViewportClient* ViewportClient = LocalPlayer->ViewportClient)
			{
				SceneViewport = ViewportClient->GetGameViewportWidget();
			}
		}
	}
	if (!SceneViewport.IsValid() || !FSlateApplication::IsInitialized())
	{
		return false;
	}
	if (HitPath[0].Widget->GetParentWidget() != SceneViewport)
	{
		// Never splice a virtual path owned by another viewport into this
		// player's physical window path.
		return false;
	}

	FWidgetPath ViewportPath;
	if (!FSlateApplication::Get().GeneratePathToWidgetUnchecked(
		SceneViewport.ToSharedRef(),
		ViewportPath,
		EVisibility::All)
		|| !ViewportPath.IsValid()
		|| ViewportPath.Widgets.Num() == 0
		|| ViewportPath.GetLastWidget() != SceneViewport)
	{
		return false;
	}

	TArray<FWidgetAndPointer> CompletePath;
	CompletePath.Reserve(ViewportPath.Widgets.Num() + HitPath.Num());
	for (int32 WidgetIndex = 0; WidgetIndex < ViewportPath.Widgets.Num(); ++WidgetIndex)
	{
		CompletePath.Emplace(ViewportPath.Widgets[WidgetIndex]);
	}
	CompletePath.Append(HitPath);

	FWidgetPath Path(CompletePath);
	if (!Path.IsValid())
	{
		return false;
	}

	OutWidgetComponent = WidgetComponent;
	OutPath = MoveTemp(Path);
	return true;
}

bool SWebNativeBrowser::OwnsTransparentSceneWidgetComponentPointer(const FPointerEvent& MouseEvent) const
{
	return TransparentSceneWidgetComponentRoutes.Contains(FSceneWidgetComponentPointerKey{
		static_cast<int32>(MouseEvent.GetUserIndex()),
		static_cast<int32>(MouseEvent.GetPointerIndex())
	});
}

void SWebNativeBrowser::AddTransparentSceneWidgetComponentRoute(const FPointerEvent& MouseEvent)
{
	TransparentSceneWidgetComponentRoutes.Add(FSceneWidgetComponentPointerKey{
		static_cast<int32>(MouseEvent.GetUserIndex()),
		static_cast<int32>(MouseEvent.GetPointerIndex())
	});
}

void SWebNativeBrowser::RemoveTransparentSceneWidgetComponentRoute(const FPointerEvent& MouseEvent)
{
	TransparentSceneWidgetComponentRoutes.Remove(FSceneWidgetComponentPointerKey{
		static_cast<int32>(MouseEvent.GetUserIndex()),
		static_cast<int32>(MouseEvent.GetPointerIndex())
	});
}

void SWebNativeBrowser::ReleaseCompletedTransparentSceneWidgetComponentRoutes()
{
	if (TransparentSceneWidgetComponentRoutes.Num() == 0 || !FSlateApplication::IsInitialized())
	{
		return;
	}

	// Slate removes the released button before routing Up, so an empty pressed
	// set means the pointer is no longer holding anything. The route is keyed
	// by pointer (not button), so clear it once the whole sequence is done.
	if (FSlateApplication::Get().GetPressedMouseButtons().Num() == 0)
	{
		TransparentSceneWidgetComponentRoutes.Reset();
	}
}

void SWebNativeBrowser::BeginTransparentScenePrimitiveViewportRoute()
{
	++TransparentScenePrimitiveViewportRouteDepth;
}

void SWebNativeBrowser::EndTransparentScenePrimitiveViewportRoute()
{
	check(TransparentScenePrimitiveViewportRouteDepth > 0);
	--TransparentScenePrimitiveViewportRouteDepth;
	FlushDeferredTransparentScenePrimitivePlayerFlags();
}

void SWebNativeBrowser::ReleaseCompletedTransparentScenePrimitiveButtons()
{
	if (PressedTransparentScenePrimitives.Num() == 0 || !FSlateApplication::IsInitialized())
	{
		return;
	}

	const TSet<FKey>& PressedButtons = FSlateApplication::Get().GetPressedMouseButtons();
	TArray<TPair<FKey, TWeakObjectPtr<UPrimitiveComponent>>> Completed;
	for (auto It = PressedTransparentScenePrimitives.CreateIterator(); It; ++It)
	{
		if (!PressedButtons.Contains(It.Key().Button))
		{
			Completed.Emplace(It.Key().Button, It.Value());
			It.RemoveCurrent();
		}
	}

	// All member state has been updated before the first callback. This keeps
	// the loop safe if a callback removes the owning UMG widget.
	for (const TPair<FKey, TWeakObjectPtr<UPrimitiveComponent>>& Entry : Completed)
	{
		UPrimitiveComponent* Component = Entry.Value.Get();
		UWorld* World = Component ? Component->GetWorld() : nullptr;
		if (IsValid(Component) && World && !World->bIsTearingDown && !IsEngineExitRequested())
		{
			DispatchTransparentScenePrimitiveReleased(Component, Entry.Key);
		}
	}
}

void SWebNativeBrowser::ClearTransparentScenePrimitiveEventState(bool bDispatchBalancedEvents)
{
	if (TransparentScenePrimitiveDispatchDepth > 0)
	{
		bTransparentScenePrimitiveClearPending = true;
		bTransparentScenePrimitiveBalancedClearPending |= bDispatchBalancedEvents;
		return;
	}

	TSharedPtr<SWebNativeBrowser> KeepAlive;
	if (bDispatchBalancedEvents)
	{
		KeepAlive = StaticCastSharedRef<SWebNativeBrowser>(AsShared());
	}

	TWeakObjectPtr<UPrimitiveComponent> PreviousHover = HoveredTransparentScenePrimitive;
	TArray<TPair<FKey, TWeakObjectPtr<UPrimitiveComponent>>> PressedComponents;
	PressedComponents.Reserve(PressedTransparentScenePrimitives.Num());
	for (const TPair<FScenePrimitivePointerKey, TWeakObjectPtr<UPrimitiveComponent>>& Entry : PressedTransparentScenePrimitives)
	{
		PressedComponents.Emplace(Entry.Key.Button, Entry.Value);
	}

	// Clear first: all following engine/Blueprint callbacks may re-enter this
	// object or remove its UWidget owner.
	HoveredTransparentScenePrimitive.Reset();
	PressedTransparentScenePrimitives.Reset();
	// A live disable/close keeps physical viewport routes until ButtonUp so the
	// SViewport/PlayerInput sequence stays paired. During final teardown there
	// is no future input event to drain, so release the bounded route set now.
	if (bSlateWidgetDestructing || IsEngineExitRequested())
	{
		TransparentSceneViewportRoutes.Reset();
		TransparentSceneWidgetComponentRoutes.Reset();
	}

	if (!bDispatchBalancedEvents || IsEngineExitRequested())
	{
		return;
	}

	if (UPrimitiveComponent* PreviousComponent = PreviousHover.Get())
	{
		UWorld* World = PreviousComponent->GetWorld();
		if (World && !World->bIsTearingDown)
		{
			DispatchTransparentScenePrimitiveHover(PreviousComponent, nullptr);
		}
	}

	for (const TPair<FKey, TWeakObjectPtr<UPrimitiveComponent>>& Entry : PressedComponents)
	{
		UPrimitiveComponent* Component = Entry.Value.Get();
		UWorld* World = Component ? Component->GetWorld() : nullptr;
		if (IsValid(Component) && World && !World->bIsTearingDown && !IsEngineExitRequested())
		{
			DispatchTransparentScenePrimitiveReleased(Component, Entry.Key);
		}
	}
}

void SWebNativeBrowser::SetMouseTransparency(bool bInEnableMouseTransparency, int32 InAlphaThreshold, int32 InMaskBlockSize)
{
	const uint64 RequestSerial = ++MouseTransparencyConfigurationSerial;
	TSharedPtr<SWebNativeBrowser> KeepAlive;
	if (bEnableMouseTransparency && !bInEnableMouseTransparency)
	{
		KeepAlive = StaticCastSharedRef<SWebNativeBrowser>(AsShared());
		ClearTransparentScenePrimitiveEventState(!IsEngineExitRequested());
		if (RequestSerial != MouseTransparencyConfigurationSerial)
		{
			return;
		}
		RestoreTransparentScenePrimitivePlayerFlags();
	}
	bEnableMouseTransparency = bInEnableMouseTransparency;
	if (bEnableMouseTransparency && bEnableTransparentScenePrimitiveEvents)
	{
		TransparentScenePrimitiveActivationFrame = GFrameCounter;
	}
	MouseTransparencyAlphaThreshold = FMath::Clamp(InAlphaThreshold, 0, 255);
	HitTestAlphaBlockSize = FMath::Clamp(InMaskBlockSize, 1, 16);
	ResetHitTestAlphaCache();
}

void SWebNativeBrowser::SetAutoResizeToWidget(bool bInAutoResizeToWidget)
{
	bAutoResizeToWidget = bInAutoResizeToWidget;
}

void SWebNativeBrowser::SetKeyboardShortcuts(bool bInKeyboardF5, bool bInCtrlScale)
{
	bKeyboardF5 = bInKeyboardF5;
	bCtrlScale = bInCtrlScale;
}

void SWebNativeBrowser::SetMessageDispatchBudgetPerFrame(int32 InMessageDispatchBudgetPerFrame)
{
	MessageDispatchBudgetPerFrame = FMath::Max(1, InMessageDispatchBudgetPerFrame);
#if WITH_WN
	if (Impl)
	{
		Impl->SetMessageDispatchBudgetPerFrame(MessageDispatchBudgetPerFrame);
	}
#endif
}

void SWebNativeBrowser::SetForwardUEKeyEvents(bool bInForwardUEKeyEvents)
{
	bForwardUEKeyEvents = bInForwardUEKeyEvents;
}

void SWebNativeBrowser::SetOnMessage(FWebNativeBrowserNativeMessageDelegate InOnMessage)
{
	OnMessage = MoveTemp(InOnMessage);
#if WITH_WN
	if (Impl)
	{
		Impl->SetOnMessage(OnMessage);
	}
#endif
}

void SWebNativeBrowser::SetOnLoadStateChanged(FWebNativeBrowserLoadStateDelegate InOnLoadStateChanged)
{
	OnLoadStateChanged = MoveTemp(InOnLoadStateChanged);
#if WITH_WN
	if (Impl)
	{
		Impl->SetOnLoadStateChanged(OnLoadStateChanged);
	}
#endif
}

void SWebNativeBrowser::SetOnUrlChanged(FWebNativeBrowserUrlChangedDelegate InOnUrlChanged)
{
	OnUrlChanged = MoveTemp(InOnUrlChanged);
#if WITH_WN
	if (Impl)
	{
		Impl->SetOnUrlChanged(OnUrlChanged);
	}
#endif
}

void SWebNativeBrowser::SetOnBeforePopup(FWebNativeBrowserBeforePopupDelegate InOnBeforePopup)
{
	OnBeforePopup = MoveTemp(InOnBeforePopup);
#if WITH_WN
	if (Impl)
	{
		Impl->SetOnBeforePopup(OnBeforePopup);
	}
#endif
}

void SWebNativeBrowser::SetOnLoadEnd(FWebNativeBrowserLoadEndDelegate InOnLoadEnd)
{
	OnLoadEnd = MoveTemp(InOnLoadEnd);
#if WITH_WN
	if (Impl)
	{
		Impl->SetOnLoadEnd(OnLoadEnd);
	}
#endif
}

bool SWebNativeBrowser::ForwardKeyDownFromInputPreProcessor(const FKeyEvent& InKeyEvent)
{
	if (!bAcceptsInput)
	{
		return false;
	}

	if (InKeyEvent.IsControlDown() && InKeyEvent.GetKey() == EKeys::F12)
	{
		ToggleDevTools();
		return true;
	}

#if WITH_WN
	// 只有 WebView 有焦点时才转发（IInputProcessor 在焦点不在 WebView 时也会被调用）
	// bForwardUEKeyEvents 控制是否在 UE 场景有焦点时也转发键盘事件给 CEF
	if (Impl)
	{
		bool bWebViewHasFocus = (GActiveWebView.Pin().Get() == this);
		if (bWebViewHasFocus || bForwardUEKeyEvents)
		{
			Impl->SendKey(InKeyEvent, false);
		}
		return bWebViewHasFocus;
	}
#endif
	return false;
}

bool SWebNativeBrowser::ForwardKeyUpFromInputPreProcessor(const FKeyEvent& InKeyEvent)
{
	if (!bAcceptsInput)
	{
		return false;
	}

#if WITH_WN
	if (Impl)
	{
		bool bWebViewHasFocus = (GActiveWebView.Pin().Get() == this);
		if (bWebViewHasFocus || bForwardUEKeyEvents)
		{
			Impl->SendKey(InKeyEvent, true);
		}
		return bWebViewHasFocus;
	}
#endif
	return false;
}

bool SWebNativeBrowser::ContainsScreenPosition(const FVector2D& ScreenPosition) const
{
	return GetTickSpaceGeometry().IsUnderLocation(ScreenPosition);
}

bool SWebNativeBrowser::ForwardMouseButtonDownFromInputPreProcessor(const FPointerEvent& MouseEvent)
{
	if (!bAcceptsInput)
	{
		return false;
	}

	const FGeometry& WidgetGeometry = GetTickSpaceGeometry();
	if (ShouldMouseEventPassThrough(WidgetGeometry, MouseEvent, true))
	{
		return false;
	}

	// Call the standard Slate mouse-button-down handler directly.
	// This bypasses UE5 viewport's CaptureDuringMouseDown which normally
	// prevents Slate from routing button-down events to embedded widgets.
	FReply Reply = OnMouseButtonDown(WidgetGeometry, MouseEvent);

	// If the webview handled the event, set it as the active webview so
	// subsequent keyboard and mouse-up events reach the right widget.
	if (Reply.IsEventHandled())
	{
		GActiveWebView = StaticCastSharedRef<SWebNativeBrowser>(AsShared());
		return true;
	}

	return false;
}

bool SWebNativeBrowser::ForwardMouseButtonUpFromInputPreProcessor(const FPointerEvent& MouseEvent)
{
	// Mouse-up is forwarded unconditionally to the active webview so CEF
	// receives the complete click sequence (down + up). Unlike button-down,
	// we don't check bAcceptsInput here because a mouse-up should always
	// release the button state that was set by the preceding button-down.
	const FGeometry& WidgetGeometry = GetTickSpaceGeometry();

	// Call the standard Slate mouse-button-up handler directly.
	FReply Reply = OnMouseButtonUp(WidgetGeometry, MouseEvent);
	return Reply.IsEventHandled();
}

bool SWebNativeBrowser::OwnsMouseButtonSequence(const FKey& Button) const
{
	const uint8 ButtonMask = GetMouseButtonCaptureMask(Button);
	return ButtonMask != 0 && (CapturedMouseButtonMask & ButtonMask) != 0;
}

void SWebNativeBrowser::DrawPerformanceOverlay(const FGeometry& AllottedGeometry, FSlateWindowElementList& OutDrawElements, int32& LayerId) const
{
	if (!Impl || !bShowCefPerformanceMonitor)
	{
		return;
	}

	// Compute values
	const double Fps = Impl->GetPerfMonitorFPS();
	const int32 TotalFrames = Impl->GetPerfMonitorFrameCount();
	const FIntPoint CefViewSize = Impl->GetViewSize();

	// CEF subprocess memory (Linux: sum of renderer/browser/GPU process RSS).
	// Cached 1 sec — /proc reads are cheap but we don't need per-frame precision.
	static float CachedCefMemMB = 0.0f;
	static double LastCefMemTime = 0.0;
	if (FPlatformTime::Seconds() - LastCefMemTime > 1.0)
	{
		CachedCefMemMB = FWebNativeBrowserCoreModule::Get().GetCefSubprocessMemoryMB();
		LastCefMemTime = FPlatformTime::Seconds();
	}

	// Process memory (UE process, includes CEF subprocesses)
	FPlatformMemoryStats MemStats = FPlatformMemory::GetStats();
	const float UsedPhysicalMB = static_cast<float>(MemStats.UsedPhysical) / (1024.0f * 1024.0f);

	// Rendering mode string — based on actual runtime state, not compile-time macros.
	FString RenderMode;
	if (Impl->bAcceleratedPaintEnabled)
	{
#if PLATFORM_LINUX && WN_USE_VULKAN_DMABUF
		if (Impl->bAccelPaintEverSucceeded)
		{
			RenderMode = TEXT("DMA-BUF");
		}
		else
		{
			RenderMode = TEXT("DMA-BUF(ERR)");
		}
#else
		RenderMode = TEXT("SharedTex");
#endif
	}
	else
	{
		RenderMode = TEXT("CPU");
	}

	// Build line array
	TArray<FString> Lines;
	Lines.Reserve(6);
	Lines.Add(FString::Printf(TEXT("CEF FPS:  %.1f"), Fps));
	Lines.Add(FString::Printf(TEXT("Frames:  %d"), TotalFrames));
	Lines.Add(FString::Printf(TEXT("View:    %dx%d"), CefViewSize.X, CefViewSize.Y));
	Lines.Add(FString::Printf(TEXT("CEF Mem: %.1f MB"), CachedCefMemMB));
	Lines.Add(FString::Printf(TEXT("Proc Mem:%.1f MB"), UsedPhysicalMB));
	Lines.Add(FString::Printf(TEXT("Accel:   %s"), *RenderMode));

	// Metrics
	const FSlateFontInfo Font = FCoreStyle::GetDefaultFontStyle("Regular", 9);
	const float LineHeight = 14.0f;
	const float PadX = 6.0f;
	const float PadY = 4.0f;
	const float PanelWidth = 160.0f;
	const float PanelHeight = Lines.Num() * LineHeight + PadY * 2;

	// Draw semi-transparent background — fixed at bottom-left corner
	const float PanelY = AllottedGeometry.GetLocalSize().Y - PanelHeight - 4.0f;
	FSlateDrawElement::MakeBox(
		OutDrawElements,
		LayerId,
		AllottedGeometry.ToPaintGeometry(FVector2D(PanelWidth, PanelHeight), FSlateLayoutTransform(FVector2D(4.0f, PanelY))),
		FCoreStyle::Get().GetDefaultBrush(),
		ESlateDrawEffect::None,
		FLinearColor(0.0f, 0.0f, 0.0f, 0.65f));
	++LayerId;

	// Draw each line of text
	for (int32 i = 0; i < Lines.Num(); ++i)
	{
		const FVector2D TextPos(PadX + 4.0f, PanelY + PadY + i * LineHeight);
		FSlateDrawElement::MakeText(
			OutDrawElements,
			LayerId,
			AllottedGeometry.ToPaintGeometry(FVector2D(PanelWidth - PadX * 2, LineHeight), FSlateLayoutTransform(TextPos)),
			Lines[i],
			Font,
			ESlateDrawEffect::None,
			FLinearColor(0.0f, 1.0f, 0.0f, 0.9f));  // green text
	}
	++LayerId;
}

void SWebNativeBrowser::DrawLicenseWatermark(const FGeometry& AllottedGeometry, FSlateWindowElementList& OutDrawElements, int32& LayerId) const
{
	const FWebNativeBrowserLicenseManager& LicenseMgr = FWebNativeBrowserLicenseManager::Get();
	if (!LicenseMgr.ShouldShowWatermark())
	{
		return;
	}

	const FVector2D LocalSize = AllottedGeometry.GetLocalSize();
	if (LocalSize.X < 10.0f || LocalSize.Y < 10.0f)
	{
		return;
	}

	const FString WatermarkText = LicenseMgr.GetWatermarkText();
	const FString StatusText = LicenseMgr.GetStatusDescription();

	// --- 1. 斜向重复水印 (铺满整个界面) ---
	const FSlateFontInfo SmallFont = FCoreStyle::GetDefaultFontStyle(TEXT("Regular"), 14);
	const float SpacingX = 300.0f;
	const float SpacingY = 200.0f;
	const float WatermarkAngle = -30.0f; // 倾斜角度 -30度
	const FVector2D Center(LocalSize.X * 0.5f, LocalSize.Y * 0.5f);

	// 构建旋转矩阵: 绕中心旋转
	FSlateRenderTransform RotTransform(
		FTransform2D(FQuat2D(FMath::DegreesToRadians(WatermarkAngle)), Center));

	for (float Y = -LocalSize.Y; Y < LocalSize.Y * 2.0f; Y += SpacingY)
	{
		for (float X = -LocalSize.X; X < LocalSize.X * 2.0f; X += SpacingX)
		{
			FSlateDrawElement::MakeText(
				OutDrawElements,
				LayerId,
				AllottedGeometry.ToPaintGeometry(LocalSize, FSlateLayoutTransform(FVector2D(X, Y)), RotTransform),
				WatermarkText,
				SmallFont,
				ESlateDrawEffect::None,
				FLinearColor(1.0f, 0.0f, 0.0f, 0.3f));
		}
	}
	++LayerId;

	// --- 2. 右下角授权状态框 ---
	const FSlateFontInfo BoldFont = FCoreStyle::GetDefaultFontStyle(TEXT("Bold"), 9);
	const float BoxW = 280.0f;
	const float BoxH = 24.0f;
	const FVector2D BoxPos(
		FMath::Max(4.0f, LocalSize.X - BoxW - 6.0f),
		FMath::Max(4.0f, LocalSize.Y - BoxH - 6.0f));

	FSlateDrawElement::MakeBox(
		OutDrawElements,
		LayerId,
		AllottedGeometry.ToPaintGeometry(FVector2D(BoxW, BoxH), FSlateLayoutTransform(BoxPos)),
		FCoreStyle::Get().GetDefaultBrush(),
		ESlateDrawEffect::None,
		FLinearColor(0.0f, 0.0f, 0.0f, 0.75f));
	++LayerId;

	FSlateDrawElement::MakeText(
		OutDrawElements,
		LayerId,
		AllottedGeometry.ToPaintGeometry(FVector2D(BoxW - 12.0f, BoxH - 12.0f), FSlateLayoutTransform(BoxPos + FVector2D(6.0f, 6.0f))),
		StatusText,
		BoldFont,
		ESlateDrawEffect::None,
		FLinearColor(1.0f, 0.8f, 0.0f, 1.0f));
	++LayerId;
}

int32 SWebNativeBrowser::OnPaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const
{
	int32 NextLayerId = LayerId;

	// 首帧未到达时，绘制加载占位界面
	if (!bHasFirstFrame)
	{
		const FVector2D LocalSize = AllottedGeometry.GetLocalSize();

		// 白色背景
		FSlateDrawElement::MakeBox(
			OutDrawElements,
			NextLayerId,
			AllottedGeometry.ToPaintGeometry(),
			FAppStyle::GetBrush(TEXT("WhiteBrush")),
			ESlateDrawEffect::None,
			FLinearColor(0.95f, 0.95f, 0.95f, 1.0f));
		++NextLayerId;

		// 旋转加载圈
		const double CurrentTime = FSlateApplication::Get().GetDeltaTime();
		const float CircleRadius = FMath::Min(LocalSize.X, LocalSize.Y) * 0.06f;
		const FVector2D Center = LocalSize * 0.5f;
		constexpr int32 SegmentCount = 8;
		const float AngleStep = 2.0f * PI / SegmentCount;

		static double RotationAngle = 0.0;
		RotationAngle += CurrentTime * 3.0f;

		for (int32 i = 0; i < SegmentCount; ++i)
		{
			const float Angle = RotationAngle + i * AngleStep;
			const FVector2D Offset(Center.X + FMath::Cos(Angle) * CircleRadius, Center.Y + FMath::Sin(Angle) * CircleRadius);
			const float Alpha = 0.15f + 0.85f * (1.0f - static_cast<float>(i) / SegmentCount);
			FSlateDrawElement::MakeBox(
				OutDrawElements,
				NextLayerId,
				AllottedGeometry.ToPaintGeometry(FVector2D(CircleRadius * 0.25f, CircleRadius * 0.25f), FSlateLayoutTransform(Offset - FVector2D(CircleRadius * 0.125f, CircleRadius * 0.125f))),
				FAppStyle::GetBrush(TEXT("WhiteBrush")),
				ESlateDrawEffect::None,
				FLinearColor(0.4f, 0.4f, 0.4f, Alpha));
		}
		++NextLayerId;

		DrawPerformanceOverlay(AllottedGeometry, OutDrawElements, NextLayerId);
		DrawLicenseWatermark(AllottedGeometry, OutDrawElements, NextLayerId);
		return NextLayerId;
	}

	if (AcceleratedTexture && bHasAcceleratedFrame)
	{
		const TSharedRef<const SWebNativeBrowser> ThisRef = StaticCastSharedRef<const SWebNativeBrowser>(AsShared());
		
		FSlateDrawElement::MakeViewport(
			OutDrawElements,
			NextLayerId,
			AllottedGeometry.ToPaintGeometry(),
			StaticCastSharedRef<const ISlateViewport>(ThisRef),
			ESlateDrawEffect::None,
			FLinearColor::White);
		++NextLayerId;
	}
	else if (Texture)
	{
		FSlateDrawElement::MakeBox(
			OutDrawElements,
			NextLayerId,
			AllottedGeometry.ToPaintGeometry(),
			&Brush,
			ESlateDrawEffect::None,
			FLinearColor::White);
		++NextLayerId;
	}

	if (bDragImageVisible && DragImageTexture
		&& DragImageDisplaySize.X > 0 && DragImageDisplaySize.Y > 0
		&& ViewSize.X > 0 && ViewSize.Y > 0)
	{
		const FVector2D ViewToLocalScale(
			AllottedGeometry.GetLocalSize().X / static_cast<float>(ViewSize.X),
			AllottedGeometry.GetLocalSize().Y / static_cast<float>(ViewSize.Y));
		const FVector2D DragLocalPosition = FVector2D(DragImagePosition - DragImageHotspot) * ViewToLocalScale;
		const FVector2D DragLocalSize = FVector2D(DragImageDisplaySize) * ViewToLocalScale;
		FSlateDrawElement::MakeBox(
			OutDrawElements,
			NextLayerId,
			AllottedGeometry.ToPaintGeometry(DragLocalSize, FSlateLayoutTransform(DragLocalPosition)),
			&DragImageBrush,
			ESlateDrawEffect::None,
			FLinearColor(1.0f, 1.0f, 1.0f, 0.78f));
		++NextLayerId;
	}

	DrawPerformanceOverlay(AllottedGeometry, OutDrawElements, NextLayerId);

	// 授权水印 - 在所有内容最上层渲染
	DrawLicenseWatermark(AllottedGeometry, OutDrawElements, NextLayerId);

	return NextLayerId;
}

FIntPoint SWebNativeBrowser::GetSize() const
{
	return AcceleratedTexture ? AcceleratedTextureSize : ViewSize;
}

FSlateShaderResource* SWebNativeBrowser::GetViewportRenderTargetTexture() const
{
	return AcceleratedTexture;
}

FVector2D SWebNativeBrowser::ComputeDesiredSize(float LayoutScaleMultiplier) const
{
	// Use GetSize() instead of ViewSize so the widget reports the stride-aligned
	// texture width (e.g. 1920) rather than CEF's content width (e.g. 1883).
	// This prevents a gap on the right side when DMA-BUF stride padding adds
	// transparent columns that need to be rendered as widget area.
	return FVector2D(GetSize());
}

bool SWebNativeBrowser::ShouldDropPaintCallbacks() const
{
	return bBrowserClosing.Load() || bSuspendPaint.Load() || bWindowMinimized.Load();
}

void SWebNativeBrowser::UpdatePaintLifecycleState()
{
	if (bBrowserClosing.Load())
	{
		return;
	}

	// Do not infer visibility from OnPaint frequency or GFrameCounter. Slate may
	// legitimately skip painting an occluded/headless/Pixel Streaming widget.
	// Automatic suspension is allowed only when this widget belongs to a real
	// SWindow and that exact window reports a minimized state.
	bool bConfirmedMinimized = false;
	if (FSlateApplication::IsInitialized())
	{
		const TSharedPtr<SWindow> HostWindow = FSlateApplication::Get().FindWidgetWindow(AsShared());
		bConfirmedMinimized = HostWindow.IsValid() && HostWindow->IsWindowMinimized();
	}
	bWindowMinimized.Store(bConfirmedMinimized);

	const bool bShouldSuspend = bSuspendPaint.Load() || bConfirmedMinimized;
	if (bAppliedPaintSuspended == bShouldSuspend)
	{
		return;
	}

	bAppliedPaintSuspended = bShouldSuspend;
#if WITH_WN
	if (Impl)
	{
		Impl->SetWindowlessRenderingSuspended(bShouldSuspend);
	}
#endif

	UE_LOG(LogWebNative, Display,
		TEXT("WebNativeBrowser: display-frame processing %s (window_minimized=%d, explicit_suspend=%d, CEF_fps=%d, WasHidden=false)."),
		bShouldSuspend ? TEXT("suspended") : TEXT("resumed"),
		bConfirmedMinimized ? 1 : 0,
		bSuspendPaint.Load() ? 1 : 0,
		bShouldSuspend ? 1 : BrowserFrameRate);

	if (!bShouldSuspend)
	{
		// CEF also receives PET_VIEW invalidation on its UI thread. Invalidate
		// Slate here so the fresh frame is painted as soon as it arrives.
		Invalidate(EInvalidateWidgetReason::Paint);
	}
}

void SWebNativeBrowser::Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime)
{
	TSharedPtr<SWebNativeBrowser> BridgeTickKeepAlive;
	if (bEnableTransparentScenePrimitiveEvents
		|| HoveredTransparentScenePrimitive.IsValid()
		|| PressedTransparentScenePrimitives.Num() > 0)
	{
		BridgeTickKeepAlive = StaticCastSharedRef<SWebNativeBrowser>(AsShared());
	}
	SLeafWidget::Tick(AllottedGeometry, InCurrentTime, InDeltaTime);
	if (bBrowserClosing.Load())
	{
		return;
	}
	ApplyPending3DWidgetComponentMode();

	// Detect minimization before resize handling, texture allocation, frame
	// consumption, or alpha readback. CEF callbacks observe the atomic state.
	UpdatePaintLifecycleState();

	// Use GetAbsoluteSize() instead of GetLocalSize() so that auto-resize
	// always uses the widget's physical pixel footprint on screen.  This
	// gives CEF the exact resolution it needs for 1:1 pixel mapping,
	// independent of DPI scaling or Slate coordinate transforms.
	const FIntPoint NewSize(
		FMath::Max(1, FMath::RoundToInt(AllottedGeometry.GetAbsoluteSize().X)),
		FMath::Max(1, FMath::RoundToInt(AllottedGeometry.GetAbsoluteSize().Y)));

	if (bAutoResizeToWidget && PendingViewSize != NewSize)
	{
		PendingViewSize = NewSize;
		LastResizeRequestTime = InCurrentTime;
	}

	if (bAutoResizeToWidget && LastResizeRequestTime > 0.0)
	{
		const double Elapsed = InCurrentTime - LastResizeRequestTime;
		if (Elapsed >= ResizeDebounceDelaySeconds)
		{
			UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: resize debounce finished, applying %dx%d -> %dx%d."), ViewSize.X, ViewSize.Y, PendingViewSize.X, PendingViewSize.Y);
			SetViewSize(PendingViewSize);
			LastResizeRequestTime = 0.0;
		}
	}

	if (bCpuRenderingFallbackRequested)
	{
		bCpuRenderingFallbackRequested = false;
		RecreateBrowserInstance(false);
		Invalidate(EInvalidateWidgetReason::Paint);
		return;
	}

	FIntPoint RequestedAcceleratedTextureSize = FIntPoint::ZeroValue;
	{
		FScopeLock Lock(&AcceleratedTextureLock);
		RequestedAcceleratedTextureSize = PendingAcceleratedTextureSize;
		PendingAcceleratedTextureSize = FIntPoint::ZeroValue;
	}

	if (RequestedAcceleratedTextureSize.X > 0 && RequestedAcceleratedTextureSize.Y > 0 && RHIHelper)
	{
		CreateAcceleratedTexture(RequestedAcceleratedTextureSize.X, RequestedAcceleratedTextureSize.Y);
	}

	// Advance two-stage retirement of textures replaced by resize: first allow
	// Slate's cached draw elements to move to the new texture, then wait for an
	// actual GPU fence. A frame number by itself is never treated as completion.
	ProcessPendingTextureDestructions();

#if PLATFORM_LINUX && WN_USE_VULKAN_DMABUF
	// Poll async DMA-BUF copy fences with vkGetFenceStatus (non-blocking).
	// When a fence signals, the corresponding temp VkImage/VkDeviceMemory/
	// VkCommandBuffer are destroyed.  This replaces the old vkWaitForFences
	// inside RHIRunOnQueue, which blocked the RHI thread and caused GPU
	// deadlocks (DEVICE_LOST) when RHI had pending command buffers.
	if (RHIHelper)
	{
		RHIHelper->ProcessAsyncDmaBufCleanup();
	}

	// No ResyncDmaBufLayout needed.
	// The external CB does the full layout cycle: UNDEFINED → TRANSFER_DST →
	// SHADER_READ_ONLY.  RHI's tracker still believes the texture is
	// SRVGraphics, which matches the actual final GPU layout.  No RHI
	// transition is needed — and adding one (Unknown/CopyDest→SRVGraphics)
	// caused either checkerboard (Unknown=UNDEFINED discards data) or
	// stalled the render pipeline (CopyDest conflicted with RHI's tracked
	// SRVGraphics state).  bNeedsDmaBufLayoutResync is intentionally
	// left false.
#endif

	// CEF performance monitor: periodically log the active CPU or GPU callback rate.
	if (Impl && Impl->bShowPerformanceMonitor)
	{
		const double Now = FPlatformTime::Seconds();
		const double Elapsed = Now - Impl->PerfMonitorLastLogTime;
		if (Elapsed >= 60.0)  // Log every 60 seconds
		{
			Impl->PerfMonitorLastLogTime = Now;
			double Fps = 0.0;
			double Duration = 0.0;
			int32 TotalFrames = 0;
			int32 RecentFrames = 0;
			Impl->GetPerfMonitorStats(Fps, TotalFrames, RecentFrames, Duration);
			UE_LOG(LogWebNative, Display,
				TEXT("WebNativeBrowser: [PerfMonitor] CEF FPS=%.1f (frames=%d in %.2fs), total frames=%d"),
				Fps, RecentFrames, Duration, TotalFrames);
		}
	}

	if (bHasAcceleratedFrame && Texture)
	{
		Texture->RemoveFromRoot();
		Texture = nullptr;
		TextureSize = FIntPoint::ZeroValue;
		Brush.SetResourceObject(nullptr);
	}

	TArray<uint8> FrameData;
	TArray<FIntRect> DirtyRects;
	int32 FrameWidth = 0;
	int32 FrameHeight = 0;
#if WITH_WN
	if (Impl)
	{
		Impl->PumpPendingDrop();
		Impl->DrainQueuedMessages(MessageDispatchBudgetPerFrame);
		// 帧末自动 flush 排队的 UE→JS 消息（模拟 JS queueMicrotask 合批）
		Impl->FlushMessagesToJS();
		Impl->UpdateTextInputGeometry(AllottedGeometry);

		bool bNewDragImageVisible = false;
		FIntPoint NewDragImagePosition = FIntPoint::ZeroValue;
		FIntPoint NewDragImageHotspot = FIntPoint::ZeroValue;
		FIntPoint NewDragImageDisplaySize = FIntPoint::ZeroValue;
		FIntPoint NewDragImagePixelSize = FIntPoint::ZeroValue;
		TArray<uint8> NewDragImagePixels;
		const bool bDragImageChanged = Impl->ConsumeDragVisualState(
			bNewDragImageVisible,
			NewDragImagePosition,
			NewDragImageHotspot,
			NewDragImageDisplaySize,
			NewDragImagePixels,
			NewDragImagePixelSize);
		if (bDragImageChanged)
		{
			if (bNewDragImageVisible && NewDragImagePixels.Num() > 0)
			{
				UpdateDragTexture(MoveTemp(NewDragImagePixels), NewDragImagePixelSize);
			}
			else
			{
				ReleaseDragTexture();
			}
		}

		bNewDragImageVisible = bNewDragImageVisible && DragImageTexture != nullptr;
		if (!bNewDragImageVisible && bDragImageVisible)
		{
			ReleaseDragTexture();
		}
		if (bDragImageVisible != bNewDragImageVisible
			|| DragImagePosition != NewDragImagePosition
			|| DragImageHotspot != NewDragImageHotspot
			|| DragImageDisplaySize != NewDragImageDisplaySize)
		{
			bDragImageVisible = bNewDragImageVisible;
			DragImagePosition = NewDragImagePosition;
			DragImageHotspot = NewDragImageHotspot;
			DragImageDisplaySize = NewDragImageDisplaySize;
			Invalidate(EInvalidateWidgetReason::Paint);
		}
	}

	if (Impl && Impl->ConsumeFrame(FrameData, FrameWidth, FrameHeight, DirtyRects))
	{
		if (!ShouldDropPaintCallbacks())
		{
			UpdateTexture(MoveTemp(FrameData), FrameWidth, FrameHeight, MoveTemp(DirtyRects));
			Invalidate(EInvalidateWidgetReason::Paint);
		}
		else
		{
			// Discard a frame that was queued just before the minimize transition.
			// New CPU/GPU callbacks return before allocation/copy while suspended.
		}
	}

	// On Linux and Windows, CEF requires the host to issue BeginFrame
#if PLATFORM_LINUX
	if (Impl)
	{
		Impl->PumpExternalBeginFrame();
	}
#endif
#endif

	// Mark that the first accelerated frame has been received.
	if (bHasAcceleratedFrame && bAcceptsInput && FSlateApplication::IsInitialized())
	{
		static bool bFocusClaimed = false;
		if (!bFocusClaimed)
		{
			bFocusClaimed = true;
		}
	}

	if (!ShouldDropPaintCallbacks() && (bAcceleratedFrameDirty || bHasAcceleratedFrame))
	{
		bAcceleratedFrameDirty = false;
		Invalidate(EInvalidateWidgetReason::Paint);
	}

	if (TransparentSceneViewportRoutes.Num() > 0)
	{
		ReleaseCompletedTransparentSceneViewportRoutes();
	}
	if (TransparentSceneWidgetComponentRoutes.Num() > 0)
	{
		// Correct inner capture routes Up directly to the 3D widget, so the
		// outer WebView may not receive OnMouseButtonUp. Retire the route once
		// Slate reports that the physical sequence has completed.
		ReleaseCompletedTransparentSceneWidgetComponentRoutes();
	}
	if (bEnableTransparentScenePrimitiveEvents)
	{
		TryActivateTransparentScenePrimitiveEventBridge();
		ReleaseCompletedTransparentScenePrimitiveButtons();
		// Freeze ownership for the complete Down-Move-Up sequence. In particular,
		// an opaque HTML Slider/CEF drag must never leak Actor hover callbacks when
		// its cursor crosses a transparent pixel.
		if (!IsInputSequenceActive() && FSlateApplication::IsInitialized())
		{
			UpdateTransparentScenePrimitiveHover(
				AllottedGeometry,
				FSlateApplication::Get().GetCursorPos());
		}
		else if (!IsInputSequenceActive())
		{
			TransitionTransparentScenePrimitiveHover(nullptr);
		}
	}
}

FReply SWebNativeBrowser::OnFocusReceived(const FGeometry& MyGeometry, const FFocusEvent& InFocusEvent)
{
	GActiveWebView = StaticCastSharedRef<SWebNativeBrowser>(AsShared());
#if WITH_WN
	if (Impl)
	{
		Impl->SendFocus(true);
	}
#endif
	return FReply::Handled();
}

void SWebNativeBrowser::OnFocusLost(const FFocusEvent& InFocusEvent)
{
	if (GActiveWebView.Pin().Get() == this)
	{
		GActiveWebView.Reset();
	}
	if (bUse3DWidgetComponentMode)
	{
		Release3DWidgetPressedButtons();
	}
	else
	{
		CapturedMouseButtonMask = 0;
	}

#if WITH_WN
	if (Impl)
	{
		Impl->CancelDragging();
		Impl->SendFocus(false);
		// OSR模式下CEF收不到系统焦点丢失事件, 注入blur让网页清空按键状态
		Impl->ExecuteJavaScript(GResetInputJS);
	}
#endif
}

FReply SWebNativeBrowser::OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	TSharedPtr<SWebNativeBrowser> BridgeKeepAlive;
	if (bEnableTransparentScenePrimitiveEvents || TransparentSceneViewportRoutes.Num() > 0)
	{
		BridgeKeepAlive = StaticCastSharedRef<SWebNativeBrowser>(AsShared());
	}
	if (!bAcceptsInput)
	{
		return FReply::Unhandled();
	}
	if (!MyGeometry.IsUnderLocation(MouseEvent.GetScreenSpacePosition()))
	{
		return FReply::Unhandled();
	}
	ReleaseStaleTransparentSceneButtonBeforeDown(MouseEvent);
	if (!bAcceptsInput || bBrowserClosing.Load())
	{
		return FReply::Unhandled();
	}

	// Once this pointer owns a scene button, keep every additional button on
	// the same route until the sequence is fully released. Splitting one
	// pointer between CEF and the scene would make Move/Up ownership
	// ambiguous and can strand either side's pressed state.
	const bool bScenePointerOwned = OwnsTransparentScenePrimitivePointer(MouseEvent);
	const bool bTransparentPixel = bScenePointerOwned
		|| ShouldMouseEventPassThrough(MyGeometry, MouseEvent, true);
	if (bTransparentPixel)
	{
		// A 3D UWidgetComponent underneath a transparent pixel needs the official
		// Slate pipeline (FWidgetPath + RoutePointer*Event). Both the direct
		// SViewport->OnMouse* call and UPrimitiveComponent::DispatchOnClicked
		// bypass the widget's internal Slate tree, so route it ourselves and
		// never mix the two paths for the same pointer.
		const bool bWidgetComponentPointerOwned = OwnsTransparentSceneWidgetComponentPointer(MouseEvent);
		if (bWidgetComponentPointerOwned || !bScenePointerOwned)
		{
			FWidgetPath WidgetPath;
			UWidgetComponent* WidgetComponent = nullptr;
			if (BuildSceneWidgetComponentPath(MouseEvent.GetScreenSpacePosition(), WidgetPath, WidgetComponent))
			{
				if (!bWidgetComponentPointerOwned)
				{
					AddTransparentSceneWidgetComponentRoute(MouseEvent);
				}
#if WITH_WN
				if (Impl)
				{
					Impl->ExecuteJavaScript(TEXT("window.dispatchEvent(new Event('blur'));document.dispatchEvent(new Event('focusout'));"));
				}
#endif
				const FReply WidgetReply = FSlateApplication::Get().RoutePointerDownEvent(WidgetPath, MouseEvent);
				// The inner route already applies focus/capture. Returning its reply
				// from this outer WebView route would process it again against the
				// wrong path and tear down the newly established capture.
				FReply OuterReply = FReply::Handled();
				if (!WidgetReply.ShouldThrottle())
				{
					OuterReply.PreventThrottling();
				}
				return OuterReply;
			}
			if (bWidgetComponentPointerOwned)
			{
				// The pointer was already routed through a 3D widget but no
				// longer hits one. Keep the sequence on the Slate route instead
				// of falling back to the Primitive/SViewport path mid-sequence.
				return FReply::Handled();
			}
		}

		TSharedPtr<SViewport> SceneViewport;
		if (GEngine && GEngine->GameViewport)
		{
			SceneViewport = GEngine->GameViewport->GetGameViewportWidget();
		}
		// Register the physical SViewport owner before any Actor/Blueprint
		// callback. A callback may disable/close/remove this WebView, but the
		// matching physical Up must still go to the same viewport.
		const bool bViewportRouteRegistered = (bEnableTransparentScenePrimitiveEvents || bScenePointerOwned)
			&& SceneViewport.IsValid()
			&& AddTransparentSceneViewportRoute(MouseEvent);
		const bool bBridgeRouteTransaction = bViewportRouteRegistered;
		if (bBridgeRouteTransaction)
		{
			BeginTransparentScenePrimitiveViewportRoute();
		}
		ON_SCOPE_EXIT
		{
			if (bBridgeRouteTransaction)
			{
				EndTransparentScenePrimitiveViewportRoute();
			}
		};
		bool bScenePrimitiveClicked = false;
		if (bEnableTransparentScenePrimitiveEvents && bViewportRouteRegistered)
		{
			bScenePrimitiveClicked = HandleTransparentScenePrimitiveButtonDown(MyGeometry, MouseEvent);
		}
#if WITH_WN
		// 鼠标穿透到 UE 场景时，通知网页失焦以关闭弹出面板
		if (Impl)
		{
			Impl->ExecuteJavaScript(TEXT("window.dispatchEvent(new Event('blur'));document.dispatchEvent(new Event('focusout'));"));
		}
#endif
		if (SceneViewport.IsValid())
		{
			FReply Reply = SceneViewport->OnMouseButtonDown(SceneViewport->GetCachedGeometry(), MouseEvent);
			if (Reply.IsEventHandled() || BridgeKeepAlive.IsValid())
			{
				FWebNativeBrowserInputPreProcessor::TryFocusGameViewport(FSlateApplication::Get(), MouseEvent);
			}
			return !Reply.IsEventHandled() && (bViewportRouteRegistered || bScenePrimitiveClicked)
				? FReply::Handled().PreventThrottling()
				: Reply;
		}
		return (bViewportRouteRegistered || bScenePrimitiveClicked)
			? FReply::Handled().PreventThrottling()
			: FReply::Unhandled();
	}
	if (bEnableTransparentScenePrimitiveEvents)
	{
		TransitionTransparentScenePrimitiveHover(nullptr);
	}

#if WITH_WN
	if (Impl)
	{
		Impl->CancelImeCompositionOnMouseClick();
		Impl->SendFocus(true);
	}
#endif
	if (bAutoFocusOnMouseDown)
	{
		GActiveWebView = StaticCastSharedRef<SWebNativeBrowser>(AsShared());
	}

	CapturedMouseButtonMask |= GetMouseButtonCaptureMask(MouseEvent.GetEffectingButton());
	SendMouseClick(MyGeometry, MouseEvent, false, 1);
	if (bUse3DWidgetComponentMode)
	{
		FReply Reply = FReply::Handled().CaptureMouse(AsShared());
		if (bAutoFocusOnMouseDown)
		{
			Reply.SetUserFocus(AsShared(), EFocusCause::Mouse);
		}
		return Reply;
	}
	return MakeInputHandledReply();
}

FReply SWebNativeBrowser::OnMouseButtonDoubleClick(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	TSharedPtr<SWebNativeBrowser> BridgeKeepAlive;
	if (bEnableTransparentScenePrimitiveEvents || TransparentSceneViewportRoutes.Num() > 0)
	{
		BridgeKeepAlive = StaticCastSharedRef<SWebNativeBrowser>(AsShared());
	}
	if (!bAcceptsInput)
	{
		return FReply::Unhandled();
	}
	const bool bScenePointerOwned = OwnsTransparentScenePrimitivePointer(MouseEvent);
	const bool bTransparentPixel = bScenePointerOwned
		|| ShouldMouseEventPassThrough(MyGeometry, MouseEvent, true);
	if (bTransparentPixel)
	{
		const bool bWidgetComponentPointerOwned = OwnsTransparentSceneWidgetComponentPointer(MouseEvent);
		if (bWidgetComponentPointerOwned || !bScenePointerOwned)
		{
			FWidgetPath WidgetPath;
			UWidgetComponent* WidgetComponent = nullptr;
			if (BuildSceneWidgetComponentPath(MouseEvent.GetScreenSpacePosition(), WidgetPath, WidgetComponent))
			{
				if (!bWidgetComponentPointerOwned)
				{
					AddTransparentSceneWidgetComponentRoute(MouseEvent);
				}
				FSlateApplication::Get().RoutePointerDoubleClickEvent(WidgetPath, MouseEvent);
				return FReply::Handled();
			}
			if (bWidgetComponentPointerOwned)
			{
				return FReply::Handled();
			}
		}

		TSharedPtr<SViewport> SceneViewport;
		if (GEngine && GEngine->GameViewport)
		{
			SceneViewport = GEngine->GameViewport->GetGameViewportWidget();
		}
		const bool bViewportRouteRegistered = (bEnableTransparentScenePrimitiveEvents || bScenePointerOwned)
			&& SceneViewport.IsValid()
			&& AddTransparentSceneViewportRoute(MouseEvent);
		const bool bBridgeRouteTransaction = bViewportRouteRegistered;
		if (bBridgeRouteTransaction)
		{
			BeginTransparentScenePrimitiveViewportRoute();
		}
		ON_SCOPE_EXIT
		{
			if (bBridgeRouteTransaction)
			{
				EndTransparentScenePrimitiveViewportRoute();
			}
		};
		bool bScenePrimitiveClicked = false;
		if (bEnableTransparentScenePrimitiveEvents && bViewportRouteRegistered)
		{
			bScenePrimitiveClicked = HandleTransparentScenePrimitiveButtonDown(MyGeometry, MouseEvent);
		}
		if (SceneViewport.IsValid())
		{
			FReply Reply = SceneViewport->OnMouseButtonDoubleClick(SceneViewport->GetCachedGeometry(), MouseEvent);
			if (Reply.IsEventHandled() || BridgeKeepAlive.IsValid())
			{
				FWebNativeBrowserInputPreProcessor::TryFocusGameViewport(FSlateApplication::Get(), MouseEvent);
			}
			return !Reply.IsEventHandled() && (bViewportRouteRegistered || bScenePrimitiveClicked)
				? FReply::Handled().PreventThrottling()
				: Reply;
		}
		return (bViewportRouteRegistered || bScenePrimitiveClicked)
			? FReply::Handled().PreventThrottling()
			: FReply::Unhandled();
	}
	if (bEnableTransparentScenePrimitiveEvents)
	{
		TransitionTransparentScenePrimitiveHover(nullptr);
	}

	CapturedMouseButtonMask |= GetMouseButtonCaptureMask(MouseEvent.GetEffectingButton());
	SendMouseClick(MyGeometry, MouseEvent, false, 2);
	if (bUse3DWidgetComponentMode)
	{
		FReply Reply = FReply::Handled().CaptureMouse(AsShared());
		if (bAutoFocusOnMouseDown)
		{
			Reply.SetUserFocus(AsShared(), EFocusCause::Mouse);
		}
		return Reply;
	}
	return MakeInputHandledReply();
}

FReply SWebNativeBrowser::OnMouseButtonUp(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	TSharedPtr<SWebNativeBrowser> BridgeKeepAlive;
	if (bEnableTransparentScenePrimitiveEvents
		|| PressedTransparentScenePrimitives.Num() > 0
		|| TransparentSceneViewportRoutes.Num() > 0
		|| TransparentSceneWidgetComponentRoutes.Num() > 0)
	{
		BridgeKeepAlive = StaticCastSharedRef<SWebNativeBrowser>(AsShared());
	}
	const FScenePrimitivePointerKey SceneRouteKey{
		static_cast<int32>(MouseEvent.GetUserIndex()),
		static_cast<int32>(MouseEvent.GetPointerIndex()),
		MouseEvent.GetEffectingButton()
	};
	const bool bSceneButtonOwned = TransparentSceneViewportRoutes.Remove(SceneRouteKey) > 0;
	const bool bWidgetComponentPointerOwned = OwnsTransparentSceneWidgetComponentPointer(MouseEvent);
	if (bSceneButtonOwned)
	{
		BeginTransparentScenePrimitiveViewportRoute();
	}
	ON_SCOPE_EXIT
	{
		if (bSceneButtonOwned)
		{
			EndTransparentScenePrimitiveViewportRoute();
		}
	};
	if (bEnableTransparentScenePrimitiveEvents || PressedTransparentScenePrimitives.Num() > 0)
	{
		HandleTransparentScenePrimitiveButtonUp(MouseEvent);
	}
	const uint8 ButtonMask = GetMouseButtonCaptureMask(MouseEvent.GetEffectingButton());
	const bool bWasCapturedByWebView = ButtonMask != 0 && (CapturedMouseButtonMask & ButtonMask) != 0;
	bool bIsCompletingDrag = false;
#if WITH_WN
	bIsCompletingDrag = MouseEvent.GetEffectingButton() == EKeys::LeftMouseButton && Impl && Impl->IsDragging();
#endif
	// Disabling input during an active press must not strand Slate capture or
	// leave CEF's button state pressed. Always complete a sequence we own.
	if (!bAcceptsInput && !bWasCapturedByWebView && !bIsCompletingDrag && !bSceneButtonOwned && !bWidgetComponentPointerOwned)
	{
		return FReply::Unhandled();
	}

	if (bWidgetComponentPointerOwned)
	{
		// Complete the 3D widget sequence through Slate. If one of its inner
		// widgets captured the pointer, Slate routes to the captor regardless of
		// the path we pass; otherwise rebuild the current path for a normal up.
		FWidgetPath WidgetPath;
		UWidgetComponent* WidgetComponent = nullptr;
		const bool bHasPath = BuildSceneWidgetComponentPath(MouseEvent.GetScreenSpacePosition(), WidgetPath, WidgetComponent);
		bool bCaptured = false;
		if (FSlateApplication::IsInitialized())
		{
			if (const TSharedPtr<FSlateUser> SlateUser = FSlateApplication::Get().GetUser(static_cast<int32>(MouseEvent.GetUserIndex())))
			{
				bCaptured = SlateUser->HasCapture(MouseEvent.GetPointerIndex());
			}
		}
		if (bHasPath || bCaptured)
		{
			FSlateApplication::Get().RoutePointerUpEvent(WidgetPath, MouseEvent);
		}
		if (FSlateApplication::Get().GetPressedMouseButtons().Num() == 0)
		{
			RemoveTransparentSceneWidgetComponentRoute(MouseEvent);
		}
		return FReply::Handled();
	}

	if (bSceneButtonOwned
		|| (!bWasCapturedByWebView
			&& !bIsCompletingDrag
			&& ShouldMouseEventPassThrough(MyGeometry, MouseEvent, true)))
	{
		if (GEngine && GEngine->GameViewport)
		{
			if (TSharedPtr<SViewport> VP = GEngine->GameViewport->GetGameViewportWidget())
			{
				FReply Reply = VP->OnMouseButtonUp(VP->GetCachedGeometry(), MouseEvent);
				return !Reply.IsEventHandled() && bSceneButtonOwned
					? FReply::Handled().PreventThrottling()
					: Reply;
			}
		}
		return bSceneButtonOwned ? FReply::Handled().PreventThrottling() : FReply::Unhandled();
	}

	SendMouseClick(MyGeometry, MouseEvent, true, 1);
	CapturedMouseButtonMask &= ~ButtonMask;
	return CapturedMouseButtonMask == 0
		? FReply::Handled().ReleaseMouseCapture()
		: MakeInputHandledReply();
}

FReply SWebNativeBrowser::OnMouseMove(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	TSharedPtr<SWebNativeBrowser> BridgeKeepAlive;
	if (bEnableTransparentScenePrimitiveEvents)
	{
		BridgeKeepAlive = StaticCastSharedRef<SWebNativeBrowser>(AsShared());
	}
	if (!bAcceptsInput)
	{
		return FReply::Unhandled();
	}
	ReleaseStaleTransparentSceneButtonBeforeDown(MouseEvent);
	if (!bAcceptsInput || bBrowserClosing.Load())
	{
		return FReply::Unhandled();
	}
	const bool bScenePointerOwned = OwnsTransparentScenePrimitivePointer(MouseEvent);
	const bool bWidgetComponentPointerOwned = OwnsTransparentSceneWidgetComponentPointer(MouseEvent);

	if (bWidgetComponentPointerOwned)
	{
		// A pointer that pressed on a 3D UWidgetComponent stays on the official
		// Slate route until the matching ButtonUp, even when it no longer hits
		// the widget or a transparent pixel. Passing an empty path when the hit
		// is gone lets Slate emit the pending OnMouseLeave for the widget tree.
		FWidgetPath WidgetPath;
		UWidgetComponent* WidgetComponent = nullptr;
		const bool bHasPath = BuildSceneWidgetComponentPath(MouseEvent.GetScreenSpacePosition(), WidgetPath, WidgetComponent);
		FSlateApplication::Get().RoutePointerMoveEvent(bHasPath ? WidgetPath : FWidgetPath(), MouseEvent, false);
		return FReply::Handled();
	}

	// When a UMG widget (EditableText, Button, etc.) is layered on top of
	// the webview, Slate routes OnMouseMove to the UMG widget first.  Many
	// UMG widgets (especially SEditableText before it has focus) return
	// FReply::Unhandled from OnMouseMove, causing Slate to forward the
	// move event to us (the webview below).  If we process the move here
	// we may interfere with focus / interaction — let the UMG widget own
	// the event exclusively.
	if (!bScenePointerOwned && CapturedMouseButtonMask == 0 &&
		HasOverlayWidgetAtPosition(StaticCastSharedRef<SWebNativeBrowser>(AsShared()), MouseEvent.GetScreenSpacePosition()))
	{
		return FReply::Unhandled();
	}

	// Slate can report no pressed buttons on the final move before OnMouseButtonUp.
	// Only an explicit button-up, focus loss or capture loss may finish the drag.
	if (CapturedMouseButtonMask == 0
		&& (bScenePointerOwned || ShouldMouseEventPassThrough(MyGeometry, MouseEvent)))
	{
		// A transparent pixel above a 3D UWidgetComponent must route hover
		// through the official Slate pipeline so the widget's inner Slate tree
		// receives enter/leave/move. The Primitive/SViewport path below only
		// dispatches primitive-level cursor events and cannot reach it.
		FWidgetPath WidgetPath;
		UWidgetComponent* WidgetComponent = nullptr;
		if (BuildSceneWidgetComponentPath(MouseEvent.GetScreenSpacePosition(), WidgetPath, WidgetComponent))
		{
			FSlateApplication::Get().RoutePointerMoveEvent(WidgetPath, MouseEvent, false);
			return FReply::Handled();
		}

		if (bEnableTransparentScenePrimitiveEvents && !bScenePointerOwned)
		{
			UpdateTransparentScenePrimitiveHover(MyGeometry, MouseEvent.GetScreenSpacePosition(), true);
		}
		if (GEngine && GEngine->GameViewport)
		{
			if (TSharedPtr<SViewport> VP = GEngine->GameViewport->GetGameViewportWidget())
			{
				return VP->OnMouseMove(VP->GetCachedGeometry(), MouseEvent);
			}
		}
		return FReply::Unhandled();
	}
	if (bEnableTransparentScenePrimitiveEvents)
	{
		if (!IsInputSequenceActive())
		{
			// The pixel is either confirmed opaque or its GPU tile is still
			// being prefetched. Let the shared three-state path decide; an
			// unknown tile must never falsely end the hover.
			UpdateTransparentScenePrimitiveHover(MyGeometry, MouseEvent.GetScreenSpacePosition(), false);
		}
		else
		{
			TransitionTransparentScenePrimitiveHover(nullptr);
		}
	}

	SendMouseMove(MyGeometry, MouseEvent, false);
	// Capture only once. FSlateUser::SetPointerCaptor releases the existing
	// captor even when it is the same widget; requesting CaptureMouse on every
	// move would fire OnMouseCaptureLost and synthesize a CEF mouse-up, which
	// breaks HTML slider/drag sequences after their first move.
	const bool bNeedsMouseCapture = CapturedMouseButtonMask != 0
		&& !HasMouseCaptureByUser(MouseEvent.GetUserIndex(), MouseEvent.GetPointerIndex());
	return bNeedsMouseCapture
		? FReply::Handled().CaptureMouse(AsShared())
		: FReply::Handled();
}

void SWebNativeBrowser::OnMouseLeave(const FPointerEvent& MouseEvent)
{
	TSharedPtr<SWebNativeBrowser> BridgeKeepAlive;
	if (bEnableTransparentScenePrimitiveEvents)
	{
		BridgeKeepAlive = StaticCastSharedRef<SWebNativeBrowser>(AsShared());
	}
	// A click on a transparent pixel forwards the Down to SViewport, whose
	// AcquireFocusAndCapture moves Slate's pointer capture away from this
	// widget and synthesizes an OnMouseLeave on the same frame. That leave is
	// not a real cursor exit; ending the hover there would emit an
	// End/Begin Cursor Over pair around every click. Keep the hover sticky
	// while any transparent scene button or viewport route is still active.
	if (bEnableTransparentScenePrimitiveEvents
		&& CapturedMouseButtonMask == 0
		&& !IsInputSequenceActive())
	{
		TransitionTransparentScenePrimitiveHover(nullptr);
	}
	bool bSendLeave = CapturedMouseButtonMask == 0;
#if WITH_WN
	if (Impl && Impl->IsDragging())
	{
		bSendLeave = false;
	}
#endif
	SendMouseMove(GetTickSpaceGeometry(), MouseEvent, bSendLeave);
	SLeafWidget::OnMouseLeave(MouseEvent);
}

void SWebNativeBrowser::OnMouseCaptureLost(const FCaptureLostEvent& CaptureLostEvent)
{
	if (bUse3DWidgetComponentMode)
	{
		Release3DWidgetPressedButtons();
	}
	else
	{
		CapturedMouseButtonMask = 0;
	}
#if WITH_WN
	if (Impl)
	{
		Impl->CancelDragging(true);
	}
#endif
	ApplyPending3DWidgetComponentMode();
}

FReply SWebNativeBrowser::OnMouseWheel(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	if (!bAcceptsInput)
	{
		return FReply::Unhandled();
	}

	if (OwnsTransparentScenePrimitivePointer(MouseEvent)
		|| ShouldMouseEventPassThrough(MyGeometry, MouseEvent, true))
	{
		// A transparent pixel above a 3D UWidgetComponent must deliver the wheel
		// through the official Slate pipeline to the widget's inner Slate tree.
		FWidgetPath WidgetPath;
		UWidgetComponent* WidgetComponent = nullptr;
		if (BuildSceneWidgetComponentPath(MouseEvent.GetScreenSpacePosition(), WidgetPath, WidgetComponent))
		{
			FSlateApplication::Get().RouteMouseWheelOrGestureEvent(WidgetPath, MouseEvent);
			return FReply::Handled();
		}

		if (GEngine && GEngine->GameViewport)
		{
			if (TSharedPtr<SViewport> VP = GEngine->GameViewport->GetGameViewportWidget())
			{
				return VP->OnMouseWheel(VP->GetCachedGeometry(), MouseEvent);
			}
		}
		return FReply::Unhandled();
	}

	if (MouseEvent.IsControlDown() && !bCtrlScale)
	{
		return FReply::Handled();
	}

#if WITH_WN
	if (Impl)
	{
		Impl->SendMouseWheel(GetBrowserPoint(MyGeometry, MouseEvent.GetScreenSpacePosition()), GetMouseModifiers(MouseEvent), MouseEvent.GetWheelDelta());
	}
#endif
	return FReply::Handled();
}

FCursorReply SWebNativeBrowser::OnCursorQuery(const FGeometry& MyGeometry, const FPointerEvent& CursorEvent) const
{
	// If a UMG widget is painted on top of the webview, let Slate query
	// that widget's cursor type instead of CEF's (e.g. I-beam for text fields).
	if (HasOverlayWidgetAtPosition(
			StaticCastSharedRef<SWebNativeBrowser>(const_cast<SWebNativeBrowser*>(this)->AsShared()),
			CursorEvent.GetScreenSpacePosition()))
	{
		return FCursorReply::Unhandled();
	}

#if WITH_WN
	if (Impl)
	{
		return FCursorReply::Cursor(Impl->GetCurrentCursorType());
	}
#endif
	return FCursorReply::Unhandled();
}

FReply SWebNativeBrowser::OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent)
{
	if (!bAcceptsInput)
	{
		return FReply::Unhandled();
	}

	if (InKeyEvent.IsControlDown() && InKeyEvent.GetKey() == EKeys::F12)
	{
		ToggleDevTools();
		return FReply::Handled();
	}

	if (InKeyEvent.GetKey() == EKeys::F5)
	{
		if (bKeyboardF5)
		{
#if WITH_WN
			if (Impl)
			{
				Impl->Reload(InKeyEvent.IsShiftDown() || InKeyEvent.IsControlDown());
			}
#endif
		}
		return FReply::Handled();
	}

#if WITH_WN
	if (Impl)
	{
		Impl->SendKey(InKeyEvent, false);
	}
#endif
	return FReply::Handled();
}

FReply SWebNativeBrowser::OnKeyUp(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent)
{
	if (!bAcceptsInput)
	{
		return FReply::Unhandled();
	}

#if WITH_WN
	if (Impl)
	{
		Impl->SendKey(InKeyEvent, true);
	}
#endif
	return FReply::Handled();
}

FReply SWebNativeBrowser::OnKeyChar(const FGeometry& MyGeometry, const FCharacterEvent& InCharacterEvent)
{
	if (!bAcceptsInput)
	{
		return FReply::Unhandled();
	}

#if WITH_WN
	if (Impl)
	{
		Impl->SendChar(InCharacterEvent);
	}
#endif
	return FReply::Handled();
}

FReply SWebNativeBrowser::OnTouchStarted(const FGeometry& MyGeometry, const FPointerEvent& InTouchEvent)
{
	if (!bAcceptsInput)
	{
		return FReply::Unhandled();
	}
	if (!MyGeometry.IsUnderLocation(InTouchEvent.GetScreenSpacePosition()))
	{
		return FReply::Unhandled();
	}

	if (ShouldMouseEventPassThrough(MyGeometry, InTouchEvent, true))
	{
#if WITH_WN
		if (Impl)
		{
			Impl->ExecuteJavaScript(TEXT("window.dispatchEvent(new Event('blur'));document.dispatchEvent(new Event('focusout'));"));
		}
#endif
		if (GEngine && GEngine->GameViewport)
		{
			if (TSharedPtr<SViewport> VP = GEngine->GameViewport->GetGameViewportWidget())
			{
				FReply Reply = VP->OnTouchStarted(VP->GetCachedGeometry(), InTouchEvent);
				if (Reply.IsEventHandled())
				{
					FWebNativeBrowserInputPreProcessor::TryFocusGameViewport(FSlateApplication::Get(), InTouchEvent);
				}
				return Reply;
			}
		}
		return FReply::Unhandled();
	}

#if WITH_WN
	if (Impl)
	{
		Impl->SendFocus(true);
		Impl->SendTouchEvent(
			GetBrowserPoint(MyGeometry, InTouchEvent.GetScreenSpacePosition()),
			InTouchEvent.GetPointerIndex(),
			InTouchEvent.GetTouchForce(),
			CEF_TET_PRESSED,
			GetMouseModifiers(InTouchEvent));
	}
#endif
	GActiveWebView = StaticCastSharedRef<SWebNativeBrowser>(AsShared());
	return MakeInputHandledReply();
}

FReply SWebNativeBrowser::OnTouchMoved(const FGeometry& MyGeometry, const FPointerEvent& InTouchEvent)
{
	if (!bAcceptsInput)
	{
		return FReply::Unhandled();
	}
	if (!MyGeometry.IsUnderLocation(InTouchEvent.GetScreenSpacePosition()))
	{
		return FReply::Unhandled();
	}

	if (ShouldMouseEventPassThrough(MyGeometry, InTouchEvent, false))
	{
		if (GEngine && GEngine->GameViewport)
		{
			if (TSharedPtr<SViewport> VP = GEngine->GameViewport->GetGameViewportWidget())
			{
				return VP->OnTouchMoved(VP->GetCachedGeometry(), InTouchEvent);
			}
		}
		return FReply::Unhandled();
	}

#if WITH_WN
	if (Impl)
	{
		Impl->SendTouchEvent(
			GetBrowserPoint(MyGeometry, InTouchEvent.GetScreenSpacePosition()),
			InTouchEvent.GetPointerIndex(),
			InTouchEvent.GetTouchForce(),
			CEF_TET_MOVED,
			GetMouseModifiers(InTouchEvent));
	}
#endif
	return MakeInputHandledReply();
}

FReply SWebNativeBrowser::OnTouchEnded(const FGeometry& MyGeometry, const FPointerEvent& InTouchEvent)
{
	if (!bAcceptsInput)
	{
		return FReply::Unhandled();
	}
	if (!MyGeometry.IsUnderLocation(InTouchEvent.GetScreenSpacePosition()))
	{
		return FReply::Unhandled();
	}

	if (ShouldMouseEventPassThrough(MyGeometry, InTouchEvent, true))
	{
		if (GEngine && GEngine->GameViewport)
		{
			if (TSharedPtr<SViewport> VP = GEngine->GameViewport->GetGameViewportWidget())
			{
				return VP->OnTouchEnded(VP->GetCachedGeometry(), InTouchEvent);
			}
		}
		return FReply::Unhandled();
	}

#if WITH_WN
	if (Impl)
	{
		Impl->SendTouchEvent(
			GetBrowserPoint(MyGeometry, InTouchEvent.GetScreenSpacePosition()),
			InTouchEvent.GetPointerIndex(),
			0.0f,
			CEF_TET_RELEASED,
			GetMouseModifiers(InTouchEvent));
	}
#endif
	return MakeInputHandledReply();
}

FReply SWebNativeBrowser::OnTouchForceChanged(const FGeometry& MyGeometry, const FPointerEvent& InTouchEvent)
{
#if WITH_WN
	if (Impl)
	{
		Impl->SendTouchEvent(
			GetBrowserPoint(MyGeometry, InTouchEvent.GetScreenSpacePosition()),
			InTouchEvent.GetPointerIndex(),
			InTouchEvent.GetTouchForce(),
			CEF_TET_MOVED,
			GetMouseModifiers(InTouchEvent));
	}
#endif
	return FReply::Handled();
}

void SWebNativeBrowser::CreateTexture(int32 InWidth, int32 InHeight)
{
	if (Texture)
	{
		Texture->RemoveFromRoot();
		Texture = nullptr;
	}

	Texture = UTexture2D::CreateTransient(InWidth, InHeight, PF_B8G8R8A8);
	Texture->NeverStream = true;
	Texture->SRGB = true;
	Texture->AddToRoot();
	Texture->UpdateResource();

	// Fill with opaque white to prevent screen tearing from uninitialized GPU
	// memory before the first async UpdateTextureRegions lands. Mouse pass-through
	// is unaffected: CPU mode uses HitTestAlpha (from CEF FrameData), not texture
	// pixel alpha. Before the first frame arrives, HitTestAlpha is empty so
	// ShouldMouseEventPassThrough returns false (no pass-through) regardless.
	{
		const int32 DataSize = InWidth * InHeight * 4;
		uint8* WhiteData = static_cast<uint8*>(FMemory::Malloc(DataSize));
		FMemory::Memset(WhiteData, 0xFF, DataSize);

		FUpdateTextureRegion2D* Region = new FUpdateTextureRegion2D(0, 0, 0, 0, InWidth, InHeight);
		Texture->UpdateTextureRegions(
			0, 1, Region,
			InWidth * 4, 4,
			WhiteData,
			[](uint8* SrcData, const FUpdateTextureRegion2D* Regions)
			{
				delete Regions;
				FMemory::Free(SrcData);
			});
	}

	TextureSize = FIntPoint(InWidth, InHeight);
	Brush.SetResourceObject(Texture);
	Brush.ImageSize = FVector2D(TextureSize);
}

void SWebNativeBrowser::UpdateDragTexture(TArray<uint8>&& PixelData, const FIntPoint& PixelSize)
{
	const int64 ExpectedBytes = static_cast<int64>(PixelSize.X) * static_cast<int64>(PixelSize.Y) * 4;
	if (PixelSize.X <= 0 || PixelSize.Y <= 0 || ExpectedBytes <= 0
		|| ExpectedBytes > FAMaxDragImageBytes || PixelData.Num() != ExpectedBytes)
	{
		ReleaseDragTexture();
		return;
	}

	ReleaseDragTexture();
	DragImageTexture = UTexture2D::CreateTransient(PixelSize.X, PixelSize.Y, PF_B8G8R8A8);
	if (!DragImageTexture || !DragImageTexture->GetPlatformData() || DragImageTexture->GetPlatformData()->Mips.Num() == 0)
	{
		ReleaseDragTexture();
		return;
	}

	DragImageTexture->NeverStream = true;
	DragImageTexture->SRGB = true;
	FTexture2DMipMap& Mip = DragImageTexture->GetPlatformData()->Mips[0];
	void* Destination = Mip.BulkData.Lock(LOCK_READ_WRITE);
	FMemory::Memcpy(Destination, PixelData.GetData(), PixelData.Num());
	Mip.BulkData.Unlock();
	DragImageTexture->AddToRoot();
	DragImageTexture->UpdateResource();

	DragImagePixelSize = PixelSize;
	DragImageBrush.SetResourceObject(DragImageTexture);
	DragImageBrush.ImageSize = FVector2D(PixelSize);
}

void SWebNativeBrowser::ReleaseDragTexture()
{
	bDragImageVisible = false;
	DragImageBrush.SetResourceObject(nullptr);
	DragImagePixelSize = FIntPoint::ZeroValue;
	if (DragImageTexture)
	{
		DragImageTexture->RemoveFromRoot();
		DragImageTexture = nullptr;
	}
}

TSharedPtr<FThreadSafeCounter, ESPMode::ThreadSafe> SWebNativeBrowser::AcquireCpuUploadBuffer(int32 Size, uint8*& OutData)
{
	for (int32 i = 0; i < CpuUploadPoolSize; ++i)
	{
		if (CpuUploadSlots[i].InUse->GetValue() == 0)
		{
			CpuUploadSlots[i].InUse->Set(1);
			WN_SETNUM_UNINITIALIZED_NO_SHRINK(CpuUploadSlots[i].Buffer, Size);
			OutData = CpuUploadSlots[i].Buffer.GetData();
			return CpuUploadSlots[i].InUse;
		}
	}
	// All pool slots are in-flight (rare with 60fps + 4 slots) – fall back to Malloc
	OutData = static_cast<uint8*>(FMemory::Malloc(Size));
	return nullptr;
}


void SWebNativeBrowser::UpdateTexture(TArray<uint8>&& FrameData, int32 InWidth, int32 InHeight, TArray<FIntRect>&& DirtyRects)
{
	if (FrameData.Num() != InWidth * InHeight * 4)
	{
		return;
	}

	bHasFirstFrame = true;

	const bool bNeedsFullUpload = !Texture || TextureSize.X != InWidth || TextureSize.Y != InHeight || DirtyRects.Num() == 0;
	if (!Texture || TextureSize.X != InWidth || TextureSize.Y != InHeight)
	{
		CreateTexture(InWidth, InHeight);
	}

	if (bEnableMouseTransparency)
	{
		StoreHitTestAlpha(FrameData, InWidth, InHeight, bNeedsFullUpload ? TArray<FIntRect>() : DirtyRects);
	}

	TArray<FIntRect> ValidDirtyRects;
	int64 DirtyArea = 0;
	if (!bNeedsFullUpload)
	{
		for (const FIntRect& DirtyRect : DirtyRects)
		{
			const int32 MinX = FMath::Clamp(DirtyRect.Min.X, 0, InWidth);
			const int32 MinY = FMath::Clamp(DirtyRect.Min.Y, 0, InHeight);
			const int32 MaxX = FMath::Clamp(DirtyRect.Max.X, 0, InWidth);
			const int32 MaxY = FMath::Clamp(DirtyRect.Max.Y, 0, InHeight);
			if (MaxX > MinX && MaxY > MinY)
			{
				const FIntRect ClampedRect(MinX, MinY, MaxX, MaxY);
				ValidDirtyRects.Add(ClampedRect);
				DirtyArea += static_cast<int64>(ClampedRect.Width()) * static_cast<int64>(ClampedRect.Height());
			}
		}
	}

	const double DirtyAreaRatio = static_cast<double>(DirtyArea) / static_cast<double>(FMath::Max(1, InWidth * InHeight));
	const bool bUseFullUpload = bNeedsFullUpload
		|| ValidDirtyRects.Num() == 0
		|| ValidDirtyRects.Num() > FAMaxPartialUploadRects
		|| DirtyAreaRatio > FAMaxPartialUploadAreaRatio;

	if (bUseFullUpload)
	{
		uint8* UploadData = nullptr;
		TSharedPtr<FThreadSafeCounter, ESPMode::ThreadSafe> InUseCounter = AcquireCpuUploadBuffer(FrameData.Num(), UploadData);
		FMemory::Memcpy(UploadData, FrameData.GetData(), FrameData.Num());

		FUpdateTextureRegion2D* Region = new FUpdateTextureRegion2D(0, 0, 0, 0, InWidth, InHeight);
		Texture->UpdateTextureRegions(
			0,
			1,
			Region,
			InWidth * 4,
			4,
			UploadData,
			[InUseCounter](uint8* SrcData, const FUpdateTextureRegion2D* Regions)
			{
				if (InUseCounter.IsValid())
				{
					InUseCounter->Decrement();
				}
				else
				{
					FMemory::Free(SrcData);
				}
				delete Regions;
			});
		return;
	}

	// Pooled path: allocate one contiguous buffer for all dirty rects.
	// Malloc fallback: each rect gets its own allocation (only when all 4 slots busy).
	int32 TotalUploadSize = 0;
	for (const FIntRect& DirtyRect : ValidDirtyRects)
	{
		TotalUploadSize += DirtyRect.Width() * DirtyRect.Height() * 4;
	}
	uint8* PoolBuffer = nullptr;
	TSharedPtr<FThreadSafeCounter, ESPMode::ThreadSafe> InUseCounter = AcquireCpuUploadBuffer(TotalUploadSize, PoolBuffer);
	const bool bIsPooled = InUseCounter.IsValid();

	if (!bIsPooled)
	{
		// Pool exhausted, the unused TotalUploadSize Malloc from AcquireCpuUploadBuffer
		// must be freed now – each rect will get its own independent Malloc below.
		FMemory::Free(PoolBuffer);
		PoolBuffer = nullptr;
	}

	if (bIsPooled && ValidDirtyRects.Num() > 1)
	{
		// Bump refcount: one Decrement per rect, slot freed when all N fire
		for (int32 i = 1; i < ValidDirtyRects.Num(); ++i)
		{
			InUseCounter->Increment();
		}
	}

	int32 UploadOffset = 0;
	for (const FIntRect& DirtyRect : ValidDirtyRects)
	{
		const int32 RectWidth = DirtyRect.Width();
		const int32 RectHeight = DirtyRect.Height();
		const int32 UploadPitch = RectWidth * 4;
		const int32 RectSize = UploadPitch * RectHeight;
		uint8* UploadData;
		if (bIsPooled)
		{
			UploadData = PoolBuffer + UploadOffset;
			UploadOffset += RectSize;
		}
		else
		{
			// Malloc fallback: each rect independently allocated & freed by cleanup lambda
			UploadData = static_cast<uint8*>(FMemory::Malloc(RectSize));
		}

		for (int32 Row = 0; Row < RectHeight; ++Row)
		{
			const uint8* SrcRow = FrameData.GetData() + (((DirtyRect.Min.Y + Row) * InWidth + DirtyRect.Min.X) * 4);
			uint8* DstRow = UploadData + Row * UploadPitch;
			FMemory::Memcpy(DstRow, SrcRow, UploadPitch);
		}

		FUpdateTextureRegion2D* Region = new FUpdateTextureRegion2D(
			DirtyRect.Min.X, DirtyRect.Min.Y, 0, 0, RectWidth, RectHeight);
		Texture->UpdateTextureRegions(
			0,
			1,
			Region,
			UploadPitch,
			4,
			UploadData,
			[InUseCounter](uint8* SrcData, const FUpdateTextureRegion2D* Regions)
			{
				if (InUseCounter.IsValid())
				{
					InUseCounter->Decrement();
				}
				else
				{
					FMemory::Free(SrcData);
				}
				delete Regions;
		});
	}
}

bool SWebNativeBrowser::CreateAcceleratedTexture(int32 InWidth, int32 InHeight)
{
	if (!RHIHelper || InWidth <= 0 || InHeight <= 0)
	{
		return false;
	}

	FScopeLock Lock(&AcceleratedTextureLock);
	if (AcceleratedTexture && AcceleratedTextureSize == FIntPoint(InWidth, InHeight))
	{
		return true;
	}

	UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: CreateAcceleratedTexture %dx%d (old=%dx%d)."),
		InWidth, InHeight,
		AcceleratedTextureSize.X, AcceleratedTextureSize.Y);

	// A stalled render/GPU queue must not turn repeated browser resizes into an
	// unbounded list of full-resolution textures. Normal debounced resizing stays
	// well below this limit; reaching it is treated as retirement back-pressure.
	static constexpr int32 MaxPendingRetiredTextures = 8;
	static constexpr uint64 MaxPendingRetiredTextureBytes = 512ull * 1024ull * 1024ull;
	uint64 PendingRetiredBytes = 0;
	for (const FPendingTextureDestruction& Pending : PendingTextureDestructions)
	{
		PendingRetiredBytes += Pending.EstimatedBytes;
	}
	const uint64 OldTextureBytes = AcceleratedTexture
		? static_cast<uint64>(FMath::Max(0, AcceleratedTextureSize.X))
			* static_cast<uint64>(FMath::Max(0, AcceleratedTextureSize.Y)) * 4ull
		: 0ull;
	const bool bWouldExceedRetirementBytes = OldTextureBytes > MaxPendingRetiredTextureBytes
		|| PendingRetiredBytes > MaxPendingRetiredTextureBytes - OldTextureBytes;
	if (AcceleratedTexture
		&& (PendingTextureDestructions.Num() >= MaxPendingRetiredTextures || bWouldExceedRetirementBytes))
	{
		if (!bLoggedTextureRetirementFailure)
		{
			bLoggedTextureRetirementFailure = true;
			UE_LOG(LogWebNative, Error,
				TEXT("WebNativeBrowser: accelerated texture retirement back-pressure (entries=%d/%d, pending=%.1f MiB, next=%.1f MiB); refusing another resize to prevent unbounded GPU memory growth."),
				PendingTextureDestructions.Num(),
				MaxPendingRetiredTextures,
				static_cast<double>(PendingRetiredBytes) / (1024.0 * 1024.0),
				static_cast<double>(OldTextureBytes) / (1024.0 * 1024.0));
		}
		return false;
	}

	FSlateTexture2DRHIRef* OldTexture = AcceleratedTexture;
	if (OldTexture)
	{
		// Slate can submit a cached draw element after the replacement itself.
		// Preserve the existing six-frame hand-off window, but do not release at
		// that point: insert a GPU fence only after the hand-off, and retire the
		// resource when that fence has actually signaled.
		FPendingTextureDestruction Pending;
		Pending.Texture = OldTexture;
		Pending.EstimatedBytes = OldTextureBytes;
		Pending.EarliestFenceFrame = GFrameCounter + 6;
		PendingTextureDestructions.Add(Pending);
	}

	AcceleratedTexture = RHIHelper->CreateTexture(FIntPoint(InWidth, InHeight));
	AcceleratedTextureSize = AcceleratedTexture ? FIntPoint(InWidth, InHeight) : FIntPoint::ZeroValue;
	bHasAcceleratedFrame = false;
	bAcceleratedFrameDirty = false;
	ResetHitTestAlphaCache();
	if (!AcceleratedTexture)
	{
		UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: failed to create accelerated texture %dx%d."), InWidth, InHeight);
	}
	else
	{
		UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: accelerated texture created %dx%d."), InWidth, InHeight);
	}

	// CRITICAL: Invalidate the widget paint cache so that Slate discards any
	// cached draw elements referencing the old (now-freed) D3D12 resource and
	// regenerates them with the new texture. Without this invalidation, Slate
	// may submit GPU commands that reference freed memory, causing a GPU
	// PageFault (observed on RTX 5080 with fast page navigation).
	Invalidate(EInvalidateWidgetReason::Paint);

	return AcceleratedTexture != nullptr;
}

void SWebNativeBrowser::ProcessPendingTextureDestructions()
{
	if (PendingTextureDestructions.Num() == 0 || !RHIHelper)
	{
		return;
	}

	FScopeLock Lock(&AcceleratedTextureLock);
	const uint64 CurrentFrame = GFrameCounter;
	const double CurrentSeconds = FPlatformTime::Seconds();
	static constexpr double RetirementFenceTimeoutSeconds = 5.0;
	for (int32 i = PendingTextureDestructions.Num() - 1; i >= 0; --i)
	{
		FPendingTextureDestruction& Pending = PendingTextureDestructions[i];
		if (!Pending.RetirementFence.IsValid())
		{
			if (CurrentFrame < Pending.EarliestFenceFrame)
			{
				continue;
			}

			Pending.RetirementFence = RHICreateGPUFence(TEXT("WebNativeBrowserTextureRetirement"));
			if (!Pending.RetirementFence.IsValid())
			{
				if (!bLoggedTextureRetirementFailure)
				{
					bLoggedTextureRetirementFailure = true;
					UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: unable to create a GPU fence; keeping the old accelerated texture alive."));
				}
				continue;
			}

			const FGPUFenceRHIRef FenceToWrite = Pending.RetirementFence;
			Pending.FenceSubmissionState = MakeShared<FPendingTextureDestruction::FFenceSubmissionState, ESPMode::ThreadSafe>();
			Pending.FenceQueuedSeconds = CurrentSeconds;
			const TSharedPtr<FPendingTextureDestruction::FFenceSubmissionState, ESPMode::ThreadSafe> SubmissionState = Pending.FenceSubmissionState;
			ENQUEUE_RENDER_COMMAND(FWebNativeBrowserWriteTextureRetirementFence)(
				[FenceToWrite, SubmissionState](FRHICommandListImmediate& RHICmdList)
				{
					RHICmdList.WriteGPUFence(FenceToWrite);
					SubmissionState->bWriteIssued.Store(true);
				});
			continue;
		}

		const bool bFenceWriteIssued = Pending.FenceSubmissionState.IsValid()
			&& Pending.FenceSubmissionState->bWriteIssued.Load();
		if (bFenceWriteIssued && Pending.RetirementFence->Poll())
		{
			FSlateTexture2DRHIRef* TexPtr = Pending.Texture;
			RHIHelper->ReleaseTexture(TexPtr);
			PendingTextureDestructions.RemoveAtSwap(i);
			continue;
		}

		if (Pending.FenceQueuedSeconds > 0.0
			&& CurrentSeconds - Pending.FenceQueuedSeconds >= RetirementFenceTimeoutSeconds)
		{
			if (!bLoggedTextureRetirementFailure)
			{
				bLoggedTextureRetirementFailure = true;
				UE_LOG(LogWebNative, Error,
					TEXT("WebNativeBrowser: accelerated texture retirement fence has not completed for %.1f seconds; preserving the texture and applying back-pressure."),
					CurrentSeconds - Pending.FenceQueuedSeconds);
			}
			// Do not switch to CPU from this condition: CPU fallback releases the
			// accelerated texture set, while this fence explicitly proves that at
			// least one old texture may still be in GPU use. Keep it alive and let
			// the queue cap reject further resizes instead.
		}
	}

	if (PendingTextureDestructions.Num() == 0)
	{
		bLoggedTextureRetirementFailure = false;
	}
}

void SWebNativeBrowser::ReleaseAcceleratedTexture()
{
	FScopeLock Lock(&AcceleratedTextureLock);

	// Teardown is the synchronous completion path: CloseBrowserInstance has
	// already detached the owner and waited out any in-flight CEF paint callback;
	// ReleaseTexture then drains UE render commands before releasing each RHI
	// resource. We never interpret an unsignaled retirement fence as completed
	// during normal operation.
	for (FPendingTextureDestruction& Pending : PendingTextureDestructions)
	{
		if (RHIHelper)
		{
			FSlateTexture2DRHIRef* TexPtr = Pending.Texture;
			RHIHelper->ReleaseTexture(TexPtr);
		}
	}
	PendingTextureDestructions.Reset();

	if (RHIHelper)
	{
		RHIHelper->ReleaseTexture(AcceleratedTexture);
	}
	else
	{
		AcceleratedTexture = nullptr;
	}

	AcceleratedTextureSize = FIntPoint::ZeroValue;
	bHasAcceleratedFrame = false;
	bAcceleratedFrameDirty = false;
	ResetHitTestAlphaCache();
}

#if PLATFORM_WINDOWS
bool SWebNativeBrowser::CopyAcceleratedFrame(void* SharedHandle, int32 InWidth, int32 InHeight, TArray<FIntRect>&& DirtyRects, bool& bOutRetryLater)
{
	bOutRetryLater = false;
	if (!SharedHandle || InWidth <= 0 || InHeight <= 0 || !RHIHelper)
	{
		static bool bLogged = false;
		if (!bLogged)
		{
			bLogged = true;
			UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: CopyAcceleratedFrame early-out: handle=%p %dx%d helper=%d"),
				SharedHandle, InWidth, InHeight, RHIHelper ? 1 : 0);
		}
		return false;
	}

	FScopeLock TextureGuard(&AcceleratedTextureLock);

	// Discard stale frames during resize.  When SetViewSize has already created
	// a texture matching ViewSize, CEF's rendering pipeline still sends old-size
	// frames for 1-3 frames due to pipeline lag.  Accepting them would flip
	// PendingAcceleratedTextureSize back to the old size, triggering redundant
	// texture rebuilds that cause GPU PageFaults on RTX 5080 / Blackwell.
	const FIntPoint IncomingSize(InWidth, InHeight);
	if (AcceleratedTexture && AcceleratedTextureSize == ViewSize && IncomingSize != ViewSize)
	{
		static bool bLoggedStaleDrop = false;
		if (!bLoggedStaleDrop)
		{
			bLoggedStaleDrop = true;
			UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: dropping stale frame %dx%d (texture=%dx%d matches ViewSize=%dx%d)"),
				InWidth, InHeight, AcceleratedTextureSize.X, AcceleratedTextureSize.Y, ViewSize.X, ViewSize.Y);
		}
		bOutRetryLater = true;
		return false;
	}

	if (!AcceleratedTexture || AcceleratedTextureSize != IncomingSize)
	{
		PendingAcceleratedTextureSize = FIntPoint(InWidth, InHeight);
		bOutRetryLater = true;
		static bool bLogged2 = false;
		if (!bLogged2)
		{
			bLogged2 = true;
			UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: CopyAcceleratedFrame texture not ready: %dx%d (current size=%dx%d), requested resize"),
				InWidth, InHeight, AcceleratedTextureSize.X, AcceleratedTextureSize.Y);
		}
		return false;
	}

	const ERHIInterfaceType RHIType = GDynamicRHI ? GDynamicRHI->GetInterfaceType() : ERHIInterfaceType::Hidden;
	const FIntRect FullFrameRect(0, 0, InWidth, InHeight);

	// CEF recycles the shared-texture kernel handle when OnAcceleratedPaint returns.
	// Duplicate it now on the CEF IPC thread so the copy below can safely use it.
	void* DuplicatedHandle = RHIHelper->DuplicateSharedHandle(SharedHandle);
	if (!DuplicatedHandle)
	{
		static bool bLogged = false;
		if (!bLogged)
		{
			bLogged = true;
			UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: DuplicateSharedHandle failed"));
		}
		return false;
	}

	// D3D11 uses the private-device bridge. D3D12 opens the duplicated CEF
	// resource and submits the copy through UE's RHI, preserving UE's resource
	// tracking and graphics-queue ordering.
	const bool bCopied = RHIHelper->CopySharedTextureSync(AcceleratedTexture, DuplicatedHandle, FullFrameRect);
	RHIHelper->CloseSharedHandle(DuplicatedHandle);

	if (!bCopied)
	{
		static int32 FailCount = 0;
		if ((++FailCount) % 60 == 1)
		{
			UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: CopyAcceleratedFrame CopySharedTextureSync FAILED, count=%d, RHI=%d, %dx%d"),
				FailCount, (int32)RHIType, InWidth, InHeight);
		}
		return false;
	}

	bHasAcceleratedFrame = true;
	bHasFirstFrame = true;
	bAcceleratedFrameDirty = true;
	InvalidateAcceleratedHitTestAlpha(DirtyRects, FIntPoint(InWidth, InHeight));
	return true;
}
#endif // PLATFORM_WINDOWS

#if PLATFORM_LINUX && WN_USE_VULKAN_DMABUF
bool SWebNativeBrowser::CopyAcceleratedFrame(const FWebNativeLinuxDmaBufFrame& Frame, int32 InWidth, int32 InHeight, TArray<FIntRect>&& DirtyRects, bool& bOutRetryLater)
{
	bOutRetryLater = false;
	if (Frame.Planes.IsEmpty() || InWidth <= 0 || InHeight <= 0 || !RHIHelper)
	{
		return false;
	}

	// Persistent texture pattern (mirrors Windows):
	//   1. Check if a persistent AcceleratedTexture exists and matches ContentSize.
	//   2. If not, set PendingAcceleratedTextureSize → Tick calls CreateAcceleratedTexture.
	//   3. If yes, call CopyDmaBufToTexture (mmap + RHIUpdateTexture2D).
	FIntPoint ContentSize(InWidth, InHeight);
	FScopeLock TextureGuard(&AcceleratedTextureLock);

	// Discard stale frames during resize (same rationale as Windows path).
	const FIntPoint IncomingSize(InWidth, InHeight);
	if (AcceleratedTexture && AcceleratedTextureSize == ViewSize && IncomingSize != ViewSize)
	{
		static bool bLoggedStaleDropLinux = false;
		if (!bLoggedStaleDropLinux)
		{
			bLoggedStaleDropLinux = true;
			UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: (Linux) dropping stale frame %dx%d (texture=%dx%d matches ViewSize=%dx%d)"),
				InWidth, InHeight, AcceleratedTextureSize.X, AcceleratedTextureSize.Y, ViewSize.X, ViewSize.Y);
		}
		bOutRetryLater = true;
		return false;
	}

	if (!AcceleratedTexture || AcceleratedTextureSize != ContentSize)
	{
		PendingAcceleratedTextureSize = ContentSize;
		bOutRetryLater = true;
		static bool bLoggedOnce = false;
		if (!bLoggedOnce)
		{
			bLoggedOnce = true;
			UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: CopyAcceleratedFrame (Vulkan DMA-BUF) texture not ready: %dx%d (current size=%dx%d), requesting resize."),
				InWidth, InHeight, AcceleratedTextureSize.X, AcceleratedTextureSize.Y);
		}
		return false;
	}

	// Plan D: upload DMA-BUF content into the persistent HOST_VISIBLE texture
	// via mmap + direct vkMapMemory memcpy. This bypasses UE's FStagingManager
	// entirely (no staging buffer pool growth / memory leak) and avoids any
	// external VkCommandBuffer submission (which caused Xid 13 on NVIDIA).
	if (!RHIHelper->UploadDmaBufToHostImage(Frame, AcceleratedTexture, ContentSize))
	{
		static int32 FailCount = 0;
		if ((++FailCount) % 60 == 1)
		{
			UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: CopyAcceleratedFrame UploadDmaBufToHostImage FAILED, count=%d, %dx%d"),
				FailCount, InWidth, InHeight);
		}
		return false;
	}

	bHasAcceleratedFrame = true;
	bHasFirstFrame = true;
	bAcceleratedFrameDirty = true;
	InvalidateAcceleratedHitTestAlpha(DirtyRects, ContentSize);
	return true;
}
#endif

void SWebNativeBrowser::ResetHitTestAlphaCache()
{
	FScopeLock Lock(&HitTestAlphaLock);
	ResetHitTestAlphaCacheLocked();
}

void SWebNativeBrowser::ResetHitTestAlphaCacheLocked()
{
	HitTestAlpha.Reset();
	HitTestAlphaSize = FIntPoint::ZeroValue;
	HitTestAlphaSourceSize = FIntPoint::ZeroValue;
	CachedHitTestAlphaBlockSize = 0;
	bHitTestAlphaUsesGpu = false;
	GpuAlphaTiles.Reset();
	PendingGpuAlphaTile = FPendingGpuAlphaTile();
	++GpuAlphaCacheEpoch;
	if (GpuAlphaCacheEpoch == 0)
	{
		++GpuAlphaCacheEpoch;
	}
	GpuAlphaUseSerial = 0;
	LastGpuAlphaReadbackAttemptSeconds = 0.0;
}

void SWebNativeBrowser::InvalidateAcceleratedHitTestAlpha(const TArray<FIntRect>& DirtyRects, const FIntPoint& SourceSize) const
{
	FScopeLock Lock(&HitTestAlphaLock);
	if (SourceSize.X <= 0 || SourceSize.Y <= 0)
	{
		return;
	}

	if (!bHitTestAlphaUsesGpu || HitTestAlphaSourceSize != SourceSize)
	{
		// CPU fallback can leave a full-resolution alpha allocation behind.
		// Entering the sparse GPU cache is a mode transition, so release it once.
		HitTestAlpha.Empty();
		HitTestAlphaSize = FIntPoint::ZeroValue;
		HitTestAlphaSourceSize = SourceSize;
		CachedHitTestAlphaBlockSize = FMath::Clamp(HitTestAlphaBlockSize, 1, 16);
		bHitTestAlphaUsesGpu = true;
		GpuAlphaTiles.Reset();
		PendingGpuAlphaTile = FPendingGpuAlphaTile();
		++GpuAlphaCacheEpoch;
		if (GpuAlphaCacheEpoch == 0)
		{
			++GpuAlphaCacheEpoch;
		}
		GpuAlphaUseSerial = 0;
		LastGpuAlphaReadbackAttemptSeconds = 0.0;
	}

	if (DirtyRects.Num() == 0)
	{
		GpuAlphaTiles.Reset();
		if (PendingGpuAlphaTile.bActive)
		{
			for (int32 Row = 0; Row < PendingGpuAlphaTile.ValidSize.Y; ++Row)
			{
				for (int32 Col = 0; Col < PendingGpuAlphaTile.ValidSize.X; ++Col)
				{
					const int32 PixelIndex = Row * GpuAlphaTileSide + Col;
					PendingGpuAlphaTile.InvalidMask[PixelIndex / 64] |= 1ull << (PixelIndex % 64);
				}
			}
		}
		return;
	}

	for (const FIntRect& DirtyRect : DirtyRects)
	{
		const FIntRect ExpandedDirty(
			FMath::Clamp(DirtyRect.Min.X - 1, 0, SourceSize.X),
			FMath::Clamp(DirtyRect.Min.Y - 1, 0, SourceSize.Y),
			FMath::Clamp(DirtyRect.Max.X + 1, 0, SourceSize.X),
			FMath::Clamp(DirtyRect.Max.Y + 1, 0, SourceSize.Y));
		if (ExpandedDirty.Width() <= 0 || ExpandedDirty.Height() <= 0)
		{
			continue;
		}

		for (int32 TileIndex = GpuAlphaTiles.Num() - 1; TileIndex >= 0; --TileIndex)
		{
			FGpuAlphaTile& Tile = GpuAlphaTiles[TileIndex];
			const FIntRect TileRect(Tile.Key.Origin, Tile.Key.Origin + Tile.ValidSize);
			if (!ExpandedDirty.Intersect(TileRect))
			{
				continue;
			}

			const int32 MinX = FMath::Max(ExpandedDirty.Min.X, TileRect.Min.X) - TileRect.Min.X;
			const int32 MinY = FMath::Max(ExpandedDirty.Min.Y, TileRect.Min.Y) - TileRect.Min.Y;
			const int32 MaxX = FMath::Min(ExpandedDirty.Max.X, TileRect.Max.X) - TileRect.Min.X;
			const int32 MaxY = FMath::Min(ExpandedDirty.Max.Y, TileRect.Max.Y) - TileRect.Min.Y;
			for (int32 Row = MinY; Row < MaxY; ++Row)
			{
				for (int32 Col = MinX; Col < MaxX; ++Col)
				{
					const int32 PixelIndex = Row * GpuAlphaTileSide + Col;
					Tile.ValidMask[PixelIndex / 64] &= ~(1ull << (PixelIndex % 64));
				}
			}

			bool bAnyValid = false;
			for (int32 WordIndex = 0; WordIndex < GpuAlphaTileMaskWordCount; ++WordIndex)
			{
				bAnyValid |= Tile.ValidMask[WordIndex] != 0;
			}
			if (!bAnyValid)
			{
				GpuAlphaTiles.RemoveAtSwap(TileIndex, 1, WN_ALLOW_NO_SHRINKING);
			}
		}

		if (PendingGpuAlphaTile.bActive)
		{
			const FIntRect PendingRect(
				PendingGpuAlphaTile.Key.Origin,
				PendingGpuAlphaTile.Key.Origin + PendingGpuAlphaTile.ValidSize);
			if (ExpandedDirty.Intersect(PendingRect))
			{
				const int32 MinX = FMath::Max(ExpandedDirty.Min.X, PendingRect.Min.X) - PendingRect.Min.X;
				const int32 MinY = FMath::Max(ExpandedDirty.Min.Y, PendingRect.Min.Y) - PendingRect.Min.Y;
				const int32 MaxX = FMath::Min(ExpandedDirty.Max.X, PendingRect.Max.X) - PendingRect.Min.X;
				const int32 MaxY = FMath::Min(ExpandedDirty.Max.Y, PendingRect.Max.Y) - PendingRect.Min.Y;
				for (int32 Row = MinY; Row < MaxY; ++Row)
				{
					for (int32 Col = MinX; Col < MaxX; ++Col)
					{
						const int32 PixelIndex = Row * GpuAlphaTileSide + Col;
						PendingGpuAlphaTile.InvalidMask[PixelIndex / 64] |= 1ull << (PixelIndex % 64);
					}
				}
			}
		}
	}
}

void SWebNativeBrowser::StoreHitTestAlpha(const TArray<uint8>& FrameData, int32 InWidth, int32 InHeight, const TArray<FIntRect>& DirtyRects)
{
	if (FrameData.Num() != InWidth * InHeight * 4)
	{
		return;
	}

	FScopeLock Lock(&HitTestAlphaLock);
	if (bHitTestAlphaUsesGpu || GpuAlphaTiles.Num() > 0 || PendingGpuAlphaTile.bActive)
	{
		GpuAlphaTiles.Reset();
		PendingGpuAlphaTile = FPendingGpuAlphaTile();
		++GpuAlphaCacheEpoch;
		if (GpuAlphaCacheEpoch == 0)
		{
			++GpuAlphaCacheEpoch;
		}
		GpuAlphaUseSerial = 0;
	}
	bHitTestAlphaUsesGpu = false;

	const int32 BlockSize = FMath::Clamp(HitTestAlphaBlockSize, 1, 16);
	const FIntPoint NewAlphaSize(
		FMath::DivideAndRoundUp(InWidth, BlockSize),
		FMath::DivideAndRoundUp(InHeight, BlockSize));

	const bool bFullRebuild = DirtyRects.Num() == 0
		|| HitTestAlphaSourceSize != FIntPoint(InWidth, InHeight)
		|| HitTestAlphaSize != NewAlphaSize
		|| CachedHitTestAlphaBlockSize != BlockSize
		|| HitTestAlpha.Num() != NewAlphaSize.X * NewAlphaSize.Y;

	if (bFullRebuild)
	{
		HitTestAlpha.SetNumZeroed(NewAlphaSize.X * NewAlphaSize.Y);
		HitTestAlphaSize = NewAlphaSize;
		HitTestAlphaSourceSize = FIntPoint(InWidth, InHeight);
		CachedHitTestAlphaBlockSize = BlockSize;
	}

	auto UpdateMaskRect = [this, &FrameData, InWidth, InHeight, BlockSize](const FIntRect& SourceRect)
	{
		const int32 MinX = FMath::Clamp(SourceRect.Min.X, 0, InWidth);
		const int32 MinY = FMath::Clamp(SourceRect.Min.Y, 0, InHeight);
		const int32 MaxX = FMath::Clamp(SourceRect.Max.X, 0, InWidth);
		const int32 MaxY = FMath::Clamp(SourceRect.Max.Y, 0, InHeight);
		if (MaxX <= MinX || MaxY <= MinY)
		{
			return;
		}

		const int32 MaskMinX = FMath::Clamp(MinX / BlockSize, 0, HitTestAlphaSize.X);
		const int32 MaskMinY = FMath::Clamp(MinY / BlockSize, 0, HitTestAlphaSize.Y);
		const int32 MaskMaxX = FMath::Clamp(FMath::DivideAndRoundUp(MaxX, BlockSize), 0, HitTestAlphaSize.X);
		const int32 MaskMaxY = FMath::Clamp(FMath::DivideAndRoundUp(MaxY, BlockSize), 0, HitTestAlphaSize.Y);

		for (int32 MaskY = MaskMinY; MaskY < MaskMaxY; ++MaskY)
		{
			for (int32 MaskX = MaskMinX; MaskX < MaskMaxX; ++MaskX)
			{
				const int32 SourceMinX = MaskX * BlockSize;
				const int32 SourceMinY = MaskY * BlockSize;
				const int32 SourceMaxX = FMath::Min(SourceMinX + BlockSize, InWidth);
				const int32 SourceMaxY = FMath::Min(SourceMinY + BlockSize, InHeight);

				uint8 MaxAlpha = 0;
				for (int32 SourceY = SourceMinY; SourceY < SourceMaxY; ++SourceY)
				{
					const uint8* Row = FrameData.GetData() + (SourceY * InWidth + SourceMinX) * 4 + 3;
					for (int32 SourceX = SourceMinX; SourceX < SourceMaxX; ++SourceX)
					{
						MaxAlpha = FMath::Max(MaxAlpha, *Row);
						Row += 4;
					}
				}

				HitTestAlpha[MaskY * HitTestAlphaSize.X + MaskX] = MaxAlpha;
			}
		}
	};

	if (bFullRebuild)
	{
		UpdateMaskRect(FIntRect(0, 0, InWidth, InHeight));
		return;
	}

	for (const FIntRect& DirtyRect : DirtyRects)
	{
		UpdateMaskRect(DirtyRect);
	}
}

void SWebNativeBrowser::ConsumeCompletedGpuAlphaTile(const FWebNativeAlphaTileResult& Result) const
{
	if (!Result.IsValid())
	{
		return;
	}

	FScopeLock Lock(&HitTestAlphaLock);
	if (!PendingGpuAlphaTile.bActive || PendingGpuAlphaTile.RequestId != Result.RequestId)
	{
		return;
	}

	const FPendingGpuAlphaTile CompletedRequest = PendingGpuAlphaTile;
	PendingGpuAlphaTile = FPendingGpuAlphaTile();
	if (!bHitTestAlphaUsesGpu
		|| CompletedRequest.Key.CacheEpoch != GpuAlphaCacheEpoch
		|| CompletedRequest.Key.SourceSize != HitTestAlphaSourceSize
		|| CompletedRequest.Key.Origin != Result.Origin
		|| CompletedRequest.ValidSize != Result.Size
		|| CompletedRequest.SourceTexture.GetReference() != Result.SourceTexture.GetReference())
	{
		return;
	}

	FGpuAlphaTile NewTile;
	NewTile.Key = CompletedRequest.Key;
	NewTile.ValidSize = Result.Size;
	FMemory::Memcpy(NewTile.Alpha, Result.Alpha, sizeof(NewTile.Alpha));

	bool bAnyValid = false;
	for (int32 Row = 0; Row < Result.Size.Y; ++Row)
	{
		for (int32 Col = 0; Col < Result.Size.X; ++Col)
		{
			const int32 PixelIndex = Row * GpuAlphaTileSide + Col;
			const uint64 PixelBit = 1ull << (PixelIndex % 64);
			const int32 WordIndex = PixelIndex / 64;
			if ((CompletedRequest.InvalidMask[WordIndex] & PixelBit) == 0)
			{
				NewTile.ValidMask[WordIndex] |= PixelBit;
				bAnyValid = true;
			}
		}
	}
	if (!bAnyValid)
	{
		return;
	}

	++GpuAlphaUseSerial;
	if (GpuAlphaUseSerial == 0)
	{
		++GpuAlphaUseSerial;
	}
	NewTile.LastUseSerial = GpuAlphaUseSerial;

	int32 TargetIndex = INDEX_NONE;
	for (int32 Index = 0; Index < GpuAlphaTiles.Num(); ++Index)
	{
		if (GpuAlphaTiles[Index].Key == NewTile.Key)
		{
			TargetIndex = Index;
			break;
		}
	}
	if (TargetIndex == INDEX_NONE && GpuAlphaTiles.Num() < GpuAlphaTileCapacity)
	{
		TargetIndex = GpuAlphaTiles.AddDefaulted();
	}
	if (TargetIndex == INDEX_NONE)
	{
		uint64 OldestUseSerial = MAX_uint64;
		for (int32 Index = 0; Index < GpuAlphaTiles.Num(); ++Index)
		{
			if (GpuAlphaTiles[Index].LastUseSerial < OldestUseSerial)
			{
				OldestUseSerial = GpuAlphaTiles[Index].LastUseSerial;
				TargetIndex = Index;
			}
		}
	}
	if (GpuAlphaTiles.IsValidIndex(TargetIndex))
	{
		GpuAlphaTiles[TargetIndex] = NewTile;
	}
}

bool SWebNativeBrowser::TryReadGpuAlphaCacheLocked(
	const FIntRect& QueryRect,
	uint8& OutAlpha,
	FIntPoint& OutMissingTileOrigin) const
{
	OutAlpha = 255;
	OutMissingTileOrigin = FIntPoint(-1, -1);
	if (!bHitTestAlphaUsesGpu
		|| HitTestAlphaSourceSize.X <= 0 || HitTestAlphaSourceSize.Y <= 0
		|| QueryRect.Min.X < 0 || QueryRect.Min.Y < 0
		|| QueryRect.Max.X > HitTestAlphaSourceSize.X
		|| QueryRect.Max.Y > HitTestAlphaSourceSize.Y
		|| QueryRect.Width() <= 0 || QueryRect.Height() <= 0)
	{
		return false;
	}

	++GpuAlphaUseSerial;
	if (GpuAlphaUseSerial == 0)
	{
		++GpuAlphaUseSerial;
	}
	const uint64 UseSerial = GpuAlphaUseSerial;
	uint8 MaxAlpha = 0;

	for (int32 Y = QueryRect.Min.Y; Y < QueryRect.Max.Y; ++Y)
	{
		for (int32 X = QueryRect.Min.X; X < QueryRect.Max.X; ++X)
		{
			const FIntPoint TileOrigin(
				(X / GpuAlphaTileSide) * GpuAlphaTileSide,
				(Y / GpuAlphaTileSide) * GpuAlphaTileSide);
			int32 TileIndex = INDEX_NONE;
			for (int32 Index = 0; Index < GpuAlphaTiles.Num(); ++Index)
			{
				const FGpuAlphaTile& Candidate = GpuAlphaTiles[Index];
				if (Candidate.Key.CacheEpoch == GpuAlphaCacheEpoch
					&& Candidate.Key.SourceSize == HitTestAlphaSourceSize
					&& Candidate.Key.Origin == TileOrigin)
				{
					TileIndex = Index;
					break;
				}
			}

			if (TileIndex == INDEX_NONE)
			{
				OutMissingTileOrigin = TileOrigin;
				return false;
			}

			FGpuAlphaTile& Tile = GpuAlphaTiles[TileIndex];
			const int32 LocalX = X - TileOrigin.X;
			const int32 LocalY = Y - TileOrigin.Y;
			if (LocalX < 0 || LocalY < 0 || LocalX >= Tile.ValidSize.X || LocalY >= Tile.ValidSize.Y)
			{
				OutMissingTileOrigin = TileOrigin;
				return false;
			}

			const int32 PixelIndex = LocalY * GpuAlphaTileSide + LocalX;
			const uint64 PixelBit = 1ull << (PixelIndex % 64);
			if ((Tile.ValidMask[PixelIndex / 64] & PixelBit) == 0)
			{
				OutMissingTileOrigin = TileOrigin;
				return false;
			}

			Tile.LastUseSerial = UseSerial;
			MaxAlpha = FMath::Max(MaxAlpha, Tile.Alpha[PixelIndex]);
		}
	}

	OutAlpha = MaxAlpha;
	return true;
}

bool SWebNativeBrowser::ReadAcceleratedHitTestAlpha(
	const FIntPoint& BrowserPoint,
	uint8& OutAlpha,
	bool bAllowReadbackRequest,
	bool bBlockingReadback) const
{
	OutAlpha = 255;
	if (bBrowserClosing.Load() || !RHIHelper || !bHasAcceleratedFrame)
	{
		return false;
	}

	auto MakeQueryRect = [this, &BrowserPoint](const FIntPoint& SourceSize)
	{
		const int32 BlockSize = FMath::Clamp(HitTestAlphaBlockSize, 1, 16);
		const int32 PointX = FMath::Clamp(BrowserPoint.X, 0, SourceSize.X - 1);
		const int32 PointY = FMath::Clamp(BrowserPoint.Y, 0, SourceSize.Y - 1);
		const FIntPoint QueryMin((PointX / BlockSize) * BlockSize, (PointY / BlockSize) * BlockSize);
		return FIntRect(
			QueryMin,
			FIntPoint(
				FMath::Min(QueryMin.X + BlockSize, SourceSize.X),
				FMath::Min(QueryMin.Y + BlockSize, SourceSize.Y)));
	};

	// Hover/move cache hits never touch the texture lock. Precise clicks first
	// serialize with a frame copy below so they cannot accept a cached pixel
	// from the previous frame while the new frame is being installed.
	if (!bBlockingReadback)
	{
		FScopeLock AlphaGuard(&HitTestAlphaLock);
		if (bHitTestAlphaUsesGpu && HitTestAlphaSourceSize.X > 0 && HitTestAlphaSourceSize.Y > 0)
		{
			FIntPoint MissingTileOrigin;
			if (TryReadGpuAlphaCacheLocked(
				MakeQueryRect(HitTestAlphaSourceSize), OutAlpha, MissingTileOrigin))
			{
				return true;
			}
		}
	}

	if (!bAllowReadbackRequest)
	{
		return false;
	}

	const double BlockingDeadlineSeconds = bBlockingReadback
		? FPlatformTime::Seconds() + 0.5
		: 0.0;
	bool bTextureLocked = AcceleratedTextureLock.TryLock();
	while (!bTextureLocked && bBlockingReadback
		&& FPlatformTime::Seconds() < BlockingDeadlineSeconds)
	{
		FPlatformProcess::SleepNoStats(0.0005f);
		bTextureLocked = AcceleratedTextureLock.TryLock();
	}
	if (!bTextureLocked)
	{
		return false;
	}

	const bool bReadSucceeded = [&]()
	{
		FSlateTexture2DRHIRef* TextureForRead = AcceleratedTexture;
		const FIntPoint SourceSize = AcceleratedTextureSize;
		if (!TextureForRead || SourceSize.X <= 0 || SourceSize.Y <= 0)
		{
			return false;
		}

		const FTextureRHIRef SourceTexture = TextureForRead->GetRHIRef();
		if (!SourceTexture.IsValid())
		{
			return false;
		}

		{
			FScopeLock AlphaGuard(&HitTestAlphaLock);
			if (!bHitTestAlphaUsesGpu || HitTestAlphaSourceSize != SourceSize)
			{
				// Release any dense CPU fallback mask when returning to sparse GPU tiles.
				HitTestAlpha.Empty();
				HitTestAlphaSize = FIntPoint::ZeroValue;
				HitTestAlphaSourceSize = SourceSize;
				CachedHitTestAlphaBlockSize = FMath::Clamp(HitTestAlphaBlockSize, 1, 16);
				bHitTestAlphaUsesGpu = true;
				GpuAlphaTiles.Reset();
				PendingGpuAlphaTile = FPendingGpuAlphaTile();
				++GpuAlphaCacheEpoch;
				if (GpuAlphaCacheEpoch == 0)
				{
					++GpuAlphaCacheEpoch;
				}
				GpuAlphaUseSerial = 0;
				LastGpuAlphaReadbackAttemptSeconds = 0.0;
			}
		}

		for (;;)
		{
			FWebNativeAlphaTileResult PolledResult;
			EWebNativeAlphaTilePollResult PollResult =
				RHIHelper->PollTextureAlphaTile(PolledResult);
			if (PollResult == EWebNativeAlphaTilePollResult::Ready)
			{
				ConsumeCompletedGpuAlphaTile(PolledResult);
			}
			else if (PollResult == EWebNativeAlphaTilePollResult::Idle)
			{
				FScopeLock AlphaGuard(&HitTestAlphaLock);
				if (PendingGpuAlphaTile.bActive)
				{
					PendingGpuAlphaTile = FPendingGpuAlphaTile();
				}
			}
			else if (PollResult == EWebNativeAlphaTilePollResult::Failed)
			{
				FScopeLock AlphaGuard(&HitTestAlphaLock);
				PendingGpuAlphaTile = FPendingGpuAlphaTile();
				return false;
			}
			else if (PollResult == EWebNativeAlphaTilePollResult::Pending && bBlockingReadback)
			{
				PollResult = RHIHelper->PollTextureAlphaTile(PolledResult, BlockingDeadlineSeconds);
				if (PollResult == EWebNativeAlphaTilePollResult::Ready)
				{
					ConsumeCompletedGpuAlphaTile(PolledResult);
				}
				else if (PollResult == EWebNativeAlphaTilePollResult::Failed)
				{
					FScopeLock AlphaGuard(&HitTestAlphaLock);
					PendingGpuAlphaTile = FPendingGpuAlphaTile();
					return false;
				}
			}

			FIntPoint MissingTileOrigin(-1, -1);
			uint64 RequestId = 0;
			uint64 RequestEpoch = 0;
			FIntPoint RequestSize = FIntPoint::ZeroValue;
			{
				FScopeLock AlphaGuard(&HitTestAlphaLock);
				if (!bHitTestAlphaUsesGpu || HitTestAlphaSourceSize != SourceSize)
				{
					return false;
				}

				if (TryReadGpuAlphaCacheLocked(
					MakeQueryRect(SourceSize), OutAlpha, MissingTileOrigin))
				{
					return true;
				}
				if (PendingGpuAlphaTile.bActive)
				{
					if (!bBlockingReadback || FPlatformTime::Seconds() >= BlockingDeadlineSeconds)
					{
						return false;
					}
					continue;
				}

#if !PLATFORM_LINUX
				if (!bBlockingReadback)
				{
					const double CurrentSeconds = FPlatformTime::Seconds();
					if (CurrentSeconds - LastGpuAlphaReadbackAttemptSeconds < (1.0 / 240.0))
					{
						return false;
					}
				}
#endif

				RequestId = NextGpuAlphaRequestId++;
				if (RequestId == 0)
				{
					RequestId = NextGpuAlphaRequestId++;
				}
				RequestEpoch = GpuAlphaCacheEpoch;
				RequestSize = FIntPoint(
					FMath::Min(GpuAlphaTileSide, SourceSize.X - MissingTileOrigin.X),
					FMath::Min(GpuAlphaTileSide, SourceSize.Y - MissingTileOrigin.Y));
			}

			FWebNativeAlphaTileResult ImmediateResult;
			const EWebNativeAlphaTileRequestResult RequestResult =
				RHIHelper->RequestTextureAlphaTile(
					TextureForRead, MissingTileOrigin, RequestId, ImmediateResult);
			if (RequestResult == EWebNativeAlphaTileRequestResult::Failed)
			{
				return false;
			}
			if (RequestResult == EWebNativeAlphaTileRequestResult::Busy)
			{
				if (!bBlockingReadback || FPlatformTime::Seconds() >= BlockingDeadlineSeconds)
				{
					return false;
				}
				continue;
			}

			{
				FScopeLock AlphaGuard(&HitTestAlphaLock);
				if (!bHitTestAlphaUsesGpu
					|| GpuAlphaCacheEpoch != RequestEpoch
					|| HitTestAlphaSourceSize != SourceSize)
				{
					return false;
				}

				PendingGpuAlphaTile = FPendingGpuAlphaTile();
				PendingGpuAlphaTile.bActive = true;
				PendingGpuAlphaTile.RequestId = RequestId;
				PendingGpuAlphaTile.Key.CacheEpoch = RequestEpoch;
				PendingGpuAlphaTile.Key.SourceSize = SourceSize;
				PendingGpuAlphaTile.Key.Origin = MissingTileOrigin;
				PendingGpuAlphaTile.ValidSize = RequestSize;
				PendingGpuAlphaTile.SourceTexture = SourceTexture;
#if !PLATFORM_LINUX
				if (!bBlockingReadback)
				{
					LastGpuAlphaReadbackAttemptSeconds = FPlatformTime::Seconds();
				}
#endif
			}

			if (RequestResult == EWebNativeAlphaTileRequestResult::Completed)
			{
				ConsumeCompletedGpuAlphaTile(ImmediateResult);
				continue;
			}

			if (!bBlockingReadback)
			{
				return false;
			}

			PollResult = RHIHelper->PollTextureAlphaTile(PolledResult, BlockingDeadlineSeconds);
			if (PollResult == EWebNativeAlphaTilePollResult::Ready)
			{
				ConsumeCompletedGpuAlphaTile(PolledResult);
				continue;
			}

			if (PollResult != EWebNativeAlphaTilePollResult::Pending)
			{
				FScopeLock AlphaGuard(&HitTestAlphaLock);
				PendingGpuAlphaTile = FPendingGpuAlphaTile();
			}
			return false;
		}
	}();

	AcceleratedTextureLock.Unlock();
	return bReadSucceeded;
}

bool SWebNativeBrowser::ShouldMouseEventPassThrough(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent, bool bRequireAccurateAlpha) const
{
	return ShouldMousePositionPassThrough(MyGeometry, MouseEvent.GetScreenSpacePosition(), bRequireAccurateAlpha);
}

bool SWebNativeBrowser::ShouldMousePositionPassThrough(
	const FGeometry& MyGeometry,
	const FVector2D& ScreenPosition,
	bool bRequireAccurateAlpha) const
{
	if (bUse3DWidgetComponentMode)
	{
		// 3D UWidgetComponent: scene-level hit testing is already handled by
		// the engine's FWidget3DHitTester, and alpha pass-through is a
		// 2D-fullscreen overlay feature. Skipping it avoids the blocking GPU
		// alpha readback (up to 0.5s) on every 3D click and prevents clicks
		// being misrouted to the game viewport with virtual coordinates.
		return false;
	}

	if (!bEnableMouseTransparency || HasMouseCapture())
	{
		return false;
	}

	const FIntPoint BrowserPoint = GetBrowserPoint(MyGeometry, ScreenPosition);
	uint8 AcceleratedAlpha = 255;
	// Hover/move misses start a bounded non-blocking tile prefetch immediately;
	// accurate button/touch events use the same request with a shared deadline.
	if (ReadAcceleratedHitTestAlpha(BrowserPoint, AcceleratedAlpha, true, bRequireAccurateAlpha))
	{
		return AcceleratedAlpha <= MouseTransparencyAlphaThreshold;
	}

	FScopeLock Lock(&HitTestAlphaLock);
	if (bHitTestAlphaUsesGpu)
	{
		// Unknown accelerated pixels are deliberately opaque/conservative. The
		// non-blocking hover prefetch will populate an exact tile on a later tick.
		return false;
	}

	if (HitTestAlpha.Num() == 0 || HitTestAlphaSize.X <= 0 || HitTestAlphaSize.Y <= 0)
	{
		return false;
	}

	const int32 BlockSize = FMath::Max(1, CachedHitTestAlphaBlockSize);
	const int32 X = FMath::Clamp(BrowserPoint.X / BlockSize, 0, HitTestAlphaSize.X - 1);
	const int32 Y = FMath::Clamp(BrowserPoint.Y / BlockSize, 0, HitTestAlphaSize.Y - 1);
	const uint8 Alpha = HitTestAlpha[Y * HitTestAlphaSize.X + X];
	return Alpha <= MouseTransparencyAlphaThreshold;
}

FIntPoint SWebNativeBrowser::GetBrowserPoint(const FGeometry& MyGeometry, const FVector2D& ScreenPosition) const
{
	const FVector2D Local = MyGeometry.AbsoluteToLocal(ScreenPosition);
	const FVector2D LocalSize = MyGeometry.GetLocalSize();
	const float ScaleX = LocalSize.X > 0.0f ? static_cast<float>(ViewSize.X) / LocalSize.X : 1.0f;
	const float ScaleY = LocalSize.Y > 0.0f ? static_cast<float>(ViewSize.Y) / LocalSize.Y : 1.0f;

	return FIntPoint(
		FMath::Clamp(FMath::RoundToInt(Local.X * ScaleX), 0, FMath::Max(0, ViewSize.X - 1)),
		FMath::Clamp(FMath::RoundToInt(Local.Y * ScaleY), 0, FMath::Max(0, ViewSize.Y - 1)));
}

void SWebNativeBrowser::SendMouseMove(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent, bool bLeaving)
{
#if WITH_WN
	if (Impl)
	{
		Impl->SendMouseMove(GetBrowserPoint(MyGeometry, MouseEvent.GetScreenSpacePosition()), GetMouseModifiers(MouseEvent), bLeaving);
	}
#endif
}

void SWebNativeBrowser::SendMouseClick(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent, bool bMouseUp, int32 ClickCount)
{
#if WITH_WN
	if (Impl)
	{
		const FIntPoint Pt = GetBrowserPoint(MyGeometry, MouseEvent.GetScreenSpacePosition());
		UE_LOG(LogWebNative, Verbose, TEXT("WebNativeBrowser: SendMouseClick forwarding pos=(%d,%d) btn=%s up=%d click=%d"),
			Pt.X, Pt.Y, *MouseEvent.GetEffectingButton().ToString(), bMouseUp ? 1 : 0, ClickCount);
		Impl->SendMouseClick(Pt, MouseEvent.GetEffectingButton(), GetMouseModifiers(MouseEvent), bMouseUp, ClickCount);
	}
	else
	{
		UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: SendMouseClick SKIPPED (Impl==null)"));
	}
#else
	UE_LOG(LogWebNative, Warning, TEXT("WebNativeBrowser: SendMouseClick SKIPPED (WITH_WN=0)"));
#endif
}

FReply SWebNativeBrowser::MakeInputHandledReply()
{
	// Return Handled without CaptureMouse.
	// CaptureMouse implicitly SetUserFocus on the webview via bLockMouseToWidget,
	// which blocks subsequent pass-through clicks from reaching the pre-processor.
	// The first opaque click goes through normal Slate routing (no capture needed),
	// and subsequent opaque clicks are handled by the pre-processor.
	return FReply::Handled();
}
