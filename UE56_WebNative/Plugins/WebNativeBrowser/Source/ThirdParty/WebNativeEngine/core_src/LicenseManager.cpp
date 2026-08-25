// Copyright (c) 2026 StarTechnology. All rights reserved.

#include "LicenseManager.h"
#include "WebNativeLog.h"
#include "WNBEngine.h"

#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/DateTime.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformMemory.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Interfaces/IPluginManager.h"
#include "Containers/StringConv.h"
#include "GenericPlatform/GenericPlatformMisc.h"

namespace
{
	FString ToFString(const std::string& S)
	{
		return FString(UTF8_TO_TCHAR(S.c_str()));
	}

	std::string ToStdString(const FString& S)
	{
		return std::string(TCHAR_TO_UTF8(*S));
	}

	EWNBLicenseStatus MapWnbStatus(wnb::LicenseStatus In)
	{
		switch (In)
		{
		case wnb::LicenseStatus::Valid: return EWNBLicenseStatus::Valid;
		case wnb::LicenseStatus::Expired: return EWNBLicenseStatus::Expired;
		case wnb::LicenseStatus::NoLicense: return EWNBLicenseStatus::NoLicense;
		case wnb::LicenseStatus::Invalid: return EWNBLicenseStatus::Invalid;
		case wnb::LicenseStatus::TimeTampered: return EWNBLicenseStatus::TimeTampered;
		default: return EWNBLicenseStatus::NotChecked;
		}
	}
}

FWebNativeBrowserLicenseManager& FWebNativeBrowserLicenseManager::Get()
{
	static FWebNativeBrowserLicenseManager Instance;
	return Instance;
}

void FWebNativeBrowserLicenseManager::Initialize()
{
	if (bInitialized)
	{
		return;
	}

	bInitialized = true;

#if WITH_EDITOR
	GenerateMachineIdFile();
#endif

	const FString LicensePath = GetLicenseFilePath();
	UE_LOG(LogWebNative, Display, TEXT("=== WebNativeBrowser 授权验证 ==="));
	UE_LOG(LogWebNative, Display, TEXT("授权文件路径: %s"), *LicensePath);
	UE_LOG(LogWebNative, Display, TEXT("文件存在: %s"), FPaths::FileExists(LicensePath) ? TEXT("是") : TEXT("否"));

	wnb::LicenseSetRunRecordPath(ToStdString(GetRunRecordPath()));

	FString FileContent;
	if (FPaths::FileExists(LicensePath))
	{
		FFileHelper::LoadFileToString(FileContent, *LicensePath);
		if (ParseLicenseFile(LicensePath))
		{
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
			const FString MaskedMachineId = LicenseInfo.MachineId.IsEmpty() ? TEXT("(浮动授权)") : TEXT("****") + LicenseInfo.MachineId.Right(4);
			const FString ExpireStr = LicenseInfo.ExpireDate.IsEmpty() ? TEXT("永久") : LicenseInfo.ExpireDate;

			UE_LOG(LogWebNative, Display, TEXT("授权: %s | 企业: %s | 类型: %s | 到期: %s | 机器码: %s"),
				*MaskedKey, *LicenseInfo.CustomerName, *LicenseInfo.LicenseType, *ExpireStr, *MaskedMachineId);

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
		}
		else
		{
			UE_LOG(LogWebNative, Warning, TEXT("授权文件解析失败"));
		}
	}
	else
	{
		UE_LOG(LogWebNative, Display, TEXT("未找到授权文件"));
	}

#if WITH_EDITOR
	// 编辑器（开发机）：机器绑定比对当前机器码，授权有效时生成构建标记
#else
	// 打包版：读取构建标记令牌交给库内校验（HMAC 防伪）。无论文件是否存在都必须
	// 调用 LicenseSetBindMachineToken —— 缺失/非法时库内设置不可匹配哨兵，水印必现。
	{
		const FString BuildMetaPath = GetBuildMetaFilePath();
		FString BuildMetaContent;
		if (FPaths::FileExists(BuildMetaPath)
			&& FFileHelper::LoadFileToString(BuildMetaContent, *BuildMetaPath))
		{
			wnb::LicenseSetBindMachineToken(ToStdString(BuildMetaContent.TrimStartAndEnd()));
			UE_LOG(LogWebNative, Log, TEXT("已加载构建标记: %s"), *BuildMetaPath);
		}
		else
		{
			wnb::LicenseSetBindMachineToken(std::string());
			UE_LOG(LogWebNative, Warning, TEXT("未找到构建标记: %s"), *BuildMetaPath);
		}
	}
#endif

	const wnb::LicenseStatus LibStatus = wnb::LicenseLoadAndCheck(
		ToStdString(FileContent),
		true);
	CurrentStatus = MapWnbStatus(LibStatus);

	UE_LOG(LogWebNative, Display, TEXT("--- 授权结果 ---"));
	UE_LOG(LogWebNative, Display, TEXT("授权状态: %s"), *GetStatusDescription());
	if (CurrentStatus == EWNBLicenseStatus::Valid)
	{
		if (LicenseInfo.ExpireDate.IsEmpty())
		{
			UE_LOG(LogWebNative, Display, TEXT("剩余天数: 永久"));
		}
		else
		{
			const int32 DaysRemaining = (LicenseInfo.ExpireDateTime - FDateTime::UtcNow()).GetDays();
			UE_LOG(LogWebNative, Display, TEXT("剩余天数: %d 天"), DaysRemaining);
		}
	}
	UE_LOG(LogWebNative, Display, TEXT("=============================="));

#if WITH_EDITOR
	// 授权有效则固化打包机机器码（随打包进 pak）；失效则清理旧固化标记
	const FString BuildMetaPath = GetBuildMetaFilePath();
	if (CurrentStatus == EWNBLicenseStatus::Valid)
	{
		GenerateBuildMetaFile();
	}
	else if (FPaths::FileExists(BuildMetaPath))
	{
		IFileManager::Get().Delete(*BuildMetaPath, false, true);
		UE_LOG(LogWebNative, Log, TEXT("授权无效，已清理打包机固化标记: %s"), *BuildMetaPath);
	}
#endif
}

