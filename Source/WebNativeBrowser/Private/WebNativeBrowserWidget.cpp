// Copyright (c) 2026 StarTechnology. All rights reserved.

#include "WebNativeBrowserWidget.h"

#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "IWebNativeBrowserCore.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/Paths.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonWriter.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SViewport.h"

UWebNativeBrowserWidget::UWebNativeBrowserWidget(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	SetVisibility(ESlateVisibility::Visible);
}

void UWebNativeBrowserWidget::LoadURL(const FString& URL)
{
	InitialURL = URL;
	LastAppliedInitialURL = URL;
	if (WebView.IsValid())
	{
		WebView->LoadURL(URL);
	}
}

void UWebNativeBrowserWidget::GoBack()
{
	if (WebView.IsValid())
	{
		WebView->GoBack();
	}
}

void UWebNativeBrowserWidget::GoForward()
{
	if (WebView.IsValid())
	{
		WebView->GoForward();
	}
}

void UWebNativeBrowserWidget::Reload(bool bIgnoreCache)
{
	if (WebView.IsValid())
	{
		WebView->Reload(bIgnoreCache);
	}
}

void UWebNativeBrowserWidget::ExecuteJavaScript(const FString& Script)
{
	if (WebView.IsValid())
	{
		WebView->ExecuteJavaScript(Script);
	}
}

void UWebNativeBrowserWidget::PasteText(const FString& Text)
{
	if (Text.IsEmpty() || !WebView.IsValid())
	{
		return;
	}

	// 1) 构造 JSON 对象 {"t":"..."}
	//    等价于蓝图：CreateEmptyJsonObject -> SetJsonStringField("t", Text) -> JsonObjectToString
	FString Json;
	{
		const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
			TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Json);
		Writer->WriteObjectStart();
		Writer->WriteIdentifierPrefix(TEXT("t"));
		Writer->WriteValue(Text);
		Writer->WriteObjectEnd();
		Writer->Close();

		Json = Json.Replace(TEXT("\u2028"), TEXT("\\u2028"));
		Json = Json.Replace(TEXT("\u2029"), TEXT("\\u2029"));
	}

	// 2) 固定模板，@@ 替换为上面的 JSON（等价于蓝图 Replace("@@", JsonString)）
	//    取值用鸭子类型 'value' in el：标准 input/textarea、iframe、Shadow DOM、
	//    框架包装的自定义输入控件都能命中；instanceof 判断在跨 realm 时会静默失配。
	FString Script = TEXT(
		"(function(){var o=@@,t=o&&o.t;if(typeof t!=='string'||!t)return;try{"
		"var el=document.activeElement;"
		"while(el&&el.contentDocument&&el.contentDocument.activeElement&&el!==el.contentDocument.activeElement)"
		"el=el.contentDocument.activeElement;"
		"if(!el)return;"
		"var d=el.ownerDocument||document;"
		"if(el.isContentEditable){d.execCommand('insertText',false,t);return}"
		"if('value' in el){var s=el.selectionStart==null?el.value.length:el.selectionStart,"
		"e=el.selectionEnd==null?s:el.selectionEnd;"
		"el.value=el.value.slice(0,s)+t+el.value.slice(e);"
		"el.selectionStart=el.selectionEnd=s+t.length;"
		"el.dispatchEvent(new Event('input',{bubbles:true}));"
		"el.dispatchEvent(new Event('change',{bubbles:true}))}"
		"}catch(err){console.error('pasteText failed',err)}})();");
	Script = Script.Replace(TEXT("@@"), *Json);

	// 3) 执行
	WebView->ExecuteJavaScript(Script);
}


void UWebNativeBrowserWidget::SendMessageToJavaScript(const FString& FunctionName, const FString& MessageBody)
{
	if (WebView.IsValid())
	{
		WebView->SendMessageToJavaScript(FunctionName, MessageBody);
	}
}

void UWebNativeBrowserWidget::SendMessageToJS(const FString& FunctionName, const FString& MessageBody)
{
	SendMessageToJavaScript(FunctionName, MessageBody);
}

void UWebNativeBrowserWidget::FlushMessagesToJS()
{
	if (WebView.IsValid())
	{
		WebView->FlushMessagesToJS();
	}
}

