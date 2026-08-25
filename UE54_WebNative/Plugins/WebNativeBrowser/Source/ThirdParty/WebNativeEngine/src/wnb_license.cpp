// Copyright (c) 2026 StarTechnology. All rights reserved.
//
// 授权核心（纯 C++，零 UE 依赖）。
// 实现 WNBEngine.h 声明的全部公共 API。

#include "WNBEngine.h"

#include "wnb_sha256.h"
#include "wnb_base64.h"
#include "wnb_bignum.h"
#include "wnb_json.h"
#include "wnb_platform.h"
#include "wnb_browser.h"

#include <cstdio>
#include <cstdlib>
#include <cstdarg>
#include <cmath>
#include <cstring>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <ctime>
#include <mutex>

namespace wnb
{

namespace
{

// ============================================================
// 日志
// ============================================================

LogFn g_LogFn = nullptr;
void* g_LogUserData = nullptr;

void WnbLog(int Level, const char* Format, ...)
{
	if (!g_LogFn)
	{
		return;
	}
	char Buf[1024];
	va_list Args;
	va_start(Args, Format);
	vsnprintf(Buf, sizeof(Buf), Format, Args);
	va_end(Args);
	g_LogFn(Level, Buf, g_LogUserData);
}

// ============================================================
// RSA-2048 公钥（对齐原 LicensePublicKey.h，数组为 little-endian）
// ============================================================

static const uint8_t kPublicModulus[256] = {
	0xE3, 0x62, 0x48, 0x24, 0x7E, 0x4F, 0xAD, 0xF2, 0xE4, 0x96, 0x57, 0x76, 0x62, 0x1D, 0x98, 0x74,
	0xB6, 0x5D, 0xC3, 0xE1, 0x29, 0x44, 0x08, 0xF7, 0x98, 0x66, 0x40, 0x9B, 0xAC, 0xF3, 0xAD, 0xBF,
	0x7C, 0xAB, 0x79, 0x2F, 0x5B, 0x92, 0x55, 0xC7, 0x17, 0xC6, 0x80, 0x0E, 0x8B, 0xB1, 0x41, 0x30,
	0x98, 0x64, 0x6C, 0x61, 0x8C, 0x08, 0x98, 0x80, 0xD6, 0x27, 0x7A, 0xF8, 0x2E, 0xFC, 0x75, 0xF7,
	0x98, 0x7F, 0x2B, 0xCA, 0x36, 0x31, 0x89, 0x58, 0xA1, 0x6F, 0x97, 0x23, 0x31, 0xCD, 0x6F, 0xFA,
	0xB9, 0xEE, 0x2D, 0xAF, 0x81, 0x20, 0x4B, 0xA5, 0xD4, 0x29, 0x51, 0x2D, 0x4D, 0xF9, 0x9E, 0xD7,
	0x0A, 0x12, 0xBD, 0x6D, 0xD1, 0x6D, 0xEC, 0x0C, 0x4C, 0x69, 0xF2, 0xB1, 0xDA, 0xC2, 0xC0, 0xC0,
	0xD1, 0xA2, 0x92, 0x27, 0x4F, 0x3B, 0x38, 0x04, 0x65, 0xF6, 0x93, 0xB0, 0xF0, 0xCD, 0x6C, 0x8E,
	0x8E, 0xA5, 0x86, 0x8E, 0xFF, 0x10, 0x75, 0x10, 0xB2, 0x2A, 0x05, 0x97, 0x3B, 0xCF, 0xA3, 0xCB,
	0x79, 0xEC, 0x5D, 0x9D, 0x6F, 0x1E, 0x09, 0x2B, 0x2A, 0xF3, 0x2E, 0x32, 0xA2, 0x78, 0xC2, 0xC5,
	0xFA, 0xF6, 0xA1, 0x43, 0x1E, 0x51, 0x65, 0x95, 0x2F, 0xC2, 0x63, 0x1D, 0xC7, 0x73, 0xBB, 0xAF,
	0xD3, 0x3C, 0x98, 0xE0, 0x9F, 0x15, 0x44, 0x6B, 0xD2, 0x63, 0x5A, 0x62, 0xCA, 0x78, 0x21, 0x83,
	0xA5, 0x61, 0x5E, 0x65, 0x84, 0xC5, 0x54, 0xEA, 0x62, 0x97, 0xC5, 0x13, 0x11, 0xE0, 0xCA, 0xE8,
	0x96, 0x30, 0x41, 0x54, 0x5A, 0x7C, 0x4E, 0x83, 0xEC, 0xE3, 0xCC, 0xED, 0x2F, 0xE2, 0x9F, 0xE7,
	0x79, 0xDF, 0x9F, 0xD9, 0xAB, 0x06, 0x74, 0x96, 0xDA, 0x29, 0xFB, 0x79, 0x6D, 0x1A, 0x27, 0x2D,
	0x91, 0x84, 0xFF, 0xD9, 0xB8, 0xDF, 0x14, 0xAA, 0x4C, 0x5C, 0x15, 0x23, 0xA1, 0x4F, 0xC7, 0xC1
};

static const uint8_t kPublicExponent[4] = { 0x01, 0x00, 0x01, 0x00 };

// SHA256 DigestInfo 前缀（19 字节）
static const uint8_t kSha256DigestInfoPrefix[19] = {
	0x30, 0x31, 0x30, 0x0D, 0x06, 0x09, 0x60, 0x86,
	0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x01, 0x05,
	0x00, 0x04, 0x20
};

// 用一组公钥(n)验签，成功返回 true
bool VerifyWithModulus(
	const uint8_t* SignatureBytes,   // 256 字节大端签名
	const uint8_t* ComputedHash,     // 32 字节 SHA256
	const std::vector<detail::Limb>& N)
{
	using namespace detail;

	const std::vector<Limb> S = FromBigEndianBytes(SignatureBytes, 256);
	const std::vector<Limb> EM = ModPow(S, 65537u, N);

	uint8_t EmBytes[256];
	ToBigEndianBytes(EM, EmBytes, sizeof(EmBytes));

	// 与原始实现一致：在解密块中搜索 DigestInfo 前缀，再比较尾部 32 字节哈希
	for (size_t i = 0; i + 19 + 32 <= sizeof(EmBytes); ++i)
	{
		if (std::memcmp(EmBytes + i, kSha256DigestInfoPrefix, 19) == 0)
		{
			return std::memcmp(EmBytes + i + 19, ComputedHash, 32) == 0;
		}
	}
	return false;
}

// ============================================================
// ISO8601 -> unix 秒（支持 "YYYY-MM-DDTHH:MM:SS[.fff][Z|±hh:mm]"）
// ============================================================

int64_t ParseIso8601UnixSeconds(const std::string& Text)
{
	if (Text.empty())
	{
		return 0;
	}
	int Y = 0, Mo = 0, D = 0, H = 0, Mi = 0, S = 0;
	int OffsetMinutes = 0;

	char Ch;
	int Matched = 0;
	if (sscanf(Text.c_str(), "%d-%d-%dT%d:%d:%d%c", &Y, &Mo, &D, &H, &Mi, &S, &Ch) >= 6)
	{
		Matched = 1;
		// 时区偏移只可能出现在 'T' 之后的时间部分后面。
		// 从 'T' 后的 HH:MM:SS[.fff] 末尾继续查找 'Z' / '+HH[:MM]'，
		// 避免把日期部分的连字符 '-' 误当作时区偏移。
		const char* P = Text.c_str();
		const char* TPos = std::strchr(P, 'T');
		const char* Q = TPos ? TPos + 1 : P;
		while (*Q && ((*Q >= '0' && *Q <= '9') || *Q == ':' || *Q == '.'))
		{
			++Q;
		}
		if (*Q == 'Z' || *Q == 'z')
		{
			OffsetMinutes = 0;
		}
		else if (*Q == '+' || *Q == '-')
		{
			int Th = 0, Tm = 0;
			if (sscanf(Q, "%c%d:%d", &Ch, &Th, &Tm) == 3 ||
				sscanf(Q, "%c%d", &Ch, &Th) == 2)
			{
				OffsetMinutes = Th * 60 + Tm;
				if (*Q == '-')
				{
					OffsetMinutes = -OffsetMinutes;
				}
			}
		}
	}
	if (!Matched)
	{
		return 0;
	}

	// days_from_civil（Howard Hinnant）：March-based year, m>2 偏移 -3
	const unsigned M = static_cast<unsigned>(Mo);
	unsigned Ym = static_cast<unsigned>(Y);
	if (M <= 2)
	{
		--Ym;
	}
	const int Era = (Ym >= 0 ? static_cast<int>(Ym) : static_cast<int>(Ym) - 399) / 400;
	const unsigned Yoe = static_cast<unsigned>(static_cast<int>(Ym) - Era * 400);
	const unsigned AdjM = M > 2 ? (M - 3u) : (M + 9u);
	const unsigned DoY = (153u * AdjM + 2u) / 5u + static_cast<unsigned>(D) - 1u;
	const unsigned DoE = Yoe * 365u + Yoe / 4u - Yoe / 100u + DoY;
	const int64_t Days = static_cast<int64_t>(Era) * 146097 + static_cast<int64_t>(DoE) - 719468;

	int64_t Unix = Days * 86400 + H * 3600 + Mi * 60 + S - OffsetMinutes * 60;
	return Unix;
}

// ============================================================
// 本地加密密钥（机器指纹 + 盐值 -> SHA256 hex）
// ============================================================

const char kLocalDataSalt[] = "WNB_2024_L1c3ns3_S3cur1ty_S4lt";

// 打包机固化令牌 HMAC 密钥（库内私有，外部无法伪造 build_meta.wnb）。
// 以 XOR 0x5A 混淆存储（运行时应答式还原），避免 strings 直接提取明文。
static const uint8_t kBuildMetaHmacKeyObfuscated[] = {
	0x0D, 0x14, 0x18, 0x05, 0x68, 0x6A, 0x68, 0x6E, 0x05, 0x18,
	0x2F, 0x33, 0x36, 0x3E, 0x05, 0x17, 0x3F, 0x2E, 0x3B, 0x05,
	0x12, 0x17, 0x1B, 0x19, 0x05, 0x09, 0x69, 0x39, 0x28, 0x69,
	0x2E, 0x05, 0x11, 0x3F, 0x23, 0x05, 0x2C, 0x68
};

std::string GetBuildMetaHmacKey()
{
	std::string Key;
	Key.reserve(sizeof(kBuildMetaHmacKeyObfuscated));
	for (size_t i = 0; i < sizeof(kBuildMetaHmacKeyObfuscated); ++i)
	{
		Key += static_cast<char>(kBuildMetaHmacKeyObfuscated[i] ^ 0x5A);
	}
	return Key;
}

std::string DeriveLocalKey()
{
	const std::string MachineId = GetMachineId();
	const std::string KeySource = MachineId + kLocalDataSalt;
	uint8_t Hash[32];
	Sha256(reinterpret_cast<const uint8_t*>(KeySource.data()), KeySource.size(), Hash);
	return ToHexUpper(Hash, 32);
}

// HMAC-SHA256（标准 RFC 2104），输出大写十六进制
std::string HmacSha256Hex(const std::string& Key, const std::string& Data)
{
	uint8_t K[64] = { 0 };
	if (Key.size() > 64)
	{
		Sha256(reinterpret_cast<const uint8_t*>(Key.data()), Key.size(), K);
	}
	else
	{
		std::memcpy(K, Key.data(), Key.size());
	}

	uint8_t InnerPad[64];
	uint8_t OuterPad[64];
	for (int i = 0; i < 64; ++i)
	{
		InnerPad[i] = K[i] ^ 0x36;
		OuterPad[i] = K[i] ^ 0x5c;
	}

	uint8_t InnerHash[32];
	{
		WNBSha256 Ctx;
		Ctx.Update(InnerPad, 64);
		Ctx.Update(reinterpret_cast<const uint8_t*>(Data.data()), static_cast<uint32_t>(Data.size()));
		Ctx.Final(InnerHash);
	}

	uint8_t OuterHash[32];
	{
		WNBSha256 Ctx;
		Ctx.Update(OuterPad, 64);
		Ctx.Update(InnerHash, 32);
		Ctx.Final(OuterHash);
	}
	return ToHexUpper(OuterHash, 32);
}

// 常量时间比较，避免时序攻击（长度不同直接失败）
bool ConstantTimeEqual(const std::string& A, const std::string& B)
{
	if (A.size() != B.size())
	{
		return false;
	}
	uint8_t Diff = 0;
	for (size_t i = 0; i < A.size(); ++i)
	{
		Diff |= static_cast<uint8_t>(A[i]) ^ static_cast<uint8_t>(B[i]);
	}
	return Diff == 0;
}

// ============================================================
// 库内权威授权状态（水印/GPU 降级的唯一裁决来源）
// ============================================================

std::mutex g_LicenseStateLock;
LicenseStatus g_LicenseStatus = LicenseStatus::NotChecked;
LicenseInfo g_LicenseInfo;
std::string g_RunRecordPath;
// 打包机机器码（构建固化标记）。非空时机器绑定以该值为准，空则用当前运行机器码。
std::string g_BindMachineId;

// 读取并解密运行记录（格式: timestamp|machineId_hash），返回上次运行 unix 秒；无记录返回 0
int64_t LoadRunRecordFile(const std::string& Path)
{
	FILE* File = std::fopen(Path.c_str(), "rb");
	if (!File)
	{
		return 0;
	}
	std::fseek(File, 0, SEEK_END);
	const long FileSize = std::ftell(File);
	std::fseek(File, 0, SEEK_SET);
	if (FileSize <= 0 || FileSize > 65536)
	{
		std::fclose(File);
		return 0;
	}
	std::string Encrypted(static_cast<size_t>(FileSize), '\0');
	const size_t ReadBytes = std::fread(&Encrypted[0], 1, static_cast<size_t>(FileSize), File);
	std::fclose(File);
	if (ReadBytes == 0)
	{
		return 0;
	}
	const std::string Plain = LicenseDecrypt(Encrypted);
	if (Plain.empty())
	{
		return 0;
	}
	const size_t Bar = Plain.find('|');
	if (Bar == std::string::npos)
	{
		return 0;
	}
	int64_t Timestamp = 0;
	try
	{
		Timestamp = std::stoll(Plain.substr(0, Bar));
	}
	catch (...)
	{
		return 0;
	}
	return Timestamp > 0 ? Timestamp : 0;
}

// 加密保存运行记录
void SaveRunRecordFile(const std::string& Path, int64_t NowUnixSeconds)
{
	const std::string MachineId = GetMachineId();
	const std::string Plain = std::to_string(NowUnixSeconds) + "|" + MachineId.substr(0, 16);
	const std::string Encrypted = LicenseEncrypt(Plain);
	FILE* File = std::fopen(Path.c_str(), "wb");
	if (!File)
	{
		return;
	}
	std::fwrite(Encrypted.data(), 1, Encrypted.size(), File);
	std::fclose(File);
}

} // namespace

// ============================================================
// 公共 API
// ============================================================

void SetLogCallback(LogFn InFn, void* InUserData)
{
	g_LogFn = InFn;
	g_LogUserData = InUserData;
}

std::string ToHexUpper(const uint8_t* Data, size_t Length)
{
	static const char Digits[] = "0123456789ABCDEF";
	std::string Out;
	Out.reserve(Length * 2);
	for (size_t i = 0; i < Length; ++i)
	{
		Out += Digits[Data[i] >> 4];
		Out += Digits[Data[i] & 0xF];
	}
	return Out;
}

bool LicenseParseContent(const std::string& FileContent, LicenseInfo& OutInfo)
{
	// 两段式：第一行 Base64 签名，其后 JSON 数据
	const size_t NewlineIdx = FileContent.find('\n');
	if (NewlineIdx == std::string::npos)
	{
		return false;
	}

	const std::string SignatureLine = FileContent.substr(0, NewlineIdx);
	std::string JsonContent = FileContent.substr(NewlineIdx + 1);
	// 去除首尾空白
	JsonContent = JsonContent.substr(0, JsonContent.find_last_not_of(" \t\r\n") + 1);

	if (SignatureLine.empty() || JsonContent.empty())
	{
		return false;
	}

	detail::MiniJson::Value Root;
	if (!detail::MiniJson::Parse(JsonContent, Root))
	{
		return false;
	}

	OutInfo = LicenseInfo();
	OutInfo.SignatureBase64 = SignatureLine;

	if (const auto* V = Root.Find("license_key")) { OutInfo.LicenseKey = V->Kind == detail::MiniJson::Value::Type::String ? V->Str : std::string(); }
	if (const auto* V = Root.Find("license_type")) { OutInfo.LicenseType = V->Kind == detail::MiniJson::Value::Type::String ? V->Str : std::string(); }
	if (const auto* V = Root.Find("issue_date")) { OutInfo.IssueDate = V->Kind == detail::MiniJson::Value::Type::String ? V->Str : std::string(); }
	if (const auto* V = Root.Find("expire_date")) { OutInfo.ExpireDate = V->Kind == detail::MiniJson::Value::Type::String ? V->Str : std::string(); }
	if (const auto* V = Root.Find("machine_id")) { OutInfo.MachineId = V->Kind == detail::MiniJson::Value::Type::String ? V->Str : std::string(); }
	if (const auto* V = Root.Find("time_anchor")) { OutInfo.TimeAnchor = V->Kind == detail::MiniJson::Value::Type::String ? V->Str : std::string(); }

	if (const auto* Customer = Root.Find("customer"))
	{
		if (Customer->Kind == detail::MiniJson::Value::Type::Object)
		{
			if (const auto* V = Customer->Find("name")) { OutInfo.CustomerName = V->Kind == detail::MiniJson::Value::Type::String ? V->Str : std::string(); }
			if (const auto* V = Customer->Find("company")) { OutInfo.CustomerCompany = V->Kind == detail::MiniJson::Value::Type::String ? V->Str : std::string(); }
			if (const auto* V = Customer->Find("tax_id")) { OutInfo.CustomerTaxId = V->Kind == detail::MiniJson::Value::Type::String ? V->Str : std::string(); }
			if (const auto* V = Customer->Find("email")) { OutInfo.CustomerEmail = V->Kind == detail::MiniJson::Value::Type::String ? V->Str : std::string(); }
		}
	}

	if (const auto* Features = Root.Find("features"))
	{
		if (Features->Kind == detail::MiniJson::Value::Type::Array)
		{
			for (const auto& F : Features->Array)
			{
				OutInfo.Features.push_back(F.Kind == detail::MiniJson::Value::Type::String ? F.Str : std::string());
			}
		}
	}

	OutInfo.IssueTimestamp = ParseIso8601UnixSeconds(OutInfo.IssueDate);
	OutInfo.ExpireTimestamp = ParseIso8601UnixSeconds(OutInfo.ExpireDate);
	return true;
}

bool LicenseVerifySignature(const std::string& JsonContent, const std::string& SignatureBase64)
{
	std::vector<uint8_t> SignatureBytes;
	if (!Base64Decode(SignatureBase64, SignatureBytes))
	{
		return false;
	}
	if (SignatureBytes.size() != 256)
	{
		return false;
	}

	uint8_t ComputedHash[32];
	Sha256(reinterpret_cast<const uint8_t*>(JsonContent.data()), JsonContent.size(), ComputedHash);

	// 公钥数组为 little-endian 表示，同时尝试两种解释以兼容服务器端字节序
	std::vector<detail::Limb> NLe;
	NLe.reserve(64);
	for (int i = 0; i < 64; ++i)
	{
		uint32_t W = 0;
		for (int j = 0; j < 4; ++j)
		{
			W |= static_cast<uint32_t>(kPublicModulus[i * 4 + j]) << (j * 8);
		}
		NLe.push_back(W);
	}
	detail::Normalize(NLe);

	if (VerifyWithModulus(SignatureBytes.data(), ComputedHash, NLe))
	{
		return true;
	}

	// 反向解释（若原始数组实为大端）
	uint8_t Reversed[256];
	for (int i = 0; i < 256; ++i)
	{
		Reversed[i] = kPublicModulus[255 - i];
	}
	std::vector<detail::Limb> NBe = detail::FromBigEndianBytes(Reversed, 256);
	return VerifyWithModulus(SignatureBytes.data(), ComputedHash, NBe);
}

std::string LicenseGetMachineId()
{
	return GetMachineId();
}

bool LicenseCheckExpiry(const LicenseInfo& Info, int64_t NowUnixSeconds, LicenseStatus& OutStatus)
{
	if (Info.ExpireTimestamp == 0)
	{
		// 无到期时间视为永久授权
		OutStatus = LicenseStatus::Valid;
		return true;
	}
	const int64_t DiffSeconds = Info.ExpireTimestamp - NowUnixSeconds;
	OutStatus = (DiffSeconds < 0) ? LicenseStatus::Expired : LicenseStatus::Valid;
	return DiffSeconds >= 0;
}

bool LicenseCheckTimeTampering(
	const LicenseInfo& Info,
	int64_t LastRunUnixSeconds,
	int64_t BootUnixSeconds,
	int64_t NowUnixSeconds)
{
	bool bTampered = false;
	if (Info.IssueTimestamp != 0 && NowUnixSeconds < Info.IssueTimestamp)
	{
		bTampered = true;
	}
	if (LastRunUnixSeconds > 0 && NowUnixSeconds < LastRunUnixSeconds)
	{
		bTampered = true;
	}
	if (BootUnixSeconds > 0 && NowUnixSeconds < BootUnixSeconds)
	{
		bTampered = true;
	}
	const int64_t AnchorTime = ParseIso8601UnixSeconds(Info.TimeAnchor);
	if (AnchorTime != 0 && NowUnixSeconds < AnchorTime)
	{
		bTampered = true;
	}
	return !bTampered;
}

int64_t LicenseGetSystemBootTime()
{
	return GetSystemBootTime();
}

std::string LicenseEncrypt(const std::string& PlainText)
{
	const std::string Key = DeriveLocalKey();
	std::vector<uint8_t> Encrypted(PlainText.size());
	for (size_t i = 0; i < PlainText.size(); ++i)
	{
		Encrypted[i] = static_cast<uint8_t>(PlainText[i]) ^ static_cast<uint8_t>(Key[i % Key.size()]);
	}
	return Base64Encode(Encrypted.data(), Encrypted.size());
}

std::string LicenseDecrypt(const std::string& CipherBase64)
{
	std::vector<uint8_t> Decrypted;
	if (!Base64Decode(CipherBase64, Decrypted))
	{
		return std::string();
	}
	const std::string Key = DeriveLocalKey();
	std::string Plain;
	Plain.reserve(Decrypted.size());
	for (size_t i = 0; i < Decrypted.size(); ++i)
	{
		Plain += static_cast<char>(Decrypted[i] ^ static_cast<uint8_t>(Key[i % Key.size()]));
	}
	return Plain;
}

LicenseStatus LicenseLoadAndCheck(const std::string& FileContent, bool /*bCheckMachineBinding*/)
{
	std::lock_guard<std::mutex> Lock(g_LicenseStateLock);
	g_LicenseStatus = LicenseStatus::Invalid;
	g_LicenseInfo = LicenseInfo();

	LicenseInfo Info;
	if (!LicenseParseContent(FileContent, Info))
	{
		return g_LicenseStatus;
	}

	// 验签：文件内容首行为 Base64 签名，其后为 JSON 数据
	const size_t NewlineIdx = FileContent.find('\n');
	if (NewlineIdx == std::string::npos)
	{
		return g_LicenseStatus;
	}
	const std::string JsonContent = FileContent.substr(NewlineIdx + 1);
	if (!LicenseVerifySignature(JsonContent, Info.SignatureBase64))
	{
		return g_LicenseStatus;
	}

	// 机器绑定：始终强制检查（bCheckMachineBinding 参数仅保留 ABI 兼容，不再作为开关，
	// 防止客户通过传 false 跳过绑定）。比对对象优先为固化的打包机机器码（打包版）。
	if (!Info.MachineId.empty())
	{
		const std::string& BindId = g_BindMachineId.empty() ? GetMachineId() : g_BindMachineId;
		if (BindId != Info.MachineId)
		{
			return g_LicenseStatus;
		}
	}

	const int64_t NowUnix = static_cast<int64_t>(std::time(nullptr));
	const int64_t LastRunUnix = g_RunRecordPath.empty() ? 0 : LoadRunRecordFile(g_RunRecordPath);

	// 到期检查（永久授权返回 Valid）
	LicenseStatus ExpiryStatus = LicenseStatus::Valid;
	if (!LicenseCheckExpiry(Info, NowUnix, ExpiryStatus))
	{
		g_LicenseInfo = Info;
		g_LicenseStatus = LicenseStatus::Expired;
		return g_LicenseStatus;
	}

	// 时间篡改检测（时间锚点 + 上次运行记录 + 系统启动时间）
	if (!LicenseCheckTimeTampering(Info, LastRunUnix, GetSystemBootTime(), NowUnix))
	{
		g_LicenseInfo = Info;
		g_LicenseStatus = LicenseStatus::TimeTampered;
		return g_LicenseStatus;
	}

	g_LicenseInfo = Info;
	g_LicenseStatus = LicenseStatus::Valid;

	// 保存运行记录（供下次启动的时间篡改检测）
	if (!g_RunRecordPath.empty())
	{
		SaveRunRecordFile(g_RunRecordPath, NowUnix);
	}
	return g_LicenseStatus;
}

LicenseStatus LicenseGetStatus()
{
	std::lock_guard<std::mutex> Lock(g_LicenseStateLock);
	return g_LicenseStatus;
}

void LicenseSetRunRecordPath(const std::string& Path)
{
	std::lock_guard<std::mutex> Lock(g_LicenseStateLock);
	g_RunRecordPath = Path;
}

std::string LicenseBuildMachineToken()
{
	const std::string MachineId = GetMachineId();
	const std::string Mac = HmacSha256Hex(GetBuildMetaHmacKey(), MachineId);
	return MachineId + ":" + Mac;
}

// 校验打包机固化令牌（内部函数，不导出）。合法返回 true 并输出机器码。
static bool LicenseValidateBuildMachineToken(const std::string& Token, std::string& OutMachineId)
{
	if (Token.empty() || Token.size() > 4096)
	{
		return false;
	}
	const size_t ColonIdx = Token.rfind(':');
	if (ColonIdx == std::string::npos || ColonIdx == 0)
	{
		return false;
	}
	const std::string MachineId = Token.substr(0, ColonIdx);
	const std::string Mac = Token.substr(ColonIdx + 1);
	if (MachineId.empty() || Mac.size() != 64)
	{
		return false;
	}
	const std::string Expected = HmacSha256Hex(GetBuildMetaHmacKey(), MachineId);
	if (!ConstantTimeEqual(Expected, Mac))
	{
		return false;
	}
	OutMachineId = MachineId;
	return true;
}

void LicenseSetBindMachineToken(const std::string& Token)
{
	std::string OutMachineId;
	const bool bValid = LicenseValidateBuildMachineToken(Token, OutMachineId);
	std::lock_guard<std::mutex> Lock(g_LicenseStateLock);
	// 合法令牌绑定其机器码；非法（伪造/篡改/缺失）设置永不匹配哨兵值，
	// 使机器绑定必然失败 → 水印。不回退当前运行机器码，
	// 确保打包产物必须携带有效构建标记才能免水印。
	g_BindMachineId = bValid ? OutMachineId : std::string("WNB-INVALID-BIND");
}

void LicensePeriodicCheck()
{
	std::lock_guard<std::mutex> Lock(g_LicenseStateLock);
	if (g_LicenseStatus == LicenseStatus::NotChecked
		|| g_LicenseStatus == LicenseStatus::Invalid
		|| g_LicenseStatus == LicenseStatus::NoLicense)
	{
		return;
	}
	const int64_t NowUnix = static_cast<int64_t>(std::time(nullptr));

	// 到期重检
	LicenseStatus ExpiryStatus = LicenseStatus::Valid;
	if (!LicenseCheckExpiry(g_LicenseInfo, NowUnix, ExpiryStatus))
	{
		g_LicenseStatus = LicenseStatus::Expired;
		return;
	}

	// 时间篡改重检（周期内不回写运行记录，仅比对启动时间与时间锚点）
	if (!LicenseCheckTimeTampering(g_LicenseInfo, 0, GetSystemBootTime(), NowUnix))
	{
		g_LicenseStatus = LicenseStatus::TimeTampered;
	}
}

void LicenseReset()
{
	std::lock_guard<std::mutex> Lock(g_LicenseStateLock);
	g_LicenseStatus = LicenseStatus::NotChecked;
	g_LicenseInfo = LicenseInfo();
}

// 运行时引擎信息查询（中性探针：叠加层绘制时调用）
bool WNBGetEngineInfo(const char** OutInfo)
{
	if (OutInfo)
	{
		*OutInfo = "WebNativeBrowser";
	}
	return true;
}

// 会话标识查询（中性探针：叠加层绘制时调用）
bool WNBGetSessionId(char* OutBuf, int32_t OutBufLen)
{
	if (OutBuf && OutBufLen > 0)
	{
		const std::string MachineId = GetMachineId();
		const std::string Session = MachineId.substr(0, 16);
		const size_t CopyLen = std::min<size_t>(
			static_cast<size_t>(OutBufLen - 1), Session.size());
		std::memcpy(OutBuf, Session.data(), CopyLen);
		OutBuf[CopyLen] = '\0';
	}
	return true;
}

bool WNBGetRuntimeBadge(const char** OutText)
{
	if (IsEditorProcess())
	{
		return false;
	}
	std::lock_guard<std::mutex> Lock(g_LicenseStateLock);
	// 仅授权有效时无水印；其余状态（含 NotChecked）一律显示水印，
	// 防止客户通过 LicenseReset()/不初始化 回到 NotChecked 免水印。
	if (g_LicenseStatus == LicenseStatus::Valid)
	{
		return false;
	}
	if (OutText)
	{
		*OutText = kBrandText;
	}
	return true;
}

void Sha256(const uint8_t* Data, size_t Length, uint8_t OutHash[32])
{
	WNBSha256::HashBuffer(Data, static_cast<uint32_t>(Length), OutHash);
}

} // namespace wnb