FString FWebNativeBrowserLicenseManager::GetLicenseFilePath() const
{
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

	const FString SavedLicensesDir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("licenses"));
	TArray<FString> FoundFiles;
	FindLicenseFiles(SavedLicensesDir, FoundFiles);
	UE_LOG(LogWebNative, Display, TEXT("Saved/licenses/ found %d .license files"), FoundFiles.Num());
	if (FoundFiles.Num() > 0)
	{
		FoundFiles.Sort();
		return FPaths::Combine(SavedLicensesDir, FoundFiles[0]);
	}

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

FString FWebNativeBrowserLicenseManager::GetRunRecordPath() const
{
	return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("WebNativeBrowser"), TEXT(".wnb_runtime"));
}

bool FWebNativeBrowserLicenseManager::ParseLicenseFile(const FString& FilePath)
{
	FString FileContent;
	if (!FFileHelper::LoadFileToString(FileContent, *FilePath))
	{
		return false;
	}

	int32 NewlineIdx;
	if (!FileContent.FindChar(TEXT('\n'), NewlineIdx))
	{
		return false;
	}

	const FString SignatureLine = FileContent.Left(NewlineIdx).TrimStartAndEnd();
	const FString JsonContent = FileContent.Right(FileContent.Len() - NewlineIdx - 1);

	if (SignatureLine.IsEmpty() || JsonContent.IsEmpty())
	{
		return false;
	}

	RawJsonContent = JsonContent;
	LicenseInfo.SignatureBase64 = SignatureLine;

	wnb::LicenseInfo LibInfo;
	if (!wnb::LicenseParseContent(ToStdString(FileContent), LibInfo))
	{
		return false;
	}

	LicenseInfo.LicenseKey = ToFString(LibInfo.LicenseKey);
	LicenseInfo.LicenseType = ToFString(LibInfo.LicenseType);
	LicenseInfo.IssueDate = ToFString(LibInfo.IssueDate);
	LicenseInfo.ExpireDate = ToFString(LibInfo.ExpireDate);
	LicenseInfo.MachineId = ToFString(LibInfo.MachineId);
	LicenseInfo.TimeAnchor = ToFString(LibInfo.TimeAnchor);
	LicenseInfo.CustomerName = ToFString(LibInfo.CustomerName);
	LicenseInfo.CustomerCompany = ToFString(LibInfo.CustomerCompany);
	LicenseInfo.CustomerTaxId = ToFString(LibInfo.CustomerTaxId);
	LicenseInfo.CustomerEmail = ToFString(LibInfo.CustomerEmail);
	LicenseInfo.Features.Reset();
	for (const std::string& F : LibInfo.Features)
	{
		LicenseInfo.Features.Add(ToFString(F));
	}

	if (LibInfo.IssueTimestamp != 0)
	{
		LicenseInfo.IssueDateTime = FDateTime::FromUnixTimestamp(LibInfo.IssueTimestamp);
	}
	if (LibInfo.ExpireTimestamp != 0)
	{
		LicenseInfo.ExpireDateTime = FDateTime::FromUnixTimestamp(LibInfo.ExpireTimestamp);
	}

	return true;
}

