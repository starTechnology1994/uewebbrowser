// Copyright (c) 2026 StarTechnology. All rights reserved.
//
// 平台实现：机器指纹（CPUID + BIOS 序列号 + 主板产品名）、系统启动时间。
// 算法与行为对齐 WebNativeBrowser 原 LicenseManager.cpp。

#include "wnb_platform.h"
#include "WNBEngine.h"
#include "wnb_sha256.h"

#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <atomic>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <intrin.h>
#undef GetComputerName
#undef GetEnvironmentVariable
#else
#include <fstream>
#include <sstream>
#endif

namespace wnb
{

namespace
{

std::string ReadFileToString(const char* Path)
{
#ifdef _WIN32
	FILE* F = nullptr;
	if (fopen_s(&F, Path, "rb") != 0 || !F)
	{
		return std::string();
	}
	std::string Content;
	char Buf[4096];
	size_t N;
	while ((N = fread(Buf, 1, sizeof(Buf), F)) > 0)
	{
		Content.append(Buf, N);
	}
	fclose(F);
	return Content;
#else
	std::ifstream F(Path, std::ios::binary);
	if (!F.is_open())
	{
		return std::string();
	}
	std::ostringstream SS;
	SS << F.rdbuf();
	return SS.str();
#endif
}

std::string TrimWhitespace(const std::string& S)
{
	size_t Begin = 0;
	while (Begin < S.size() && (S[Begin] == ' ' || S[Begin] == '\t' || S[Begin] == '\r' || S[Begin] == '\n'))
	{
		++Begin;
	}
	size_t End = S.size();
	while (End > Begin && (S[End - 1] == ' ' || S[End - 1] == '\t' || S[End - 1] == '\r' || S[End - 1] == '\n'))
	{
		--End;
	}
	return S.substr(Begin, End - Begin);
}

std::string HexUpper16(const uint8_t* Hash)
{
	static const char Digits[] = "0123456789ABCDEF";
	std::string Out;
	Out.reserve(32);
	for (int i = 0; i < 16; ++i)
	{
		Out += Digits[Hash[i] >> 4];
		Out += Digits[Hash[i] & 0xF];
	}
	return Out;
}

#ifdef _WIN32

std::string ReadRegistryString(HKEY Root, const char* SubKey, const char* ValueName)
{
	std::string Result;
	HKEY Key = nullptr;
	if (RegOpenKeyExA(Root, SubKey, 0, KEY_READ, &Key) == ERROR_SUCCESS)
	{
		char Buffer[512] = { 0 };
		DWORD Size = sizeof(Buffer);
		if (RegQueryValueExA(Key, ValueName, nullptr, nullptr,
			reinterpret_cast<LPBYTE>(Buffer), &Size) == ERROR_SUCCESS)
		{
			Result = std::string(Buffer, Size > 0 ? Size - 1 : 0);
		}
		RegCloseKey(Key);
	}
	return Result;
}

#endif // _WIN32

} // namespace

std::string GetMachineId()
{
	std::string RawId;

#ifdef _WIN32
	int CpuInfo[4] = { 0 };
	__cpuid(CpuInfo, 0);
	char Vendor[13] = { 0 };
	std::memcpy(Vendor + 0, &CpuInfo[1], 4);
	std::memcpy(Vendor + 4, &CpuInfo[3], 4);
	std::memcpy(Vendor + 8, &CpuInfo[2], 4);

	__cpuid(CpuInfo, 1);
	char CpuFeatures[17] = { 0 };
	std::snprintf(CpuFeatures, sizeof(CpuFeatures), "%08X%08X", CpuInfo[0], CpuInfo[3]);

	const std::string BiosSerial = ReadRegistryString(
		HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\BIOS", "SystemSerialNumber");
	const std::string BaseboardProduct = ReadRegistryString(
		HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\BIOS", "BaseBoardProduct");

	RawId = std::string(Vendor) + "|" + CpuFeatures + "|" + BiosSerial + "|" + BaseboardProduct;
#else
	const std::string CpuInfo = ReadFileToString("/proc/cpuinfo");
	std::string CpuModel;
	{
		const size_t ModelIdx = CpuInfo.find("model name");
		if (ModelIdx != std::string::npos)
		{
			const std::string Sub = CpuInfo.substr(ModelIdx);
			const size_t ColonIdx = Sub.find(':');
			if (ColonIdx != std::string::npos)
			{
				const size_t NewlineIdx = Sub.find('\n', ColonIdx);
				CpuModel = TrimWhitespace(Sub.substr(
					ColonIdx + 1,
					NewlineIdx == std::string::npos ? std::string::npos : NewlineIdx - ColonIdx - 1));
			}
		}
	}
	const std::string BoardSerial = TrimWhitespace(ReadFileToString("/sys/class/dmi/id/board_serial"));
	const std::string ProductUuid = TrimWhitespace(ReadFileToString("/sys/class/dmi/id/product_uuid"));
	RawId = CpuModel + "|" + BoardSerial + "|" + ProductUuid;
#endif

	uint8_t Hash[32];
	Sha256(reinterpret_cast<const uint8_t*>(RawId.data()), RawId.size(), Hash);
	return HexUpper16(Hash);
}

int64_t GetSystemBootTime()
{
#ifdef _WIN32
	const uint64_t TickCount = ::GetTickCount64();
	const int64_t NowUnix = static_cast<int64_t>(time(nullptr));
	return NowUnix - static_cast<int64_t>(TickCount / 1000);
#else
	const std::string StatContent = ReadFileToString("/proc/stat");
	const size_t BtimeIdx = StatContent.find("btime");
	if (BtimeIdx != std::string::npos)
	{
		std::string BtimeStr = TrimWhitespace(StatContent.substr(BtimeIdx + 5));
		const size_t NewlineIdx = BtimeStr.find('\n');
		if (NewlineIdx != std::string::npos)
		{
			BtimeStr = TrimWhitespace(BtimeStr.substr(0, NewlineIdx));
		}
		if (!BtimeStr.empty())
		{
			const int64_t BootTimestamp = std::strtoll(BtimeStr.c_str(), nullptr, 10);
			if (BootTimestamp > 0)
			{
				return BootTimestamp;
			}
		}
	}
	return 0;
#endif
}

namespace
{
// 运行环境标记（由宿主层启动时通过 WNBSetRuntimeContext 设置）
std::atomic<bool> g_EditorProcessSet{ false };
std::atomic<bool> g_EditorProcess{ false };
} // namespace

void SetEditorProcess(bool bIsEditor)
{
	g_EditorProcess.store(bIsEditor, std::memory_order_relaxed);
	g_EditorProcessSet.store(true, std::memory_order_relaxed);
}

// 公共 API：宿主层启动时设置运行环境标记（命名中性，避免暴露用途）
void WNBSetRuntimeContext(bool bIsEditor)
{
	SetEditorProcess(bIsEditor);
}

// 进程名推断是否为 UE 编辑器（抗伪造确认层：仅当进程名匹配才认定为编辑器）。
static bool ProcessNameIsEditor()
{
#ifdef _WIN32
	wchar_t Path[4096];
	const DWORD N = ::GetModuleFileNameW(nullptr, Path, 4096);
	if (N == 0 || N >= 4096)
	{
		return false;
	}
	std::wstring Name(Path);
	const size_t Slash = Name.find_last_of(L"\\/");
	if (Slash != std::wstring::npos)
	{
		Name = Name.substr(Slash + 1);
	}
	// UnrealEditor.exe / UnrealEditor-Win64-DebugGame.exe / UE4Editor.exe ...
	if (Name.rfind(L"UnrealEditor", 0) == 0 || Name.rfind(L"UE4Editor", 0) == 0)
	{
		return true;
	}
	return false;
#else
	// /proc/self/comm 最多 15 字符，UnrealEditor/UE4Editor 均小于该长度
	const std::string Comm = ReadFileToString("/proc/self/comm");
	if (Comm.rfind("UnrealEditor", 0) == 0 || Comm.rfind("UE4Editor", 0) == 0)
	{
		return true;
	}
	return false;
#endif
}

bool IsEditorProcess()
{
	// 宿主显式标记为"打包环境"→ 直接认定打包（进程名无需参与）。
	// 宿主标记为"编辑器环境"（或未设置）→ 仍需进程名确认，防止买家在
	// 打包版里把 WNBSetRuntimeContext 参数硬编码为 true 来伪装编辑器。
	const bool bExplicit = g_EditorProcessSet.load(std::memory_order_relaxed);
	const bool bFlag = g_EditorProcess.load(std::memory_order_relaxed);
	if (bExplicit && !bFlag)
	{
		return false;
	}
	return ProcessNameIsEditor();
}

} // namespace wnb
