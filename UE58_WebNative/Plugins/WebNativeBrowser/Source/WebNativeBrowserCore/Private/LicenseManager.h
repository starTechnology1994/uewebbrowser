// Copyright (c) 2026 StarTechnology. All rights reserved.

// WebNativeBrowser 授权管理器 - 离线验证 + 防时间篡改
#pragma once

#include "CoreMinimal.h"

// 授权状态
enum class EWNBLicenseStatus : uint8
{
    NotChecked,         // 未检查
    Valid,              // 授权有效 (未到期)
    Expired,            // 已到期 (功能正常,显示水印)
    NoLicense,          // 未找到授权文件 (功能正常,显示水印)
    Invalid,            // 授权文件无效/签名错误 (功能正常,显示水印)
    TimeTampered,       // 检测到时间篡改 (功能正常,显示水印)
};

// 授权信息 (从 .license 文件解析)
struct FWNBLicenseInfo
{
    FString LicenseKey;
    FString CustomerName;
    FString CustomerCompany;
    FString CustomerTaxId;      // 企业税号
    FString CustomerEmail;      // 联系邮箱
    FString LicenseType;        // trial / annual / decade / perpetual / enterprise
    FString IssueDate;          // 发行时间 (ISO 8601)
    FString ExpireDate;         // 到期时间 (ISO 8601)
    FString MachineId;          // 绑定的机器指纹
    FString TimeAnchor;         // 时间锚点 (发行时服务器时间)
    TArray<FString> Features;
    FString SignatureBase64;    // RSA签名 (Base64)

    // 运行时计算的字段
    FDateTime ExpireDateTime;
    FDateTime IssueDateTime;
    int32 DaysRemaining = 0;
};

/**
 * WebNativeBrowser 授权管理器
 *
 * 设计原则:
 * 1. 离线验证 - 不需要网络,只读取本地 .license 文件
 * 2. 功能不锁 - 到期/未授权只显示水印,功能正常使用
 * 3. 防时间篡改 - 多层检测 (时间锚点 + 本地运行记录 + 系统启动时间)
 * 4. RSA签名 - 授权文件不可伪造
 * 5. 机器绑定 - 授权文件绑定机器指纹
 */
class FWebNativeBrowserLicenseManager
{
public:
    // 获取单例
    static FWebNativeBrowserLicenseManager& Get();

    // 初始化 - 插件启动时调用
    void Initialize();

    // 是否需要显示水印
    bool ShouldShowWatermark() const;

    // 获取当前授权状态
    EWNBLicenseStatus GetStatus() const { return CurrentStatus; }

    // 获取授权信息
    const FWNBLicenseInfo& GetLicenseInfo() const { return LicenseInfo; }

    // 获取水印文字
    FString GetWatermarkText() const;

    // 获取机器指纹 (供用户复制发送给授权方)
    static FString GetMachineId();

    // 生成机器码文件到插件目录 (供用户复制发送给授权方)
    static void GenerateMachineIdFile();

    // 获取授权状态描述文字 (用于UI显示)
    FString GetStatusDescription() const;

    // 重新加载授权文件 (用户放入新授权后调用)
    void ReloadLicense();

private:
    FWebNativeBrowserLicenseManager() = default;

    // 解析 .license 文件
    bool ParseLicenseFile(const FString& FilePath);

    // 验证RSA签名
    bool VerifySignature(const FString& JsonContent, const FString& SignatureBase64);

    // 检查授权到期
    bool CheckExpiry();

    // 防时间篡改检测
    bool CheckTimeTampering();

    // 本地运行记录 (加密存储)
    void SaveRunRecord();
    bool LoadRunRecord();

    // 加密/解密本地运行记录
    FString EncryptLocalData(const FString& PlainText);
    FString DecryptLocalData(const FString& CipherText);

    // 获取授权文件路径
    FString GetLicenseFilePath() const;

    // 获取运行记录文件路径
    FString GetRunRecordPath() const;

    // 获取本地加密密钥 (基于机器指纹 + 硬编码盐值)
    FString GetLocalEncryptionKey() const;

    // 系统启动时间 (用于时间篡改检测)
    FDateTime GetSystemBootTime() const;

    // --- 状态 ---

    EWNBLicenseStatus CurrentStatus = EWNBLicenseStatus::NotChecked;
    FWNBLicenseInfo LicenseInfo;
    FString RawJsonContent;  // 原始JSON内容 (用于签名验证)
    bool bInitialized = false;

    // 本地运行记录 (防时间篡改)
    FDateTime LastRunTime;
    bool bHasLastRunRecord = false;

    // RSA公钥句柄
    void* RSAKeyHandle = nullptr;

    // 硬编码盐值 (用于本地文件加密,不影响RSA验证安全性)
    static const FString LocalDataSalt;
};
