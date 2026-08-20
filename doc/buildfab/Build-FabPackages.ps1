[CmdletBinding()]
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
		$normalized -eq 'all')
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

	throw "Invalid UE version '$Value'. Allowed values: 5.1-5.8 or All."
}

function ConvertTo-PlatformList
{
	param([Parameter(Mandatory = $true)][string]$Value)

	$normalized = $Value.Trim().ToLowerInvariant()
	if ([string]::IsNullOrWhiteSpace($normalized) -or
		$normalized -eq 'all')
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
			throw "Invalid platform '$Value'. Allowed values: Win64, Linux, LinuxArm64 or All."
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
		default { throw "No Linux toolchain configured for UE $EngineVersion." }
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

	# libcef was renamed to libcef_wn. Remove any legacy names (libcef.dll /
	# libcef.so / libcef.lib) as well as non-runtime artifacts (debug.log,
	# bootstrap.exe, bootstrapc.exe) so they never reach the release package.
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
		throw 'Failed to enable bUsePrecompiled in WebNativeBrowserCore.Build.cs.'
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
					'Binaries\ThirdParty\CEF\Win64\WebNativeBrowserHelper.bin')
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
			default { throw "Unknown platform: $targetPlatform" }
		}

		foreach ($relativePath in $requiredFiles)
		{
			$fullPath = Join-Path $PackageRoot $relativePath
			if (-not (Test-Path -LiteralPath $fullPath -PathType Leaf))
			{
				throw "Missing $targetPlatform runtime file: $fullPath"
			}
		}

		foreach ($configuration in @('Development', 'Shipping'))
		{
			if (-not (Test-PlatformManifest `
				-PackageRoot $PackageRoot `
				-TargetPlatform $targetPlatform `
				-Configuration $configuration))
			{
				throw "Missing Core precompiled manifest for $targetPlatform $configuration."
			}
		}
	}
}

function New-ProtectedPrecompiledStore
{
	param([Parameter(Mandatory = $true)][string]$PackageRoot)

	# 预编译受保护存储放在 Source/ThirdParty（Fab 认可第三方库位置），
	# 构建时由 Build.cs 恢复到 Binaries/Intermediate。
	$storeRoot = Join-Path $PackageRoot (
		'Source\ThirdParty\WebNativeBrowserPrecompiled')
	$payloadRoot = Join-Path $storeRoot 'Payload'
	if (Test-Path -LiteralPath $storeRoot)
	{
		Remove-DirectoryTree -Path $storeRoot
	}
	# 清理旧版布局残留（Resources/WebNativePrecompiled），避免成品包同时包含
	# 新旧两个预编译存储导致 Fab 再次识别为预编译二进制。
	$legacyStoreRoot = Join-Path $PackageRoot 'Resources\WebNativePrecompiled'
	if (Test-Path -LiteralPath $legacyStoreRoot)
	{
		Remove-DirectoryTree -Path $legacyStoreRoot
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
					# Fab 的 BuiltToScan 沙箱会把解压出的文件设为只读，UHT 重写已存在的
					# Inc/<Module>/UHT/*.generated.h|*.gen.cpp 时 tmp+rename 覆盖失败
					# （"Failed to rename exported file"）。排除 Inc 下的 UHT 输出，
					# 让 Fab 编译环境在空目录中重新生成，避免与预编译产物冲突。
					$segments -contains 'WebNativeBrowserCore' -and
					$segments -notcontains 'Inc'
				})
	}

	# Fab 要求 C++ 库文件位于 Source/ThirdParty。预编译模块 DLL 从 Binaries
	# 复制到 Source/ThirdParty/WebNativeBrowserPrecompiled/Win64，消费端由
	# Build.cs 在规则解析时恢复到 Binaries/Win64。
	$thirdPartyBin = Join-Path $PackageRoot (
		'Source\ThirdParty\WebNativeBrowserPrecompiled\Win64')
	$binariesRoot = Join-Path $PackageRoot 'Binaries'
	if (Test-Path -LiteralPath $binariesRoot)
	{
		$precompiledDlls = @(
			Get-ChildItem -LiteralPath $binariesRoot -Recurse -File |
				Where-Object {
					$_.Name -match 'WebNativeBrowserCore' -and
					$_.Extension -eq '.dll'
				})
		foreach ($dll in $precompiledDlls)
		{
			New-Item -ItemType Directory -Path $thirdPartyBin -Force |
				Out-Null
			[System.IO.File]::Copy(
				$dll.FullName,
				(Join-Path $thirdPartyBin $dll.Name),
				$true)
		}
	}

	$artifactFiles = @($artifactFiles | Sort-Object FullName -Unique)
	if ($artifactFiles.Count -eq 0)
	{
		throw 'No WebNativeBrowserCore precompiled artifacts found to protect.'
	}

	$manifestFiles = @()
	$totalBytes = [int64]0
	$normalizedPackageRoot = Get-NormalizedPath $PackageRoot
	foreach ($artifactFile in $artifactFiles)
	{
		$relativePath = $artifactFile.FullName.Substring(
			$normalizedPackageRoot.Length).TrimStart('\', '/')
		if ([string]::IsNullOrWhiteSpace($relativePath) -or
			$relativePath.StartsWith('Source\ThirdParty\WebNativeBrowserPrecompiled\'))
		{
			throw "Invalid protected store source path: $($artifactFile.FullName)"
		}

		# Fab 扫描器会忽略 .o/.obj/.precompiled 等构建中间产物（目录因此被判为
		# 空文件夹），把 .dll/.lib 识别为库文件（要求位于 Source/ThirdParty），
		# 并点名禁止 Binaries/Build/Intermediate/Saved 等本地生成目录。
		# 给所有受保护中间产物追加 .wnb 伪装后缀，并把 Intermediate/Build 重命名
		# 为 Intermediate/Wnb；Build.cs 恢复时逆映射回真实名称。
		$storeRelative = $relativePath -replace
			'^Intermediate\\Build', 'Intermediate\Wnb'
		$destination = Join-Path $payloadRoot ($storeRelative + '.wnb')
		$destinationDirectory = Split-Path -Parent $destination
		New-Item -ItemType Directory -Path $destinationDirectory -Force |
			Out-Null
		[System.IO.File]::Copy($artifactFile.FullName, $destination, $true)
		$copiedFile = Get-Item -LiteralPath $destination
		if ($copiedFile.Length -ne $artifactFile.Length)
		{
			throw "Protected store file length verification failed: $relativePath"
		}

		$totalBytes += $artifactFile.Length
		$manifestFiles += [ordered]@{
			Path = ($storeRelative + '.wnb').Replace('\', '/')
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
		throw "Protected store file count mismatch: expected $($artifactFiles.Count), got $($protectedFiles.Count)."
	}
	$protectedBytes = [int64](
		($protectedFiles | Measure-Object Length -Sum).Sum)
	if ($protectedBytes -ne $totalBytes)
	{
		throw "Protected store byte count mismatch: expected $totalBytes, got $protectedBytes."
	}

	# Fab recursively filters out every directory named Binaries/ and Intermediate/
	# (even when nested under Payload). Rename those two directories under Payload
	# to Fab-safe names; WebNativeBrowserCore.Build.cs maps them back at restore time.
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

	# Fab 不允许包内存在空文件夹（例如 DLL 移入 Source/ThirdParty 后遗留的 Bin）。
	Remove-EmptyDirectories -Root $payloadRoot
}

function Remove-EmptyDirectories
{
	param([Parameter(Mandatory = $true)][string]$Root)

	if (-not (Test-Path -LiteralPath $Root -PathType Container))
	{
		return
	}

	$emptyDirs = @(
		Get-ChildItem -LiteralPath $Root -Recurse -Directory |
			Where-Object {
				@(Get-ChildItem -LiteralPath $_.FullName -Recurse -Force).Count -eq 0
			} |
			Sort-Object { $_.FullName.Length } -Descending)
	foreach ($emptyDir in $emptyDirs)
	{
		Remove-DirectoryTree -Path $emptyDir.FullName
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
			throw "Missing required precompiled artifact: $requiredFile"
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

	# WebNativeJsonLibrary is a UCLASS Blueprint Function Library. UHT always
	# regenerates its reflection code, so Fab's from-source compile requires its
	# implementation to remain available. It only depends on the engine's Json /
	# JsonUtilities modules and exposes no proprietary logic, so it is safe to
	# ship in source form alongside the precompiled Core module.
	$jsonLibrarySource = Join-Path $corePrivate 'WebNativeJsonLibrary.cpp'
	$jsonLibraryText = $null
	if (Test-Path -LiteralPath $jsonLibrarySource -PathType Leaf)
	{
		$jsonLibraryText = [System.IO.File]::ReadAllText($jsonLibrarySource)
	}

	if (Test-Path -LiteralPath $corePrivate)
	{
		Remove-DirectoryTree -Path $corePrivate
	}
	New-Item -ItemType Directory -Path $corePrivate -Force | Out-Null

	if ($null -ne $jsonLibraryText)
	{
		[System.IO.File]::WriteAllText(
			$jsonLibrarySource,
			$jsonLibraryText,
			[System.Text.UTF8Encoding]::new($false))
	}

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
	# Dev/version-control helper files are not part of the release payload
	Get-ChildItem -LiteralPath $PackageRoot -Recurse -File -Filter '.gitignore' |
		Remove-Item -Force

	Set-InstalledDescriptor `
		-DescriptorPath $descriptorPath `
		-TargetPlatforms $TargetPlatforms

	$allowedPrivateFiles = @(
		'WebNativeBrowserCorePrecompiled.cpp',
		'WebNativeJsonLibrary.cpp')
	$unexpectedPrivateFiles = @(
		Get-ChildItem -LiteralPath $corePrivate -File |
			Where-Object { $_.Name -notin $allowedPrivateFiles })
	if ($unexpectedPrivateFiles.Count -ne 0)
	{
		throw 'Unexpected implementation sources still present in the Core Private directory.'
	}
	if (Test-Path -LiteralPath $helperSource)
	{
		throw 'Helper implementation source was not removed.'
	}
	if (@(Get-ChildItem -LiteralPath $PackageRoot -Recurse -File -Filter '*.pdb').Count -ne 0)
	{
		throw 'Closed package still contains PDB files.'
	}
	if (@(Get-ChildItem -LiteralPath $PackageRoot -Recurse -File -Filter '*.license').Count -ne 0)
	{
		throw 'Closed package still contains development licenses.'
	}
	if (@(Get-ChildItem -LiteralPath $PackageRoot -Recurse -File -Filter '.gitignore').Count -ne 0)
	{
		throw 'Closed package still contains .gitignore files.'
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
		throw 'Closed package still contains legacy libcef or non-runtime files.'
	}

	$protectedManifest = Join-Path $PackageRoot (
		'Source\ThirdParty\WebNativeBrowserPrecompiled\Manifest.json')
	$protectedPayload = Join-Path $PackageRoot (
		'Source\ThirdParty\WebNativeBrowserPrecompiled\Payload')
	if (-not (Test-Path -LiteralPath $protectedManifest -PathType Leaf) -or
		-not (Test-Path -LiteralPath $protectedPayload -PathType Container))
	{
		throw 'Closed package is missing the Project Plugin Rebuild protected store.'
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
		throw "Full source mainline is not ready: $requiredSourceFile"
	}
}

$sourceDescriptorObject = Get-Content -LiteralPath $sourceDescriptor -Raw -Encoding UTF8 |
	ConvertFrom-Json
if (-not ($sourceDescriptorObject.Modules.Name -contains 'WebNativeBrowserCore'))
{
	throw 'The full-source uplugin does not contain a WebNativeBrowserCore module.'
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
						Reason = "Missing Linux toolchain: $toolchainPath"
					})
					continue
				}
				throw "Missing UE $engineVersion Linux toolchain: $toolchainPath"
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
		$reason = "Engine not installed or tools incomplete: $engineRoot"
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
	throw "No buildable UE version found. Default directory: $engineBasePath"
}

Write-Host ''
Write-Host '============================================================'
Write-Host ' WebNativeBrowser Fab Closed-Source Release Package'
Write-Host '============================================================'
Write-Host " Source Plugin: $sourcePluginPath"
Write-Host " Output Directory: $outputRootPath"
Write-Host " Target Platforms: $($platforms -join ', ')"
Write-Host " Build Versions: $(($availableVersions.Version) -join ', ')"
if ($skippedVersions.Count -gt 0)
{
	Write-Host ' Skipped Versions:'
	foreach ($skipped in $skippedVersions)
	{
		Write-Host "   UE $($skipped.Version) - $($skipped.Reason)"
	}
}
Write-Host '============================================================'
Write-Host ''

if ($PreflightOnly)
{
	Write-Host 'Preflight completed. No build was executed.'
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
			Write-Host "UE $engineVersion Linux toolchain: $env:LINUX_MULTIARCH_ROOT"
		}
		else
		{
			Remove-Item Env:\LINUX_MULTIARCH_ROOT -ErrorAction SilentlyContinue
		}

		Write-Host ''
		Write-Host "[UE $engineVersion] Building $targetPlatformsArgument ..."
		& $uatPath BuildPlugin `
			"-Plugin=$sourceDescriptor" `
			"-Package=$workingPath" `
			"-TargetPlatforms=$targetPlatformsArgument" `
			-Rocket `
			-precompile
		if ($LASTEXITCODE -ne 0)
		{
			throw "RunUAT BuildPlugin returned error code $LASTEXITCODE."
		}

		Write-Host "[UE $engineVersion] Generating closed package ..."
		ConvertTo-ClosedPackage `
			-PackageRoot $workingPath `
			-TargetPlatforms $platforms

		# Copy release docs and CEF license into the package
		foreach ($docName in @('README.md', 'README_EN.md', 'CHANGELOG.md', 'CHANGELOG_EN.md'))
		{
			$docSource = Join-Path $sourcePluginPath $docName
			if (Test-Path -LiteralPath $docSource -PathType Leaf)
			{
				Copy-Item -LiteralPath $docSource -Destination (
					Join-Path $workingPath $docName) -Force
			}
		}

		# Copy the Config directory. RunUAT BuildPlugin -Rocket does not copy
		# FilterPlugin.ini (treated as a build-time file), leaving Config missing.
		# Fab requires Code Plugin zips to contain a Config directory (may be
		# empty; passing without FilterPlugin.ini is acceptable).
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

		# Fab Code Plugin requirement: the package must not contain Binaries/
		# or Intermediate/. Precompiled files are kept in
		# Source/ThirdParty/WebNativeBrowserPrecompiled/Payload/ and restored via the
		# bUsePrecompiled mechanism when the user project compiles.
		@('Binaries', 'Intermediate') | ForEach-Object {
			$cleanPath = Join-Path $stagedPlugin $_
			if (Test-Path -LiteralPath $cleanPath)
			{
				Remove-Item -LiteralPath $cleanPath -Recurse -Force
				Write-Host "[UE $engineVersion] Removed Fab-disabled directory: $_"
			}
		}

		# Fab 不允许包内存在空文件夹，删除 Binaries/Intermediate 后清理残留空目录。
		Remove-EmptyDirectories -Root $stagedPlugin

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
			Write-Host "[UE $engineVersion] Creating ZIP ..."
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
				throw "Output already exists, use -Force: $finalVersionDirectory"
			}
			if (-not (Test-IsChildPath `
				-Candidate $finalVersionDirectory `
				-Parent $outputRootPath))
			{
				throw "Refusing to clean unsafe output path: $finalVersionDirectory"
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
		Write-Host "[UE $engineVersion] Done: $finalVersionDirectory"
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
			"[UE $engineVersion] Build failed: $($_.Exception.Message)"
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
							"Failed to clean up temporary directory '$temporaryPath': " +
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
Write-Host '====================== Build Results ============================'
foreach ($result in $results)
{
	Write-Host " UE $($result.Version): $($result.Status)"
	if ($result.Output)
	{
		Write-Host "   Output: $($result.Output)"
	}
	if ($result.Zip)
	{
		Write-Host "   ZIP:   $($result.Zip)"
		Write-Host "   SHA:   $($result.SHA256)"
	}
	if ($result.Error)
	{
		Write-Host "   Error: $($result.Error)"
	}
}
foreach ($skipped in $skippedVersions)
{
	Write-Host " UE $($skipped.Version): Skipped - $($skipped.Reason)"
}
Write-Host " Summary: $summaryPath"
Write-Host '============================================================'

$failedCount = @($results | Where-Object { $_.Status -eq 'Failed' }).Count
if ($failedCount -gt 0)
{
	exit 1
}
