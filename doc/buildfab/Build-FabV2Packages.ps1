[CmdletBinding()]
param(
	[string]$Version = 'All',
	[string]$Platform = 'All',
	[string]$RepositoryRoot = '',
	[string]$OutputRoot = '',
	[string[]]$EngineBaseDirectory = @(
		'E:\Program Files\Epic Games',
		'C:\Program Files\Epic Games',
		'D:\Program Files\Epic Games'),
	[switch]$ToTest,
	[switch]$Force,
	[switch]$BuildLinuxEditorLib
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

# ============================================================
#  WebNativeBrowser Fab V2 package builder (closed static-library mode)
#
#  The plugin ships UE-layer implementation as prebuilt static libraries
#  (Win64 .lib / Linux .a) plus public headers and a thin link shim.
#  No UE module precompiled DLLs / Binaries / Intermediate are included.
#
#  This builder:
#    1. Rebuilds the closed libraries before packaging: Win64
#       WebNativeCoreUe.lib / WebNativeCoreUeGame.lib via UBT -NoPCH
#       (core_src sources staged into the module dir, then restored),
#       WebNativeEngine.lib/.a from src/. Linux UE-layer libs are only
#       verified (their build needs a special manual UBT flow).
#    2. robocopy's the source plugin, excluding dev/build/reserved sources
#       (core_src, WebNativeEngine/src, WebNativeEngine/build, Binaries,
#        Intermediate, helper sources, test artifacts).
#    3. Prunes unselected platform payloads (CEF + engine libs).
#    4. Finalizes the uplugin (Installed=false by design), writes
#       BuildManifest.json, packs WebNativeBrowser-UE5.x.zip + .sha256.
#  Output layout mirrors FabRelease:
#      FabV2Release\
#        UE5.1\
#          BuildManifest.json
#          WebNativeBrowser\
#          WebNativeBrowser-UE5.1.zip
#          WebNativeBrowser-UE5.1.zip.sha256
#        BuildSummary.json
# ============================================================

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

# ------------------------------------------------------------
#  Build hard-fail gates (added with the alpha-SIMD library sync)
#
#  Gate 1 - UBT exit code: a non-zero UnrealBuildTool exit used to be only
#  logged ("link may fail; obj is what matters"), so a compile error fell
#  through to lib.exe / llvm-ar packaging the STALE objects of the previous
#  build and the batch still printed [SUCCESS].
#  Gate 2 - marker sentinel: every archive built here must contain a UTF-16
#  build marker proving the current sources really reached the .lib/.a.
#  Development/Editor archives carry "[WNB][ALPHA]" (UE_LOG literal); Shipping
#  archives carry "alpha_mask_reduce" because UE_LOG compiles out under
#  NO_LOGGING. Override with WNB_BUILD_SENTINEL / WNB_BUILD_SENTINEL_SHIPPING,
#  disable the check with WNB_SKIP_BUILD_SENTINEL=1.
# ------------------------------------------------------------
function Get-BuildMarker
{
	param([switch]$Shipping)

	if ($Shipping)
	{
		# UE_LOG expands to nothing under NO_LOGGING (UE_BUILD_SHIPPING), so the
		# log-literal marker never reaches a Shipping archive. The ini key read by
		# the very same alpha patch is a plain runtime literal and does survive.
		if (-not [string]::IsNullOrEmpty($env:WNB_BUILD_SENTINEL_SHIPPING))
		{
			return $env:WNB_BUILD_SENTINEL_SHIPPING
		}
		return 'alpha_mask_reduce'
	}
	if (-not [string]::IsNullOrEmpty($env:WNB_BUILD_SENTINEL))
	{
		return $env:WNB_BUILD_SENTINEL
	}
	return '[WNB][ALPHA]'
}

function Assert-UbtSucceeded
{
	param(
		[Parameter(Mandatory = $true)][int]$ExitCode,
		[Parameter(Mandatory = $true)][string]$Stage,
		[switch]$AllowLinkFailure
	)

	if ($ExitCode -eq 0)
	{
		return
	}
	if ($AllowLinkFailure)
	{
		Write-Host "         [WARN] $Stage : UBT exit $ExitCode (link-only failure tolerated; archive sentinel still has to pass)."
		return
	}
	Write-Host "[FAIL] $Stage : UnrealBuildTool exited with code $ExitCode - refusing to package the stale objects of the previous build."
	throw "UBT failed for $Stage (exit code $ExitCode)."
}

function Test-ArchiveMarker
{
	param(
		[Parameter(Mandatory = $true)][string]$ArchivePath,
		[Parameter(Mandatory = $true)][string]$Marker
	)

	$bytes = [System.IO.File]::ReadAllBytes($ArchivePath)
	# TCHAR literals land in .rdata as UTF-16LE. Decode from both byte
	# alignments so a marker starting on an odd file offset is still found.
	$decoded = [System.Text.Encoding]::Unicode.GetString($bytes)
	if ($decoded.Contains($Marker))
	{
		return $true
	}
	if ($bytes.Length -gt 2)
	{
		$shifted = [System.Text.Encoding]::Unicode.GetString($bytes, 1, $bytes.Length - 1)
		return $shifted.Contains($Marker)
	}
	return $false
}

function Assert-ArchiveHasMarker
{
	param(
		[Parameter(Mandatory = $true)][string]$ArchivePath,
		[Parameter(Mandatory = $true)][string]$Stage,
		[switch]$Shipping
	)

	$marker = Get-BuildMarker -Shipping:$Shipping
	if ($env:WNB_SKIP_BUILD_SENTINEL -eq '1')
	{
		Write-Host "         [WARN] $Stage : sentinel check skipped (WNB_SKIP_BUILD_SENTINEL=1)."
		return
	}
	if (-not (Test-Path -LiteralPath $ArchivePath -PathType Leaf))
	{
		Write-Host "[FAIL] $Stage : archive not found: $ArchivePath"
		throw "Archive missing for $Stage : $ArchivePath"
	}
	if (-not (Test-ArchiveMarker -ArchivePath $ArchivePath -Marker $marker))
	{
		Write-Host "[FAIL] $Stage : sentinel '$marker' (UTF-16) not found in $ArchivePath - the archive was not built from the current sources."
		throw "Build sentinel '$marker' missing in $ArchivePath"
	}
	Write-Host "         [OK] sentinel '$marker' present in $(Split-Path -Leaf $ArchivePath)"
}

function ConvertTo-VersionList
{
	param([Parameter(Mandatory = $true)][string]$Value)

	$normalized = $Value.Trim().ToLowerInvariant()
	if ([string]::IsNullOrWhiteSpace($normalized) -or $normalized -eq 'all')
	{
		return @(1..9 | ForEach-Object { "5.$_" })
	}

	if ($normalized -match '^(?:ue)?(5[1-9])$')
	{
		return @("5.$($Matches[1].Substring(1))")
	}
	if ($normalized -match '^5\.([1-9])$')
	{
		return @("5.$($Matches[1])")
	}

	throw "Invalid UE version '$Value'. Allowed values: UE51-UE59, 51-59, 5.1-5.9 or All."
}

function ConvertTo-PlatformList
{
	param([Parameter(Mandatory = $true)][string]$Value)

	$normalized = $Value.Trim().ToLowerInvariant()
	if ([string]::IsNullOrWhiteSpace($normalized) -or $normalized -eq 'all')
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

function Get-EngineRoot
{
	param(
		[Parameter(Mandatory = $true)][string]$EngineVersion,
		[Parameter(Mandatory = $true)][string[]]$EngineBaseDirectories
	)

	# 在不同电脑上 UE 各版本可能装在不同的盘/目录（如 E 盘全装、
	# 本机 5.1/5.2/5.3/5.8 在 C 盘、5.4-5.7 在 D 盘）。
	# 按 UE_<版本> 逐个候选目录探测，返回第一个存在 Build.bat 的引擎根目录。
	foreach ($base in $EngineBaseDirectories)
	{
		$candidate = Join-Path $base "UE_$EngineVersion"
		$buildBat = Join-Path $candidate 'Engine\Build\BatchFiles\Build.bat'
		if (Test-Path -LiteralPath $buildBat -PathType Leaf)
		{
			return $candidate
		}
	}

	throw "UE $EngineVersion engine not found. Searched: $($EngineBaseDirectories -join '; ')"
}

function Get-PlatformLibraries
{
	param([Parameter(Mandatory = $true)][string]$Platform)

	switch ($Platform)
	{
		'Win64'
		{
			return [pscustomobject]@{
				RelativeDir = 'Win64'
				Libraries = @('WebNativeEngine.lib', 'WebNativeCoreUe.lib', 'WebNativeCoreUeGame.lib')
			}
		}
		'Linux'
		{
			return [pscustomobject]@{
				RelativeDir = 'Linux\x86_64'
				Libraries = @('libWebNativeEngine.a', 'libWebNativeCoreUe.a', 'libWebNativeCoreUeEditor.a')
			}
		}
		'LinuxArm64'
		{
			return [pscustomobject]@{
				RelativeDir = 'Linux\arm64'
				Libraries = @('libWebNativeEngine.a', 'libWebNativeCoreUe.a', 'libWebNativeCoreUeEditor.a')
			}
		}
		default { throw "Unknown platform: $Platform" }
	}
}

function Test-PlatformLibraries
{
	param(
		[Parameter(Mandatory = $true)][string]$PluginPath,
		[Parameter(Mandatory = $true)][string[]]$Platforms
	)

	$webEngineRoot = Join-Path $PluginPath 'Source\ThirdParty\WebNativeEngine'
	foreach ($platform in $Platforms)
	{
		$info = Get-PlatformLibraries -Platform $platform
		$libDir = Join-Path $webEngineRoot $info.RelativeDir
		# Linux Editor 库（libWebNativeCoreUeEditor.a）走特殊手动流程（仅
		# -BuildLinuxEditorLib 时重建），且 Build.cs 已回退到 Game 库兜底，
		# 因此只提示缺失、不作为硬性门槛，避免整版本被跳过。
		$optionalLibs = @()
		if ($platform -eq 'Linux' -or $platform -eq 'LinuxArm64')
		{
			$optionalLibs = @('libWebNativeCoreUeEditor.a')
		}
		$requiredLibraries = @($info.Libraries | Where-Object { $_ -notin $optionalLibs })
		$missingOptional = @($optionalLibs | Where-Object {
			-not (Test-Path -LiteralPath (Join-Path $libDir $_) -PathType Leaf)
		})
		if ($missingOptional.Count -gt 0)
		{
			Write-Warning "Editor library missing, Game lib fallback will be used: $($missingOptional -join ', ')"
		}
		$missing = @($requiredLibraries | Where-Object {
			-not (Test-Path -LiteralPath (Join-Path $libDir $_) -PathType Leaf)
		})
		if ($missing.Count -gt 0)
		{
			return $false, "Missing closed-core libraries for ${platform}: $($missing -join ', ')"
		}
	}
	return $true, $null
}

function Invoke-Robocopy
{
	param(
		[Parameter(Mandatory = $true)][string]$Source,
		[Parameter(Mandatory = $true)][string]$Destination
	)

	# Absolute paths so name-based exclusion cannot touch unrelated dirs.
	$excludeDirs = @(
		(Join-Path $Source '.git'),
		(Join-Path $Source 'Binaries'),
		(Join-Path $Source 'Intermediate'),
		(Join-Path $Source 'Saved'),
		(Join-Path $Source '.vs'),
		(Join-Path $Source 'Source\WebNativeBrowserHelper'),
		(Join-Path $Source 'Source\ThirdParty\WebNativeEngine\src'),
		(Join-Path $Source 'Source\ThirdParty\WebNativeEngine\build'),
		(Join-Path $Source 'Source\ThirdParty\WebNativeEngine\core_src'),
		(Join-Path $Source 'Content\webnative\Licenses'),
		# 按名称过滤：插件内任意位置的 Licenses 目录都不打包（授权/密钥风险）
		'Licenses')

	$args = @($Source, $Destination, '/MIR')
	foreach ($dir in $excludeDirs)
	{
		$args += @('/XD', $dir)
	}
	$args += @(
		'/XF', '*.bak', 'test_wnb.*', '*.pdb', '*.sln', '*.slnx', 'webnative_bridge.dat',
		'WNBMessageBridge.h', 'WNBSHA256.h', 'LicensePublicKey.h',
		'/NFL', '/NDL', '/NJH', '/NP', '/R:1', '/W:1')

	& robocopy.exe @args | Out-Null
	$exitCode = $LASTEXITCODE
	if ($exitCode -ge 8)
	{
		throw "robocopy failed with exit code $exitCode."
	}
}

function Remove-UnselectedPlatforms
{
	param(
		[Parameter(Mandatory = $true)][string]$PackageRoot,
		[Parameter(Mandatory = $true)][string[]]$Platforms
	)

	$cefRoot = Join-Path $PackageRoot 'Source\ThirdParty\CEF'
	if (Test-Path -LiteralPath $cefRoot -PathType Container)
	{
		if (-not ($Platforms -contains 'Win64'))
		{
			Remove-DirectoryTree -Path (Join-Path $cefRoot 'Win64')
		}

		$linuxCef = Join-Path $cefRoot 'Linux'
		if (-not ($Platforms -contains 'Linux') -and
			-not ($Platforms -contains 'LinuxArm64'))
		{
			Remove-DirectoryTree -Path $linuxCef
		}
		else
		{
			if (-not ($Platforms -contains 'Linux'))
			{
				Remove-DirectoryTree -Path (Join-Path $linuxCef 'x86_64')
			}
			if (-not ($Platforms -contains 'LinuxArm64'))
			{
				Remove-DirectoryTree -Path (Join-Path $linuxCef 'arm64')
			}
		}
	}

	$webEngineRoot = Join-Path $PackageRoot 'Source\ThirdParty\WebNativeEngine'
	if (Test-Path -LiteralPath $webEngineRoot -PathType Container)
	{
		if (-not ($Platforms -contains 'Win64'))
		{
			Remove-DirectoryTree -Path (Join-Path $webEngineRoot 'Win64')
		}

		$linuxEngine = Join-Path $webEngineRoot 'Linux'
		if (-not ($Platforms -contains 'Linux') -and
			-not ($Platforms -contains 'LinuxArm64'))
		{
			Remove-DirectoryTree -Path $linuxEngine
		}
		else
		{
			if (-not ($Platforms -contains 'Linux'))
			{
				Remove-DirectoryTree -Path (Join-Path $linuxEngine 'x86_64')
			}
			if (-not ($Platforms -contains 'LinuxArm64'))
			{
				Remove-DirectoryTree -Path (Join-Path $linuxEngine 'arm64')
			}
		}
	}
}

function Set-InstalledDescriptor
{
	param(
		[Parameter(Mandatory = $true)][string]$DescriptorPath,
		[Parameter(Mandatory = $true)][string]$EngineVersion,
		[Parameter(Mandatory = $true)][string[]]$TargetPlatforms
	)

	$descriptor = Get-Content -LiteralPath $DescriptorPath -Raw -Encoding UTF8 |
		ConvertFrom-Json
	# Installed 必须保持 false：本插件是"源码壳模块 + 预编译静态库"分发，
	# 用户项目里 UBT 需要编译壳模块来链接静态库。若 Installed=true，
	# UBT 会把插件当作已预编译的引擎级插件而跳过编译 → 用户构建直接缺二进制失败。
	$descriptor.Installed = $false
	# Fab launcher 按 .uplugin 的 EngineVersion 匹配可安装的引擎版本。
	# 与旧版 FabRelease 一致采用完整版本号 "5.1.0"（带 .0），
	# 避免某些工具按字符串精确匹配时与 "5.1" 不一致。
	# 注意：源 .uplugin 现已包含 EngineVersion/FabURL 字段（本仓库
	# UE51~UE59_WebNative 的插件描述文件均已手工维护），此处的
	# Add-Member -Force 仅为幂等兜底：即使源里缺失或写错，产物也
	# 一定携带正确的值；脚本开了 Set-StrictMode，对不存在的属性
	# 直接赋值会抛异常，因此必须用 Add-Member -Force。
	$descriptor | Add-Member -NotePropertyName 'EngineVersion' `
		-NotePropertyValue "$EngineVersion.0" -Force
	# FabURL：Fab 商店官方商品链接；MarketplaceURL 保留以兼容旧版 launcher。
	$descriptor | Add-Member -NotePropertyName 'FabURL' `
		-NotePropertyValue 'https://www.fab.com/listings/4f480d4e-869a-4ebb-bafa-6bbb55b5b8a8' -Force
	$descriptor.SupportedTargetPlatforms = @($TargetPlatforms)
	# ConvertTo-Json 按属性添加顺序输出，Add-Member 追加的 EngineVersion/FabURL
	# 会落在文件末尾，观感奇怪。这里重排属性顺序，把这两个字段放到最前面，
	# 与源 .uplugin 的手工编辑风格一致（位置不影响 Fab launcher/UBT 解析）。
	$orderedProperties = [ordered]@{}
	$orderedProperties['EngineVersion'] = "$EngineVersion.0"
	$orderedProperties['FabURL'] = $descriptor.FabURL
	foreach ($prop in $descriptor.PSObject.Properties)
	{
		if ($prop.Name -ne 'EngineVersion' -and $prop.Name -ne 'FabURL')
		{
			$orderedProperties[$prop.Name] = $prop.Value
		}
	}
	$json = [pscustomobject]$orderedProperties | ConvertTo-Json -Depth 20
	[System.IO.File]::WriteAllText(
		$DescriptorPath,
		$json + [System.Environment]::NewLine,
		[System.Text.UTF8Encoding]::new($false))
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

# ============================================================
#  Library build helpers (formerly build_win64.bat / build_linux.bat)
#  Compile WebNativeEngine/src into the prebuilt static libraries
#  that the Fab V2 package ships.
# ============================================================

function Get-MsvcToolsetForEngine
{
	param(
		[Parameter(Mandatory = $true)][string]$VsRoot,
		[Parameter(Mandatory = $true)][string]$EngineVersion
	)

	# 引擎版本 -> UBT 允许使用的最大 MSVC 工具集。
	# 各引擎 UBT 启动时会打印 "Using Visual Studio ... toolchain ..."，
	# 以下映射是实测各版本本机输出得到的：
	#   5.1 -> 14.29, 5.2 -> 14.34, 5.3 -> 14.36,
	#   5.4/5.5/5.6 -> 14.38, 5.7/5.8/5.9 -> 14.44
	# 闭源库必须用与目标引擎 UBT 相同的工具集编译：用更新的 MSVC 编译的
	# 库会引用旧工具链 STL 不存在的辅助符号（__std_find_trivial_4、
	# __std_remove_4、__std_search_1 等），旧工具链链接时报 LNK2019。
	$maxMinor = @{
		'5.1' = 29; '5.2' = 34; '5.3' = 36;
		'5.4' = 38; '5.5' = 38; '5.6' = 38;
		'5.7' = 44; '5.8' = 44; '5.9' = 44
	}[$EngineVersion]
	if ($null -eq $maxMinor)
	{
		throw "No MSVC toolset mapping for engine version $EngineVersion"
	}

	$toolsets = Get-ChildItem (Join-Path $VsRoot 'VC\Tools\MSVC') -Directory |
		ForEach-Object {
			try { [pscustomobject]@{ FullName = $_.FullName; Version = [version]$_.Name } }
			catch { $null }
		} |
		Where-Object { $null -ne $_ }

	# 优先取"版本不高于引擎上限"的最新工具集（与 UBT 的选择一致）；
	# 若本机没有不高于上限的工具集，则退而取最新（UBT 也是这么回退的）。
	$compatible = $toolsets |
		Where-Object { $_.Version.Major -eq 14 -and $_.Version.Minor -le $maxMinor } |
		Sort-Object Version -Descending |
		Select-Object -First 1
	if ($null -ne $compatible)
	{
		return $compatible.FullName
	}
	$fallback = $toolsets |
		Sort-Object Version -Descending |
		Select-Object -First 1
	if ($null -eq $fallback)
	{
		throw "No MSVC toolset found under $(Join-Path $VsRoot 'VC\Tools\MSVC')"
	}
	return $fallback.FullName
}

function Invoke-WebNativeEngineWin64Build
{
	param(
		[Parameter(Mandatory = $true)][string]$PluginRoot,
		[Parameter(Mandatory = $true)][string]$EngineVersion
	)

	$engineRoot = Join-Path $PluginRoot 'Source\ThirdParty\WebNativeEngine'
	$srcDir = Join-Path $engineRoot 'src'
	$incDir = Join-Path $engineRoot 'include'
	$outDir = Join-Path $engineRoot 'Win64'
	$cefRoot = Join-Path $PluginRoot 'Source\ThirdParty\CEF\Win64'
	New-Item -ItemType Directory -Path $outDir -Force | Out-Null

	if (-not (Test-Path -LiteralPath (Join-Path $srcDir 'wnb_browser.cpp') -PathType Leaf))
	{
		throw "WebNativeEngine sources not found: $srcDir"
	}

	$vsWhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
	if (-not (Test-Path -LiteralPath $vsWhere))
	{
		$vsWhere = Join-Path ${env:ProgramFiles} 'Microsoft Visual Studio\Installer\vswhere.exe'
	}
	$vsRoot = & $vsWhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
	if ([string]::IsNullOrWhiteSpace($vsRoot))
	{
		throw 'Visual Studio C++ tools not found (vswhere).'
	}
	$vcvars = Join-Path $vsRoot 'VC\Auxiliary\Build\vcvars64.bat'
	if (-not (Test-Path -LiteralPath $vcvars))
	{
		throw "vcvars64.bat not found: $vcvars"
	}

	# 用与目标引擎 UBT 相同的 MSVC 工具集编译（见 Get-MsvcToolsetForEngine 注释，
	# 防止新 STL 符号在旧工具链链接时报 LNK2019）。
	$msvcRoot = Get-MsvcToolsetForEngine `
		-VsRoot $vsRoot `
		-EngineVersion $EngineVersion
	$clExe = Join-Path $msvcRoot 'bin\Hostx64\x64\cl.exe'
	$libExe = Join-Path $msvcRoot 'bin\Hostx64\x64\lib.exe'
	if (-not (Test-Path -LiteralPath $clExe) -or -not (Test-Path -LiteralPath $libExe))
	{
		throw "MSVC cl.exe/lib.exe not found under $msvcRoot"
	}

	# Import the vcvars64 environment (INCLUDE/LIB/PATH) into this process.
	# vcvars64.bat 默认把 INCLUDE/LIB 指向本机【最新】工具集（14.44），
	# 若不传 -vcvars_ver 锁定，就会出现"14.29 的 cl.exe 配 14.44 的
	# STL 头文件/运行时库"的混用，等价于没修复 LNK2019。
	# 因此 -vcvars_ver 必须与上面选定的 cl.exe 所属工具集目录名完全一致
	# （如 14.29.30133），使 INCLUDE/LIB 与 cl.exe 版本匹配。
	# vcvars64.bat 还会向 PATH 追加 VS 目录；All 模式连续打包多版本会让 PATH
	# 越积越长，最终超过 cmd 8191 字符上限报 "The input line is too long"，
	# 因此导入前先把 PATH 恢复为脚本启动时的原始值，避免累积。
	$toolsetVer = Split-Path $msvcRoot -Leaf
	$env:PATH = $script:OriginalPath
	$vcvarsOutput = & $env:ComSpec /s /c "`"$vcvars`" -vcvars_ver=$toolsetVer >nul && set" 2>&1
	foreach ($line in $vcvarsOutput)
	{
		if ($line -match '^([^=]+)=(.*)$')
		{
			Set-Item -Path "env:$($matches[1])" -Value $matches[2]
		}
	}

	$hasCef = Test-Path -LiteralPath (Join-Path $cefRoot 'include\cef_version.h') -PathType Leaf
	$coreSrcs = @('wnb_license.cpp', 'wnb_platform.cpp', 'wnb_browser.cpp')
	$cefSrcs = @('wnb_engine_cef.cpp', 'wnb_renderer.cpp')
	$allSrcs = @($coreSrcs) + @($cefSrcs)
	$srcPaths = $allSrcs | ForEach-Object { Join-Path $srcDir $_ }

	# _USE_STD_VECTOR_ALGORITHMS=0：禁用 MSVC STL 的矢量化算法辅助符号
	# （__std_find_end_2 / __std_search_1 / __std_remove_4 等）。这些符号的
	# 实现编译在"编译该库的工具集"配套运行库里；若链接方用更旧的工具链
	# （如 UE5.1 用 14.33 链接 14.34+ 编译的库）会报 LNK2019 无法解析。
	# 显式关闭后，库不再引用任何 __std_* 符号，任何工具链都可链接。
	$commonArgs = @(
		'/nologo', '/c', '/O2', '/EHsc', '/MD', '/std:c++17', '/W3',
		'/utf-8', '/D_CRT_SECURE_NO_WARNINGS', '/D_USE_STD_VECTOR_ALGORITHMS=0',
		"/I$incDir", "/I$srcDir", "/Fo$outDir\")
	if ($hasCef)
	{
		$commonArgs += "/I$cefRoot"
	}

	Write-Host '  [Win64] Compiling WebNativeEngine.lib ...'
	& $clExe @commonArgs @srcPaths
	if ($LASTEXITCODE -ne 0)
	{
		throw "Win64 compile failed (exit code $LASTEXITCODE)."
	}

	$objPaths = $allSrcs | ForEach-Object {
		Join-Path $outDir ($_.Replace('.cpp', '.obj'))
	}
	& $libExe /nologo "/OUT:$outDir\WebNativeEngine.lib" @objPaths
	if ($LASTEXITCODE -ne 0)
	{
		throw "Win64 lib packaging failed (exit code $LASTEXITCODE)."
	}

	Remove-Item -Path (Join-Path $outDir '*.obj') -Force -ErrorAction SilentlyContinue
	Write-Host "  [Win64] Built $outDir\WebNativeEngine.lib"
}

function Invoke-WebNativeCoreUeWindowsBuild
{
	param(
		[Parameter(Mandatory = $true)][string]$ProjectRoot,
		[Parameter(Mandatory = $true)][string]$PluginRoot,
		[Parameter(Mandatory = $true)][string]$EngineBase,
		[Parameter(Mandatory = $true)][string]$ProjectName,
		[Parameter(Mandatory = $true)][string]$EngineVersion
	)

	# 构建 UE 层闭源库（WebNativeCoreUe.lib / WebNativeCoreUeGame.lib）：
	# SWebNativeBrowser / WebNativeBrowserCoreModule / WebNativeBrowserRHIHelper /
	# LicenseManager 的实现保存在 core_src（不参与交付，打包时被排除）。
	# 流程：临时把 4 个核心 cpp 复制回模块 Private 目录 → 用 UBT -NoPCH 编译
	# Editor/Game 目标生成 obj（-NoPCH 使 obj 不携带共享 PCH 签名，避免跨项目
	# 链接时 PCH 对象签名不匹配报 LNK2011）→ lib.exe 打包成静态库。
	# 无论成败 finally 都恢复模块目录，保证目录始终是交付形态（只留 .h + 链接壳）。
	$coreSrcDir = Join-Path $PluginRoot 'Source\ThirdParty\WebNativeEngine\core_src'
	$modulePrivate = Join-Path $PluginRoot 'Source\WebNativeBrowserCore\Private'
	$libDir = Join-Path $PluginRoot 'Source\ThirdParty\WebNativeEngine\Win64'
	# 输出目录可能尚不存在（新机器/首次打包），先创建，否则 lib.exe 报 LNK1104
	New-Item -ItemType Directory -Path $libDir -Force | Out-Null
	$uproject = Join-Path $ProjectRoot "$ProjectName.uproject"
	$buildBat = Join-Path $EngineBase 'Engine\Build\BatchFiles\Build.bat'
	$coreFiles = @(
		'SWebNativeBrowser.cpp',
		'WebNativeBrowserCoreModule.cpp',
		'WebNativeBrowserRHIHelper.cpp',
		'LicenseManager.cpp')

	if (-not (Test-Path -LiteralPath $buildBat -PathType Leaf))
	{
		throw "UE build script not found: $buildBat"
	}
	foreach ($file in $coreFiles)
	{
		if (-not (Test-Path -LiteralPath (Join-Path $coreSrcDir $file) -PathType Leaf))
		{
			throw "Closed-core source missing: $coreSrcDir\$file"
		}
	}

	$vsWhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
	if (-not (Test-Path -LiteralPath $vsWhere))
	{
		$vsWhere = Join-Path ${env:ProgramFiles} 'Microsoft Visual Studio\Installer\vswhere.exe'
	}
	$vsRoot = & $vsWhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
	if ([string]::IsNullOrWhiteSpace($vsRoot))
	{
		throw 'Visual Studio C++ tools not found (vswhere).'
	}
	$msvcRoot = Get-MsvcToolsetForEngine `
		-VsRoot $vsRoot `
		-EngineVersion $EngineVersion
	$libExe = Join-Path $msvcRoot 'bin\Hostx64\x64\lib.exe'
	if (-not (Test-Path -LiteralPath $libExe))
	{
		throw "MSVC lib.exe not found under $msvcRoot"
	}

	# 1. 临时复制核心源码到模块目录（供 UBT 编译）
	$staged = @()
	foreach ($file in $coreFiles)
	{
		$dst = Join-Path $modulePrivate $file
		Copy-Item -LiteralPath (Join-Path $coreSrcDir $file) -Destination $dst -Force
		$staged += $dst
	}

	try
	{
		# 2. UBT -NoPCH 编译 Editor 目标（只编译本模块；链接失败不影响 obj 生成）
		$editorArgs = @(
			($ProjectName + 'Editor'), 'Win64', 'Development',
			"-Project=$uproject",
			'-Module=WebNativeBrowserCore',
			'-NoPCH', '-NoHotReloadFromIDE')
		Write-Host '  [Win64] Compiling WebNativeCoreUe.lib (-NoPCH, Editor target) ...'
		& $buildBat @editorArgs
		$ubtExit = $LASTEXITCODE
		Write-Host "         UBT exit: $ubtExit (link may fail; obj is what matters)"
		Assert-UbtSucceeded -ExitCode $ubtExit -Stage "$ProjectName/Win64 Development (WebNativeCoreUe)"

		# 3. 打包 Editor 库（obj 落在插件的 Intermediate；UE5.1 无 x64 层，UE5.2+ 有）。
		#    必须按引擎版本确定目录，不能用 -First 1 猜：历史遗留的无 x64 旧目录
		#    （由其他引擎版本编译，含错误的引擎 API 引用）会被递归遍历先命中，
		#    导致打包出的 .lib 混入不匹配的 obj，最终链接 DLL 时批量 LNK2019。
		$archSub = if ([version]$EngineVersion -ge [version]'5.2') { 'x64\' } else { '' }
		$editorObjDir = Join-Path $PluginRoot (
			"Intermediate\Build\Win64\$archSub" + 'UnrealEditor\Development\WebNativeBrowserCore')
		if (-not $editorObjDir)
		{
			throw 'Editor obj dir not found under Intermediate\Build\Win64'
		}
		$editorObjs = $coreFiles | ForEach-Object { Join-Path $editorObjDir ($_ + '.obj') }
		$missingEditor = @($editorObjs | Where-Object { -not (Test-Path -LiteralPath $_) })
		if ($missingEditor.Count -gt 0)
		{
			throw "Editor obj not generated: $($missingEditor -join ', ')"
		}
		& $libExe /nologo "/OUT:$libDir\WebNativeCoreUe.lib" @editorObjs
		if ($LASTEXITCODE -ne 0)
		{
			throw "WebNativeCoreUe.lib packaging failed (exit code $LASTEXITCODE)."
		}
		Write-Host "  [Win64] Built $libDir\WebNativeCoreUe.lib"
		Assert-ArchiveHasMarker -ArchivePath "$libDir\WebNativeCoreUe.lib" -Stage "$ProjectName/Win64 WebNativeCoreUe.lib"

		# 4. UBT -NoPCH 编译 Game 目标
		$gameArgs = @(
			$ProjectName, 'Win64', 'Development',
			"-Project=$uproject",
			'-Module=WebNativeBrowserCore',
			'-NoPCH', '-NoHotReloadFromIDE')
		Write-Host '  [Win64] Compiling WebNativeCoreUeGame.lib (-NoPCH, Game target) ...'
		& $buildBat @gameArgs
		$ubtExit = $LASTEXITCODE
		Write-Host "         UBT exit: $ubtExit (link may fail; obj is what matters)"
		Assert-UbtSucceeded -ExitCode $ubtExit -Stage "$ProjectName/Win64 Development (WebNativeCoreUeGame)"

		# 5. 打包 Game 库（obj 落在插件的 Intermediate；UE5.1 无 x64 层，UE5.2+ 有）
		$archSub = if ([version]$EngineVersion -ge [version]'5.2') { 'x64\' } else { '' }
		$gameObjDir = Join-Path $PluginRoot (
			"Intermediate\Build\Win64\$archSub" + 'UnrealGame\Development\WebNativeBrowserCore')
		if (-not $gameObjDir)
		{
			throw 'Game obj dir not found under Intermediate\Build\Win64'
		}
		$gameObjs = $coreFiles | ForEach-Object { Join-Path $gameObjDir ($_ + '.obj') }
		$missingGame = @($gameObjs | Where-Object { -not (Test-Path -LiteralPath $_) })
		if ($missingGame.Count -gt 0)
		{
			throw "Game obj not generated: $($missingGame -join ', ')"
		}
		& $libExe /nologo "/OUT:$libDir\WebNativeCoreUeGame.lib" @gameObjs
		if ($LASTEXITCODE -ne 0)
		{
			throw "WebNativeCoreUeGame.lib packaging failed (exit code $LASTEXITCODE)."
		}
		Write-Host "  [Win64] Built $libDir\WebNativeCoreUeGame.lib"
		Assert-ArchiveHasMarker -ArchivePath "$libDir\WebNativeCoreUeGame.lib" -Stage "$ProjectName/Win64 WebNativeCoreUeGame.lib"

		# 4b. UBT -NoPCH 编译 Game Shipping 目标（打包发布用；Shipping 下引擎
		#     不提供 ensure/check/LLM/Trace 辅助符号，Game 库必须用 Shipping
		#     配置重编，否则链接 Shipping exe 时批量 LNK2001）
		$gameShippingArgs = @(
			$ProjectName, 'Win64', 'Shipping',
			"-Project=$uproject",
			'-Module=WebNativeBrowserCore',
			'-NoPCH', '-NoHotReloadFromIDE')
		Write-Host '  [Win64] Compiling WebNativeCoreUeShipping.lib (-NoPCH, Game Shipping) ...'
		& $buildBat @gameShippingArgs
		$ubtExit = $LASTEXITCODE
		Write-Host "         UBT exit: $ubtExit (link may fail; obj is what matters)"
		Assert-UbtSucceeded -ExitCode $ubtExit -Stage "$ProjectName/Win64 Shipping (WebNativeCoreUeShipping)"

		# 5b. 打包 Game Shipping 库（obj 落在插件的 Intermediate；UE5.1 无 x64 层，UE5.2+ 有）
		$archSub = if ([version]$EngineVersion -ge [version]'5.2') { 'x64\' } else { '' }
		$gameShippingObjDir = Join-Path $PluginRoot (
			"Intermediate\Build\Win64\$archSub" + 'UnrealGame\Shipping\WebNativeBrowserCore')
		if (-not $gameShippingObjDir)
		{
			throw 'Game Shipping obj dir not found under Intermediate\Build\Win64'
		}
		$gameShippingObjs = $coreFiles | ForEach-Object { Join-Path $gameShippingObjDir ($_ + '.obj') }
		$missingGameShipping = @($gameShippingObjs | Where-Object { -not (Test-Path -LiteralPath $_) })
		if ($missingGameShipping.Count -gt 0)
		{
			throw "Game Shipping obj not generated: $($missingGameShipping -join ', ')"
		}
		& $libExe /nologo "/OUT:$libDir\WebNativeCoreUeShipping.lib" @gameShippingObjs
		if ($LASTEXITCODE -ne 0)
		{
			throw "WebNativeCoreUeShipping.lib packaging failed (exit code $LASTEXITCODE)."
		}
		Write-Host "  [Win64] Built $libDir\WebNativeCoreUeShipping.lib"
		Assert-ArchiveHasMarker -ArchivePath "$libDir\WebNativeCoreUeShipping.lib" -Stage "$ProjectName/Win64 WebNativeCoreUeShipping.lib" -Shipping
	}
	finally
	{
		# 6. 恢复模块目录：删除临时复制的核心源码（无论成败）
		foreach ($file in $staged)
		{
			Remove-Item -LiteralPath $file -Force -ErrorAction SilentlyContinue
		}
		Write-Host '  [Win64] Restored WebNativeBrowserCore/Private (core sources removed)'
	}
}

function Invoke-WebNativeCoreUeLinuxBuild
{
	param(
		[Parameter(Mandatory = $true)][string]$ProjectRoot,
		[Parameter(Mandatory = $true)][string]$PluginRoot,
		[Parameter(Mandatory = $true)][string]$EngineBase,
		[Parameter(Mandatory = $true)][string]$ProjectName,
		[Parameter(Mandatory = $true)][string]$EngineVersion,
		[Parameter(Mandatory = $true)][string[]]$Arches
	)

	# 构建 Linux UE 层闭源库（libWebNativeCoreUe.a Development / libWebNativeCoreUeShipping.a
	# Shipping）：临时把 core_src 的 4 个核心 cpp 复制回模块目录 → UBT -NoPCH 编译
	# Game 目标（Linux / LinuxArm64，Development + Shipping）→ llvm-ar 打包。
	# Shipping 下引擎不提供 LLM/Trace 辅助符号，必须用 Shipping 配置重编，否则链接
	# Shipping 目标报 ld.lld undefined symbol。Editor 库（libWebNativeCoreUeEditor.a）
	# 因本机引擎限制需特殊流程，保持手动构建（Build.cs 已回退到 Game 库兜底）。
	$coreSrcDir = Join-Path $PluginRoot 'Source\ThirdParty\WebNativeEngine\core_src'
	$modulePrivate = Join-Path $PluginRoot 'Source\WebNativeBrowserCore\Private'
	$libDir = Join-Path $PluginRoot 'Source\ThirdParty\WebNativeEngine\Linux'
	$uproject = Join-Path $ProjectRoot "$ProjectName.uproject"
	$buildBat = Join-Path $EngineBase 'Engine\Build\BatchFiles\Build.bat'
	$coreFiles = @(
		'SWebNativeBrowser.cpp',
		'WebNativeBrowserCoreModule.cpp',
		'WebNativeBrowserRHIHelper.cpp',
		'LicenseManager.cpp')

	if (-not (Test-Path -LiteralPath $buildBat -PathType Leaf))
	{
		throw "UE build script not found: $buildBat"
	}
	foreach ($file in $coreFiles)
	{
		if (-not (Test-Path -LiteralPath (Join-Path $coreSrcDir $file) -PathType Leaf))
		{
			throw "Closed-core source missing: $coreSrcDir\$file"
		}
	}

	$toolchainVersions = @{
		'5.1' = 20; '5.2' = 21; '5.3' = 22; '5.4' = 22
		'5.5' = 23; '5.6' = 25; '5.7' = 26; '5.8' = 26
		'5.9' = 26
	}
	$toolchainVersion = $toolchainVersions[$EngineVersion]
	if (-not $toolchainVersion)
	{
		throw "No Linux toolchain mapping for engine version $EngineVersion"
	}
	$toolchainBase = Get-ChildItem 'C:\UnrealToolchains' -Directory -ErrorAction SilentlyContinue |
		Where-Object { $_.Name -match "^v${toolchainVersion}_clang" } |
		Select-Object -First 1 -ExpandProperty FullName
	if (-not $toolchainBase)
	{
		throw "Linux toolchain v${toolchainVersion} not found under C:\UnrealToolchains (required for engine $EngineVersion)"
	}

	# 设置进程级 LINUX_MULTIARCH_ROOT（UBT 按此环境变量选工具链；
	# 不改用户/系统变量，finally 中恢复原值）
	$prevLinuxMultiarchRoot = $env:LINUX_MULTIARCH_ROOT
	$env:LINUX_MULTIARCH_ROOT = $toolchainBase

	# 1. 临时复制核心源码到模块目录（供 UBT 编译）
	$staged = @()
	foreach ($file in $coreFiles)
	{
		$dst = Join-Path $modulePrivate $file
		Copy-Item -LiteralPath (Join-Path $coreSrcDir $file) -Destination $dst -Force
		$staged += $dst
	}

	try
	{
		foreach ($arch in $Arches)
		{
			$ubtPlatform = if ($arch -eq 'x86_64') { 'Linux' } else { 'LinuxArm64' }
			$triple = if ($arch -eq 'x86_64')
			{
				'x86_64-unknown-linux-gnu'
			}
			else
			{
				'aarch64-unknown-linux-gnueabi'
			}
			$ar = Join-Path $toolchainBase "$triple\bin\llvm-ar.exe"
			if (-not (Test-Path -LiteralPath $ar))
			{
				throw "llvm-ar not found: $ar"
			}

			# 输出目录可能尚不存在（新机器/首次打包），先创建，否则 llvm-ar 无法写 .a
			$archLibDir = Join-Path $libDir $arch
			New-Item -ItemType Directory -Path $archLibDir -Force | Out-Null

			foreach ($config in @('Development', 'Shipping'))
			{
				$libName = if ($config -eq 'Shipping')
				{
					'libWebNativeCoreUeShipping.a'
				}
				else
				{
					'libWebNativeCoreUe.a'
				}
				$ubtArgs = @(
					$ProjectName, $ubtPlatform, $config,
					"-Project=$uproject",
					'-Module=WebNativeBrowserCore',
					'-NoPCH', '-NoHotReloadFromIDE')
				Write-Host "  [$arch/$config] Compiling UE-layer core (-NoPCH) ..."
				& $buildBat @ubtArgs
				$ubtExit = $LASTEXITCODE
				Write-Host "         UBT exit: $ubtExit (link may fail; obj is what matters)"
				Assert-UbtSucceeded -ExitCode $ubtExit -Stage "$ProjectName/$arch/$config"

				# 2. 定位 obj：<Plugin>\Intermediate\Build\<plat>\<arch>\UnrealGame\<config>\WebNativeBrowserCore。
				#    UE5.2+ 的输出带架构层（Linux\x64、LinuxArm64\arm64），UE5.1 无架构层
				#    （直接 <hash>\UnrealGame\...）。5.2+ 用确定性路径：递归 -First 1 会先命中
				#    历史遗留的旧 hash 目录（如 B4D820EA，由其他引擎版本编译），把旧 obj
				#    混入 .a 导致链接 undefined symbol；5.1 无法预知 hash，则取最新写入的目录
				#    （刚被 UBT 编译的 obj 目录 LastWriteTime 最新）。
				$archDir = if ($arch -eq 'x86_64') { 'x64' } else { 'arm64' }
				if ([version]$EngineVersion -ge [version]'5.2')
				{
					$objDir = Join-Path $PluginRoot (
						"Intermediate\Build\$ubtPlatform\$archDir\UnrealGame\$config\WebNativeBrowserCore")
				}
				else
				{
					$objDir = Get-ChildItem (
						Join-Path $PluginRoot "Intermediate\Build\$ubtPlatform") -Recurse -Directory `
						-ErrorAction SilentlyContinue |
						Where-Object {
							$_.FullName -match "\\UnrealGame\\$config\\WebNativeBrowserCore$"
						} |
						Sort-Object LastWriteTime -Descending |
						Select-Object -First 1 -ExpandProperty FullName
				}
				if (-not $objDir -or -not (Test-Path -LiteralPath $objDir -PathType Container))
				{
					throw "obj dir not found for [$arch/$config]"
				}
				$objs = $coreFiles | ForEach-Object { Join-Path $objDir ($_ + '.o') }
				$missing = @($objs | Where-Object { -not (Test-Path -LiteralPath $_) })
				if ($missing.Count -gt 0)
				{
					throw "obj not generated for [$arch/$config]: $($missing -join ', ')"
				}

				# 3. llvm-ar 打包
				$outLib = Join-Path $libDir "$arch\$libName"
				& $ar rcs $outLib @objs
				if ($LASTEXITCODE -ne 0)
				{
					throw "llvm-ar failed for $outLib (exit code $LASTEXITCODE)."
				}
				Write-Host "  [$arch/$config] Built $outLib"
				Assert-ArchiveHasMarker -ArchivePath $outLib -Stage "$ProjectName/$arch/$config $libName" -Shipping:($config -eq 'Shipping')
			}
		}
	}
	finally
	{
		# 4. 恢复模块目录（无论成败）
		foreach ($file in $staged)
		{
			Remove-Item -LiteralPath $file -Force -ErrorAction SilentlyContinue
		}
		Write-Host '  [Linux] Restored WebNativeBrowserCore/Private (core sources removed)'

		# 恢复进程级 LINUX_MULTIARCH_ROOT
		$env:LINUX_MULTIARCH_ROOT = $prevLinuxMultiarchRoot
	}
}

