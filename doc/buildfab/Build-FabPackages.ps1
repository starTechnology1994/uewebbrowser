﻿[CmdletBinding()]
param(
	[string]$Version = 'All',
	[string]$Platform = 'All',
	[string]$EngineBaseDirectory = 'C:\Program Files\Epic Games',
	[string]$ToolchainBaseDirectory = 'C:\UnrealToolchains',
	[string]$SourcePlugin = '',
	[string]$OutputRoot = '',
	[string]$WorkingRoot = '',
	[switch]$Force,
	[switch]$NoZip,
	[switch]$PreflightOnly
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

function Get-NormalizedPath
{
	param([Parameter(Mandatory = $true)][string]$Path)

	return [System.IO.Path]::GetFullPath($Path).TrimEnd(
		[System.IO.Path]::DirectorySeparatorChar,
		[System.IO.Path]::AltDirectorySeparatorChar)
}

function Test-IsChildPath
{
	param(
		[Parameter(Mandatory = $true)][string]$Candidate,
		[Parameter(Mandatory = $true)][string]$Parent
	)

	$normalizedCandidate = Get-NormalizedPath $Candidate
	$normalizedParent = Get-NormalizedPath $Parent
	$prefix = $normalizedParent + [System.IO.Path]::DirectorySeparatorChar
	return $normalizedCandidate.StartsWith(
		$prefix,
		[System.StringComparison]::OrdinalIgnoreCase)
}

function Remove-DirectoryTree
{
	param([Parameter(Mandatory = $true)][string]$Path)

	if (-not (Test-Path -LiteralPath $Path))
	{
		return
	}

	try
	{
		Remove-Item -LiteralPath $Path -Recurse -Force
		return
	}
	catch
	{
		$normalizedPath = Get-NormalizedPath $Path
		$extendedPath = if ($normalizedPath.StartsWith('\\'))
		{
			'\\?\UNC\' + $normalizedPath.TrimStart('\')
		}
		else
		{
			'\\?\' + $normalizedPath
		}
		[System.IO.Directory]::Delete($extendedPath, $true)
	}
}

function ConvertTo-VersionList
{
	param([Parameter(Mandatory = $true)][string]$Value)

	$normalized = $Value.Trim().ToLowerInvariant()
	if ([string]::IsNullOrWhiteSpace($normalized) -or
		$normalized -eq 'all' -or
		$normalized -eq '全部')
	{
		return @(1..8 | ForEach-Object { "5.$_" })
	}

	if ($normalized -match '^5?([1-8])$')
	{
		return @("5.$($Matches[1])")
	}
	if ($normalized -match '^5\.([1-8])$')
	{
		return @("5.$($Matches[1])")
	}

	throw "无效的 UE 版本 '$Value'。可用值：5.1-5.8 或 All。"
}

function ConvertTo-PlatformList
{
	param([Parameter(Mandatory = $true)][string]$Value)

	$normalized = $Value.Trim().ToLowerInvariant()
	if ([string]::IsNullOrWhiteSpace($normalized) -or
		$normalized -eq 'all' -or
		$normalized -eq '全部')
	{
		return @('Win64', 'Linux', 'LinuxArm64')
	}

	switch ($normalized)
	{
		'win64' { return @('Win64') }
		'windows' { return @('Win64') }
		'linux' { return @('Linux') }
		'linuxarm64' { return @('LinuxArm64') }
		'arm64' { return @('LinuxArm64') }
		default
		{
			throw "无效的平台 '$Value'。可用值：Win64、Linux、LinuxArm64 或 All。"
		}
	}
}

function Test-UsableEngine
{
	param([Parameter(Mandatory = $true)][string]$EngineRoot)

	$uat = Join-Path $EngineRoot 'Engine\Build\BatchFiles\RunUAT.bat'
	$ubt = Join-Path $EngineRoot (
		'Engine\Binaries\DotNET\UnrealBuildTool\UnrealBuildTool.dll')
	$automationTool = Join-Path $EngineRoot (
		'Engine\Binaries\DotNET\AutomationTool\AutomationTool.dll')

	return (
		(Test-Path -LiteralPath $uat -PathType Leaf) -and
		(Test-Path -LiteralPath $ubt -PathType Leaf) -and
		(Test-Path -LiteralPath $automationTool -PathType Leaf))
}

function Get-ToolchainName
{
	param([Parameter(Mandatory = $true)][string]$EngineVersion)

	switch ($EngineVersion)
	{
		'5.1' { return 'v20_clang-13.0.1-centos7' }
		'5.2' { return 'v21_clang-15.0.1-centos7' }
		'5.3' { return 'v22_clang-16.0.6-centos7' }
		'5.4' { return 'v22_clang-16.0.6-centos7' }
		'5.5' { return 'v23_clang-18.1.0-rockylinux8' }
		'5.6' { return 'v25_clang-18.1.0-rockylinux8' }
		'5.7' { return 'v26_clang-20.1.8-rockylinux8' }
		'5.8' { return 'v26_clang-20.1.8-rockylinux8' }
		default { throw "没有为 UE $EngineVersion 配置 Linux 工具链。" }
	}
}

function Set-InstalledDescriptor
{
	param(
		[Parameter(Mandatory = $true)][string]$DescriptorPath,
		[Parameter(Mandatory = $true)][string[]]$TargetPlatforms
	)

	$descriptor = Get-Content -LiteralPath $DescriptorPath -Raw -Encoding UTF8 |
		ConvertFrom-Json
	$descriptor.Installed = $true
	$descriptor.SupportedTargetPlatforms = @($TargetPlatforms)
	$json = $descriptor | ConvertTo-Json -Depth 20
	[System.IO.File]::WriteAllText(
		$DescriptorPath,
		$json + [System.Environment]::NewLine,
		[System.Text.UTF8Encoding]::new($false))
}

function Remove-UnselectedPlatformPayloads
{
	param(
		[Parameter(Mandatory = $true)][string]$PackageRoot,
		[Parameter(Mandatory = $true)][string[]]$TargetPlatforms
	)

	$cefRoots = @(
		(Join-Path $PackageRoot 'Binaries\ThirdParty\CEF')
		(Join-Path $PackageRoot 'Source\ThirdParty\CEF'))

	foreach ($cefRoot in $cefRoots)
	{
		if (-not ($TargetPlatforms -contains 'Win64'))
		{
			$win64Payload = Join-Path $cefRoot 'Win64'
			if (Test-Path -LiteralPath $win64Payload)
			{
				Remove-DirectoryTree -Path $win64Payload
			}
		}

		$linuxPayload = Join-Path $cefRoot 'Linux'
		if (-not ($TargetPlatforms -contains 'Linux') -and
			-not ($TargetPlatforms -contains 'LinuxArm64'))
		{
			if (Test-Path -LiteralPath $linuxPayload)
			{
				Remove-DirectoryTree -Path $linuxPayload
			}
			continue
		}

		if (-not ($TargetPlatforms -contains 'Linux'))
		{
			$linuxX64Payload = Join-Path $linuxPayload 'x86_64'
			if (Test-Path -LiteralPath $linuxX64Payload)
			{
				Remove-DirectoryTree -Path $linuxX64Payload
			}
		}
		if (-not ($TargetPlatforms -contains 'LinuxArm64'))
		{
			$linuxArm64Payload = Join-Path $linuxPayload 'arm64'
			if (Test-Path -LiteralPath $linuxArm64Payload)
			{
				Remove-DirectoryTree -Path $linuxArm64Payload
			}
		}
	}
}

function Remove-StaleCefFiles
{
	param([Parameter(Mandatory = $true)][string]$PackageRoot)

	# libcef 已更名为 libcef_wn。清理任何旧名文件（libcef.dll / libcef.so /
	# libcef.lib）以及非运行时产物（debug.log、bootstrap.exe、bootstrapc.exe），
	# 确保它们不会被误打进发布包。
	$staleNames = @(
		'libcef.dll',
		'libcef.so',
		'libcef.lib',
		'debug.log',
		'bootstrap.exe',
		'bootstrapc.exe')

	foreach ($cefRoot in @(
		(Join-Path $PackageRoot 'Binaries\ThirdParty\CEF'),
		(Join-Path $PackageRoot 'Source\ThirdParty\CEF')))
	{
		if (-not (Test-Path -LiteralPath $cefRoot -PathType Container))
		{
			continue
		}
		foreach ($staleName in $staleNames)
		{
			Get-ChildItem -LiteralPath $cefRoot -Recurse -File -Filter $staleName |
				Remove-Item -Force
		}
	}
}

function Enable-CorePrecompiledMode
{
	param([Parameter(Mandatory = $true)][string]$BuildRulesPath)

	$buildRulesText = [System.IO.File]::ReadAllText($BuildRulesPath)
	if ($buildRulesText -notmatch '\bbUsePrecompiled\s*=')
	{
		$constructorPattern = (
			'(public\s+WebNativeBrowserCore\s*\(\s*ReadOnlyTargetRules\s+Target\s*\)' +
			'\s*:\s*base\s*\(\s*Target\s*\)\s*\{\s*\r?\n)')
		$buildRulesText = [System.Text.RegularExpressions.Regex]::Replace(
			$buildRulesText,
			$constructorPattern,
			'$1' + "`t`tbUsePrecompiled = true;`r`n",
			[System.Text.RegularExpressions.RegexOptions]::None,
			[System.TimeSpan]::FromSeconds(2))
	}

	if ($buildRulesText -notmatch '\bbUsePrecompiled\s*=\s*true\s*;')
	{
		throw '无法在 WebNativeBrowserCore.Build.cs 中启用 bUsePrecompiled。'
	}

	[System.IO.File]::WriteAllText(
		$BuildRulesPath,
		$buildRulesText,
		[System.Text.UTF8Encoding]::new($false))
}

function Test-PlatformManifest
{
	param(
		[Parameter(Mandatory = $true)][string]$PackageRoot,
		[Parameter(Mandatory = $true)][string]$TargetPlatform,
		[Parameter(Mandatory = $true)][string]$Configuration
	)

	$manifests = @(
		Get-ChildItem -LiteralPath (Join-Path $PackageRoot 'Intermediate\Build') `
			-Recurse -File -Filter 'WebNativeBrowserCore.precompiled' |
			Where-Object {
				$segments = $_.FullName -split '[\\/]'
				$segments -contains $TargetPlatform -and
				$segments -contains $Configuration -and
				$segments -contains 'UnrealGame'
			}
	)
	return $manifests.Count -gt 0
}

function Assert-RuntimeFiles
{
	param(
		[Parameter(Mandatory = $true)][string]$PackageRoot,
		[Parameter(Mandatory = $true)][string[]]$TargetPlatforms
	)

	foreach ($targetPlatform in $TargetPlatforms)
	{
		switch ($targetPlatform)
		{
			'Win64'
			{
				$requiredFiles = @(
					'Binaries\ThirdParty\CEF\Win64\libcef_wn.dll',
					'Binaries\ThirdParty\CEF\Win64\WebNativeBrowserHelper.exe')
			}
			'Linux'
			{
				$requiredFiles = @(
					'Binaries\ThirdParty\CEF\Linux\x86_64\libcef_wn.so',
					'Binaries\ThirdParty\CEF\Linux\x86_64\WebNativeBrowserHelper')
			}
			'LinuxArm64'
			{
				$requiredFiles = @(
					'Binaries\ThirdParty\CEF\Linux\arm64\libcef_wn.so',
					'Binaries\ThirdParty\CEF\Linux\arm64\WebNativeBrowserHelper')
			}
			default { throw "未知的平台：$targetPlatform" }
		}

		foreach ($relativePath in $requiredFiles)
		{
			$fullPath = Join-Path $PackageRoot $relativePath
			if (-not (Test-Path -LiteralPath $fullPath -PathType Leaf))
			{
				throw "缺少 $targetPlatform 运行文件：$fullPath"
			}
		}

		foreach ($configuration in @('Development', 'Shipping'))
		{
			if (-not (Test-PlatformManifest `
				-PackageRoot $PackageRoot `
				-TargetPlatform $targetPlatform `
				-Configuration $configuration))
			{
				throw "缺少 $targetPlatform $configuration 的 Core 预编译清单。"
			}
		}
	}
}

