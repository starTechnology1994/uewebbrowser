// Copyright (c) 2026 StarTechnology. All rights reserved.

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <string>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <sys/prctl.h>
#include <unistd.h>
#endif

#include "cef_app.h"
#include "cef_browser.h"
#include "cef_command_line.h"
#include "cef_frame.h"
#include "cef_process_message.h"
#include "cef_render_process_handler.h"
#include "cef_shared_process_message_builder.h"
#include "cef_v8.h"
#include "cef_values.h"

namespace
{
constexpr char WNMessageJsToUE[] = "WN::JS_TO_UE";
constexpr char WNMessageJsToUEShared[] = "WN::JS_TO_UE_SHARED";
constexpr char WNMessageUEToJs[] = "WN::UE_TO_JS";
constexpr char WNMessageUEToJsBatch[] = "WN::UE_TO_JS_BATCH";
constexpr uint32_t WNSharedBatchMagic = 0x42464346; // FACB
constexpr uint32_t WNSharedBatchVersion = 1;
constexpr uint32_t WNUEToJSBatchMagic = 0x4A534255; // UBJS
constexpr uint32_t WNUEToJSBatchVersion = 1;
constexpr size_t WNMaxSharedBatchBytes = 64ull * 1024ull * 1024ull;
constexpr size_t WNMaxBatchScriptBytes = 16ull * 1024ull * 1024ull;
constexpr char WNOwnerPidSwitch[] = "webnative-owner-pid";
constexpr char WNCleanupOwnerPidSwitch[] = "webnative-cleanup-owner-pid";
constexpr char WNCleanupCacheSwitch[] = "webnative-cleanup-cache";
constexpr char WNCleanupLogSwitch[] = "webnative-cleanup-log";

uint32_t GetProcessIdSwitch(
	CefRefPtr<CefCommandLine> CommandLine,
	const char* SwitchName)
{
	if (!CommandLine || !CommandLine->HasSwitch(SwitchName))
	{
		return 0;
	}

	const std::string Value = CommandLine->GetSwitchValue(SwitchName).ToString();
	if (Value.empty())
	{
		return 0;
	}

	char* End = nullptr;
	const unsigned long long Parsed = std::strtoull(Value.c_str(), &End, 10);
	if (!End || *End != '\0' || Parsed == 0 ||
		Parsed > static_cast<unsigned long long>(std::numeric_limits<uint32_t>::max()))
	{
		return 0;
	}

	return static_cast<uint32_t>(Parsed);
}

uint32_t GetOwnerProcessId(CefRefPtr<CefCommandLine> CommandLine)
{
	return GetProcessIdSwitch(CommandLine, WNOwnerPidSwitch);
}

std::filesystem::path GetCleanupPathSwitch(
	CefRefPtr<CefCommandLine> CommandLine,
	const char* SwitchName)
{
	if (!CommandLine || !CommandLine->HasSwitch(SwitchName))
	{
		return {};
	}

#if defined(_WIN32)
	return std::filesystem::path(
		CommandLine->GetSwitchValue(SwitchName).ToWString());
#else
	return std::filesystem::path(
		CommandLine->GetSwitchValue(SwitchName).ToString());
#endif
}

bool HasExpectedDirectoryName(
	const std::filesystem::path& Directory,
	const std::filesystem::path::string_type& Prefix,
	uint32_t OwnerProcessId)
{
	if (Directory.empty() || !Directory.is_absolute() || OwnerProcessId == 0)
	{
		return false;
	}

	const std::filesystem::path::string_type Name =
		Directory.filename().native();
#if defined(_WIN32)
	const std::filesystem::path::string_type OwnerSuffix =
		L"_" + std::to_wstring(OwnerProcessId);
#else
	const std::filesystem::path::string_type OwnerSuffix =
		"_" + std::to_string(OwnerProcessId);
#endif
	return Name.size() > Prefix.size() &&
		Name.compare(0, Prefix.size(), Prefix) == 0 &&
		Name.size() >= OwnerSuffix.size() &&
		Name.compare(Name.size() - OwnerSuffix.size(), OwnerSuffix.size(), OwnerSuffix) == 0;
}

void RemoveCleanupDirectory(
	const std::filesystem::path& Directory,
	const std::filesystem::path::string_type& ExpectedPrefix,
	uint32_t OwnerProcessId)
{
	if (!HasExpectedDirectoryName(Directory, ExpectedPrefix, OwnerProcessId))
	{
		return;
	}

	for (int Attempt = 0; Attempt < 50; ++Attempt)
	{
		std::error_code Error;
		std::filesystem::remove_all(Directory, Error);

		Error.clear();
		if (!std::filesystem::exists(Directory, Error))
		{
			return;
		}

#if defined(_WIN32)
		::Sleep(100);
#else
		::usleep(100 * 1000);
#endif
	}
}

bool RunCleanupModeIfRequested(
	CefRefPtr<CefCommandLine> CommandLine,
	int& ExitCode)
{
	const uint32_t OwnerProcessId =
		GetProcessIdSwitch(CommandLine, WNCleanupOwnerPidSwitch);
	if (OwnerProcessId == 0)
	{
		return false;
	}

#if defined(_WIN32)
	HANDLE OwnerHandle = ::OpenProcess(SYNCHRONIZE, FALSE, OwnerProcessId);
	if (OwnerHandle)
	{
		::WaitForSingleObject(OwnerHandle, INFINITE);
		::CloseHandle(OwnerHandle);
	}
	else if (::GetLastError() != ERROR_INVALID_PARAMETER)
	{
		ExitCode = 1;
		return true;
	}
	::Sleep(100);
#else
	const pid_t OwnerPid = static_cast<pid_t>(OwnerProcessId);
	// FUnixPlatformProcess::CreateProc uses posix_spawn, so this cleanup
	// worker is a direct child of UE. At process exit Linux reparents the
	// worker immediately, even while the old UE PID is briefly a zombie.
	while (::getppid() == OwnerPid)
	{
		::usleep(50 * 1000);
	}
	::usleep(100 * 1000);
#endif

	const std::filesystem::path CacheDirectory =
		GetCleanupPathSwitch(CommandLine, WNCleanupCacheSwitch);
	const std::filesystem::path LogDirectory =
		GetCleanupPathSwitch(CommandLine, WNCleanupLogSwitch);
#if defined(_WIN32)
	RemoveCleanupDirectory(CacheDirectory, L"WebNativeCache_", OwnerProcessId);
	RemoveCleanupDirectory(LogDirectory, L"cef_", OwnerProcessId);
#else
	RemoveCleanupDirectory(CacheDirectory, "WebNativeCache_", OwnerProcessId);
	RemoveCleanupDirectory(LogDirectory, "cef_", OwnerProcessId);
#endif
	ExitCode = 0;
	return true;
}

#if defined(_WIN32)
DWORD WINAPI WaitForOwnerProcess(LPVOID Parameter)
{
	HANDLE OwnerHandle = static_cast<HANDLE>(Parameter);
	const DWORD WaitResult = ::WaitForSingleObject(OwnerHandle, INFINITE);
	::CloseHandle(OwnerHandle);

	if (WaitResult == WAIT_OBJECT_0)
	{
		::TerminateProcess(::GetCurrentProcess(), 0);
	}
	return 0;
}

bool OwnerAlreadyExitedOrEnableProtection(uint32_t OwnerProcessId)
{
	if (OwnerProcessId == 0 || OwnerProcessId == ::GetCurrentProcessId())
	{
		return false;
	}

	HANDLE OwnerHandle = ::OpenProcess(SYNCHRONIZE, FALSE, OwnerProcessId);
	if (!OwnerHandle)
	{
		// ERROR_INVALID_PARAMETER means the PID no longer exists. For access
		// or policy failures, preserve the previous CEF behavior.
		return ::GetLastError() == ERROR_INVALID_PARAMETER;
	}

	HANDLE WaitThread = ::CreateThread(
		nullptr,
		0,
		&WaitForOwnerProcess,
		OwnerHandle,
		0,
		nullptr);
	if (!WaitThread)
	{
		const bool bOwnerExited = ::WaitForSingleObject(OwnerHandle, 0) == WAIT_OBJECT_0;
		::CloseHandle(OwnerHandle);
		return bOwnerExited;
	}

	::CloseHandle(WaitThread);
	return false;
}
#else
bool OwnerAlreadyExitedOrEnableProtection(uint32_t OwnerProcessId)
{
	if (OwnerProcessId == 0 ||
		OwnerProcessId > static_cast<uint32_t>(std::numeric_limits<pid_t>::max()))
	{
		return false;
	}

	const pid_t OwnerPid = static_cast<pid_t>(OwnerProcessId);
	if (::kill(OwnerPid, 0) != 0 && errno == ESRCH)
	{
		return true;
	}

	const pid_t ParentPid = ::getppid();
	if (ParentPid <= 1)
	{
		return true;
	}

	// The kernel delivers SIGKILL if the process/thread that spawned this
	// Helper exits unexpectedly. Reapplying from CefApp also covers CEF
	// processes created through the Linux zygote/fork path.
	if (::prctl(PR_SET_PDEATHSIG, SIGKILL) != 0)
	{
		return false;
	}

	return ::getppid() != ParentPid;
}
#endif

constexpr char WNNativeBridgeScript[] = R"JS(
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
    // [Disabled] window.dispatchEvent triggers DOM event overhead — use WebNative.on() instead
    // window.dispatchEvent(new CustomEvent('WebNativeMessage', { detail }));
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

