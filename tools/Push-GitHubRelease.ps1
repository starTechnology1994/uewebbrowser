<#
.SYNOPSIS
  将 FabRelease 中的插件 ZIP 包复制到 GitRelease 并推送到 Git 仓库 Release

.DESCRIPTION
  1. 从 FabRelease\UE5.x\ 找到 WebNativeBrowser-UE5.x.zip
  2. 复制到 GitRelease\{ReleaseVersion}\
  3. 使用 gh release 推送到远程仓库（自动检测 release 是否已存在）

.PARAMETER ReleaseVersion
  发布版本号，如 v1.0.0（不传则使用脚本内 $DefaultReleaseVersion）

.PARAMETER UEVersions
  要发布的 UE 版本，如 @("5.1","5.2")，默认 "All" 表示全部 5.1-5.8

.PARAMETER SkipCopy
  跳过从 FabRelease 复制 zip 到 GitRelease

.PARAMETER SkipUpload
  跳过 gh release 上传步骤

.PARAMETER DryRun
  仅预览不执行

.EXAMPLE
  .\Push-GitHubRelease.ps1 -ReleaseVersion "v1.0.0"
  .\Push-GitHubRelease.ps1 -ReleaseVersion "v1.0.0" -UEVersions "5.1","5.2"
  .\Push-GitHubRelease.ps1                          # 使用脚本内的默认版本号
#>

param(
    [string]$ReleaseVersion,

    [string[]]$UEVersions = @("All"),

    [switch]$SkipCopy,
    [switch]$SkipUpload,
    [switch]$DryRun
)

# ═══════════════════════════════════════════════════════════════
#  配置区 —— 修改这里的值即可，也可通过 -ReleaseVersion 参数覆盖
# ═══════════════════════════════════════════════════════════════

# 默认发布版本（使用 -ReleaseVersion 参数时可覆盖）
$DefaultReleaseVersion = "v1.0.0"

# Git 仓库信息（gh release 需要）
#   格式: owner/repo   例如: sunrui19950401/webnativebrowser
$GitHubRepo = "sunrui19950401/webnativebrowser"

# 所有支持的 UE 版本
$AllUEVersions = @("5.1", "5.2", "5.3", "5.4", "5.5", "5.6", "5.7", "5.8")

# FabRelease 根目录（通常不需要改）
$FabReleaseRoot = "$PSScriptRoot\..\FabRelease"

# GitRelease 根目录（通常不需要改）
$GitReleaseRoot = "$PSScriptRoot\..\GitRelease"

# Release 标题模板（{V} = 版本号, {UE} = UE 版本, {RV} = ReleaseVersion）
$ReleaseTitleTemplate = "WebNativeBrowser UE{UE} {RV}"

# Release 说明模板
$ReleaseNotesTemplate = @"
WebNativeBrowser Fab 闭源发布包

- 适用引擎: Unreal Engine {UE}
- 平台: Win64 / Linux / LinuxArm64
- 版本: {RV}

SHA256 见同目录 .sha256 文件。
"@

# ═══════════════════════════════════════════════════════════════
#  核心逻辑
# ═══════════════════════════════════════════════════════════════

$ErrorActionPreference = "Stop"

# ── 确定版本号 ─────────────────────────────────────────────
if (-not $ReleaseVersion) {
    $ReleaseVersion = $DefaultReleaseVersion
}

# ── 确定要处理的 UE 版本列表 ────────────────────────────────
$targetUEVersions = if ($UEVersions -eq "All" -or $UEVersions.Count -eq 1 -and $UEVersions[0] -eq "All") {
    $AllUEVersions
} else {
    $UEVersions
}

# ── helper functions ────────────────────────────────────────
function Write-Step { param([string]$Text) Write-Host "`n========================================`n  $Text`n========================================" -ForegroundColor Cyan }
function Write-OK    { param([string]$Text) Write-Host "  [OK] $Text" -ForegroundColor Green }
function Write-Warn  { param([string]$Text) Write-Host "  [WARN] $Text" -ForegroundColor Yellow }
function Write-Err   { param([string]$Text) Write-Host "  [ERROR] $Text" -ForegroundColor Red }

function Test-GhInstalled {
    try {
        $null = gh version 2>&1
        return $true
    } catch {
        return $false
    }
}

function Get-ReleaseTag {
    param([string]$UEVersion)
    return "UE$($UEVersion.Replace('.',''))-$ReleaseVersion"
}

# ── 入口 ────────────────────────────────────────────────────

Clear-Host
Write-Host @"

+-------------------------------------------------+
|  WebNativeBrowser  FabRelease -> Git Release    |
+-------------------------------------------------+

  Release Version : $ReleaseVersion
  Git Repo        : $GitHubRepo
  UE Versions     : $($targetUEVersions -join ', ')
  FabRelease Root : $FabReleaseRoot
  GitRelease Root : $GitReleaseRoot
  SkipCopy        : $SkipCopy
  SkipUpload      : $SkipUpload
  DryRun          : $DryRun

"@

