// Copyright (c) 2026 StarTechnology. All rights reserved.

// WebNativeBrowser 授权管理器 - 离线验证 + 防时间篡改
#include "LicenseManager.h"
#include "LicensePublicKey.h"
#include "WebNativeLog.h"

#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/DateTime.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformMemory.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonReader.h"
#include "Misc/Base64.h"
#include "Interfaces/IPluginManager.h"
#include "Containers/StringConv.h"
#include "WNBSHA256.h"

// RSA 模块
#include "RSA.h"
#include "Misc/IEngineCrypto.h"
#include "GenericPlatform/GenericPlatformMisc.h"

#if PLATFORM_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <intrin.h>
// windows.h 定义了 GetComputerName/GetEnvironmentVariable 宏, 与 UE API 冲突
#ifdef GetComputerName
#undef GetComputerName
#endif
#ifdef GetEnvironmentVariable
#undef GetEnvironmentVariable
#endif
#elif PLATFORM_LINUX
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#endif

// 硬编码盐值 (用于本地运行记录加密,不影响RSA验证安全性)
const FString FWebNativeBrowserLicenseManager::LocalDataSalt = TEXT("WNB_2024_L1c3ns3_S3cur1ty_S4lt");

// ============================================================
// 单例
// ============================================================

FWebNativeBrowserLicenseManager& FWebNativeBrowserLicenseManager::Get()
{
    static FWebNativeBrowserLicenseManager Instance;
    return Instance;
}

// ============================================================
// 初始化
// ============================================================

