[CmdletBinding()]
param(
	[string]$EngineRoot = 'C:\Program Files\Epic Games\UE_5.1',
	[string]$PluginRoot = '',
	[string]$OutputDirectory = '',
	[switch]$Force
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

$repositoryRoot = Get-NormalizedPath (Split-Path -Parent (Split-Path -Parent $PSScriptRoot))
$allowedOutputRoot = Get-NormalizedPath (
	Join-Path $repositoryRoot 'UE51_WebNative\Release\Fab\UE5.1')

if ([string]::IsNullOrWhiteSpace($PluginRoot))
{
	$PluginRoot = Join-Path $repositoryRoot 'UE51_WebNative\Plugins\WebNativeBrowser'
}
if ([string]::IsNullOrWhiteSpace($OutputDirectory))
{
	$OutputDirectory = Join-Path $allowedOutputRoot 'WebNativeBrowser-UE5.1-Win64-Closed'
}

$engineRootPath = Get-NormalizedPath $EngineRoot
$pluginRootPath = Get-NormalizedPath $PluginRoot
$outputPath = Get-NormalizedPath $OutputDirectory
$uatPath = Join-Path $engineRootPath 'Engine\Build\BatchFiles\RunUAT.bat'
$pluginDescriptor = Join-Path $pluginRootPath 'WebNativeBrowser.uplugin'

if (-not (Test-Path -LiteralPath $uatPath -PathType Leaf))
{
	throw "UE5.1 RunUAT.bat was not found: $uatPath"
}
if (-not (Test-Path -LiteralPath $pluginDescriptor -PathType Leaf))
{
	throw "WebNativeBrowser.uplugin was not found: $pluginDescriptor"
}
if (-not (Test-IsChildPath -Candidate $outputPath -Parent $allowedOutputRoot))
{
	throw "For safety, OutputDirectory must be a child of: $allowedOutputRoot"
}

New-Item -ItemType Directory -Path $allowedOutputRoot -Force | Out-Null

if (Test-Path -LiteralPath $outputPath)
{
	if (-not $Force)
	{
		throw "Output already exists. Choose another path or pass -Force: $outputPath"
	}

	Remove-Item -LiteralPath $outputPath -Recurse -Force
}

$workingPath = Join-Path $allowedOutputRoot (
	'.build-' + [System.Guid]::NewGuid().ToString('N'))

try
{
	Write-Host 'Building the full UE5.1 Win64 plugin package...'
	& $uatPath BuildPlugin `
		"-Plugin=$pluginDescriptor" `
		"-Package=$workingPath" `
		-TargetPlatforms=Win64 `
		-Rocket
	if ($LASTEXITCODE -ne 0)
	{
		throw "RunUAT BuildPlugin failed with exit code $LASTEXITCODE."
	}

	$coreBuildRules = Join-Path $workingPath (
		'Source\WebNativeBrowserCore\WebNativeBrowserCore.Build.cs')
	$corePrivate = Join-Path $workingPath 'Source\WebNativeBrowserCore\Private'
	$helperSource = Join-Path $workingPath 'Source\WebNativeBrowserHelper'
	$coreEditorDll = Join-Path $workingPath (
		'Binaries\Win64\UnrealEditor-WebNativeBrowserCore.dll')
	$coreDevelopmentManifest = Join-Path $workingPath (
		'Intermediate\Build\Win64\UnrealGame\Development\WebNativeBrowserCore\WebNativeBrowserCore.precompiled')
	$coreShippingManifest = Join-Path $workingPath (
		'Intermediate\Build\Win64\UnrealGame\Shipping\WebNativeBrowserCore\WebNativeBrowserCore.precompiled')

	foreach ($requiredFile in @(
		$coreBuildRules,
		$coreEditorDll,
		$coreDevelopmentManifest,
		$coreShippingManifest))
	{
		if (-not (Test-Path -LiteralPath $requiredFile -PathType Leaf))
		{
			throw "Required precompiled artifact is missing: $requiredFile"
		}
	}

	Write-Host 'Creating the closed-source distribution layout...'

	$buildRulesText = [System.IO.File]::ReadAllText($coreBuildRules)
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
		if ($buildRulesText -notmatch '\bbUsePrecompiled\s*=\s*true\s*;')
		{
			throw 'Could not add bUsePrecompiled to WebNativeBrowserCore.Build.cs.'
		}
		[System.IO.File]::WriteAllText(
			$coreBuildRules,
			$buildRulesText,
			[System.Text.UTF8Encoding]::new($false))
	}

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
		Remove-Item -LiteralPath $corePrivate -Recurse -Force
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
		"#include `"IWebNativeBrowserCore.h`"`r`n`r`n// The implementation is supplied by the precompiled WebNativeBrowserCore module.`r`n",
		[System.Text.UTF8Encoding]::new($false))

	if (Test-Path -LiteralPath $helperSource)
	{
		Remove-Item -LiteralPath $helperSource -Recurse -Force
	}

	Get-ChildItem -LiteralPath $workingPath -Recurse -File -Filter '*.pdb' |
		Remove-Item -Force

	$developmentLicense = Join-Path $workingPath (
		'Content\webnative\Licenses\RUI_11093_license.license')
	if (Test-Path -LiteralPath $developmentLicense)
	{
		Remove-Item -LiteralPath $developmentLicense -Force
	}

	$descriptorPath = Join-Path $workingPath 'WebNativeBrowser.uplugin'
	$descriptor = Get-Content -LiteralPath $descriptorPath -Raw |
		ConvertFrom-Json
	$descriptor.Installed = $true
	$descriptor | ConvertTo-Json -Depth 20 |
		Set-Content -LiteralPath $descriptorPath -Encoding UTF8

	$allowedPrivateFiles = @(
		'WebNativeBrowserCorePrecompiled.cpp',
		'WebNativeJsonLibrary.cpp')
	$privateImplementationFiles = @(
		Get-ChildItem -LiteralPath $corePrivate -File |
			Where-Object { $_.Name -notin $allowedPrivateFiles })
	if ($privateImplementationFiles.Count -ne 0)
	{
		throw 'The Core Private directory contains unexpected source files.'
	}
	if (Test-Path -LiteralPath $helperSource)
	{
		throw 'The Helper implementation source was not removed.'
	}
	if (Get-ChildItem -LiteralPath $workingPath -Recurse -File -Filter '*.pdb')
	{
		throw 'One or more PDB files remain in the closed package.'
	}
	if (Test-Path -LiteralPath $developmentLicense)
	{
		throw 'The development license remains in the closed package.'
	}

	Move-Item -LiteralPath $workingPath -Destination $outputPath
	Write-Host "Closed UE5.1 Win64 package created: $outputPath"
	Write-Host 'Do not run BuildPlugin on this closed output. Validate it by installing it into a customer project.'
}
finally
{
	if (Test-Path -LiteralPath $workingPath)
	{
		Remove-Item -LiteralPath $workingPath -Recurse -Force
	}
}