# ── 步骤 1: 复制 zip 文件 ────────────────────────────────────
if (-not $SkipCopy) {
    Write-Step "Step 1: 从 FabRelease 复制 ZIP 到 GitRelease"
    
    $destRoot = Join-Path $GitReleaseRoot $ReleaseVersion
    
    foreach ($ueVer in $targetUEVersions) {
        $ueDir = Join-Path $FabReleaseRoot "UE$ueVer"
        $zipName = "WebNativeBrowser-UE$ueVer.zip"
        $shaName = "$zipName.sha256"
        $zipPath = Join-Path $ueDir $zipName
        $shaPath = Join-Path $ueDir $shaName

        if (-not (Test-Path $zipPath)) {
            Write-Err "UE $ueVer : ZIP 不存在 $zipPath"
            continue
        }

        $destDir = Join-Path $destRoot
        $destZip = Join-Path $destDir $zipName
        $destSha = Join-Path $destDir $shaName

        if ($DryRun) {
            Write-Warn "[DRY-RUN] Would copy: $zipName -> $destDir"
        } else {
            New-Item -ItemType Directory -Path $destDir -Force | Out-Null
            Copy-Item -Path $zipPath -Destination $destZip -Force
            Write-OK "UE $ueVer : $zipName 已复制"
            if (Test-Path $shaPath) {
                Copy-Item -Path $shaPath -Destination $destSha -Force
            }
        }
    }
}

# ── 步骤 2: 推送到 GitHub Release ───────────────────────────
if (-not $SkipUpload) {
    Write-Step "Step 2: 推送到 Git Release"

    if (-not (Test-GhInstalled)) {
        Write-Err "gh CLI 未安装或未在 PATH 中。请先安装: winget install GitHub.cli"
        exit 1
    }

    $destRoot = Join-Path $GitReleaseRoot $ReleaseVersion
    
    # 检查 gh 是否登录
    $authStatus = gh auth status 2>&1
    if ($LASTEXITCODE -ne 0) {
        Write-Err "gh CLI 未登录。请先运行: gh auth login"
        exit 1
    }

    $ok = 0
    $fail = 0

    foreach ($ueVer in $targetUEVersions) {
        $zipName = "WebNativeBrowser-UE$ueVer.zip"
        $zipPath = Join-Path $destRoot $zipName
        $tagName = Get-ReleaseTag -UEVersion $ueVer
        $title = $ReleaseTitleTemplate.Replace("{UE}", $ueVer).Replace("{RV}", $ReleaseVersion)
        $notes = $ReleaseNotesTemplate.Replace("{UE}", $ueVer).Replace("{RV}", $ReleaseVersion)
        $shaPath = Join-Path $destRoot "$zipName.sha256"

        Write-Host "`n  UE $ueVer  ($tagName)" -ForegroundColor White

        if (-not (Test-Path $zipPath)) {
            Write-Err "ZIP 不存在: $zipPath"
            $fail++
            continue
        }

        if ($DryRun) {
            Write-Warn "[DRY-RUN] Would upload: $zipName -> $tagName"
        } else {
            # 构建命令行
            $uploadFiles = @($zipPath)
            if (Test-Path $shaPath) {
                $uploadFiles += $shaPath
            }

            # 先检查 release 是否已存在
            $releaseExists = $false
            $checkResult = gh release view $tagName --repo $GitHubRepo 2>&1
            if ($LASTEXITCODE -eq 0) {
                $releaseExists = $true
            }

            if (-not $releaseExists) {
                # 创建新 release 并上传
                Write-Host "    创建 Release..." -ForegroundColor Gray
                $args = @(
                    "release", "create", $tagName,
                    "--repo", $GitHubRepo,
                    "--title", $title,
                    "--notes", $notes
                ) + $uploadFiles

                $result = & gh @args 2>&1
                if ($LASTEXITCODE -eq 0) {
                    Write-OK "Release 已创建: $tagName"
                    $ok++
                } else {
                    Write-Err "创建失败: $result"
                    $fail++
                }
            } else {
                # Release 已存在，上传文件
                Write-Host "    Release 已存在，上传资产..." -ForegroundColor Gray
                $args = @(
                    "release", "upload", $tagName,
                    "--repo", $GitHubRepo
                ) + $uploadFiles

                $result = & gh @args 2>&1
                if ($LASTEXITCODE -eq 0) {
                    Write-OK "资产已上传: $tagName"
                    $ok++
                } else {
                    Write-Err "上传失败: $result"
                    $fail++
                }
            }
        }
    }

    Write-Host "`n========================================" -ForegroundColor Cyan
    Write-Host "  Done.  OK: $ok  |  Failed: $fail  |  Total: $($targetUEVersions.Count)" -ForegroundColor $(if ($fail -eq 0) { "Green" } else { "Yellow" })
    Write-Host "========================================" -ForegroundColor Cyan
}

if ($DryRun) {
    Write-Warn "这是 DryRun 模式，未实际执行任何操作。移除 -DryRun 参数即可真正执行。"
}