void FWebNativeBrowserLicenseManager::Initialize()
{
    if (bInitialized)
    {
        return;
    }

    bInitialized = true;

#if WITH_EDITOR
    // 0. 编辑器下生成机器码文件 (供开发者复制发送给授权方,打包后不需要)
    GenerateMachineIdFile();
#endif

    // 1. 加载本地运行记录 (防时间篡改)
    LoadRunRecord();

    // 2. 查找并解析授权文件
    const FString LicensePath = GetLicenseFilePath();
    UE_LOG(LogWebNative, Display, TEXT("=== WebNativeBrowser 授权验证 ==="));
    UE_LOG(LogWebNative, Display, TEXT("授权文件路径: %s"), *LicensePath);
    UE_LOG(LogWebNative, Display, TEXT("文件存在: %s"), FPaths::FileExists(LicensePath) ? TEXT("是") : TEXT("否"));

    if (FPaths::FileExists(LicensePath))
    {
        if (ParseLicenseFile(LicensePath))
        {
            // 脱敏显示授权码: 只显示前4段和后1段, 中间隐藏
            FString MaskedKey = LicenseInfo.LicenseKey;
            {
                TArray<FString> Parts;
                MaskedKey.ParseIntoArray(Parts, TEXT("-"));
                if (Parts.Num() >= 5)
                {
                    MaskedKey = FString::Printf(TEXT("%s-%s-****-****-%s"), *Parts[0], *Parts[1], *Parts[4]);
                }
                else if (MaskedKey.Len() > 8)
                {
                    MaskedKey = MaskedKey.Left(4) + TEXT("-****-") + MaskedKey.Right(4);
                }
            }
            // 机器码只显示后4位
            const FString MaskedMachineId = LicenseInfo.MachineId.IsEmpty() ? TEXT("(浮动授权)") : TEXT("****") + LicenseInfo.MachineId.Right(4);
            const FString ExpireStr = LicenseInfo.ExpireDate.IsEmpty() ? TEXT("永久") : LicenseInfo.ExpireDate;

            // 概要日志 (Display - Shipping可见, 不含敏感信息)
            UE_LOG(LogWebNative, Display, TEXT("授权: %s | 企业: %s | 类型: %s | 到期: %s | 机器码: %s"),
                *MaskedKey, *LicenseInfo.CustomerName, *LicenseInfo.LicenseType, *ExpireStr, *MaskedMachineId);

            // 详细信息 (Verbose - 仅Development/Debug可见, 用于排查)
            UE_LOG(LogWebNative, Verbose, TEXT("--- 授权文件详细信息 ---"));
            UE_LOG(LogWebNative, Verbose, TEXT("授权码: %s"), *LicenseInfo.LicenseKey);
            UE_LOG(LogWebNative, Verbose, TEXT("企业名称: %s"), *LicenseInfo.CustomerName);
            const FString CompanyName = LicenseInfo.CustomerCompany.IsEmpty() ? TEXT("(无)") : LicenseInfo.CustomerCompany;
            UE_LOG(LogWebNative, Verbose, TEXT("组织: %s"), *CompanyName);
            const FString TaxId = LicenseInfo.CustomerTaxId.IsEmpty() ? TEXT("(无)") : LicenseInfo.CustomerTaxId;
            UE_LOG(LogWebNative, Verbose, TEXT("税号: %s"), *TaxId);
            const FString Email = LicenseInfo.CustomerEmail.IsEmpty() ? TEXT("(无)") : LicenseInfo.CustomerEmail;
            UE_LOG(LogWebNative, Verbose, TEXT("邮箱: %s"), *Email);
            UE_LOG(LogWebNative, Verbose, TEXT("授权类型: %s"), *LicenseInfo.LicenseType);
            UE_LOG(LogWebNative, Verbose, TEXT("发行时间: %s"), *LicenseInfo.IssueDate);
            UE_LOG(LogWebNative, Verbose, TEXT("到期时间: %s"), *ExpireStr);
            UE_LOG(LogWebNative, Verbose, TEXT("绑定机器码: %s"), *MaskedMachineId);

            // 3. 验证RSA签名
            if (VerifySignature(RawJsonContent, LicenseInfo.SignatureBase64))
            {
                UE_LOG(LogWebNative, Display, TEXT("RSA签名验证: 通过"));

#if WITH_EDITOR
                // 4. 编辑器环境: 验证机器指纹 (防止授权文件跨机器复制)
                if (!LicenseInfo.MachineId.IsEmpty())
                {
                    const FString CurrentMachineId = GetMachineId();
                    if (CurrentMachineId != LicenseInfo.MachineId)
                    {
                        UE_LOG(LogWebNative, Warning, TEXT("机器码不匹配! 授权绑定: %s, 当前机器: %s"),
                            *LicenseInfo.MachineId.Left(16), *CurrentMachineId.Left(16));
                        CurrentStatus = EWNBLicenseStatus::Invalid;
                        SaveRunRecord();
                        UE_LOG(LogWebNative, Display, TEXT("授权状态: 无效 (机器码不匹配)"));
                        UE_LOG(LogWebNative, Display, TEXT("=============================="));
                        return;
                    }
                    else
                    {
                        UE_LOG(LogWebNative, Display, TEXT("机器码验证: 匹配"));
                    }
                }
#endif
                // 5. 检查到期和时间篡改 (编辑器和打包后都检查)
                CheckExpiry();
                // 只有未过期时才检查时间篡改 (避免覆盖Expired状态)
                if (CurrentStatus != EWNBLicenseStatus::Expired)
                {
                    CheckTimeTampering();
                }
            }
            else
            {
                UE_LOG(LogWebNative, Warning, TEXT("RSA签名验证: 失败"));
                CurrentStatus = EWNBLicenseStatus::Invalid;
            }
        }
        else
        {
            UE_LOG(LogWebNative, Warning, TEXT("授权文件解析失败"));
            CurrentStatus = EWNBLicenseStatus::Invalid;
        }
    }
    else
    {
        UE_LOG(LogWebNative, Display, TEXT("未找到授权文件"));
        CurrentStatus = EWNBLicenseStatus::NoLicense;
    }

    // 打印最终授权状态
    UE_LOG(LogWebNative, Display, TEXT("--- 授权结果 ---"));
    UE_LOG(LogWebNative, Display, TEXT("授权状态: %s"), *GetStatusDescription());
    if (CurrentStatus == EWNBLicenseStatus::Valid)
    {
        if (LicenseInfo.DaysRemaining >= 0)
        {
            UE_LOG(LogWebNative, Display, TEXT("剩余天数: %d 天"), LicenseInfo.DaysRemaining);
        }
        else
        {
            UE_LOG(LogWebNative, Display, TEXT("剩余天数: 永久"));
        }
        UE_LOG(LogWebNative, Display, TEXT("水印显示: 否"));
    }
    else
    {
        UE_LOG(LogWebNative, Display, TEXT("水印显示: 是"));
    }
    UE_LOG(LogWebNative, Display, TEXT("=============================="));

    // 保存运行记录 (记录本次运行时间)
    SaveRunRecord();
}

// ============================================================
// 授权文件路径
// ============================================================

