// Copyright (c) 2026 StarTechnology. All rights reserved.
//
// 渲染进程处理器（闭源实现）—— 从 UE 侧 WebNativeBrowserCoreModule.cpp 迁移。
// 职责：
//  1. 向页面注入 WebNativeNativeFlush V8 函数与 window.WebNative JS 桥
//  2. JS -> UE：V8 flush 处理器构建共享内存批量消息（多进程）或
//     直接路由到对应 BrowserEngine（Linux --single-process，Mojo IPC 不可用）
//  3. UE -> JS：渲染端接收 WN::UE_TO_JS / WN::UE_TO_JS_BATCH 并分块分发

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "WNBRenderer.h"

#include "wnb_browser.h"
#include "wnb_engine_cef.h"

#include "include/cef_browser.h"
#include "include/cef_frame.h"
#include "include/cef_process_message.h"
#include "include/cef_shared_process_message_builder.h"
#include "include/cef_v8.h"
#include "include/cef_values.h"

#include <algorithm>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace wnb
{

namespace
{

// 单进程模式标记（Linux --single-process，由 UE 层在 CEF 初始化前设置）
std::mutex g_SingleProcessLock;
bool g_SingleProcess = false;

// ---- JS 桥（window.WebNative：on/off/send/__receive/__receiveBatch）----
// 与 UE 侧 WebNativeBrowserCoreModule.cpp / WebNativeBrowserHelper.cpp 版本一致。
constexpr char kWNBridgeScript[] = R"JS(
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
  let listenerVersion = 0;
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
    const callbacks = listeners[name] ? listeners[name].slice() : [];
    for (const callback of callbacks) {
      try {
        callback(raw);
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
      listenerVersion++;
    },
    off(functionName, callback) {
      const name = String(functionName || '');
      if (!listeners[name]) {
        return;
      }
      const updated = listeners[name].filter((entry) => entry !== callback);
      if (updated.length !== listeners[name].length) {
        listeners[name] = updated;
        listenerVersion++;
      }
    },
    send(functionName, messageBody) {
      const name = String(functionName || '');
      let body;
      if (messageBody == null) {
        body = '';
      } else if (typeof messageBody === 'object') {
        try {
          const serialized = JSON.stringify(messageBody);
          if (serialized === undefined) {
            console.error('[WebNative] send: JSON.stringify returned undefined for', functionName);
            return false;
          }
          body = serialized;
        } catch (error) {
          console.error('[WebNative] send: JSON.stringify failed for', functionName, error);
          return false;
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
      return true;
    },
    __receive(payload) {
      payload = payload || {};
      const functionName = payload.functionName || payload.name || '';
      const messageBody = payload.messageBody == null
        ? (payload.body == null ? '' : payload.body)
        : payload.messageBody;
      emit(functionName, messageBody);
    },
    __receiveBatch(messages) {
      if (!Array.isArray(messages)) return;
      let lastName = '';
      let lastCallbacks = null;
      let lastListenerVersion = -1;

      for (let i = 0; i < messages.length; i++) {
        const pair = messages[i];
        if (!pair) continue;
        const name = String(pair[0] || '');
        const raw = pair[1] == null ? '' : String(pair[1]);
        let cbs;
        if (name === lastName && listenerVersion === lastListenerVersion) {
          cbs = lastCallbacks;
        } else {
          cbs = listeners[name];
          lastName = name;
          lastCallbacks = cbs || null;
          lastListenerVersion = listenerVersion;
        }
        if (!cbs || cbs.length === 0) continue;

        if (cbs.length === 1) {
          try { cbs[0](raw); } catch (error) { console.error(error); }
        } else {
          const callbacks = cbs.slice();
          for (let j = 0; j < callbacks.length; j++) {
            try { callbacks[j](raw); } catch (error) { console.error(error); }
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
        Object.defineProperty(window, 'prompt', { value: function(message, defaultValue, callback) { createModal(escapeHtml(message), '<input type="text" id="__wnPromptInput" style="width:100%;margin-top:16px;padding:10px 12px;background:#f1f3f4;border:1px solid #dadce0;border-radius:4px;color:#202124;font-size:14px;outline:none;font-family:inherit;" value="' + escapeHtml(defaultValue || '') + '" />', [{ text: 'OK', style: btnPrimary, onClick: () => { const input = document.getElementById('__wnPromptInput'); if (callback) callback(input ? input.value : ''); } }, { text: 'Cancel', style: btnSecondary, onClick: () => { if (callback) callback(null); } }]); setTimeout(() => { const input = document.getElementById('__wnPromptInput'); if (input) { input.focus(); input.select(); } }, 200); return defaultValue || ''; }, writable: true, configurable: true, enumerable: false });
      } catch (e) {
        window.alert = function(message) { createModal(escapeHtml(message), '', [{ text: 'OK', style: btnPrimary }]); };
        window.confirm = function(message, callback) { let result = false; createModal(escapeHtml(message), '', [{ text: 'OK', style: btnPrimary, onClick: () => { result = true; if (callback) callback(true); } }, { text: 'Cancel', style: btnSecondary, onClick: () => { if (callback) callback(false); } }]); return result; };
        window.prompt = function(message, defaultValue, callback) { createModal(escapeHtml(message), '<input type="text" id="__wnPromptInput" style="width:100%;margin-top:16px;padding:10px 12px;background:#f1f3f4;border:1px solid #dadce0;border-radius:4px;color:#202124;font-size:14px;outline:none;font-family:inherit;" value="' + escapeHtml(defaultValue || '') + '" />', [{ text: 'OK', style: btnPrimary, onClick: () => { const input = document.getElementById('__wnPromptInput'); if (callback) callback(input ? input.value : ''); } }, { text: 'Cancel', style: btnSecondary, onClick: () => { if (callback) callback(null); } }]); setTimeout(() => { const input = document.getElementById('__wnPromptInput'); if (input) { input.focus(); input.select(); } }, 200); return defaultValue || ''; };
      }
    };
    installOverride();
  }
})();
)JS";

// ---- 字节序/共享内存辅助 ----

void WriteUInt32(uint8_t*& Cursor, uint32_t Value)
{
	std::memcpy(Cursor, &Value, sizeof(Value));
	Cursor += sizeof(Value);
}

bool ReadUInt32(const uint8_t*& Cursor, const uint8_t* End, uint32_t& OutValue)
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

// JS -> UE：构建共享内存批量消息（magic + 版本 + 计数 + 长度前缀条目）
bool BuildSharedMessage(
	CefRefPtr<CefV8Value> FunctionNames,
	CefRefPtr<CefV8Value> MessageBodies,
	CefRefPtr<CefProcessMessage>& OutMessage)
{
	if (!FunctionNames || !FunctionNames->IsArray() || !MessageBodies || !MessageBodies->IsArray())
	{
		return false;
	}
	const int Count = FunctionNames->GetArrayLength();
	if (Count <= 0 || MessageBodies->GetArrayLength() != Count)
	{
		return false;
	}

	std::vector<std::string> Names;
	std::vector<std::string> Bodies;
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
		if (TotalBytes > kUEToJSMaxBatchBytes)
		{
			return false;
		}
		Names.emplace_back(std::move(Name));
		Bodies.emplace_back(std::move(Body));
	}

	CefRefPtr<CefSharedProcessMessageBuilder> Builder =
		CefSharedProcessMessageBuilder::Create(kMsgJsToUEShared, TotalBytes);
	if (!Builder || !Builder->IsValid() || Builder->Size() != TotalBytes || !Builder->Memory())
	{
		return false;
	}

	uint8_t* Cursor = static_cast<uint8_t*>(Builder->Memory());
	WriteUInt32(Cursor, kSharedBatchMagic);
	WriteUInt32(Cursor, kSharedBatchVersion);
	WriteUInt32(Cursor, static_cast<uint32_t>(Bodies.size()));

	for (size_t Index = 0; Index < Bodies.size(); ++Index)
	{
		const std::string& Name = Names[Index];
		const std::string& Body = Bodies[Index];
		WriteUInt32(Cursor, static_cast<uint32_t>(Name.size()));
		WriteUInt32(Cursor, static_cast<uint32_t>(Body.size()));
		if (!Name.empty())
		{
			std::memcpy(Cursor, Name.data(), Name.size());
			Cursor += Name.size();
		}
		if (!Body.empty())
		{
			std::memcpy(Cursor, Body.data(), Body.size());
			Cursor += Body.size();
		}
	}

	OutMessage = Builder->Build();
	return OutMessage != nullptr;
}

// JS -> UE：共享内存构建失败时的逐条降级（IPC 单条）
void SendFallbackMessages(
	CefRefPtr<CefFrame> Frame,
	CefRefPtr<CefV8Value> FunctionNames,
	CefRefPtr<CefV8Value> MessageBodies)
{
	if (!Frame || !FunctionNames || !FunctionNames->IsArray()
		|| !MessageBodies || !MessageBodies->IsArray())
	{
		return;
	}
	const int Count = std::min(
		FunctionNames->GetArrayLength(), MessageBodies->GetArrayLength());
	for (int Index = 0; Index < Count; ++Index)
	{
		CefRefPtr<CefV8Value> NameValue = FunctionNames->GetValue(Index);
		CefRefPtr<CefV8Value> BodyValue = MessageBodies->GetValue(Index);
		CefRefPtr<CefProcessMessage> Message = CefProcessMessage::Create(kMsgJsToUE);
		CefRefPtr<CefListValue> MessageArguments = Message->GetArgumentList();
		MessageArguments->SetString(0, NameValue ? NameValue->GetStringValue() : CefString());
		MessageArguments->SetString(1, BodyValue ? BodyValue->GetStringValue() : CefString());
		Frame->SendProcessMessage(PID_BROWSER, Message);
	}
}

// ---- V8 flush 处理器（window.WebNativeNativeFlush）----

class FWNBFlushV8Handler final : public CefV8Handler
{
public:
	bool Execute(
		const CefString& Name,
		CefRefPtr<CefV8Value> Object,
		const CefV8ValueList& Arguments,
		CefRefPtr<CefV8Value>& ReturnValue,
		CefString& Exception) override
	{
		if (Name.ToString() != "WebNativeNativeFlush")
		{
			return false;
		}

		if (Arguments.size() < 2)
		{
			Exception = "WebNativeNativeFlush requires names and bodies arrays.";
			return true;
		}

		CefRefPtr<CefV8Context> Context = CefV8Context::GetCurrentContext();
		CefRefPtr<CefFrame> Frame = Context ? Context->GetFrame() : nullptr;
		if (!Frame)
		{
			ReturnValue = CefV8Value::CreateBool(false);
			return true;
		}

		const bool bSingleProcess = g_SingleProcess;

		// 单进程模式：Mojo IPC 未建立，直接路由到同进程内的 BrowserEngine，
		// 由引擎按 Cbs.OnMessage 回调投递（与 IPC 到达后的路径一致）。
		if (bSingleProcess)
		{
			CefRefPtr<CefBrowser> Browser = Context->GetBrowser();
			if (Browser)
			{
				BrowserEngine* Engine = FindEngineByBrowserId(Browser->GetIdentifier());
				if (Engine)
				{
					const int NameCount = Arguments[0]->IsArray() ? Arguments[0]->GetArrayLength() : 0;
					const int BodyCount = Arguments[1]->IsArray() ? Arguments[1]->GetArrayLength() : 0;
					const int Count = std::min(NameCount, BodyCount);
					for (int Index = 0; Index < Count; ++Index)
					{
						CefRefPtr<CefV8Value> NameValue = Arguments[0]->GetValue(Index);
						CefRefPtr<CefV8Value> BodyValue = Arguments[1]->GetValue(Index);
						Engine->EnqueueMessage(
							NameValue ? NameValue->GetStringValue().ToString() : std::string(),
							BodyValue ? BodyValue->GetStringValue().ToString() : std::string());
					}
					ReturnValue = CefV8Value::CreateBool(true);
					return true;
				}
			}
		}

		// 多进程：共享内存批量，失败时逐条降级
		CefRefPtr<CefProcessMessage> SharedMessage;
		const bool bBuilt = BuildSharedMessage(Arguments[0], Arguments[1], SharedMessage);
		if (bBuilt)
		{
			Frame->SendProcessMessage(PID_BROWSER, SharedMessage);
		}
		else
		{
			SendFallbackMessages(Frame, Arguments[0], Arguments[1]);
		}

		ReturnValue = CefV8Value::CreateBool(bBuilt);
		return true;
	}

private:
	IMPLEMENT_REFCOUNTING(FWNBFlushV8Handler);
};

// ---- 渲染进程处理器 ----

class WNBAppRenderProcessHandler final : public CefRenderProcessHandler
{
public:
	void OnContextCreated(
		CefRefPtr<CefBrowser> Browser,
		CefRefPtr<CefFrame> Frame,
		CefRefPtr<CefV8Context> Context) override
	{
		// 多进程模式下由 WebNativeBrowserHelper 子进程注入，主进程跳过，避免重复注入
		if (!g_SingleProcess)
		{
			return;
		}

		CefRefPtr<CefV8Value> Global = Context->GetGlobal();
		CefRefPtr<CefV8Value> FlushFunction = CefV8Value::CreateFunction(
			"WebNativeNativeFlush",
			new FWNBFlushV8Handler());
		Global->SetValue(
			"WebNativeNativeFlush",
			FlushFunction,
			static_cast<CefV8Value::PropertyAttribute>(
				V8_PROPERTY_ATTRIBUTE_READONLY | V8_PROPERTY_ATTRIBUTE_DONTENUM | V8_PROPERTY_ATTRIBUTE_DONTDELETE));

		Frame->ExecuteJavaScript(kWNBridgeScript, Frame->GetURL(), 0);
	}

	bool OnProcessMessageReceived(
		CefRefPtr<CefBrowser> Browser,
		CefRefPtr<CefFrame> Frame,
		CefProcessId SourceProcess,
		CefRefPtr<CefProcessMessage> Message) override
	{
		if (!g_SingleProcess)
		{
			return false;
		}
		if (!Frame || SourceProcess != PID_BROWSER)
		{
			return false;
		}

		const std::string MessageName = Message->GetName().ToString();

		// 批量消息：共享内存，分块 ExecuteJavaScript 分发
		if (MessageName == kMsgUEToJsBatch)
		{
			return HandleUEToJSBatchMessage(Frame, Message);
		}

		// 单条消息：逐条 ExecuteJavaScript
		if (MessageName != kMsgUEToJs)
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

		const std::string Script = MakeDispatchScriptLocal(FunctionName, MessageBody);
		Frame->ExecuteJavaScript(Script, Frame->GetURL(), 0);
		return true;
	}

private:
	bool HandleUEToJSBatchMessage(CefRefPtr<CefFrame> Frame, CefRefPtr<CefProcessMessage> Message)
	{
		if (!Message)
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
		if (!ReadUInt32(ReadPtr, End, Magic)
			|| !ReadUInt32(ReadPtr, End, Version)
			|| !ReadUInt32(ReadPtr, End, Count)
			|| Magic != kUEToJSBatchMagic
			|| Version != kUEToJSBatchVersion)
		{
			return true;
		}

		const size_t RemainingBytes = static_cast<size_t>(End - ReadPtr);
		if (static_cast<size_t>(Count) > RemainingBytes / (sizeof(uint32_t) * 2))
		{
			return true;
		}

		std::vector<std::pair<std::string, std::string>> Messages;
		Messages.reserve(Count);

		for (uint32_t Index = 0; Index < Count; ++Index)
		{
			uint32_t NameLength = 0;
			uint32_t BodyLength = 0;
			if (!ReadUInt32(ReadPtr, End, NameLength)
				|| !ReadUInt32(ReadPtr, End, BodyLength)
				|| static_cast<size_t>(NameLength) > static_cast<size_t>(End - ReadPtr))
			{
				return true;
			}

			std::string FunctionName(
				reinterpret_cast<const char*>(ReadPtr),
				static_cast<size_t>(NameLength));
			ReadPtr += NameLength;

			if (static_cast<size_t>(BodyLength) > static_cast<size_t>(End - ReadPtr))
			{
				return true;
			}

			std::string MessageBody(
				reinterpret_cast<const char*>(ReadPtr),
				static_cast<size_t>(BodyLength));
			ReadPtr += BodyLength;

			Messages.emplace_back(std::move(FunctionName), std::move(MessageBody));
		}

		if (Messages.empty())
		{
			return true;
		}

		// 分块 ExecuteJavaScript：20000 条/chunk，避免单次巨型脚本阻塞 V8
		std::vector<std::string> Chunks;
		if (BuildLinuxBatchScriptChunks(Messages, Chunks) && !Chunks.empty())
		{
			for (const std::string& Script : Chunks)
			{
				Frame->ExecuteJavaScript(Script, Frame->GetURL(), 0);
			}
		}
		else
		{
			// 降级：脚本过大时逐条分发（保证消息不丢失）
			for (const auto& Pair : Messages)
			{
				const std::string FallbackScript = MakeDispatchScriptLocal(Pair.first, Pair.second);
				Frame->ExecuteJavaScript(FallbackScript, Frame->GetURL(), 0);
			}
		}

		return true;
	}

	IMPLEMENT_REFCOUNTING(WNBAppRenderProcessHandler);
};

CefRefPtr<CefRenderProcessHandler> GetRenderProcessHandlerSingleton()
{
	static CefRefPtr<CefRenderProcessHandler> Handler = new WNBAppRenderProcessHandler();
	return Handler;
}

} // namespace

CefRefPtr<CefRenderProcessHandler> WNBGetRenderProcessHandler()
{
	return GetRenderProcessHandlerSingleton();
}

void WNBSetSingleProcessMode(bool bSingleProcess)
{
	std::lock_guard<std::mutex> Lock(g_SingleProcessLock);
	g_SingleProcess = bSingleProcess;
}

} // namespace wnb
