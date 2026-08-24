// Copyright (c) 2026 StarTechnology. All rights reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * In-process message bridge for Linux single-process mode.
 *
 * In single-process mode, CefProcessMessage / SendProcessMessage does not
 * route correctly because the Mojo in-process IPC channel is not established.
 * This bridge allows the V8 handler (Renderer thread) and the Slate widget
 * (Game thread) to exchange messages via direct function calls, bypassing
 * IPC entirely.
 *
 * Only used on Linux (PLATFORM_LINUX). On other platforms the normal
 * multi-process IPC path is used.
 */

#if PLATFORM_LINUX

THIRD_PARTY_INCLUDES_START
#include <string>
#include <vector>
#include <utility>
THIRD_PARTY_INCLUDES_END

// Opaque handle to FImpl - we only need to pass the pointer through.
using WNBImplHandle = void*;

// Bridge functions are defined in SWebNativeBrowser.cpp and declared here
// as extern (not WEBNATIVEBROWSER_API) to avoid duplicate-declaration
// ambiguity when both this header and the .cpp definitions are visible
// in the same translation unit. They are only called within the
// WebNativeBrowser module (SWebNativeBrowser.cpp + WebNativeBrowserModule.cpp).

extern void WNBRegisterBrowserImpl(int32 BrowserIdentifier, WNBImplHandle Impl);
extern void WNBUnregisterBrowserImpl(int32 BrowserIdentifier);
extern bool WNBTryEnqueueMessagesBatchForBrowser(
	int32 BrowserIdentifier,
	const std::vector<std::pair<std::string, std::string>>& Messages);

#endif // PLATFORM_LINUX