FString FWebNativeBrowserLicenseManager::GetLicenseFilePath() const
{
	// .pak 中 FindFiles 通配符不生效, 统一用 IterateDirectory 兜底
	auto FindLicenseFiles = [](const FString& Dir, TArray<FString>& OutFiles)
	{
		IFileManager::Get().FindFiles(OutFiles, *(Dir / TEXT("*.license")), true, false);
		if (OutFiles.Num() == 0)
		{
			IPlatformFile& PF = FPlatformFileManager::Get().GetPlatformFile();
			PF.IterateDirectory(*Dir, [&](const TCHAR* Path, bool bIsDir)
			{
				if (!bIsDir && FString(Path).EndsWith(TEXT(".license")))
					OutFiles.Add(FPaths::GetCleanFilename(Path));
				return true;
			});
		}
	};

	// --- 1. Saved/licenses/ (续期授权, 最高优先级) ---
	const FString SavedLicensesDir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("licenses"));
	TArray<FString> FoundFiles;
	FindLicenseFiles(SavedLicensesDir, FoundFiles);
	UE_LOG(LogWebNative, Display, TEXT("Saved/licenses/ found %d .license files"), FoundFiles.Num());
	if (FoundFiles.Num() > 0)
	{
		FoundFiles.Sort();
		return FPaths::Combine(SavedLicensesDir, FoundFiles[0]);
	}

	// --- 2. Plugin Content/webnative/licenses/ (packaged NonUFS deployment license) ---
	// Packaged builds stage the deployment license as a physical file under the
	// plugin Content directory.
	TSharedPtr<IPlugin> PackagedPlugin = IPluginManager::Get().FindPlugin(TEXT("WebNativeBrowser"));
	if (PackagedPlugin.IsValid())
	{
		const FString PluginLicensesDir = FPaths::Combine(
			PackagedPlugin->GetContentDir(), TEXT("webnative"), TEXT("licenses"));
		FoundFiles.Reset();
		FindLicenseFiles(PluginLicensesDir, FoundFiles);
		UE_LOG(LogWebNative, Display, TEXT("Plugin Content/webnative/licenses/ found %d .license files"), FoundFiles.Num());
		if (FoundFiles.Num() > 0)
		{
			FoundFiles.Sort();
			return FPaths::Combine(PluginLicensesDir, FoundFiles[0]);
		}
	}

	return FString();
}

// ============================================================
// 运行记录文件路径
// ============================================================

FString FWebNativeBrowserLicenseManager::GetRunRecordPath() const
{
    return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("WebNativeBrowser"), TEXT(".wnb_runtime"));
}

// ============================================================
// 解析授权文件
// ============================================================

bool FWebNativeBrowserLicenseManager::ParseLicenseFile(const FString& FilePath)
{
    FString FileContent;
    if (!FFileHelper::LoadFileToString(FileContent, *FilePath))
    {
        return false;
    }

    // 两段式格式: 第一行=Base64签名, 第二行起=JSON数据
    int32 NewlineIdx;
    if (!FileContent.FindChar(TEXT('\n'), NewlineIdx))
    {
        return false;
    }

    const FString SignatureLine = FileContent.Left(NewlineIdx).TrimStartAndEnd();
    // 跳过换行符
    const FString JsonContent = FileContent.Right(FileContent.Len() - NewlineIdx - 1);

    if (SignatureLine.IsEmpty() || JsonContent.IsEmpty())
    {
        return false;
    }

    // 保存原始JSON内容 (用于签名验证,不重新序列化)
    RawJsonContent = JsonContent;
    LicenseInfo.SignatureBase64 = SignatureLine;

    TSharedPtr<FJsonObject> JsonObject;
    TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonContent);
    if (!FJsonSerializer::Deserialize(Reader, JsonObject) || !JsonObject.IsValid())
    {
        return false;
    }

    // 安全地解析字段 (使用TryGet避免字段缺失时崩溃)
    JsonObject->TryGetStringField(TEXT("license_key"), LicenseInfo.LicenseKey);
    JsonObject->TryGetStringField(TEXT("license_type"), LicenseInfo.LicenseType);
    JsonObject->TryGetStringField(TEXT("issue_date"), LicenseInfo.IssueDate);
    JsonObject->TryGetStringField(TEXT("expire_date"), LicenseInfo.ExpireDate);
    JsonObject->TryGetStringField(TEXT("machine_id"), LicenseInfo.MachineId);
    JsonObject->TryGetStringField(TEXT("time_anchor"), LicenseInfo.TimeAnchor);

    // 客户信息
    const TSharedPtr<FJsonObject>* CustomerObj;
    if (JsonObject->TryGetObjectField(TEXT("customer"), CustomerObj) && CustomerObj->IsValid())
    {
        (*CustomerObj)->TryGetStringField(TEXT("name"), LicenseInfo.CustomerName);
        (*CustomerObj)->TryGetStringField(TEXT("company"), LicenseInfo.CustomerCompany);
        (*CustomerObj)->TryGetStringField(TEXT("tax_id"), LicenseInfo.CustomerTaxId);
        (*CustomerObj)->TryGetStringField(TEXT("email"), LicenseInfo.CustomerEmail);
    }

    // 功能列表
    const TArray<TSharedPtr<FJsonValue>>* FeaturesArray;
    if (JsonObject->TryGetArrayField(TEXT("features"), FeaturesArray))
    {
        for (const auto& Feature : *FeaturesArray)
        {
            LicenseInfo.Features.Add(Feature->AsString());
        }
    }

    // 解析时间 (检查返回值)
    if (!FDateTime::ParseIso8601(*LicenseInfo.IssueDate, LicenseInfo.IssueDateTime))
    {
        UE_LOG(LogWebNative, Warning, TEXT("解析发行时间失败: %s"), *LicenseInfo.IssueDate);
    }
    if (!FDateTime::ParseIso8601(*LicenseInfo.ExpireDate, LicenseInfo.ExpireDateTime))
    {
        UE_LOG(LogWebNative, Warning, TEXT("解析到期时间失败: %s"), *LicenseInfo.ExpireDate);
    }

    return true;
}

