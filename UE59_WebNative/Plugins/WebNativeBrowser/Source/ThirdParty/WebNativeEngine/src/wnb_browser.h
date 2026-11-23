// Copyright (c) 2026 StarTechnology. All rights reserved.
//
// 浏览器引擎核心（CEF）—— 零 UE 依赖。
// 从 UE 侧 SWebNativeBrowser.cpp 的 FImpl 逐行移植（行为必须保持一致）。
// 第一批：消息协议常量、URL 规范化、JSON / Linux 批处理辅助。

#pragma once

#include <cstdint>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace wnb
{

// ---- 消息协议常量（与 UE 侧原实现逐字一致）----
inline constexpr char kMsgJsToUE[] = "WN::JS_TO_UE";
inline constexpr char kMsgJsToUEShared[] = "WN::JS_TO_UE_SHARED";
inline constexpr char kMsgUEToJs[] = "WN::UE_TO_JS";
inline constexpr char kMsgUEToJsBatch[] = "WN::UE_TO_JS_BATCH";
inline constexpr uint32_t kSharedBatchMagic = 0x42464346; // FACB
inline constexpr uint32_t kSharedBatchVersion = 1;
inline constexpr uint32_t kUEToJSBatchMagic = 0x4A534255; // UBJS
inline constexpr uint32_t kUEToJSBatchVersion = 1;
inline constexpr size_t kUEToJSMaxBatchBytes = 64ull * 1024ull * 1024ull;
inline constexpr int32_t kUEToJSMaxBatchMessages = 20000;

// 渲染区域优化
inline constexpr int32_t kFAMaxPartialUploadRects = 64;
inline constexpr double kFAMaxPartialUploadAreaRatio = 0.65;
inline constexpr double kFADragDropMinSettleSeconds = 1.0 / 120.0;
inline constexpr double kFADragDropCursorUpdateTimeoutSeconds = 1.0 / 30.0;
inline constexpr int64_t kFAMaxDragImageBytes = 64ll * 1024ll * 1024ll;

// Linux 单进程批处理
inline constexpr size_t kLinuxUEToJSBatchChunkSize = 20000;
inline constexpr size_t kLinuxMaxBatchScriptBytes = 16ull * 1024ull * 1024ull;

// ---- 品牌标识（水印/角标共用）----
inline constexpr char kBrandText[] = "WEBNATIVE";

// ---- URL ----
// 与 UE 侧 FImpl::NormalizeURL 逻辑逐行一致：
// 已有 :// 原样返回；本地路径补 file:///；host:port 补 http://
std::string NormalizeURL(const std::string& URL);

// ---- JSON 工具（与 UE TJsonWriter 紧凑输出转义规则一致）----
size_t JsonQuotedSize(const std::string& Value);
void JsonQuoteAppend(std::string& Out, const std::string& Value);

// ---- Linux 单进程消息分发（与 UE 侧辅助函数逐行一致）----
std::string MakeDispatchScriptLocal(const std::string& FunctionName, const std::string& MessageBody);
bool BuildLinuxBatchScriptChunks(
	const std::vector<std::pair<std::string, std::string>>& Messages,
	std::vector<std::string>& OutChunks);

} // namespace wnb