function New-ProtectedPrecompiledStore
{
	param([Parameter(Mandatory = $true)][string]$PackageRoot)

	$storeRoot = Join-Path $PackageRoot 'Resources\WebNativePrecompiled'
	$payloadRoot = Join-Path $storeRoot 'Payload'
	if (Test-Path -LiteralPath $storeRoot)
	{
		Remove-DirectoryTree -Path $storeRoot
	}
	New-Item -ItemType Directory -Path $payloadRoot -Force | Out-Null

	$artifactFiles = @()
	$intermediateRoot = Join-Path $PackageRoot 'Intermediate\Build'
	if (Test-Path -LiteralPath $intermediateRoot)
	{
		$artifactFiles += @(
			Get-ChildItem -LiteralPath $intermediateRoot -Recurse -File |
				Where-Object {
					$segments = $_.FullName -split '[\\/]'
					$segments -contains 'WebNativeBrowserCore'
				})
	}

	$binariesRoot = Join-Path $PackageRoot 'Binaries'
	if (Test-Path -LiteralPath $binariesRoot)
	{
		$artifactFiles += @(
			Get-ChildItem -LiteralPath $binariesRoot -Recurse -File |
				Where-Object {
					$_.Name -match 'WebNativeBrowserCore' -and
					$_.Extension -ne '.pdb'
				})
	}

	$artifactFiles = @($artifactFiles | Sort-Object FullName -Unique)
	if ($artifactFiles.Count -eq 0)
	{
		throw '没有找到可保护的 WebNativeBrowserCore 预编译产物。'
	}

	$manifestFiles = @()
	$totalBytes = [int64]0
	$normalizedPackageRoot = Get-NormalizedPath $PackageRoot
	foreach ($artifactFile in $artifactFiles)
	{
		$relativePath = $artifactFile.FullName.Substring(
			$normalizedPackageRoot.Length).TrimStart('\', '/')
		if ([string]::IsNullOrWhiteSpace($relativePath) -or
			$relativePath.StartsWith('Resources\WebNativePrecompiled\'))
		{
			throw "无效的保护仓库源路径：$($artifactFile.FullName)"
		}

		$destination = Join-Path $payloadRoot $relativePath
		$destinationDirectory = Split-Path -Parent $destination
		New-Item -ItemType Directory -Path $destinationDirectory -Force |
			Out-Null
		[System.IO.File]::Copy($artifactFile.FullName, $destination, $true)
		$copiedFile = Get-Item -LiteralPath $destination
		if ($copiedFile.Length -ne $artifactFile.Length)
		{
			throw "保护仓库文件长度校验失败：$relativePath"
		}

		$totalBytes += $artifactFile.Length
		$manifestFiles += [ordered]@{
			Path = $relativePath.Replace('\', '/')
			Bytes = $artifactFile.Length
		}
	}

	$storeManifest = [ordered]@{
		FormatVersion = 1
		PayloadFiles = $artifactFiles.Count
		PayloadBytes = $totalBytes
		Files = $manifestFiles
	}
	[System.IO.File]::WriteAllText(
		(Join-Path $storeRoot 'Manifest.json'),
		($storeManifest | ConvertTo-Json -Depth 8),
		[System.Text.UTF8Encoding]::new($false))

	$protectedFiles = @(
		Get-ChildItem -LiteralPath $payloadRoot -Recurse -File)
	if ($protectedFiles.Count -ne $artifactFiles.Count)
	{
		throw "保护仓库文件数量校验失败：预期 $($artifactFiles.Count)，实际 $($protectedFiles.Count)。"
	}
	$protectedBytes = [int64](
		($protectedFiles | Measure-Object Length -Sum).Sum)
	if ($protectedBytes -ne $totalBytes)
	{
		throw "保护仓库字节数校验失败：预期 $totalBytes，实际 $protectedBytes。"
	}

	# Fab 会递归过滤所有名为 Binaries/ 和 Intermediate/ 的目录（即便嵌套在
	# Payload 下面也不例外）。将 Payload 下的这两个目录重命名为 Fab 安全名称，
	# 恢复时由 WebNativeBrowserCore.Build.cs 映射回原始名称。
	$renameMap = [ordered]@{
		'Binaries'     = 'Bin'
		'Intermediate' = 'Int'
	}
	foreach ($oldName in $renameMap.Keys)
	{
		$oldDir = Join-Path $payloadRoot $oldName
		if (Test-Path -LiteralPath $oldDir -PathType Container)
		{
			$newDir = Join-Path $payloadRoot $renameMap[$oldName]
			if (Test-Path -LiteralPath $newDir)
			{
				Remove-DirectoryTree -Path $newDir
			}
			Move-Item -LiteralPath $oldDir -Destination $newDir
		}
	}
}

function ConvertTo-ClosedPackage
{
	param(
		[Parameter(Mandatory = $true)][string]$PackageRoot,
		[Parameter(Mandatory = $true)][string[]]$TargetPlatforms
	)

	$coreBuildRules = Join-Path $PackageRoot (
		'Source\WebNativeBrowserCore\WebNativeBrowserCore.Build.cs')
	$corePrivate = Join-Path $PackageRoot 'Source\WebNativeBrowserCore\Private'
	$helperSource = Join-Path $PackageRoot 'Source\WebNativeBrowserHelper'
	$coreEditorDll = Join-Path $PackageRoot (
		'Binaries\Win64\UnrealEditor-WebNativeBrowserCore.dll')
	$descriptorPath = Join-Path $PackageRoot 'WebNativeBrowser.uplugin'

	foreach ($requiredFile in @(
		$coreBuildRules,
		$coreEditorDll,
		$descriptorPath))
	{
		if (-not (Test-Path -LiteralPath $requiredFile -PathType Leaf))
		{
			throw "缺少必需的预编译产物：$requiredFile"
		}
	}

	Assert-RuntimeFiles `
		-PackageRoot $PackageRoot `
		-TargetPlatforms $TargetPlatforms
	Enable-CorePrecompiledMode -BuildRulesPath $coreBuildRules
	Remove-UnselectedPlatformPayloads `
		-PackageRoot $PackageRoot `
		-TargetPlatforms $TargetPlatforms
	Remove-StaleCefFiles -PackageRoot $PackageRoot
	New-ProtectedPrecompiledStore -PackageRoot $PackageRoot

	if (Test-Path -LiteralPath $corePrivate)
	{
		Remove-DirectoryTree -Path $corePrivate
	}
	New-Item -ItemType Directory -Path $corePrivate -Force | Out-Null

	$coreStub = Join-Path $corePrivate 'WebNativeBrowserCorePrecompiled.cpp'
	[System.IO.File]::WriteAllText(
		$coreStub,
		"// Copyright (c) 2026 StarTechnology. All rights reserved.`r`n`r`n#include `"IWebNativeBrowserCore.h`"`r`n`r`n// The implementation is supplied by the precompiled WebNativeBrowserCore module.`r`n",
		[System.Text.UTF8Encoding]::new($false))

	if (Test-Path -LiteralPath $helperSource)
	{
		Remove-DirectoryTree -Path $helperSource
	}

	Get-ChildItem -LiteralPath $PackageRoot -Recurse -File -Filter '*.pdb' |
		Remove-Item -Force
	Get-ChildItem -LiteralPath $PackageRoot -Recurse -File -Filter '*.license' |
		Remove-Item -Force
	# 开发/版本控制辅助文件不属于发布内容，不随包分发
	Get-ChildItem -LiteralPath $PackageRoot -Recurse -File -Filter '.gitignore' |
		Remove-Item -Force

	Set-InstalledDescriptor `
		-DescriptorPath $descriptorPath `
		-TargetPlatforms $TargetPlatforms

	$privateFiles = @(Get-ChildItem -LiteralPath $corePrivate -File)
	if ($privateFiles.Count -ne 1 -or
		$privateFiles[0].Name -ne 'WebNativeBrowserCorePrecompiled.cpp')
	{
		throw 'Core Private 目录中仍有未预期的实现源码。'
	}
	if (Test-Path -LiteralPath $helperSource)
	{
		throw 'Helper 实现源码未被移除。'
	}
	if (@(Get-ChildItem -LiteralPath $PackageRoot -Recurse -File -Filter '*.pdb').Count -ne 0)
	{
		throw '封闭包中仍有 PDB 文件。'
	}
	if (@(Get-ChildItem -LiteralPath $PackageRoot -Recurse -File -Filter '*.license').Count -ne 0)
	{
		throw '封闭包中仍有开发许可证。'
	}
	if (@(Get-ChildItem -LiteralPath $PackageRoot -Recurse -File -Filter '.gitignore').Count -ne 0)
	{
		throw '封闭包中仍有 .gitignore 文件。'
	}

	$staleCefFiles = @(
		Get-ChildItem -LiteralPath $PackageRoot -Recurse -File |
			Where-Object {
				$_.Name -in @(
					'libcef.dll',
					'libcef.so',
					'libcef.lib',
					'debug.log',
					'bootstrap.exe',
					'bootstrapc.exe')
			})
	if ($staleCefFiles.Count -ne 0)
	{
		throw '封闭包中仍有旧版 libcef 或非运行时文件。'
	}

	$protectedManifest = Join-Path $PackageRoot (
		'Resources\WebNativePrecompiled\Manifest.json')
	$protectedPayload = Join-Path $PackageRoot (
		'Resources\WebNativePrecompiled\Payload')
	if (-not (Test-Path -LiteralPath $protectedManifest -PathType Leaf) -or
		-not (Test-Path -LiteralPath $protectedPayload -PathType Container))
	{
		throw '封闭包缺少 Project Plugin Rebuild 保护仓库。'
	}
}

function New-PackageZip
{
	param(
		[Parameter(Mandatory = $true)][string]$SourceDirectory,
		[Parameter(Mandatory = $true)][string]$ZipPath
	)

	Add-Type -AssemblyName System.IO.Compression
	Add-Type -AssemblyName System.IO.Compression.FileSystem
	if (Test-Path -LiteralPath $ZipPath)
	{
		Remove-Item -LiteralPath $ZipPath -Force
	}

	$normalizedSource = Get-NormalizedPath $SourceDirectory
	$sourcePrefix = $normalizedSource +
		[System.IO.Path]::DirectorySeparatorChar
	$zipStream = [System.IO.File]::Open(
		$ZipPath,
		[System.IO.FileMode]::CreateNew,
		[System.IO.FileAccess]::ReadWrite,
		[System.IO.FileShare]::None)
	try
	{
		$archive = [System.IO.Compression.ZipArchive]::new(
			$zipStream,
			[System.IO.Compression.ZipArchiveMode]::Create,
			$false)
		try
		{
			foreach ($file in Get-ChildItem `
				-LiteralPath $normalizedSource `
				-Recurse -File)
			{
				$entryName = $file.FullName.Substring(
					$sourcePrefix.Length).Replace('\', '/')
				$entry = $archive.CreateEntry(
					$entryName,
					[System.IO.Compression.CompressionLevel]::Fastest)
				$entry.LastWriteTime = $file.LastWriteTime

				$inputStream = $file.OpenRead()
				$outputStream = $entry.Open()
				try
				{
					$inputStream.CopyTo($outputStream)
				}
				finally
				{
					$outputStream.Dispose()
					$inputStream.Dispose()
				}
			}
		}
		finally
		{
			$archive.Dispose()
		}
	}
	finally
	{
		$zipStream.Dispose()
	}
}

$repositoryRoot = Get-NormalizedPath (
	Split-Path -Parent (Split-Path -Parent $PSScriptRoot))
if ([string]::IsNullOrWhiteSpace($SourcePlugin))
{
	$SourcePlugin = Join-Path $repositoryRoot (
		'UE51_WebNative\Plugins\WebNativeBrowser')
}
if ([string]::IsNullOrWhiteSpace($OutputRoot))
{
	$OutputRoot = Join-Path $repositoryRoot 'FabRelease'
}

$sourcePluginPath = Get-NormalizedPath $SourcePlugin
$outputRootPath = Get-NormalizedPath $OutputRoot
$engineBasePath = Get-NormalizedPath $EngineBaseDirectory
$toolchainBasePath = Get-NormalizedPath $ToolchainBaseDirectory
if ([string]::IsNullOrWhiteSpace($WorkingRoot))
{
	$outputDriveRoot = [System.IO.Path]::GetPathRoot($outputRootPath)
	$WorkingRoot = Join-Path $outputDriveRoot 'WNFabTmp'
}
$workingRootPath = Get-NormalizedPath $WorkingRoot
$sourceDescriptor = Join-Path $sourcePluginPath 'WebNativeBrowser.uplugin'
$coreInterface = Join-Path $sourcePluginPath (
	'Source\WebNativeBrowserCore\Public\IWebNativeBrowserCore.h')
$thinModule = Join-Path $sourcePluginPath (
	'Source\WebNativeBrowser\Private\WebNativeBrowserModule.cpp')

foreach ($requiredSourceFile in @(
	$sourceDescriptor,
	$coreInterface,
	$thinModule))
{
	if (-not (Test-Path -LiteralPath $requiredSourceFile -PathType Leaf))
	{
		throw "完整源码主线尚未准备好：$requiredSourceFile"
	}
}

$sourceDescriptorObject = Get-Content -LiteralPath $sourceDescriptor -Raw -Encoding UTF8 |
	ConvertFrom-Json
if (-not ($sourceDescriptorObject.Modules.Name -contains 'WebNativeBrowserCore'))
{
	throw '完整源码主线的 uplugin 中没有 WebNativeBrowserCore 模块。'
}

$versions = @(ConvertTo-VersionList -Value $Version)
$platforms = @(ConvertTo-PlatformList -Value $Platform)
$isAllVersions = $versions.Count -gt 1
$usesLinux = $platforms -contains 'Linux' -or
	$platforms -contains 'LinuxArm64'

New-Item -ItemType Directory -Path $outputRootPath -Force | Out-Null
New-Item -ItemType Directory -Path $workingRootPath -Force | Out-Null

$availableVersions = [System.Collections.Generic.List[object]]::new()
$skippedVersions = [System.Collections.Generic.List[object]]::new()
foreach ($engineVersion in $versions)
{
	$engineRoot = Join-Path $engineBasePath "UE_$engineVersion"
	if (Test-UsableEngine -EngineRoot $engineRoot)
	{
		$toolchainPath = $null
		if ($usesLinux)
		{
			$toolchainName = Get-ToolchainName -EngineVersion $engineVersion
			$toolchainPath = Join-Path $toolchainBasePath $toolchainName
			if (-not (Test-Path -LiteralPath $toolchainPath -PathType Container))
			{
				if ($isAllVersions)
				{
					$skippedVersions.Add([pscustomobject]@{
						Version = $engineVersion
						Reason = "缺少 Linux 工具链：$toolchainPath"
					})
					continue
				}
				throw "缺少 UE $engineVersion Linux 工具链：$toolchainPath"
			}
		}

		$availableVersions.Add([pscustomobject]@{
			Version = $engineVersion
			EngineRoot = Get-NormalizedPath $engineRoot
			ToolchainPath = $toolchainPath
		})
	}
	else
	{
		$reason = "未安装或引擎工具不完整：$engineRoot"
		if ($isAllVersions)
		{
			$skippedVersions.Add([pscustomobject]@{
				Version = $engineVersion
				Reason = $reason
			})
			continue
		}
		throw $reason
	}
}

if ($availableVersions.Count -eq 0)
{
	throw "没有找到可构建的 UE 版本。默认目录：$engineBasePath"
}

Write-Host ''
Write-Host '============================================================'
Write-Host ' WebNativeBrowser Fab 闭源发布包'
Write-Host '============================================================'
Write-Host " 完整源码：$sourcePluginPath"
Write-Host " 输出目录：$outputRootPath"
Write-Host " 目标平台：$($platforms -join ', ')"
Write-Host " 构建版本：$(($availableVersions.Version) -join ', ')"
if ($skippedVersions.Count -gt 0)
{
	Write-Host ' 跳过版本：'
	foreach ($skipped in $skippedVersions)
	{
		Write-Host "   UE $($skipped.Version) - $($skipped.Reason)"
	}
}
Write-Host '============================================================'
Write-Host ''

if ($PreflightOnly)
{
	Write-Host '预检查完成，未执行构建。'
	exit 0
}

$results = [System.Collections.Generic.List[object]]::new()
$targetPlatformsArgument = $platforms -join '+'
$platformLabel = $platforms -join '-'

foreach ($engineInfo in $availableVersions)
{
	$engineVersion = $engineInfo.Version
	$engineRoot = $engineInfo.EngineRoot
	$uatPath = Join-Path $engineRoot 'Engine\Build\BatchFiles\RunUAT.bat'
	$workingPath = Join-Path $workingRootPath (
		$engineVersion.Replace('.', '') + '-' +
		[System.Guid]::NewGuid().ToString('N').Substring(0, 8))
	$publishStaging = Join-Path $outputRootPath (
		".publish-UE$($engineVersion.Replace('.', ''))-" +
		[System.Guid]::NewGuid().ToString('N'))
	$finalVersionDirectory = Join-Path $outputRootPath "UE$engineVersion"

	try
	{
		if ($usesLinux)
		{
			$env:LINUX_MULTIARCH_ROOT = $engineInfo.ToolchainPath
			Write-Host "UE $engineVersion Linux 工具链：$env:LINUX_MULTIARCH_ROOT"
		}
		else
		{
			Remove-Item Env:\LINUX_MULTIARCH_ROOT -ErrorAction SilentlyContinue
		}

		Write-Host ''
		Write-Host "[UE $engineVersion] 正在编译 $targetPlatformsArgument ..."
		& $uatPath BuildPlugin `
			"-Plugin=$sourceDescriptor" `
			"-Package=$workingPath" `
			"-TargetPlatforms=$targetPlatformsArgument" `
			-Rocket
		if ($LASTEXITCODE -ne 0)
		{
			throw "RunUAT BuildPlugin 返回错误码 $LASTEXITCODE。"
		}

		Write-Host "[UE $engineVersion] 正在生成封闭包 ..."
		ConvertTo-ClosedPackage `
			-PackageRoot $workingPath `
			-TargetPlatforms $platforms

		# 同步发布文档（中英文）与 CEF 许可证，确保随包分发
		foreach ($docName in @('README.md', 'README_EN.md', 'CHANGELOG.md', 'CHANGELOG_EN.md'))
		{
			$docSource = Join-Path $sourcePluginPath $docName
			if (Test-Path -LiteralPath $docSource -PathType Leaf)
			{
				Copy-Item -LiteralPath $docSource -Destination (
					Join-Path $workingPath $docName) -Force
			}
		}

		# 补拷 Config 目录。RunUAT BuildPlugin -Rocket 不拷贝 FilterPlugin.ini
		#（被识别为构建时文件），导致 Config 目录缺失。Fab 要求 Code Plugin
		# zip 必须包含 Config 目录（可为空，不含 FilterPlugin.ini 也可通过）。
		$sourceConfig = Join-Path $sourcePluginPath 'Config'
		$destConfig = Join-Path $workingPath 'Config'
		if (Test-Path -LiteralPath $sourceConfig -PathType Container)
		{
			New-Item -ItemType Directory -Path $destConfig -Force | Out-Null
			Copy-Item -Path (Join-Path $sourceConfig '*') `
				-Destination $destConfig -Recurse -Force
		}

		New-Item -ItemType Directory -Path $publishStaging -Force |
			Out-Null
		$stagedPlugin = Join-Path $publishStaging 'WebNativeBrowser'
		Move-Item -LiteralPath $workingPath -Destination $stagedPlugin

		# Fab Code Plugin 要求：包内不能有 Binaries/ 和 Intermediate/
		# 预编译文件已保留在 Resources/WebNativePrecompiled/Payload/，
		# 用户项目编译时通过 bUsePrecompiled 机制自动恢复。
		@('Binaries', 'Intermediate') | ForEach-Object {
			$cleanPath = Join-Path $stagedPlugin $_
			if (Test-Path -LiteralPath $cleanPath)
			{
				Remove-Item -LiteralPath $cleanPath -Recurse -Force
				Write-Host "[UE $engineVersion] 已删除 Fab 禁用目录：$_"
			}
		}

		$manifest = [ordered]@{
			Product = 'WebNativeBrowser'
			EngineVersion = $engineVersion
			Platforms = $platforms
			EngineRoot = $engineRoot
			SourcePlugin = $sourcePluginPath
			GeneratedAt = [System.DateTimeOffset]::Now.ToString('o')
			Installed = $true
			ClosedCore = $true
			ProjectPluginRebuildRecovery = $true
		}
		$zipName = "WebNativeBrowser-UE$engineVersion.zip"
		$zipStaging = Join-Path $outputRootPath (
			".zip-$([System.Guid]::NewGuid().ToString('N')).zip")
		if (-not $NoZip)
		{
			Write-Host "[UE $engineVersion] 正在生成 ZIP ..."
			New-PackageZip `
				-SourceDirectory $publishStaging `
				-ZipPath $zipStaging
		}

		$manifestPath = Join-Path $publishStaging 'BuildManifest.json'
		[System.IO.File]::WriteAllText(
			$manifestPath,
			($manifest | ConvertTo-Json -Depth 10) +
				[System.Environment]::NewLine,
			[System.Text.UTF8Encoding]::new($false))

		if (Test-Path -LiteralPath $finalVersionDirectory)
		{
			if (-not $Force)
			{
				throw "输出已存在，请使用 -Force：$finalVersionDirectory"
			}
			if (-not (Test-IsChildPath `
				-Candidate $finalVersionDirectory `
				-Parent $outputRootPath))
			{
				throw "拒绝清理不安全的输出路径：$finalVersionDirectory"
			}
			Remove-DirectoryTree -Path $finalVersionDirectory
		}

		Move-Item `
			-LiteralPath $publishStaging `
			-Destination $finalVersionDirectory

		$finalZip = $null
		$zipHash = $null
		if (-not $NoZip)
		{
			$finalZip = Join-Path $finalVersionDirectory $zipName
			Move-Item -LiteralPath $zipStaging -Destination $finalZip
			$zipHash = (Get-FileHash `
				-LiteralPath $finalZip `
				-Algorithm SHA256).Hash
			[System.IO.File]::WriteAllText(
				$finalZip + '.sha256',
				$zipHash + '  ' + $zipName +
					[System.Environment]::NewLine,
				[System.Text.UTF8Encoding]::new($false))
		}

		$results.Add([pscustomobject]@{
			Version = $engineVersion
			Status = 'Success'
			Platforms = $platforms
			Output = $finalVersionDirectory
			Zip = $finalZip
			SHA256 = $zipHash
			Error = $null
		})
		Write-Host "[UE $engineVersion] 完成：$finalVersionDirectory"
	}
	catch
	{
		$results.Add([pscustomobject]@{
			Version = $engineVersion
			Status = 'Failed'
			Platforms = $platforms
			Output = $null
			Zip = $null
			SHA256 = $null
			Error = $_.Exception.Message
		})
		Write-Host `
			-ForegroundColor Red `
			"[UE $engineVersion] 构建失败：$($_.Exception.Message)"
	}
	finally
	{
		foreach ($temporaryPath in @($workingPath, $publishStaging))
		{
			if (Test-Path -LiteralPath $temporaryPath)
			{
				$allowedTemporaryParent = if (
					Test-IsChildPath `
						-Candidate $temporaryPath `
						-Parent $workingRootPath)
				{
					$workingRootPath
				}
				elseif (
					Test-IsChildPath `
						-Candidate $temporaryPath `
						-Parent $outputRootPath)
				{
					$outputRootPath
				}
				else
				{
					$null
				}

				if ($allowedTemporaryParent)
				{
					try
					{
						Remove-DirectoryTree -Path $temporaryPath
					}
					catch
					{
						Write-Warning (
							"无法清理临时目录 '$temporaryPath'：" +
							$_.Exception.Message)
					}
				}
			}
		}
		Get-ChildItem -LiteralPath $outputRootPath -File -Filter '.zip-*.zip' |
			Remove-Item -Force
	}
}

$summary = [ordered]@{
	Product = 'WebNativeBrowser'
	GeneratedAt = [System.DateTimeOffset]::Now.ToString('o')
	RequestedVersion = $Version
	RequestedPlatform = $Platform
	SourcePlugin = $sourcePluginPath
	EngineBaseDirectory = $engineBasePath
	Skipped = @($skippedVersions)
	Results = @($results)
}
$summaryPath = Join-Path $outputRootPath 'BuildSummary.json'
[System.IO.File]::WriteAllText(
	$summaryPath,
	($summary | ConvertTo-Json -Depth 20) +
		[System.Environment]::NewLine,
	[System.Text.UTF8Encoding]::new($false))

Write-Host ''
Write-Host '====================== 构建结果 ============================'
foreach ($result in $results)
{
	Write-Host " UE $($result.Version): $($result.Status)"
	if ($result.Output)
	{
		Write-Host "   输出：$($result.Output)"
	}
	if ($result.Zip)
	{
		Write-Host "   ZIP： $($result.Zip)"
		Write-Host "   SHA： $($result.SHA256)"
	}
	if ($result.Error)
	{
		Write-Host "   错误：$($result.Error)"
	}
}
foreach ($skipped in $skippedVersions)
{
	Write-Host " UE $($skipped.Version): Skipped - $($skipped.Reason)"
}
Write-Host " 汇总：$summaryPath"
Write-Host '============================================================'

$failedCount = @($results | Where-Object { $_.Status -eq 'Failed' }).Count
if ($failedCount -gt 0)
{
	exit 1
}