// ============================================================
// RSA 签名验证
// ============================================================

bool FWebNativeBrowserLicenseManager::VerifySignature(const FString& JsonContent, const FString& SignatureBase64)
{
    // 直接用原始JSON字节验证 (不重新序列化,确保与服务器签名时字节一致)
    // 服务器: PKCS#1 v1.5 + SHA256

    // 1. Base64 解码签名
    TArray<uint8> SignatureBytes;
    if (!FBase64::Decode(SignatureBase64, SignatureBytes))
    {
        return false;
    }

    if (SignatureBytes.Num() != 256) // RSA-2048 = 256字节
    {
        return false;
    }

    // 2. 转换JSON字符串为UTF8字节
    FTCHARToUTF8 Utf8Converter(*JsonContent);
    const uint8* DataPtr = reinterpret_cast<const uint8*>(Utf8Converter.Get());
    const int32 DataLen = Utf8Converter.Length();

    // 3. 计算SHA256哈希
    uint8 ComputedHash[32];
    FWNBSHA256::HashBuffer(DataPtr, static_cast<uint32>(DataLen), ComputedHash);

    // 4. 创建RSA公钥
    TArray<uint8> Modulus;
    Modulus.Append(WNB_License_PublicModulus, 256);

    TArray<uint8> Exponent;
    Exponent.Append(WNB_License_PublicExponent, 4);

    FRSAKeyHandle KeyHandle = FRSA::CreateKey(Exponent, TArray<uint8>(), Modulus);
    if (!KeyHandle)
    {
        return false;
    }

    // 5. 用公钥解密签名 (PKCS#1 v1.5: 解密后得到 DER(ASN.1(Hash)))
    TArray<uint8> Decrypted;
    const TArrayView<const uint8> SignatureView(SignatureBytes);
    const int32 Result = FRSA::DecryptPublic(SignatureView, Decrypted, KeyHandle);

    FRSA::DestroyKey(KeyHandle);

    if (Result <= 0 || Decrypted.Num() < 11)
    {
        return false;
    }

    // 6. 解析 PKCS#1 v1.5 的 DigestInfo 结构
    // DER格式: 30 31 30 0D 06 09 60 86 48 01 65 03 04 02 01 05 00 04 20 [32字节哈希]
    // 其中 SHA256 的 OID 固定为: 30 31 30 0D 06 09 60 86 48 01 65 03 04 02 01 05 00 04 20
    // 总共 19 字节头 + 32 字节哈希 = 51 字节

    // PKCS#1 v1.5 签名格式: 0x00 0x01 [FF填充] 0x00 [DigestInfo]
    // 解密后的数据开头应该是 0x00 0x01 ... 0x00 [DigestInfo]
    // FRSA::DecryptPublic 可能已经去掉了 padding, 也可能没有
    // 我们直接搜索 DigestInfo 头

    // SHA256 DigestInfo 前缀 (19字节)
    static const uint8 Sha256DigestInfoPrefix[] = {
        0x30, 0x31, 0x30, 0x0D, 0x06, 0x09, 0x60, 0x86,
        0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x01, 0x05,
        0x00, 0x04, 0x20
    };

    // 在解密数据中查找 DigestInfo 前缀
    int32 HashOffset = INDEX_NONE;
    for (int32 i = 0; i <= Decrypted.Num() - 19 - 32; i++)
    {
        if (FMemory::Memcmp(Decrypted.GetData() + i, Sha256DigestInfoPrefix, 19) == 0)
        {
            HashOffset = i + 19;
            break;
        }
    }

    if (HashOffset == INDEX_NONE)
    {
        // 没找到DigestInfo,可能FRSA返回的是已去padding的纯哈希
        // 检查是否直接是32字节哈希
        if (Decrypted.Num() == 32)
        {
            return FMemory::Memcmp(Decrypted.GetData(), ComputedHash, 32) == 0;
        }
        return false;
    }

    // 7. 比较提取的哈希与计算的哈希
    return FMemory::Memcmp(Decrypted.GetData() + HashOffset, ComputedHash, 32) == 0;
}