void UWebNativeBrowserWidget::SetFocusToGameViewport()
{
	// 将焦点切回UE游戏场景前, 先给CEF注入清理事件清空网页按键状态
	if (WebView.IsValid())
	{
		// 与 GResetInputJS 保持一致: 直接调clearAllInputState + dispatch blur/focusout
		WebView->ExecuteJavaScript(TEXT(
			"if(window.clearAllInputState)window.clearAllInputState();"
			"window.dispatchEvent(new Event('blur'));"
			"document.dispatchEvent(new Event('focusout'));"
		));
	}

	if (FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().ReleaseAllPointerCapture();
		FSlateApplication::Get().SetAllUserFocusToGameViewport(EFocusCause::SetDirectly);
	}
}

void UWebNativeBrowserWidget::ShowDevTools()
{
	if (WebView.IsValid())
	{
		WebView->ShowDevTools();
	}
}

void UWebNativeBrowserWidget::CloseDevTools()
{
	if (WebView.IsValid())
	{
		WebView->CloseDevTools();
	}
}

void UWebNativeBrowserWidget::ToggleDevTools()
{
	if (WebView.IsValid())
	{
		WebView->ToggleDevTools();
	}
}

void UWebNativeBrowserWidget::SetViewResolution(FIntPoint NewSize)
{
	ViewSize.X = FMath::Max(1, NewSize.X);
	ViewSize.Y = FMath::Max(1, NewSize.Y);
	if (WebView.IsValid())
	{
		WebView->SetViewSize(ViewSize);
	}
}

void UWebNativeBrowserWidget::SetAutoResizeToWidget(bool bEnabled)
{
	bAutoResizeToWidget = bEnabled;
	if (WebView.IsValid())
	{
		WebView->SetAutoResizeToWidget(bAutoResizeToWidget);
	}
}

void UWebNativeBrowserWidget::SetForwardUEKeyEvents(bool bEnabled)
{
	bForwardUEKeyEvents = bEnabled;
	if (WebView.IsValid())
	{
		WebView->SetForwardUEKeyEvents(bEnabled);
	}
}

void UWebNativeBrowserWidget::SetUse3DWidgetComponentMode(bool bEnabled)
{
	bUse3DWidgetComponentMode = bEnabled;
	if (WebView.IsValid())
	{
		WebView->SetUse3DWidgetComponentMode(bEnabled);
	}
}

void UWebNativeBrowserWidget::SetTransparentScenePrimitiveEventsEnabled(bool bEnabled)
{
	bEnableTransparentScenePrimitiveEvents = bEnabled;
	if (WebView.IsValid())
	{
		WebView->SetTransparentScenePrimitiveEvents(bEnabled, GetOwningPlayer());
	}
}

bool UWebNativeBrowserWidget::GetRawPlatformCursorPos(FVector2D& OutScreenPos) const
{
	// Slate 层直接读取平台光标,绕过 CEF 事件管道
	if (FSlateApplication::IsInitialized())
	{
		OutScreenPos = FSlateApplication::Get().GetCursorPos();
		return true;
	}
	return false;
}

bool UWebNativeBrowserWidget::DeprojectCursorToWorld(FVector2D ScreenPos, FVector& OutWorldPos, FVector& OutWorldDir) const
{
	APlayerController* PC = GetOwningPlayer();
	if (!PC)
	{
		return false;
	}

	// 屏幕绝对坐标 → 视口相对坐标（修复 PIE/窗口模式偏移）
	UGameViewportClient* VP = GetWorld()->GetGameViewport();
	if (VP)
	{
		TSharedPtr<SViewport> VPWidget = VP->GetGameViewportWidget();
		if (VPWidget.IsValid())
		{
			const FVector2D ViewportScreenPos = VPWidget->GetCachedGeometry().GetAbsolutePosition();
			ScreenPos -= ViewportScreenPos;
		}
	}

	return UGameplayStatics::DeprojectScreenToWorld(PC, ScreenPos, OutWorldPos, OutWorldDir);
}

FIntPoint UWebNativeBrowserWidget::GetViewSize() const
{
	return ViewSize;
}