  // ====== 全局 alert/confirm/prompt 重写（Google 风格白色对话框） ======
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
        const b = document.createElement('button');
        b.style.cssText = 'padding:8px 24px;border-radius:4px;border:none;font-size:14px;font-weight:500;cursor:pointer;transition:box-shadow 0.15s;text-transform:uppercase;letter-spacing:0.5px;' + btn.style;
        b.textContent = btn.text;
        b.onmouseenter = () => { b.style.boxShadow = '0 1px 2px rgba(0,0,0,0.1)'; };
        b.onmouseleave = () => { b.style.boxShadow = 'none'; };
        b.onclick = () => { close(); if (btn.onClick) btn.onClick(); };
        footer.appendChild(b);
      });
      return { overlay, body, close };
    };

    const btnPrimary = 'background:#1a73e8;color:#fff;';
    const btnSecondary = 'background:transparent;color:#1a73e8;';

    // CEF 的 window.alert/confirm/prompt 是 native 属性,直接赋值 window.alert = fn
    // 在某些情况下无法覆盖(尤其是 Linux)。用 Object.defineProperty 强制覆盖,
    // 确保 alert/confirm/prompt 走我们的 HTML 对话框,不再触发 CEF 的 OnJSDialog。
    const installOverride = () => {
      try {
        Object.defineProperty(window, 'alert', {
          value: function(message) {
            createModal(escapeHtml(message), '', [
              { text: 'OK', style: btnPrimary }
            ]);
          },
          writable: true, configurable: true, enumerable: false
        });
        Object.defineProperty(window, 'confirm', {
          value: function(message, callback) {
            let result = false;
            createModal(escapeHtml(message), '', [
              { text: 'OK', style: btnPrimary, onClick: () => { result = true; if (callback) callback(true); } },
              { text: 'Cancel', style: btnSecondary, onClick: () => { if (callback) callback(false); } }
            ]);
            return result;
          },
          writable: true, configurable: true, enumerable: false
        });
        Object.defineProperty(window, 'prompt', {
          value: function(message, defaultValue, callback) {
            createModal(escapeHtml(message), '<input type="text" id="__wnPromptInput" style="width:100%;margin-top:16px;padding:10px 12px;background:#f1f3f4;border:1px solid #dadce0;border-radius:4px;color:#202124;font-size:14px;outline:none;font-family:inherit;" value="' + escapeHtml(defaultValue || '') + '" />', [
              { text: 'OK', style: btnPrimary, onClick: () => {
                const input = document.getElementById('__wnPromptInput');
                if (callback) callback(input ? input.value : '');
              }},
              { text: 'Cancel', style: btnSecondary, onClick: () => { if (callback) callback(null); } }
            ]);
            setTimeout(() => { const input = document.getElementById('__wnPromptInput'); if (input) { input.focus(); input.select(); } }, 200);
            return defaultValue || '';
          },
          writable: true, configurable: true, enumerable: false
        });
      } catch (e) {
        // fallback: 直接赋值(部分环境 Object.defineProperty 会失败)
        window.alert = function(message) {
          createModal(escapeHtml(message), '', [{ text: 'OK', style: btnPrimary }]);
        };
        window.confirm = function(message, callback) {
          let result = false;
          createModal(escapeHtml(message), '', [
            { text: 'OK', style: btnPrimary, onClick: () => { result = true; if (callback) callback(true); } },
            { text: 'Cancel', style: btnSecondary, onClick: () => { if (callback) callback(false); } }
          ]);
          return result;
        };
        window.prompt = function(message, defaultValue, callback) {
          createModal(escapeHtml(message), '<input type="text" id="__wnPromptInput" style="width:100%;margin-top:16px;padding:10px 12px;background:#f1f3f4;border:1px solid #dadce0;border-radius:4px;color:#202124;font-size:14px;outline:none;font-family:inherit;" value="' + escapeHtml(defaultValue || '') + '" />', [
            { text: 'OK', style: btnPrimary, onClick: () => { const input = document.getElementById('__wnPromptInput'); if (callback) callback(input ? input.value : ''); }},
            { text: 'Cancel', style: btnSecondary, onClick: () => { if (callback) callback(null); } }
          ]);
          setTimeout(() => { const input = document.getElementById('__wnPromptInput'); if (input) { input.focus(); input.select(); } }, 200);
          return defaultValue || '';
        };
      }
    };
    installOverride();
  }
})();
)JS";