// ============================================================
// 检查授权到期
// ============================================================

bool FWebNativeBrowserLicenseManager::CheckExpiry()
{
    // 如果没有到期时间,视为永久授权
    if (LicenseInfo.ExpireDate.IsEmpty())
    {
        LicenseInfo.DaysRemaining = -1; // 永久
        CurrentStatus = EWNBLicenseStatus::Valid;
        return true;
    }

    // 使用 UTC 时间比较 (服务器签发的日期为 UTC)
    const FDateTime Now = FDateTime::UtcNow();

    // 计算剩余天数
    LicenseInfo.DaysRemaining = (LicenseInfo.ExpireDateTime - Now).GetDays();

    if (Now > LicenseInfo.ExpireDateTime)
    {
        CurrentStatus = EWNBLicenseStatus::Expired;
        return false;
    }

    CurrentStatus = EWNBLicenseStatus::Valid;
    return true;
}

// ============================================================
// 防时间篡改检测
// ============================================================

bool FWebNativeBrowserLicenseManager::CheckTimeTampering()
{
    // 使用 UTC 时间比较 (服务器签发的日期为 UTC)
    const FDateTime Now = FDateTime::UtcNow();
    bool bTampered = false;

    // 检查1: 当前时间不能早于授权发行时间
    if (Now < LicenseInfo.IssueDateTime)
    {
        bTampered = true;
    }

    // 检查2: 当前时间不能早于上次运行时间
    if (bHasLastRunRecord && Now < LastRunTime)
    {
        bTampered = true;
    }

    // 检查3: 当前时间不能早于系统启动时间
    const FDateTime BootTime = GetSystemBootTime();
    if (BootTime.GetTicks() > 0 && Now < BootTime)
    {
        bTampered = true;
    }

    // 检查4: 当前时间不能比时间锚点早太多 (允许少量时差)
    FDateTime AnchorTime;
    if (FDateTime::ParseIso8601(*LicenseInfo.TimeAnchor, AnchorTime))
    {
        // 如果当前时间比发行时间还早,说明时间被回拨
        if (Now < AnchorTime)
        {
            bTampered = true;
        }
    }

    if (bTampered)
    {
        CurrentStatus = EWNBLicenseStatus::TimeTampered;
        return false;
    }

    return true;
}

// ============================================================
// 系统启动时间
// ============================================================

FDateTime FWebNativeBrowserLicenseManager::GetSystemBootTime() const
{
#if PLATFORM_WINDOWS
    // Windows: GetTickCount64 返回毫秒
    const uint64 TickCount = ::GetTickCount64();
    const FDateTime Now = FDateTime::UtcNow();
    return Now - FTimespan::FromMilliseconds(static_cast<int64>(TickCount));
#elif PLATFORM_LINUX
    // Linux: 读取 /proc/stat 的 btime
    FString StatContent;
    if (FFileHelper::LoadFileToString(StatContent, TEXT("/proc/stat")))
    {
        // 查找 btime 行
        int32 BtimeIndex = StatContent.Find(TEXT("btime"));
        if (BtimeIndex != INDEX_NONE)
        {
            FString BtimeStr = StatContent.Mid(BtimeIndex + 6).TrimStartAndEnd();
            int32 NewlineIndex;
            if (BtimeStr.FindChar(TEXT('\n'), NewlineIndex))
            {
                BtimeStr = BtimeStr.Left(NewlineIndex).TrimStartAndEnd();
            }
            const int64 BootTimestamp = FCString::Atoi64(*BtimeStr);
            if (BootTimestamp > 0)
            {
                return FDateTime::FromUnixTimestamp(BootTimestamp);
            }
        }
    }
    return FDateTime(0);
#else
    return FDateTime(0);
#endif
}

// ============================================================
// 生成机器码文件到插件目录
// ============================================================