void UWebNativeBrowserWidget::SynchronizeProperties()
{
	Super::SynchronizeProperties();

	// Keep a local strong reference because applying the bridge setting may
	// synchronously dispatch balanced gameplay callbacks. A Blueprint callback
	// is allowed to remove this UWidget and clear the member WebView.
	TSharedPtr<IWebNativeBrowserView> View = WebView;
	if (View.IsValid())
	{
		const FWebNativeBrowserRuntimeOptions& RuntimeOptions = IWebNativeBrowserCoreModule::Get().GetRuntimeOptions();

		if (InitialURL != LastAppliedInitialURL)
		{
			LastAppliedInitialURL = InitialURL;
			View->LoadURL(InitialURL);
		}

		if (!bAutoResizeToWidget)
		{
			View->SetViewSize(ViewSize);
		}
		// CEF 的 GPU 渲染能力与"是否用共享纹理交付"解耦：
	//   shared_texture=1 → CEF GPU 渲染 + dma-buf 共享纹理交付（零 CPU 回读）
	//   shared_texture=0 + gpu_raster=1 → CEF 仍然 GPU 渲染，但走 CPU 位图交付
	// 之前把两者绑在一起，导致 N 卡（shared_texture 被强制为 0）上 CEF 完全退化为
	// 软件渲染，Game 线程被整帧软光栅打满（4090 上实测仅 ~35fps、单线程 94.6%）。
	const bool bCefGpuRendering = !RuntimeOptions.bOffGpu
		&& (RuntimeOptions.bSharedTexture || RuntimeOptions.bGpuRaster);
	View->SetRenderOptions(bUseGpuAcceleratedRendering && bCefGpuRendering, bAllowCpuRenderFallback);
		View->SetAcceptsInput(bAcceptsInput);
		if (WebView != View)
		{
			return;
		}
		View->SetAutoFocusOnMouseDown(bAutoFocusOnMouseDown);
		View->SetUse3DWidgetComponentMode(bUse3DWidgetComponentMode);
		if (WebView != View)
		{
			return;
		}
		View->SetTransparentScenePrimitiveEvents(bEnableTransparentScenePrimitiveEvents, GetOwningPlayer());
		if (WebView != View)
		{
			return;
		}
		View->SetMouseTransparency(bEnableMouseTransparency, MouseTransparencyAlphaThreshold, MouseTransparencyMaskBlockSize);
		if (WebView != View)
		{
			return;
		}
		View->SetAutoResizeToWidget(bAutoResizeToWidget);
		View->SetMessageDispatchBudgetPerFrame(MessageDispatchBudgetPerFrame);
		View->SetForwardUEKeyEvents(bForwardUEKeyEvents);
		View->SetOnMessage(BIND_UOBJECT_DELEGATE(FWebNativeBrowserNativeMessageDelegate, HandleSlateMessage));
		View->SetOnLoadStateChanged(BIND_UOBJECT_DELEGATE(FWebNativeBrowserLoadStateDelegate, HandleSlateLoadStateChanged));
		View->SetOnUrlChanged(BIND_UOBJECT_DELEGATE(FWebNativeBrowserUrlChangedDelegate, HandleSlateUrlChanged));
		View->SetOnBeforePopup(BIND_UOBJECT_DELEGATE(FWebNativeBrowserBeforePopupDelegate, HandleSlateBeforePopup));
		View->SetOnLoadEnd(BIND_UOBJECT_DELEGATE(FWebNativeBrowserLoadEndDelegate, HandleSlateLoadEnd));
	}
}