function Invoke-WebNativeCoreUeLinuxEditorBuild
{
	param(
		[Parameter(Mandatory = $true)][string]$ProjectRoot,
		[Parameter(Mandatory = $true)][string]$PluginRoot,
		[Parameter(Mandatory = $true)][string]$EngineBase,
		[Parameter(Mandatory = $true)][string]$ProjectName,
		[Parameter(Mandatory = $true)][string]$EngineVersion,
		[Parameter(Mandatory = $true)][string[]]$Arches
	)

	# Linux Editor 库（libWebNativeCoreUeEditor.a）：链接进 Linux 编辑器目标，
	# WITH_EDITOR 分支（机器码绑定文件生成、Slate 徽标）与 Game 库不同。
	# 本机引擎未把 Linux/LinuxArm64 声明为 Editor 平台，需临时修改
	# Engine\Config\BaseEngine.ini 的 [InstalledPlatforms] 追加 Editor 条目，
	# 并确保 UnrealEditor 生成头存在，之后 UBT -NoPCH 编译 Editor 目标再打包。
	# 修改引擎配置有风险：备份原文件，finally 必须还原并做 SHA256 校验。
	# 仅当 -BuildLinuxEditorLib 显式传入时调用；默认关闭避免每次打包动引擎。
	$coreSrcDir = Join-Path $PluginRoot 'Source\ThirdParty\WebNativeEngine\core_src'
	$modulePrivate = Join-Path $PluginRoot 'Source\WebNativeBrowserCore\Private'
	$libDir = Join-Path $PluginRoot 'Source\ThirdParty\WebNativeEngine\Linux'
	$uproject = Join-Path $ProjectRoot "$ProjectName.uproject"
	$buildBat = Join-Path $EngineBase 'Engine\Build\BatchFiles\Build.bat'
	$baseEngineIni = Join-Path $EngineBase 'Engine\Config\BaseEngine.ini'
	$winEditorInc = Join-Path $EngineBase 'Engine\Intermediate\Build\Win64\UnrealEditor\Inc'
	$coreFiles = @(
		'SWebNativeBrowser.cpp',
		'WebNativeBrowserCoreModule.cpp',
		'WebNativeBrowserRHIHelper.cpp',
		'LicenseManager.cpp')

	if (-not (Test-Path -LiteralPath $buildBat -PathType Leaf))
	{
		throw "UE build script not found: $buildBat"
	}
	if (-not (Test-Path -LiteralPath $baseEngineIni -PathType Leaf))
	{
		throw "BaseEngine.ini not found: $baseEngineIni"
	}
	foreach ($file in $coreFiles)
	{
		if (-not (Test-Path -LiteralPath (Join-Path $coreSrcDir $file) -PathType Leaf))
		{
			throw "Closed-core source missing: $coreSrcDir\$file"
		}
	}

	$toolchainVersions = @{
		'5.1' = 20; '5.2' = 21; '5.3' = 22; '5.4' = 22
		'5.5' = 23; '5.6' = 25; '5.7' = 26; '5.8' = 26
		'5.9' = 26
	}
	$toolchainVersion = $toolchainVersions[$EngineVersion]
	if (-not $toolchainVersion)
	{
		throw "No Linux toolchain mapping for engine version $EngineVersion"
	}
	$toolchainBase = Get-ChildItem 'C:\UnrealToolchains' -Directory -ErrorAction SilentlyContinue |
		Where-Object { $_.Name -match "^v${toolchainVersion}_clang" } |
		Select-Object -First 1 -ExpandProperty FullName
	if (-not $toolchainBase)
	{
		throw "Linux toolchain v${toolchainVersion} not found under C:\UnrealToolchains (required for engine $EngineVersion)"
	}

	# 设置进程级 LINUX_MULTIARCH_ROOT（UBT 按此环境变量选工具链；
	# 不改用户/系统变量，finally 中恢复原值）
	$prevLinuxMultiarchRoot = $env:LINUX_MULTIARCH_ROOT
	$env:LINUX_MULTIARCH_ROOT = $toolchainBase

	# 0. 编译 Linux Editor 目标时临时在 .uproject 禁用 TextureFormatOodle。
	#    Epic Launcher 安装的引擎只带 Win64 版 Oodle redist，而该插件 Build.cs
	#    会为 Linux/LinuxArm64 强制校验 Sdks\<ver>\redist\<Platform>\liboo2texlinux*.so
	#    （5.1~5.7 分别要求 4~10 个 SDK 版本），缺任意一个即抛 BuildException，
	#    导致 Linux Editor 目标无法实例化模块。禁用后 UBT 不再实例化该模块；
	#    finally 中按 SHA256 校验还原，不影响随后的打包与 Windows 构建。
	#    5.8 起引擎无此插件目录，跳过。
	$oodlerModuleDir = Join-Path $EngineBase 'Engine\Plugins\Developer\TextureFormatOodle'
	$uprojectBackup = $uproject + '.wnb_bak'
	$uprojectHashBefore = (Get-FileHash -LiteralPath $uproject -Algorithm SHA256).Hash
	$uprojectPatched = $false
	if (Test-Path -LiteralPath $oodlerModuleDir -PathType Container)
	{
		$uprojectLines = @(Get-Content -LiteralPath $uproject)
		if (-not ($uprojectLines -match 'TextureFormatOodle'))
		{
			$pluginsIdx = -1
			for ($i = 0; $i -lt $uprojectLines.Count; $i++)
			{
				if ($uprojectLines[$i] -match '"Plugins"\s*:\s*\[')
				{
					$pluginsIdx = $i
					break
				}
			}
			if ($pluginsIdx -ge 0)
			{
				Copy-Item -LiteralPath $uproject -Destination $uprojectBackup -Force
				$patchedLines = [System.Collections.Generic.List[string]]::new()
				for ($i = 0; $i -lt $uprojectLines.Count; $i++)
				{
					$patchedLines.Add($uprojectLines[$i])
					if ($i -eq $pluginsIdx)
					{
						$patchedLines.Add("`t`t{ `"Name`": `"TextureFormatOodle`", `"Enabled`": false },")
					}
				}
				[System.IO.File]::WriteAllLines($uproject, $patchedLines, [System.Text.Encoding]::UTF8)
				$uprojectPatched = $true
				Write-Host '  [Project] .uproject 已临时禁用 TextureFormatOodle'
			}
			else
			{
				Write-Host '  [Project] 警告：.uproject 无 Plugins 段，无法临时禁用 TextureFormatOodle'
			}
		}
	}

	# 1. 临时复制核心源码到模块目录（供 UBT 编译）
	$staged = @()
	foreach ($file in $coreFiles)
	{
		$dst = Join-Path $modulePrivate $file
		Copy-Item -LiteralPath (Join-Path $coreSrcDir $file) -Destination $dst -Force
		$staged += $dst
	}

	# 2. 备份并修改 BaseEngine.ini（追加 Linux/LinuxArm64 Editor 平台条目）
	$backupPath = $baseEngineIni + '.wnb_bak'
	$iniLines = @(Get-Content -LiteralPath $baseEngineIni)
	# UE5.2+ 的 InstalledPlatformConfigurations 必须带 Architecture 字段（5.1 没有），
	# 缺失时 UBT 会抛 "The Architecture name  is not a valid Architecture name"。
	$editorEntries = if ([version]$EngineVersion -ge [version]'5.2')
	{
		@(
			'+InstalledPlatformConfigurations=(PlatformName="Linux", Configuration="Development", PlatformType="Editor", Architecture="x64", bCanBeDisplayed=False)',
			'+InstalledPlatformConfigurations=(PlatformName="Linux", Configuration="DebugGame", PlatformType="Editor", Architecture="x64", bCanBeDisplayed=False)',
			'+InstalledPlatformConfigurations=(PlatformName="LinuxArm64", Configuration="Development", PlatformType="Editor", Architecture="arm64", bCanBeDisplayed=False)',
			'+InstalledPlatformConfigurations=(PlatformName="LinuxArm64", Configuration="DebugGame", PlatformType="Editor", Architecture="arm64", bCanBeDisplayed=False)')
	}
	else
	{
		@(
			'+InstalledPlatformConfigurations=(PlatformName="Linux", Configuration="Development", PlatformType="Editor", bCanBeDisplayed=False)',
			'+InstalledPlatformConfigurations=(PlatformName="Linux", Configuration="DebugGame", PlatformType="Editor", bCanBeDisplayed=False)',
			'+InstalledPlatformConfigurations=(PlatformName="LinuxArm64", Configuration="Development", PlatformType="Editor", bCanBeDisplayed=False)',
			'+InstalledPlatformConfigurations=(PlatformName="LinuxArm64", Configuration="DebugGame", PlatformType="Editor", bCanBeDisplayed=False)')
	}
	$needIniPatch = -not ($iniLines -match 'PlatformName="Linux", Configuration="Development", PlatformType="Editor"')
	if ($needIniPatch)
	{
		Copy-Item -LiteralPath $baseEngineIni -Destination $backupPath -Force
		$beforeHash = (Get-FileHash -LiteralPath $baseEngineIni -Algorithm SHA256).Hash
		$insertAt = -1
		for ($i = 0; $i -lt $iniLines.Count; $i++)
		{
			if ($iniLines[$i] -match '^\[InstalledPlatforms\]')
			{
				$insertAt = $i + 1
				break
			}
		}
		if ($insertAt -lt 0)
		{
			throw "Cannot find [InstalledPlatforms] section in BaseEngine.ini"
		}
		$newLines = [System.Collections.Generic.List[string]]::new()
		for ($i = 0; $i -lt $iniLines.Count; $i++)
		{
			$newLines.Add($iniLines[$i])
			if ($i -eq ($insertAt - 1))
			{
				foreach ($entry in $editorEntries) { $newLines.Add($entry) }
			}
		}
		[System.IO.File]::WriteAllLines($baseEngineIni, $newLines, [System.Text.Encoding]::UTF8)
		Write-Host '  [Engine] BaseEngine.ini 已临时添加 Linux/LinuxArm64 Editor 平台声明'
	}

	try
	{
		foreach ($arch in $Arches)
		{
			$ubtPlatform = if ($arch -eq 'x86_64') { 'Linux' } else { 'LinuxArm64' }
			$triple = if ($arch -eq 'x86_64')
			{
				'x86_64-unknown-linux-gnu'
			}
			else
			{
				'aarch64-unknown-linux-gnueabi'
			}
			$ar = Join-Path $toolchainBase "$triple\bin\llvm-ar.exe"
			if (-not (Test-Path -LiteralPath $ar))
			{
				throw "llvm-ar not found: $ar"
			}

			# 输出目录可能尚不存在（新机器/首次打包），先创建，否则 llvm-ar 无法写 .a
			New-Item -ItemType Directory -Path (Join-Path $libDir $arch) -Force | Out-Null

			# 3. 确保 UnrealEditor 生成头存在（缺失时从 Win64 复制）。
			#    UE5.2+ 引擎的 Linux 输出带架构层（Linux\x64\UnrealEditor\Inc），
			#    UE5.1 无架构层；5.2+ 用确定性路径，5.1 取最新写入目录。
			$archDir = if ($arch -eq 'x86_64') { 'x64' } else { 'arm64' }
			if ([version]$EngineVersion -ge [version]'5.2')
			{
				$editorInc = Join-Path $EngineBase (
					"Engine\Intermediate\Build\$ubtPlatform\$archDir\UnrealEditor\Inc")
				$hashDir = Join-Path $EngineBase (
					"Engine\Intermediate\Build\$ubtPlatform\$archDir")
			}
			else
			{
				$editorInc = Get-ChildItem (
					Join-Path $EngineBase "Engine\Intermediate\Build\$ubtPlatform") -Directory -Recurse `
					-ErrorAction SilentlyContinue |
					Where-Object { $_.FullName -match "\\UnrealEditor\\Inc$" } |
					Sort-Object LastWriteTime -Descending |
					Select-Object -First 1 -ExpandProperty FullName
				$hashDir = $null
			}
			# 5.2+ 的 $editorInc 是确定性路径字符串（恒非空），必须用 Test-Path 判断
			# 目录是否存在；5.1 是 Get-ChildItem 结果（缺失时为 $null）。
			$needEditorInc = if ($editorInc) { -not (Test-Path -LiteralPath $editorInc -PathType Container) } else { $true }
			if ($needEditorInc)
			{
				if (-not (Test-Path -LiteralPath $winEditorInc -PathType Container))
				{
					throw "Win64 UnrealEditor Inc not found: $winEditorInc"
				}
				if (-not $hashDir)
				{
					$hashDir = Get-ChildItem (
						Join-Path $EngineBase "Engine\Intermediate\Build\$ubtPlatform") -Directory `
						-ErrorAction SilentlyContinue |
						Sort-Object LastWriteTime -Descending |
						Select-Object -First 1 -ExpandProperty FullName
				}
				if (-not $hashDir)
				{
					$hashDir = Join-Path $EngineBase "Engine\Intermediate\Build\$ubtPlatform"
					New-Item -ItemType Directory -Path $hashDir -Force | Out-Null
				}
				$editorInc = Join-Path $hashDir 'UnrealEditor\Inc'
				robocopy $winEditorInc $editorInc /MIR /NFL /NDL /NJH /NP /R:1 /W:1 | Out-Null
				Write-Host "  [Engine] UnrealEditor Inc 已复制到 $ubtPlatform"
			}

			# 4. UBT -NoPCH 编译 Editor 目标（链接必然失败，只需 obj）
			$ubtArgs = @(
				($ProjectName + 'Editor'), $ubtPlatform, 'Development',
				"-Project=$uproject",
				'-Module=WebNativeBrowserCore',
				'-NoPCH', '-NoHotReloadFromIDE')
			Write-Host "  [$arch/Editor] Compiling UE-layer core (-NoPCH) ..."
			& $buildBat @ubtArgs
			$ubtExit = $LASTEXITCODE
			Write-Host "         UBT exit: $ubtExit (link may fail; obj is what matters)"
			Assert-UbtSucceeded -ExitCode $ubtExit -Stage "$ProjectName/$arch/Editor" -AllowLinkFailure

			# 5. 定位 obj：<Plugin>\Intermediate\Build\<plat>\<arch>\UnrealEditor\Development\WebNativeBrowserCore。
			#    UE5.2+ 带架构层（Linux\x64、LinuxArm64\arm64），UE5.1 无架构层（<hash>\...）；
			#    5.2+ 用确定性路径避免递归 -First 1 命中旧 hash 目录，5.1 取最新写入目录。
			$archDir = if ($arch -eq 'x86_64') { 'x64' } else { 'arm64' }
			if ([version]$EngineVersion -ge [version]'5.2')
			{
				$objDir = Join-Path $PluginRoot (
					"Intermediate\Build\$ubtPlatform\$archDir\UnrealEditor\Development\WebNativeBrowserCore")
			}
			else
			{
				$objDir = Get-ChildItem (
					Join-Path $PluginRoot "Intermediate\Build\$ubtPlatform") -Recurse -Directory `
					-ErrorAction SilentlyContinue |
					Where-Object {
						$_.FullName -match "\\UnrealEditor\\Development\\WebNativeBrowserCore$"
					} |
					Sort-Object LastWriteTime -Descending |
					Select-Object -First 1 -ExpandProperty FullName
			}
			if (-not $objDir -or -not (Test-Path -LiteralPath $objDir -PathType Container))
			{
				throw "obj dir not found for [$arch/Editor]"
			}
			$objs = $coreFiles | ForEach-Object { Join-Path $objDir ($_ + '.o') }
			$missing = @($objs | Where-Object { -not (Test-Path -LiteralPath $_) })
			if ($missing.Count -gt 0)
			{
				throw "obj not generated for [$arch/Editor]: $($missing -join ', ')"
			}

			# 6. llvm-ar 打包
			$outLib = Join-Path $libDir "$arch\libWebNativeCoreUeEditor.a"
			& $ar rcs $outLib @objs
			if ($LASTEXITCODE -ne 0)
			{
				throw "llvm-ar failed for $outLib (exit code $LASTEXITCODE)."
			}
			Write-Host "  [$arch/Editor] Built $outLib"
			Assert-ArchiveHasMarker -ArchivePath $outLib -Stage "$ProjectName/$arch/Editor libWebNativeCoreUeEditor.a"
		}
	}
	finally
	{
		# 7. 恢复 .uproject（移除 TextureFormatOodle 临时禁用条目）
		if ($uprojectPatched -and (Test-Path -LiteralPath $uprojectBackup))
		{
			Copy-Item -LiteralPath $uprojectBackup -Destination $uproject -Force
			Remove-Item -LiteralPath $uprojectBackup -Force
			$uprojectHashAfter = (Get-FileHash -LiteralPath $uproject -Algorithm SHA256).Hash
			if ($uprojectHashAfter -ne $uprojectHashBefore)
			{
				throw ".uproject 还原校验失败！SHA256 不一致"
			}
			Write-Host '  [Project] .uproject 已还原（SHA256 校验通过）'
		}

		# 7.1 恢复模块目录
		foreach ($file in $staged)
		{
			Remove-Item -LiteralPath $file -Force -ErrorAction SilentlyContinue
		}
		Write-Host '  [Linux/Editor] Restored WebNativeBrowserCore/Private (core sources removed)'

		# 恢复进程级 LINUX_MULTIARCH_ROOT
		$env:LINUX_MULTIARCH_ROOT = $prevLinuxMultiarchRoot

		# 8. 还原 BaseEngine.ini 并校验
		if ($needIniPatch -and (Test-Path -LiteralPath $backupPath))
		{
			Copy-Item -LiteralPath $backupPath -Destination $baseEngineIni -Force
			Remove-Item -LiteralPath $backupPath -Force
			$afterHash = (Get-FileHash -LiteralPath $baseEngineIni -Algorithm SHA256).Hash
			if ($afterHash -ne $beforeHash)
			{
				throw "BaseEngine.ini 还原校验失败！SHA256 不一致"
			}
			Write-Host '  [Engine] BaseEngine.ini 已还原（SHA256 校验通过）'
		}
	}
}

function Invoke-WebNativeEngineLinuxBuild
{
	param(
		[Parameter(Mandatory = $true)][string]$PluginRoot,
		[Parameter(Mandatory = $true)][string[]]$Arches,
		[Parameter(Mandatory = $true)][string]$EngineBase,
		[Parameter(Mandatory = $true)][string]$EngineVersion
	)

	$engineRoot = Join-Path $PluginRoot 'Source\ThirdParty\WebNativeEngine'
	$srcDir = Join-Path $engineRoot 'src'
	$incDir = Join-Path $engineRoot 'include'
	$cefBase = Join-Path $PluginRoot 'Source\ThirdParty\CEF\Linux'

	# UE version -> bundled clang toolchain version (matches C:\UnrealToolchains).
	$toolchainVersions = @{
		'5.1' = 20; '5.2' = 21; '5.3' = 22; '5.4' = 22
		'5.5' = 23; '5.6' = 25; '5.7' = 26; '5.8' = 26
		'5.9' = 26
	}
	$toolchainVersion = $toolchainVersions[$EngineVersion]
	if (-not $toolchainVersion)
	{
		throw "No Linux toolchain mapping for engine version $EngineVersion"
	}
	$toolchainBase = Get-ChildItem 'C:\UnrealToolchains' -Directory -ErrorAction SilentlyContinue |
		Where-Object { $_.Name -match "^v${toolchainVersion}_clang" } |
		Select-Object -First 1 -ExpandProperty FullName
	if (-not $toolchainBase)
	{
		throw "Linux toolchain v${toolchainVersion} not found under C:\UnrealToolchains (required for engine $EngineVersion)"
	}

	# 设置进程级 LINUX_MULTIARCH_ROOT（UBT 按此环境变量选工具链；
	# 不改用户/系统变量，finally 中恢复原值）
	$prevLinuxMultiarchRoot = $env:LINUX_MULTIARCH_ROOT
	$env:LINUX_MULTIARCH_ROOT = $toolchainBase

	$coreSrcs = @('wnb_license.cpp', 'wnb_platform.cpp', 'wnb_browser.cpp')
	$cefSrcs = @('wnb_engine_cef.cpp', 'wnb_renderer.cpp')

	foreach ($arch in $Arches)
	{
		$triple = if ($arch -eq 'x86_64')
		{
			'x86_64-unknown-linux-gnu'
		}
		else
		{
			'aarch64-unknown-linux-gnueabi'
		}
		$outDir = Join-Path $engineRoot "Linux\$arch"
		$cefInc = Join-Path $cefBase $arch
		$clang = Join-Path $toolchainBase "$triple\bin\clang++.exe"
		$ar = Join-Path $toolchainBase "$triple\bin\llvm-ar.exe"
		New-Item -ItemType Directory -Path $outDir -Force | Out-Null

		# libc++ headers: prefer the target engine's bundled Unix/LibCxx,
		# otherwise fall back to the bundled libc++ shipped inside the toolchain
		# itself (UE 5.7/5.8 do not ship Engine/Source/ThirdParty/Unix/LibCxx,
		# but their clang SDK carries a complete libc++ under include\c++\v1).
		# Paths containing spaces are fine: PowerShell passes each array element
		# as a single argv to clang, so no junction is needed.
		$libcxxEngine = Join-Path $EngineBase 'Engine\Source\ThirdParty\Unix\LibCxx\include\c++\v1'
		$libcxxToolchain = Join-Path $toolchainBase "$triple\include\c++\v1"
		if (Test-Path -LiteralPath $libcxxEngine -PathType Container)
		{
			$libcxxInc = $libcxxEngine
		}
		elseif (Test-Path -LiteralPath $libcxxToolchain -PathType Container)
		{
			$libcxxInc = $libcxxToolchain
		}
		else
		{
			throw "No libc++ headers found for [$arch] (checked engine LibCxx and toolchain bundled libc++)"
		}

		$hasCef = Test-Path -LiteralPath (Join-Path $cefInc 'include\cef_version.h') -PathType Leaf
		$allSrcs = @($coreSrcs) + @($cefSrcs)
		$srcPaths = $allSrcs | ForEach-Object { Join-Path $srcDir $_ }

		Write-Host "  [$arch] Compiling libWebNativeEngine.a ..."
		$commonArgs = @(
			'-c', '-O2', '-fPIC', '-std=c++17',
			'-Wno-unused-parameter', '-Wno-deprecated-declarations',
			'-nostdinc++',
			"--target=$triple",
			"--sysroot=$toolchainBase\$triple",
			"-I$libcxxInc",
			"-I$incDir",
			"-I$srcDir")
		if ($hasCef)
		{
			$commonArgs += "-I$cefInc"
		}
		$commonArgs += $srcPaths

		Push-Location $outDir
		try
		{
			& $clang @commonArgs
			if ($LASTEXITCODE -ne 0)
			{
				throw "[$arch] compile failed (exit code $LASTEXITCODE)."
			}

			$objects = $allSrcs | ForEach-Object {
				Join-Path $outDir ($_.Replace('.cpp', '.o'))
			}
			& $ar rcs (Join-Path $outDir 'libWebNativeEngine.a') @objects
			if ($LASTEXITCODE -ne 0)
			{
				throw "[$arch] llvm-ar failed (exit code $LASTEXITCODE)."
			}
		}
		finally
		{
			Pop-Location
			Remove-Item -Path (Join-Path $outDir '*.o') -Force -ErrorAction SilentlyContinue
		}
		Write-Host "  [$arch] Built $outDir\libWebNativeEngine.a"
	}
}

# ------------------------------------------------------------
#  Resolve root paths
# ------------------------------------------------------------
$scriptDir = Get-NormalizedPath (Split-Path -Parent $MyInvocation.MyCommand.Path)
if ([string]::IsNullOrWhiteSpace($RepositoryRoot))
{
	$RepositoryRoot = Get-NormalizedPath (Split-Path -Parent (Split-Path -Parent $scriptDir))
}
if ([string]::IsNullOrWhiteSpace($OutputRoot))
{
	$OutputRoot = Join-Path $RepositoryRoot 'FabV2Release'
}

$repositoryRootPath = Get-NormalizedPath $RepositoryRoot
$outputRootPath = Get-NormalizedPath $OutputRoot
$engineBaseDirectories = @($EngineBaseDirectory | ForEach-Object { Get-NormalizedPath $_ })
New-Item -ItemType Directory -Path $outputRootPath -Force | Out-Null

# 保存启动时的原始 PATH，供各库编译函数导入 vcvars 前恢复（避免多版本累积）
$script:OriginalPath = $env:PATH

$versions = @(ConvertTo-VersionList -Value $Version)
$platforms = @(ConvertTo-PlatformList -Value $Platform)
$isAllVersions = $versions.Count -gt 1

Write-Host ''
Write-Host '============================================================'
Write-Host ' WebNativeBrowser Fab V2 (Closed Static-Library) Package'
Write-Host '============================================================'
Write-Host " Repository  : $repositoryRootPath"
Write-Host " Output      : $outputRootPath"
Write-Host " Platforms   : $($platforms -join ', ')"
Write-Host " Versions    : $($versions -join ', ')"
Write-Host '============================================================'
Write-Host ''

$skippedVersions = [System.Collections.Generic.List[object]]::new()
$results = [System.Collections.Generic.List[object]]::new()

foreach ($engineVersion in $versions)
{
	$minor = $engineVersion.Replace('.', '')
	$projectName = "UE${minor}_WebNative"
	$sourcePlugin = Join-Path $repositoryRootPath (
		"$projectName\Plugins\WebNativeBrowser")
	$descriptorPath = Join-Path $sourcePlugin 'WebNativeBrowser.uplugin'
	$finalVersionDirectory = Join-Path $outputRootPath "UE$engineVersion"

	Write-Host "[UE $engineVersion] Checking $sourcePlugin ..."

	if (-not (Test-Path -LiteralPath $descriptorPath -PathType Leaf))
	{
		$reason = "Source plugin not found: $sourcePlugin"
		if ($isAllVersions)
		{
			$skippedVersions.Add([pscustomobject]@{
				Version = $engineVersion
				Reason = $reason
			})
			Write-Host "   Skipped - $reason"
			continue
		}
		throw $reason
	}

	# 解析该版本的引擎根目录（多候选目录自动探测，找不到则跳过该版本）
	try
	{
		$engineRoot = Get-EngineRoot `
			-EngineVersion $engineVersion `
			-EngineBaseDirectories $engineBaseDirectories
	}
	catch
	{
		$reason = $_.Exception.Message
		if ($isAllVersions)
		{
			$skippedVersions.Add([pscustomobject]@{
				Version = $engineVersion
				Reason = $reason
			})
			Write-Host "   Skipped - $reason"
			continue
		}
		throw
	}

	# 每次打包前默认重新编译 WebNativeEngine 闭源库（源有改动时保证
	# 打包用的是最新代码）。按目标平台编译 Win64 .lib / Linux .a。
	Write-Host "[UE $engineVersion] Building closed libraries ..."
	$needWin64 = $platforms -contains 'Win64'
	$linuxArches = @()
	if ($platforms -contains 'Linux') { $linuxArches += 'x86_64' }
	if ($platforms -contains 'LinuxArm64') { $linuxArches += 'arm64' }
	if ($needWin64)
	{
		Invoke-WebNativeCoreUeWindowsBuild `
			-ProjectRoot (Join-Path $repositoryRootPath $projectName) `
			-PluginRoot $sourcePlugin `
			-EngineBase $engineRoot `
			-ProjectName $projectName `
			-EngineVersion $engineVersion
		Invoke-WebNativeEngineWin64Build `
			-PluginRoot $sourcePlugin `
			-EngineVersion $engineVersion
	}
	if ($linuxArches.Count -gt 0)
	{
		Invoke-WebNativeCoreUeLinuxBuild `
			-ProjectRoot (Join-Path $repositoryRootPath $projectName) `
			-PluginRoot $sourcePlugin `
			-EngineBase $engineRoot `
			-ProjectName $projectName `
			-EngineVersion $engineVersion `
			-Arches $linuxArches
		if ($BuildLinuxEditorLib)
		{
			Invoke-WebNativeCoreUeLinuxEditorBuild `
				-ProjectRoot (Join-Path $repositoryRootPath $projectName) `
				-PluginRoot $sourcePlugin `
				-EngineBase $engineRoot `
				-ProjectName $projectName `
				-EngineVersion $engineVersion `
				-Arches $linuxArches
		}
		Invoke-WebNativeEngineLinuxBuild -PluginRoot $sourcePlugin -Arches $linuxArches -EngineBase $engineRoot -EngineVersion $engineVersion
	}

	# 重编译完成后校验闭源库是否齐全（缺失则跳过/报错）
	$librariesOk = $null
	$libraryReason = $null
	$librariesOk, $libraryReason = Test-PlatformLibraries `
		-PluginPath $sourcePlugin `
		-Platforms $platforms
	if (-not $librariesOk)
	{
		if ($isAllVersions)
		{
			$skippedVersions.Add([pscustomobject]@{
				Version = $engineVersion
				Reason = $libraryReason
			})
			Write-Host "   Skipped - $libraryReason"
			continue
		}
		throw $libraryReason
	}

	$stagingRoot = Join-Path $outputRootPath (
		".staging-$([System.Guid]::NewGuid().ToString('N'))")
	$stagedPlugin = Join-Path $stagingRoot 'WebNativeBrowser'

	try
	{
		New-Item -ItemType Directory -Path $stagedPlugin -Force | Out-Null
		Write-Host "[UE $engineVersion] Copying plugin (excluding dev/build artifacts) ..."
		Invoke-Robocopy `
			-Source $sourcePlugin `
			-Destination $stagedPlugin

		# Defense in depth: drop any dev/build leftovers that robocopy
		# exclusions may have missed.
		@('Binaries', 'Intermediate', 'Saved', '.vs', 'Content\webnative\Licenses') | ForEach-Object {
			Remove-DirectoryTree -Path (Join-Path $stagedPlugin $_)
		}
		# 加强：递归删除插件内任意位置的 Licenses 目录（授权/密钥绝不进交付包）
		Get-ChildItem -LiteralPath $stagedPlugin -Recurse -Directory -Filter 'Licenses' -ErrorAction SilentlyContinue |
			ForEach-Object { Remove-DirectoryTree -Path $_.FullName }
		Get-ChildItem -LiteralPath $stagedPlugin -Recurse -File -Filter 'test_wnb.*' |
			Remove-Item -Force -ErrorAction SilentlyContinue
		Get-ChildItem -LiteralPath $stagedPlugin -Recurse -File -Filter '*.bak' |
			Remove-Item -Force -ErrorAction SilentlyContinue
		# 构建环境元数据不进交付包（含构建机机器码，客户侧运行时自行生成）
		Get-ChildItem -LiteralPath $stagedPlugin -Recurse -File -Filter 'webnative_bridge.dat' |
			Remove-Item -Force -ErrorAction SilentlyContinue
		Get-ChildItem -LiteralPath $stagedPlugin -Recurse -File -Filter '*.pdb' |
			Remove-Item -Force -ErrorAction SilentlyContinue
		Get-ChildItem -LiteralPath $stagedPlugin -Recurse -File -Filter '.gitignore' |
			Remove-Item -Force -ErrorAction SilentlyContinue

		Write-Host "[UE $engineVersion] Pruning unselected platform payloads ..."
		Remove-UnselectedPlatforms `
			-PackageRoot $stagedPlugin `
			-Platforms $platforms
		Remove-EmptyDirectories -Root $stagedPlugin

		Write-Host "[UE $engineVersion] Finalizing uplugin ..."
		Set-InstalledDescriptor `
			-DescriptorPath (Join-Path $stagedPlugin 'WebNativeBrowser.uplugin') `
			-EngineVersion $engineVersion `
			-TargetPlatforms $platforms

		$manifest = [ordered]@{
			Product = 'WebNativeBrowser'
			EngineVersion = $engineVersion
			Platforms = $platforms
			EngineRoot = $engineRoot
			SourcePlugin = $sourcePlugin
			GeneratedAt = [System.DateTimeOffset]::Now.ToString('o')
			Installed = $true
			ClosedCore = $true
		}
		$manifestPath = Join-Path $stagingRoot 'BuildManifest.json'
		[System.IO.File]::WriteAllText(
			$manifestPath,
			($manifest | ConvertTo-Json -Depth 10) +
				[System.Environment]::NewLine,
			[System.Text.UTF8Encoding]::new($false))

		$zipName = "WebNativeBrowser-UE$engineVersion.zip"
		$zipStaging = Join-Path $outputRootPath (
			".zip-$([System.Guid]::NewGuid().ToString('N')).zip")
		Write-Host "[UE $engineVersion] Creating ZIP ..."
		# BuildManifest.json 是本地打包记录（含本机路径、Installed 等），
		# 不得随 Fab 分发的 zip 流出。打包前临时移出 stagingRoot，
		# zip 生成后再移回（随后随目录 Move 到最终输出目录保留）。
		$manifestTemp = Join-Path $outputRootPath (
			".manifest-$([System.Guid]::NewGuid().ToString('N')).json")
		Move-Item -LiteralPath $manifestPath -Destination $manifestTemp
		try
		{
			New-PackageZip `
				-SourceDirectory $stagingRoot `
				-ZipPath $zipStaging
		}
		finally
		{
			Move-Item -LiteralPath $manifestTemp -Destination $manifestPath -Force
		}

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
			-LiteralPath $stagingRoot `
			-Destination $finalVersionDirectory

		$finalZip = Join-Path $finalVersionDirectory $zipName
		Move-Item -LiteralPath $zipStaging -Destination $finalZip
		$zipHash = (Get-FileHash -LiteralPath $finalZip -Algorithm SHA256).Hash
		[System.IO.File]::WriteAllText(
			$finalZip + '.sha256',
			$zipHash + '  ' + $zipName +
				[System.Environment]::NewLine,
			[System.Text.UTF8Encoding]::new($false))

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
		if (Test-Path -LiteralPath $stagingRoot)
		{
			Remove-DirectoryTree -Path $stagingRoot
		}
		if (Test-Path -LiteralPath $zipStaging)
		{
			Remove-Item -LiteralPath $zipStaging -Force
		}
	}
}

# ------------------------------------------------------------
#  Optional: sync to the UE_WebNative test project plugin
# ------------------------------------------------------------
if ($ToTest)
{
	$testPlugin = Join-Path $repositoryRootPath 'UE_WebNative\Plugins\WebNativeBrowser'
	if (Test-Path -LiteralPath $testPlugin)
	{
		$firstSource = Join-Path $repositoryRootPath (
			"UE$($versions[0].Replace('.', ''))_WebNative\Plugins\WebNativeBrowser")
		if (Test-Path -LiteralPath $firstSource)
		{
			Write-Host ''
			Write-Host 'Syncing plugin to UE_WebNative test project ...'
			Remove-DirectoryTree -Path $testPlugin
			Invoke-Robocopy -Source $firstSource -Destination $testPlugin
			@('Binaries', 'Intermediate', 'Saved', '.vs') | ForEach-Object {
				Remove-DirectoryTree -Path (Join-Path $testPlugin $_)
			}
			Write-Host 'Done.'
		}
	}
	else
	{
		Write-Warning "Test project plugin not found, skipped: $testPlugin"
	}
}

$summary = [ordered]@{
	Product = 'WebNativeBrowser'
	GeneratedAt = [System.DateTimeOffset]::Now.ToString('o')
	RequestedVersion = $Version
	RequestedPlatform = $Platform
	SourcePlugin = (Join-Path $repositoryRootPath (
		"UE$($versions[0].Replace('.', ''))_WebNative\Plugins\WebNativeBrowser"))
	EngineBaseDirectories = $engineBaseDirectories -join '; '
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