void FWebNativeBrowserLicenseManager::GenerateMachineIdFile()
{
    const FString MachineId = GetMachineId();

    // --- 收集系统信息 (方便授权方识别是哪台电脑) ---

    // 当前登录用户名
    FString UserName = FPlatformMisc::GetEnvironmentVariable(TEXT("USERNAME"));
    if (UserName.IsEmpty())
    {
        UserName = FPlatformMisc::GetEnvironmentVariable(TEXT("USER"));
    }

    // 计算机名 (使用环境变量,避免 windows.h 宏冲突)
    FString ComputerName = FPlatformMisc::GetEnvironmentVariable(TEXT("COMPUTERNAME"));
    if (ComputerName.IsEmpty())
    {
        ComputerName = FPlatformMisc::GetEnvironmentVariable(TEXT("HOSTNAME"));
    }

    // 操作系统版本
    FString OSVersion = FPlatformMisc::GetOSVersion();
    FString OSName;
#if PLATFORM_WINDOWS
    OSName = TEXT("Windows");
#elif PLATFORM_LINUX
    OSName = TEXT("Linux");
#else
    OSName = TEXT("Unknown");
#endif

    // CPU型号
    FString CpuBrand = FPlatformMisc::GetCPUBrand();

    // 内存大小
    const FPlatformMemoryConstants& MemConstants = FPlatformMemory::GetConstants();
    const FString TotalRAM = FString::Printf(TEXT("%.1f GB"),
        static_cast<double>(MemConstants.TotalPhysicalGB));

    // 生成时间
    const FString GeneratedTime = FDateTime::Now().ToString(TEXT("%Y-%m-%d %H:%M:%S"));

    const FString Content = FString::Printf(TEXT(
        "========================================\n"
        "   WebNativeBrowser Machine Info\n"
        "========================================\n"
        "\n"
        "[Machine ID]      %s\n"
        "\n"
        "--- System Information ---\n"
        "User Name:        %s\n"
        "Computer Name:    %s\n"
        "OS:               %s %s\n"
        "CPU:              %s\n"
        "Total RAM:        %s\n"
        "Generated Time:   %s\n"
        "\n"
        "========================================\n"
        "Please send this file to the license\n"
        "provider to get your license file.\n"
        "\n"
        "请将此文件发送给授权方以获取授权文件。\n"
        "========================================\n"
    ),
        *MachineId,
        *UserName,
        *ComputerName,
        *OSName, *OSVersion,
        *CpuBrand,
        *TotalRAM,
        *GeneratedTime
    );

    // 生成 机器码文件到 Saved/licenses/ (不参与打包,每台机器独立)
    // 文件名格式: 计算机名_用户名_machine_id.dat (方便授权方识别)
    const FString LicensesDir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("licenses"));
    IFileManager::Get().MakeDirectory(*LicensesDir, true);
    const FString FileName = FString::Printf(TEXT("%s_%s_machine_id.dat"), *ComputerName, *UserName);
    const FString FilePath = FPaths::Combine(LicensesDir, *FileName);

    // 如果文件已存在,不覆盖
    if (FPaths::FileExists(FilePath))
    {
        return;
    }

    if (FFileHelper::SaveStringToFile(Content, *FilePath, FFileHelper::EEncodingOptions::ForceUTF8))
    {
        UE_LOG(LogWebNative, Log, TEXT("机器码文件已生成: %s"), *FilePath);
    }
    else
    {
        UE_LOG(LogWebNative, Warning, TEXT("机器码文件写入失败: %s"), *FilePath);
    }
}

// ============================================================
// 机器指纹生成
// ============================================================