FString FWebNativeBrowserLicenseManager::GetMachineId()
{
	return ToFString(wnb::LicenseGetMachineId());
}

void FWebNativeBrowserLicenseManager::GenerateMachineIdFile()
{
	const FString MachineId = GetMachineId();

	FString UserName = FPlatformMisc::GetEnvironmentVariable(TEXT("USERNAME"));
	if (UserName.IsEmpty())
	{
		UserName = FPlatformMisc::GetEnvironmentVariable(TEXT("USER"));
	}

	FString ComputerName = FPlatformMisc::GetEnvironmentVariable(TEXT("COMPUTERNAME"));
	if (ComputerName.IsEmpty())
	{
		ComputerName = FPlatformMisc::GetEnvironmentVariable(TEXT("HOSTNAME"));
	}

	FString OSVersion = FPlatformMisc::GetOSVersion();
	FString OSName;
#if PLATFORM_WINDOWS
	OSName = TEXT("Windows");
#elif PLATFORM_LINUX
	OSName = TEXT("Linux");
#else
	OSName = TEXT("Unknown");
#endif

	FString CpuBrand = FPlatformMisc::GetCPUBrand();

	const FPlatformMemoryConstants& MemConstants = FPlatformMemory::GetConstants();
	const FString TotalRAM = FString::Printf(TEXT("%.1f GB"),
		static_cast<double>(MemConstants.TotalPhysicalGB));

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

	const FString LicensesDir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("licenses"));
	IFileManager::Get().MakeDirectory(*LicensesDir, true);
	const FString FileName = FString::Printf(TEXT("%s_%s_machine_id.dat"), *ComputerName, *UserName);
	const FString FilePath = FPaths::Combine(LicensesDir, *FileName);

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

FString FWebNativeBrowserLicenseManager::GetBuildMetaFilePath() const
{
	TSharedPtr<IPlugin> PackagedPlugin = IPluginManager::Get().FindPlugin(TEXT("WebNativeBrowser"));
	if (PackagedPlugin.IsValid())
	{
		return FPaths::Combine(
			PackagedPlugin->GetContentDir(), TEXT("webnative"), TEXT("webnative_bridge.dat"));
	}
	return FPaths::Combine(
		FPaths::ProjectContentDir(), TEXT("webnative"), TEXT("webnative_bridge.dat"));
}

bool FWebNativeBrowserLicenseManager::GenerateBuildMetaFile()
{
	const FString FilePath = GetBuildMetaFilePath();
	IFileManager::Get().MakeDirectory(*FPaths::GetPath(FilePath), true);
	// 固化令牌 = 机器码 + HMAC 防伪签名（库内私密密钥），外部无法伪造
	const FString Token = ToFString(wnb::LicenseBuildMachineToken());
	if (FFileHelper::SaveStringToFile(Token, *FilePath, FFileHelper::EEncodingOptions::ForceUTF8))
	{
		UE_LOG(LogWebNative, Log, TEXT("打包机固化标记已生成: %s"), *FilePath);
		return true;
	}
	UE_LOG(LogWebNative, Warning, TEXT("打包机固化标记写入失败: %s"), *FilePath);
	return false;
}

FString FWebNativeBrowserLicenseManager::GetStatusDescription() const
{
	switch (CurrentStatus)
	{
	case EWNBLicenseStatus::Valid:
		return FString::Printf(TEXT("授权有效 | 到期: %s"), *LicenseInfo.ExpireDate);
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

void FWebNativeBrowserLicenseManager::ReloadLicense()
{
	CurrentStatus = EWNBLicenseStatus::NotChecked;
	LicenseInfo = FWNBLicenseInfo();
	RawJsonContent.Reset();
	bInitialized = false;
	wnb::LicenseReset();
	Initialize();
}