std::string JsonQuote(const std::string& Value)
{
	std::string Result;
	Result.reserve(Value.size() + 2);
	Result.push_back('"');

	static constexpr char Hex[] = "0123456789abcdef";
	for (const unsigned char Character : Value)
	{
		switch (Character)
		{
		case '\\':
			Result += "\\\\";
			break;
		case '"':
			Result += "\\\"";
			break;
		case '\b':
			Result += "\\b";
			break;
		case '\f':
			Result += "\\f";
			break;
		case '\n':
			Result += "\\n";
			break;
		case '\r':
			Result += "\\r";
			break;
		case '\t':
			Result += "\\t";
			break;
		default:
			if (Character < 0x20)
			{
				Result += "\\u00";
				Result.push_back(Hex[(Character >> 4) & 0x0f]);
				Result.push_back(Hex[Character & 0x0f]);
			}
			else
			{
				Result.push_back(static_cast<char>(Character));
			}
			break;
		}
	}

	Result.push_back('"');
	return Result;
}

// Direct-append version: writes quoted string into Out, no heap allocation
void JsonQuoteAppend(std::string& Out, const std::string& Value)
{
	Out.push_back('"');
	static constexpr char Hex[] = "0123456789abcdef";
	for (const unsigned char Character : Value)
	{
		switch (Character)
		{
		case '\\': Out += "\\\\"; break;
		case '"':  Out += "\\\""; break;
		case '\b': Out += "\\b";  break;
		case '\f': Out += "\\f";  break;
		case '\n': Out += "\\n";  break;
		case '\r': Out += "\\r";  break;
		case '\t': Out += "\\t";  break;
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

// Estimate quoted size without allocating (for pre-reserve)
size_t JsonQuoteSize(const std::string& Value)
{
	size_t Size = 2; // quotes
	for (const unsigned char Character : Value)
	{
		switch (Character)
		{
		case '\\': case '"': Size += 2; break;
		case '\b': case '\f': case '\n': case '\r': case '\t': Size += 2; break;
		default:
			Size += (Character < 0x20) ? 6 : 1; // \u00XX or literal
			break;
		}
	}
	return Size;
}

std::string MakeDispatchScript(const std::string& FunctionName, const std::string& MessageBody)
{
	std::string Script;
	Script.reserve(FunctionName.size() + MessageBody.size() + 512);
	Script += "(() => { const payload = { functionName: ";
	Script += JsonQuote(FunctionName);
	Script += ", messageBody: ";
	Script += JsonQuote(MessageBody);
	Script += " }; if (window.WebNative && typeof window.WebNative.__receive === 'function') {";
	Script += " window.WebNative.__receive(payload); return; }";
	// [Disabled] DOM CustomEvent fallback — use WebNative.on() to subscribe
	// Script += " window.dispatchEvent(new CustomEvent('WebNativeMessage', { detail: payload })); })();";
	Script += " })();";
	return Script;
}

bool ReadUInt32FromPtr(const uint8_t*& Cursor, const uint8_t* End, uint32_t& OutValue)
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
constexpr size_t WNBatchChunkSize = 20000; // messages per ExecuteJavaScript chunk (100K→5 calls)

// Returns vector of script strings, each holding at most WNBatchChunkSize messages.
// Uses JSON.parse with single-quote wrapper for maximum V8 parse speed.
// JSON content is double-escaped to survive JS string parsing unmodified.
std::vector<std::string> BuildBatchScriptChunks(const std::vector<std::pair<std::string, std::string>>& Messages)
{
	std::vector<std::string> Chunks;
	if (Messages.empty()) return Chunks;

	const size_t NumChunks = (Messages.size() + WNBatchChunkSize - 1) / WNBatchChunkSize;
	Chunks.reserve(NumChunks);

	// JSON.parse('...'): V8 JSON 解析器比 JS 字面量解析快 5-10 倍
	constexpr size_t PrefixLen = 62;  // window.WebNative&&...__receiveBatch(JSON.parse('[
	constexpr size_t SuffixLen = 6;   // ]'))

	for (size_t ChunkIdx = 0; ChunkIdx < NumChunks; ++ChunkIdx)
	{
		const size_t Start = ChunkIdx * WNBatchChunkSize;
		const size_t End = (std::min)(Start + WNBatchChunkSize, Messages.size());

		// 1. Build JSON content using JsonQuoteAppend
		std::string Json;
		size_t JsonEstimate = 3; // []
		for (size_t i = Start; i < End; ++i)
		{
			JsonEstimate += JsonQuoteSize(Messages[i].first)
				+ JsonQuoteSize(Messages[i].second)
				+ 4;
		}
		Json.reserve(JsonEstimate);
		Json += "[";
		for (size_t i = Start; i < End; ++i)
		{
			if (i > Start) Json += ",";
			Json += "[";
			JsonQuoteAppend(Json, Messages[i].first);
			Json += ",";
			JsonQuoteAppend(Json, Messages[i].second);
			Json += "]";
		}
		Json += "]";

		// 2. Double-escape for single-quoted JS string:
		//    \ → \\  (JS string consumes \\ → yields \ for JSON.parse)
		//    ' → \'  (JS string consumes \' → yields ' for JSON.parse)
		//    " stays literal (no conflict with single-quote wrapper)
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

		size_t FinalSize = Escaped.size();
		if (FinalSize > WNMaxBatchScriptBytes)
		{
			Chunks.clear();
			return Chunks;
		}

		Chunks.emplace_back(std::move(Escaped));
	}

	return Chunks;
}

std::string MakeBatchDispatchScript(const std::vector<std::pair<std::string, std::string>>& Messages)
{
	if (Messages.empty()) return {};
	if (Messages.size() > WNBatchChunkSize)
	{
		const auto Chunks = BuildBatchScriptChunks(Messages);
		// 多 chunk 场景由 HandleUEToJSBatchMessage 直接遍历调用
		return {}; // 指示调用方使用 BuildBatchScriptChunks
	}
	const auto Chunks = BuildBatchScriptChunks(Messages);
	return Chunks.empty() ? std::string() : std::move(Chunks[0]);
}

void WriteUInt32(uint8_t*& Cursor, uint32_t Value)
{
	std::memcpy(Cursor, &Value, sizeof(Value));
	Cursor += sizeof(Value);
}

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
	if (Count <= 0)
	{
		return false;
	}
	if (MessageBodies->GetArrayLength() != Count)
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
		if (TotalBytes > WNMaxSharedBatchBytes)
		{
			return false;
		}
		Names.emplace_back(std::move(Name));
		Bodies.emplace_back(std::move(Body));
	}

	CefRefPtr<CefSharedProcessMessageBuilder> Builder =
		CefSharedProcessMessageBuilder::Create(WNMessageJsToUEShared, TotalBytes);
	if (!Builder || !Builder->IsValid() || Builder->Size() != TotalBytes || !Builder->Memory())
	{
		return false;
	}

	uint8_t* Cursor = static_cast<uint8_t*>(Builder->Memory());
	WriteUInt32(Cursor, WNSharedBatchMagic);
	WriteUInt32(Cursor, WNSharedBatchVersion);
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

void SendFallbackMessages(
	CefRefPtr<CefFrame> Frame,
	CefRefPtr<CefV8Value> FunctionNames,
	CefRefPtr<CefV8Value> MessageBodies)
{
	if (!Frame || !FunctionNames || !FunctionNames->IsArray() || !MessageBodies || !MessageBodies->IsArray())
	{
		return;
	}

	const int Count = std::min(FunctionNames->GetArrayLength(), MessageBodies->GetArrayLength());
	for (int Index = 0; Index < Count; ++Index)
	{
		CefRefPtr<CefV8Value> NameValue = FunctionNames->GetValue(Index);
		CefRefPtr<CefV8Value> BodyValue = MessageBodies->GetValue(Index);
		CefRefPtr<CefProcessMessage> Message = CefProcessMessage::Create(WNMessageJsToUE);
		CefRefPtr<CefListValue> MessageArguments = Message->GetArgumentList();
		MessageArguments->SetString(0, NameValue ? NameValue->GetStringValue() : CefString());
		MessageArguments->SetString(1, BodyValue ? BodyValue->GetStringValue() : CefString());
		Frame->SendProcessMessage(PID_BROWSER, Message);
	}
}

#if defined(_WIN32)
void ConfigureCefRuntimeDllDirectory()
{
	DWORD Length = ::GetEnvironmentVariableW(L"WN_RUNTIME_DIR", nullptr, 0);
	if (Length <= 1)
	{
		return;
	}

	std::wstring RuntimeDir;
	RuntimeDir.resize(Length);
	const DWORD Written = ::GetEnvironmentVariableW(L"WN_RUNTIME_DIR", RuntimeDir.data(), Length);
	if (Written == 0 || Written >= Length)
	{
		return;
	}

	RuntimeDir.resize(Written);
	::SetDllDirectoryW(RuntimeDir.c_str());
}
#endif

class FWebNativeFlushV8Handler final : public CefV8Handler
{
public:
	bool Execute(
		const CefString& Name,
		CefRefPtr<CefV8Value> Object,
		const CefV8ValueList& Arguments,
		CefRefPtr<CefV8Value>& ReturnValue,
		CefString& Exception) override
	{
		const std::string NativeFunctionName = Name.ToString();
		if (NativeFunctionName != "WebNativeNativeFlush")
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
	IMPLEMENT_REFCOUNTING(FWebNativeFlushV8Handler);
};

class FWebNativeHelperApp final
	: public CefApp
	, public CefRenderProcessHandler
{
public:
	void OnBeforeCommandLineProcessing(
		const CefString& ProcessType,
		CefRefPtr<CefCommandLine> CommandLine) override
	{
		(void)ProcessType;
#if !defined(_WIN32)
		// PR_SET_PDEATHSIG is cleared by fork(). CEF calls this method on the
		// main thread for each process, so restore the protection after a
		// zygote-created renderer or utility process starts.
		if (OwnerAlreadyExitedOrEnableProtection(GetOwnerProcessId(CommandLine)))
		{
			::_exit(0);
		}
#else
		(void)CommandLine;
#endif
	}

	CefRefPtr<CefRenderProcessHandler> GetRenderProcessHandler() override
	{
		return this;
	}

	void OnContextCreated(
		CefRefPtr<CefBrowser> Browser,
		CefRefPtr<CefFrame> Frame,
		CefRefPtr<CefV8Context> Context) override
	{
		CefRefPtr<CefV8Value> Global = Context->GetGlobal();
		CefRefPtr<CefV8Value> FlushFunction = CefV8Value::CreateFunction(
		"WebNativeNativeFlush",
		new FWebNativeFlushV8Handler());
	Global->SetValue(
		"WebNativeNativeFlush",
			FlushFunction,
			static_cast<CefV8Value::PropertyAttribute>(
				V8_PROPERTY_ATTRIBUTE_READONLY | V8_PROPERTY_ATTRIBUTE_DONTENUM | V8_PROPERTY_ATTRIBUTE_DONTDELETE));

		Frame->ExecuteJavaScript(WNNativeBridgeScript, Frame->GetURL(), 0);
	}

	bool OnProcessMessageReceived(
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

		// 批量消息：共享内存，单次 ExecuteJavaScript 分发全部
		if (MessageName == WNMessageUEToJsBatch)
		{
			return HandleUEToJSBatchMessage(Frame, Message);
		}

		// 单条消息：逐条 ExecuteJavaScript
		if (MessageName != WNMessageUEToJs)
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

		const std::string Script = MakeDispatchScript(FunctionName, MessageBody);
		Frame->ExecuteJavaScript(Script, Frame->GetURL(), 0);
		return true;
	}

	bool HandleUEToJSBatchMessage(CefRefPtr<CefFrame> Frame, CefRefPtr<CefProcessMessage> Message)
	{
		if (!Message)
		{
			return true;
		}

		CefRefPtr<CefSharedMemoryRegion> Region = Message->GetSharedMemoryRegion();
		if (!Region || !Region->IsValid() || !Region->Memory()
			|| Region->Size() < sizeof(uint32_t) * 3
			|| Region->Size() > WNMaxSharedBatchBytes)
		{
			return true;
		}

		const uint8_t* ReadPtr = static_cast<const uint8_t*>(Region->Memory());
		const uint8_t* const End = ReadPtr + Region->Size();

		uint32_t Magic = 0;
		uint32_t Version = 0;
		uint32_t Count = 0;
		if (!ReadUInt32FromPtr(ReadPtr, End, Magic)
			|| !ReadUInt32FromPtr(ReadPtr, End, Version)
			|| !ReadUInt32FromPtr(ReadPtr, End, Count)
			|| Magic != WNUEToJSBatchMagic
			|| Version != WNUEToJSBatchVersion)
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
			if (!ReadUInt32FromPtr(ReadPtr, End, NameLength)
				|| !ReadUInt32FromPtr(ReadPtr, End, BodyLength)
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

		// 分片 ExecuteJavaScript：5000 条/chunk，避免单次巨型脚本阻塞 V8
		const std::vector<std::string> Chunks = BuildBatchScriptChunks(Messages);
		if (!Chunks.empty())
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
				const std::string FallbackScript = MakeDispatchScript(Pair.first, Pair.second);
				Frame->ExecuteJavaScript(FallbackScript, Frame->GetURL(), 0);
			}
		}

		return true;
	}

private:
	IMPLEMENT_REFCOUNTING(FWebNativeHelperApp);
};
} // namespace

#if defined(_WIN32)
int APIENTRY wWinMain(HINSTANCE Instance, HINSTANCE PrevInstance, LPWSTR CmdLine, int ShowCmd)
{
	UNREFERENCED_PARAMETER(PrevInstance);
	UNREFERENCED_PARAMETER(CmdLine);
	UNREFERENCED_PARAMETER(ShowCmd);

	ConfigureCefRuntimeDllDirectory();

	CefRefPtr<CefCommandLine> CommandLine = CefCommandLine::CreateCommandLine();
	CommandLine->InitFromString(::GetCommandLineW());
	int CleanupExitCode = 0;
	if (RunCleanupModeIfRequested(CommandLine, CleanupExitCode))
	{
		return CleanupExitCode;
	}
	const uint32_t OwnerProcessId = GetOwnerProcessId(CommandLine);
	if (OwnerAlreadyExitedOrEnableProtection(OwnerProcessId))
	{
		return 0;
	}

	CefMainArgs MainArgs(Instance);
	CefRefPtr<CefApp> App = new FWebNativeHelperApp();
	return CefExecuteProcess(MainArgs, App, nullptr);
}
#else
int main(int Argc, char* Argv[])
{
	CefRefPtr<CefCommandLine> CommandLine = CefCommandLine::CreateCommandLine();
	CommandLine->InitFromArgv(Argc, Argv);
	int CleanupExitCode = 0;
	if (RunCleanupModeIfRequested(CommandLine, CleanupExitCode))
	{
		return CleanupExitCode;
	}
	const uint32_t OwnerProcessId = GetOwnerProcessId(CommandLine);
	if (OwnerAlreadyExitedOrEnableProtection(OwnerProcessId))
	{
		return 0;
	}

	CefMainArgs MainArgs(Argc, Argv);
	CefRefPtr<CefApp> App = new FWebNativeHelperApp();
	return CefExecuteProcess(MainArgs, App, nullptr);
}
#endif