FString FWebNativeBrowserLicenseManager::GetMachineId()
{
    FString RawId;

#if PLATFORM_WINDOWS
    // --- 1. CPUID (硬件级CPU标识,不依赖操作系统) ---
    int32 CpuInfo[4] = { 0 };
    // Leaf 0: CPU厂商字符串 (如 "GenuineIntel", "AuthenticAMD")
    __cpuid(CpuInfo, 0);
    char Vendor[13] = { 0 };
    memcpy(Vendor + 0, &CpuInfo[1], 4);
    memcpy(Vendor + 4, &CpuInfo[3], 4);
    memcpy(Vendor + 8, &CpuInfo[2], 4);

    // Leaf 1: CPU功能信息 (包含family/model/stepping,同型号CPU也可能有微小差异)
    __cpuid(CpuInfo, 1);
    char CpuFeatures[16];
    FCStringAnsi::Sprintf(CpuFeatures, "%08X%08X", CpuInfo[0], CpuInfo[3]);

    // --- 2. BIOS系统序列号 (重装系统/换显卡/改计算机名都不变) ---
    FString BiosSerial;
    HKEY hKey;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS", 0, KEY_READ, &hKey) == ERROR_SUCCESS)
    {
        WCHAR ValueBuffer[256] = { 0 };
        DWORD ValueSize = sizeof(ValueBuffer);
        if (RegQueryValueExW(hKey, L"SystemSerialNumber", nullptr, nullptr, reinterpret_cast<LPBYTE>(ValueBuffer), &ValueSize) == ERROR_SUCCESS)
        {
            BiosSerial = FString(ValueBuffer);
        }
        RegCloseKey(hKey);
    }

    // --- 3. 主板产品名称 (辅助标识,换主板才变) ---
    FString BaseboardProduct;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS", 0, KEY_READ, &hKey) == ERROR_SUCCESS)
    {
        WCHAR ValueBuffer[256] = { 0 };
        DWORD ValueSize = sizeof(ValueBuffer);
        if (RegQueryValueExW(hKey, L"BaseBoardProduct", nullptr, nullptr, reinterpret_cast<LPBYTE>(ValueBuffer), &ValueSize) == ERROR_SUCCESS)
        {
            BaseboardProduct = FString(ValueBuffer);
        }
        RegCloseKey(hKey);
    }

    // 组合: CPUID厂商 + CPU功能特征 + BIOS序列号 + 主板产品名
    // 不含: 计算机名、卷序列号、显卡信息 → 重装系统/换显卡/改名都不影响
    RawId = FString::Printf(TEXT("%s|%s|%s|%s"),
        UTF8_TO_TCHAR(Vendor),
        UTF8_TO_TCHAR(CpuFeatures),
        *BiosSerial,
        *BaseboardProduct);

#elif PLATFORM_LINUX
    // --- 1. CPUID (与Windows一致,硬件级标识) ---
    // Linux下通过/proc/cpuinfo获取
    FString CpuInfo;
    FFileHelper::LoadFileToString(CpuInfo, TEXT("/proc/cpuinfo"));

    // 提取 processor 0 的 model name
    FString CpuModel;
    int32 ModelIdx = CpuInfo.Find(TEXT("model name"));
    if (ModelIdx != INDEX_NONE)
    {
        FString Sub = CpuInfo.Mid(ModelIdx);
        int32 ColonIdx;
        if (Sub.FindChar(TEXT(':'), ColonIdx))
        {
            FString AfterColon = Sub.Mid(ColonIdx + 1);
            int32 NewlineIdx;
            if (AfterColon.FindChar(TEXT('\n'), NewlineIdx))
            {
                CpuModel = AfterColon.Left(NewlineIdx).TrimStartAndEnd();
            }
        }
    }

    // --- 2. /sys/class/dmi/id/board_serial (主板序列号,重装系统不变) ---
    FString BoardSerial;
    FFileHelper::LoadFileToString(BoardSerial, TEXT("/sys/class/dmi/id/board_serial"));
    BoardSerial = BoardSerial.TrimStartAndEnd();

    // --- 3. /sys/class/dmi/id/product_uuid (产品UUID,硬件级唯一标识) ---
    FString ProductUuid;
    FFileHelper::LoadFileToString(ProductUuid, TEXT("/sys/class/dmi/id/product_uuid"));
    ProductUuid = ProductUuid.TrimStartAndEnd();

    // 组合: CPU型号 + 主板序列号 + 产品UUID
    // 不含: machine-id(重装系统会变)、计算机名
    RawId = FString::Printf(TEXT("%s|%s|%s"), *CpuModel, *BoardSerial, *ProductUuid);
#else
    RawId = FPlatformMisc::GetCPUBrand();
#endif

    // SHA256 哈希,取前32位hex
    FTCHARToUTF8 Utf8Raw(*RawId);
    uint8 Hash[32];
    FWNBSHA256::HashBuffer(
        reinterpret_cast<const uint8*>(Utf8Raw.Get()),
        static_cast<uint32>(Utf8Raw.Length()),
        Hash);

    FString Result;
    for (int32 i = 0; i < 16; i++)
    {
        Result += FString::Printf(TEXT("%02X"), Hash[i]);
    }
    return Result;
}

// ============================================================
// 本地运行记录 (加密存储,防时间篡改)
// ============================================================

void FWebNativeBrowserLicenseManager::SaveRunRecord()
{
    const FString RecordPath = GetRunRecordPath();

    // 确保目录存在
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(RecordPath), true);

    LastRunTime = FDateTime::UtcNow();
    bHasLastRunRecord = true;

    // 格式: timestamp|machineId_hash
    const FString PlainText = FString::Printf(TEXT("%lld|%s"),
        LastRunTime.ToUnixTimestamp(),
        *GetMachineId().Left(16));

    const FString Encrypted = EncryptLocalData(PlainText);

    FFileHelper::SaveStringToFile(Encrypted, *RecordPath);
}