TSharedRef<SWidget> UWebNativeBrowserWidget::RebuildWidget()
{
	LastAppliedInitialURL = InitialURL;

	if (IsDesignTime())
	{
		return SNew(SBox)
			.WidthOverride(ViewSize.X)
			.HeightOverride(ViewSize.Y);
	}

	IWebNativeBrowserCoreModule& CoreModule = IWebNativeBrowserCoreModule::Get();
	const FWebNativeBrowserRuntimeOptions& RuntimeOptions = CoreModule.GetRuntimeOptions();

	FWebNativeBrowserViewArgs Args;
	Args.InitialURL = InitialURL;
	Args.ViewSize = ViewSize;
	Args.FrameRate = FrameRate;
	Args.bUseGpuAcceleratedRendering = bUseGpuAcceleratedRendering && !RuntimeOptions.bOffGpu
		&& (RuntimeOptions.bSharedTexture || RuntimeOptions.bGpuRaster);
	Args.bAllowCpuRenderFallback = bAllowCpuRenderFallback;
	Args.bShowCefPerformanceMonitor = RuntimeOptions.bShowCefPerformanceMonitor;
	Args.bShowDownloadNotification = RuntimeOptions.bShowDownloadNotification;
	Args.bAcceptsInput = bAcceptsInput;
	Args.bAutoFocusOnMouseDown = bAutoFocusOnMouseDown;
	Args.bUse3DWidgetComponentMode = bUse3DWidgetComponentMode;
	Args.bEnableMouseTransparency = bEnableMouseTransparency;
	Args.MouseTransparencyAlphaThreshold = MouseTransparencyAlphaThreshold;
	Args.MouseTransparencyMaskBlockSize = MouseTransparencyMaskBlockSize;
	Args.bAutoResizeToWidget = bAutoResizeToWidget;
	Args.bKeyboardF5 = RuntimeOptions.bKeyboardF5;
	Args.bCtrlScale = RuntimeOptions.bCtrlScale;
	Args.MessageDispatchBudgetPerFrame = MessageDispatchBudgetPerFrame;
	Args.OnMessage = BIND_UOBJECT_DELEGATE(FWebNativeBrowserNativeMessageDelegate, HandleSlateMessage);
	Args.OnLoadStateChanged = BIND_UOBJECT_DELEGATE(FWebNativeBrowserLoadStateDelegate, HandleSlateLoadStateChanged);
	Args.OnUrlChanged = BIND_UOBJECT_DELEGATE(FWebNativeBrowserUrlChangedDelegate, HandleSlateUrlChanged);
	Args.OnBeforePopup = BIND_UOBJECT_DELEGATE(FWebNativeBrowserBeforePopupDelegate, HandleSlateBeforePopup);
	Args.OnLoadEnd = BIND_UOBJECT_DELEGATE(FWebNativeBrowserLoadEndDelegate, HandleSlateLoadEnd);

	WebView = CoreModule.CreateBrowserView(Args);
	WebView->SetTransparentScenePrimitiveEvents(bEnableTransparentScenePrimitiveEvents, GetOwningPlayer());
	return WebView->GetSlateWidget();
}

void UWebNativeBrowserWidget::ReleaseSlateResources(bool bReleaseChildren)
{
	Super::ReleaseSlateResources(bReleaseChildren);

	TSharedPtr<IWebNativeBrowserView> View = WebView;
	WebView.Reset();
	if (View.IsValid())
	{
		View->SetTransparentScenePrimitiveEvents(false, nullptr);
		View->CloseBrowser();
	}
}

#if WITH_EDITOR
const FText UWebNativeBrowserWidget::GetPaletteCategory()
{
	return FText::FromString(TEXT("Web View"));
}
#endif

void UWebNativeBrowserWidget::HandleSlateMessage(const FString& FunctionName, const FString& MessageBody)
{
	OnMessageReceived.Broadcast(FunctionName, MessageBody);
}

void UWebNativeBrowserWidget::HandleSlateLoadStateChanged(bool bIsLoading, bool bCanGoBack, bool bCanGoForward)
{
	OnLoadStateChanged.Broadcast(bIsLoading, bCanGoBack, bCanGoForward);
}

void UWebNativeBrowserWidget::HandleSlateUrlChanged(const FString& URL)
{
	OnUrlChanged.Broadcast(URL);
}

void UWebNativeBrowserWidget::HandleSlateBeforePopup(const FString& TargetURL, const FString& TargetFrameName)
{
	OnBeforePopup.Broadcast(TargetURL, TargetFrameName);
}

void UWebNativeBrowserWidget::HandleSlateLoadEnd(const FString& URL, int32 HttpStatusCode)
{
	OnLoadEnd.Broadcast(URL, HttpStatusCode);
}