bool FWebNativeBrowserLicenseManager::LoadRunRecord()
{
    const FString RecordPath = GetRunRecordPath();
    FString Encrypted;

    if (!FPaths::FileExists(RecordPath))
    {
        bHasLastRunRecord = false;
        return false;
    }

    if (!FFileHelper::LoadFileToString(Encrypted, *RecordPath))
    {
        bHasLastRunRecord = false;
        return false;
    }

    const FString PlainText = DecryptLocalData(Encrypted);
    if (PlainText.IsEmpty())
    {
        bHasLastRunRecord = false;
        return false;
    }

    // 解析时间戳
    FString TimestampStr;
    if (PlainText.Split(TEXT("|"), &TimestampStr, nullptr))
    {
        const int64 Timestamp = FCString::Atoi64(*TimestampStr);
        if (Timestamp > 0)
        {
            LastRunTime = FDateTime::FromUnixTimestamp(Timestamp);
            bHasLastRunRecord = true;
            return true;
        }
    }

    bHasLastRunRecord = false;
    return false;
}

// ============================================================
// 本地数据加密/解密 (简单XOR + Base64)
// ============================================================

FString FWebNativeBrowserLicenseManager::GetLocalEncryptionKey() const
{
    // 基于机器指纹 + 硬编码盐值
    // 这样运行记录不能跨机器复制
    const FString MachineId = GetMachineId();
    const FString KeySource = MachineId + LocalDataSalt;

    uint8 Hash[32];
    FTCHARToUTF8 Utf8Key(*KeySource);
    FWNBSHA256::HashBuffer(
        reinterpret_cast<const uint8*>(Utf8Key.Get()),
        static_cast<uint32>(Utf8Key.Length()),
        Hash);

    FString Result;
    for (int32 i = 0; i < 32; i++)
    {
        Result += FString::Printf(TEXT("%02X"), Hash[i]);
    }
    return Result;
}

FString FWebNativeBrowserLicenseManager::EncryptLocalData(const FString& PlainText)
{
    const FString Key = GetLocalEncryptionKey();

    // XOR 加密
    FTCHARToUTF8 Utf8Plain(*PlainText);
    TArray<uint8> EncryptedBytes;
    EncryptedBytes.SetNumUninitialized(Utf8Plain.Length());

    FTCHARToUTF8 Utf8Key(*Key);
    const int32 KeyLen = Utf8Key.Length();

    for (int32 i = 0; i < Utf8Plain.Length(); i++)
    {
        EncryptedBytes[i] = Utf8Plain.Get()[i] ^ Utf8Key.Get()[i % KeyLen];
    }

    // Base64 编码
    return FBase64::Encode(EncryptedBytes);
}

FString FWebNativeBrowserLicenseManager::DecryptLocalData(const FString& CipherText)
{
    TArray<uint8> DecryptedBytes;
    if (!FBase64::Decode(CipherText, DecryptedBytes))
    {
        return FString();
    }

    const FString Key = GetLocalEncryptionKey();
    FTCHARToUTF8 Utf8Key(*Key);
    const int32 KeyLen = Utf8Key.Length();

    for (int32 i = 0; i < DecryptedBytes.Num(); i++)
    {
        DecryptedBytes[i] = DecryptedBytes[i] ^ Utf8Key.Get()[i % KeyLen];
    }

    const FUTF8ToTCHAR Converter(reinterpret_cast<const ANSICHAR*>(DecryptedBytes.GetData()), DecryptedBytes.Num());
    return FString(Converter);
}

// ============================================================
// 水印相关
// ============================================================

bool FWebNativeBrowserLicenseManager::ShouldShowWatermark() const
{
    switch (CurrentStatus)
    {
    case EWNBLicenseStatus::Valid:
        return false;  // 授权有效,不显示水印
    case EWNBLicenseStatus::NotChecked:
        return false;  // 未检查,暂时不显示
    default:
        return true;   // 其他状态都显示水印
    }
}

FString FWebNativeBrowserLicenseManager::GetWatermarkText() const
{
    return TEXT("WebNative");
}

FString FWebNativeBrowserLicenseManager::GetStatusDescription() const
{
    switch (CurrentStatus)
    {
    case EWNBLicenseStatus::Valid:
        return FString::Printf(TEXT("授权有效 | 到期: %s | 剩余 %d 天"),
            *LicenseInfo.ExpireDate, LicenseInfo.DaysRemaining);
    case EWNBLicenseStatus::Expired:
        return FString::Printf(TEXT("授权已到期 | 到期: %s"), *LicenseInfo.ExpireDate);
    case EWNBLicenseStatus::NoLicense:
        return TEXT("未找到授权文件");
    case EWNBLicenseStatus::Invalid:
        return TEXT("授权文件无效");
    case EWNBLicenseStatus::TimeTampered:
        return TEXT("检测到时间篡改");
    default:
        return TEXT("未检查");
    }
}

// ============================================================
// 重新加载授权
// ============================================================

void FWebNativeBrowserLicenseManager::ReloadLicense()
{
    CurrentStatus = EWNBLicenseStatus::NotChecked;
    LicenseInfo = FWNBLicenseInfo();
    bInitialized = false;
    Initialize();
}
