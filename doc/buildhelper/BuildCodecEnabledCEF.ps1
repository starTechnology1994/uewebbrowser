param(
	[string]$DownloadDir = "E:\cefcb",
	[string]$Branch = "7559",
	[string]$DepotToolsDir = "",
	[string]$PythonExe = "",
	[string]$OutConfigs = "Release_GN_x64",
	[string]$BuildTarget = "libcef_wn",
	[int]$NinjaJobs = 8,
	[int]$RetryCount = 3,
	[switch]$ForceBuild,
	[switch]$GenerateVsProjects,
	[switch]$WithChromiumHistory,
	[switch]$ClientDistrib,
	[switch]$InstallToPlugin
)

$ErrorActionPreference = "Stop"

$ProjectRoot = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $PSScriptRoot)))
if ([string]::IsNullOrWhiteSpace($DepotToolsDir)) {
	$DepotToolsDir = Join-Path $DownloadDir "depot_tools"
}

if ([string]::IsNullOrWhiteSpace($PythonExe)) {
	$BundledPython = Join-Path $DownloadDir "python311\python.exe"
	if (Test-Path $BundledPython) {
		$PythonExe = $BundledPython
	} else {
		$PythonExe = "python"
	}
}

if (!(Test-Path -LiteralPath $DownloadDir)) {
	New-Item -ItemType Directory -Force $DownloadDir | Out-Null
}

if (!(Test-Path (Join-Path $DepotToolsDir ".git"))) {
	if (Test-Path $DepotToolsDir) {
		throw "Depot tools directory exists but is not a git checkout: $DepotToolsDir"
	}
	git clone https://chromium.googlesource.com/chromium/tools/depot_tools.git $DepotToolsDir
}

$AutomateDir = Join-Path $DownloadDir "automate"
$AutomatePy = Join-Path $AutomateDir "automate-git.py"
New-Item -ItemType Directory -Force $AutomateDir | Out-Null
Invoke-WebRequest `
	-Uri "https://raw.githubusercontent.com/chromiumembedded/cef/master/tools/automate/automate-git.py" `
	-OutFile $AutomatePy

$env:PATH = "$DepotToolsDir;$env:PATH"
$env:CEF_USE_GN = "1"
$env:DEPOT_TOOLS_WIN_TOOLCHAIN = "0"
$env:GN_OUT_CONFIGS = $OutConfigs
if ($NinjaJobs -gt 0) {
	$env:NINJA_CORE_ADDITION = ($NinjaJobs - [Environment]::ProcessorCount).ToString()
}
$env:GN_DEFINES = @(
	"is_debug=false",
	"is_component_build=false",
	"is_official_build=true",
	"proprietary_codecs=true",
	"ffmpeg_branding=Chrome",
	"enable_hevc_parser_and_hw_decoder=true",
	"enable_platform_hevc=true",
	"enable_av1_decoder=true",
	"enable_dav1d_decoder=true",
	"media_use_ffmpeg=true",
	"enable_ffmpeg_video_decoders=true",
	"use_siso=false",
	"symbol_level=1",
	"blink_symbol_level=0",
	"v8_symbol_level=0",
	"chrome_pgo_phase=0"
) -join " "
if ($GenerateVsProjects) {
	$env:GN_ARGUMENTS = "--ide=vs2022 --sln=cef --filters=//cef/*"
} else {
	Remove-Item Env:\GN_ARGUMENTS -ErrorAction SilentlyContinue
}

Write-Host "GN_DEFINES=$env:GN_DEFINES"
Write-Host "GN_OUT_CONFIGS=$env:GN_OUT_CONFIGS"
Write-Host "BUILD_TARGET=$BuildTarget"
if ($NinjaJobs -gt 0) {
	Write-Host "NINJA_JOBS=$NinjaJobs"
	Write-Host "NINJA_CORE_ADDITION=$env:NINJA_CORE_ADDITION"
}
Write-Host "DEPOT_TOOLS_WIN_TOOLCHAIN=$env:DEPOT_TOOLS_WIN_TOOLCHAIN"
if ($GenerateVsProjects) {
	Write-Host "GN_ARGUMENTS=$env:GN_ARGUMENTS"
} else {
	Write-Host "GN_ARGUMENTS disabled. Ninja build does not need Visual Studio project generation."
}
Write-Host "Starting CEF build. This can take many hours and hundreds of GB of disk space."

$AutomateArgs = @(
	"--download-dir=$DownloadDir"
	"--depot-tools-dir=$DepotToolsDir"
	"--branch=$Branch"
	"--minimal-distrib"
	"--build-target=$BuildTarget"
	"--x64-build"
	"--no-debug-build"
	"--build-log-file"
	"--no-distrib-archive"
)

if ($ClientDistrib) {
	$AutomateArgs += "--client-distrib"
}

if (!$WithChromiumHistory) {
	$AutomateArgs += "--no-chromium-history"
	$AutomateArgs += "--force-config"
}

if ($ForceBuild) {
	$AutomateArgs += "--force-build"
}

$ChromiumDir = Join-Path $DownloadDir "chromium"
if (Test-Path $ChromiumDir) {
	Get-ChildItem -Path $ChromiumDir -Force -ErrorAction SilentlyContinue |
		Where-Object { $_.Name -like "_gclient_src_*" -or $_.Name -eq "_bad_scm" } |
		Remove-Item -Recurse -Force -ErrorAction SilentlyContinue
}

for ($Attempt = 1; $Attempt -le [Math]::Max(1, $RetryCount); ++$Attempt) {
	Write-Host "CEF automate attempt $Attempt / $RetryCount"
	if ($Attempt -gt 1 -and ($AutomateArgs -notcontains "--force-build")) {
		$AutomateArgs += "--force-build"
	}
	& $PythonExe $AutomatePy @AutomateArgs
	if ($LASTEXITCODE -eq 0) {
		break
	}

	if ($Attempt -lt [Math]::Max(1, $RetryCount)) {
		$ChromiumDir = Join-Path $DownloadDir "chromium"
		if (Test-Path $ChromiumDir) {
			Get-ChildItem -Path $ChromiumDir -Force -ErrorAction SilentlyContinue |
				Where-Object { $_.Name -like "_gclient_src_*" -or $_.Name -eq "_bad_scm" } |
				Remove-Item -Recurse -Force -ErrorAction SilentlyContinue
		}
		Write-Warning "CEF automate failed with exit code $LASTEXITCODE. Retrying in 30 seconds..."
		Start-Sleep -Seconds 30
	}
}

if ($LASTEXITCODE -ne 0) {
	throw "CEF build failed with exit code $LASTEXITCODE."
}

$DistribRoot = Join-Path $DownloadDir "chromium\src\cef\binary_distrib"
$DistribCandidates = Get-ChildItem -Path $DistribRoot -Directory -Filter "cef_binary_*windows64*" |
	Sort-Object LastWriteTime -Descending |
	Select-Object

$Distrib = $DistribCandidates |
	Where-Object { $_.Name -like "*_minimal" } |
	Select-Object -First 1

if (!$Distrib) {
	$Distrib = $DistribCandidates | Select-Object -First 1
}

if (!$Distrib) {
	throw "CEF binary distribution was not found under $DistribRoot"
}

Write-Host "CEF distribution: $($Distrib.FullName)"

$CMake = Get-Command cmake -ErrorAction SilentlyContinue
if (!$CMake) {
	throw "cmake was not found in PATH. Install CMake before building libcef_dll_wrapper."
}

$WrapperBuildDir = Join-Path $Distrib.FullName "build_libcef_wrapper"
if (Test-Path -LiteralPath $WrapperBuildDir) {
	Remove-Item -LiteralPath $WrapperBuildDir -Recurse -Force
}

& cmake -S $Distrib.FullName -B $WrapperBuildDir -G "Visual Studio 17 2022" -A x64 `
	-DCMAKE_C_FLAGS="/utf-8 /wd4819" `
	-DCMAKE_CXX_FLAGS="/utf-8 /wd4819" `
	-DCEF_RUNTIME_LIBRARY_FLAG="/MD"
if ($LASTEXITCODE -ne 0) {
	throw "CMake configure failed with exit code $LASTEXITCODE."
}

& cmake --build $WrapperBuildDir --config Release --target libcef_dll_wrapper
if ($LASTEXITCODE -ne 0) {
	throw "libcef_dll_wrapper build failed with exit code $LASTEXITCODE."
}

$WrapperLib = Get-ChildItem -Path $WrapperBuildDir -Recurse -Filter "libcef_dll_wrapper.lib" |
	Where-Object { $_.FullName -match "\\Release\\" } |
	Sort-Object LastWriteTime -Descending |
	Select-Object -First 1

if (!$WrapperLib) {
	throw "libcef_dll_wrapper.lib was not found after build."
}

Write-Host "CEF wrapper lib: $($WrapperLib.FullName)"

if ($InstallToPlugin) {
	$PluginCefSource = Join-Path $ProjectRoot "Plugins\WebNativeBrowser\Source\ThirdParty\CEF\Win64"
	$PluginCefRuntime = Join-Path $ProjectRoot "Plugins\WebNativeBrowser\Binaries\ThirdParty\CEF\Win64"
	$SourceLibDir = Join-Path $PluginCefSource "lib"
	New-Item -ItemType Directory -Force $SourceLibDir | Out-Null
	New-Item -ItemType Directory -Force $PluginCefRuntime | Out-Null

	Copy-Item -Path (Join-Path $Distrib.FullName "include") -Destination $PluginCefSource -Recurse -Force

	# GN outputs libcef_wn.dll.lib (MSVC naming: {dll}.lib). Copy and rename to libcef_wn.lib
	# so the Build.cs PublicAdditionalLibraries path stays clean.
	$DistribLibcefWnDllLib = Join-Path $Distrib.FullName "Release\libcef_wn.dll.lib"
	$SourceLibcefWnLib = Join-Path $SourceLibDir "libcef_wn.lib"
	if (Test-Path $DistribLibcefWnDllLib) {
		Copy-Item -Path $DistribLibcefWnDllLib -Destination $SourceLibcefWnLib -Force
		Write-Host "Copied libcef_wn.dll.lib -> libcef_wn.lib ($( (Get-Item $SourceLibcefWnLib).Length ) bytes)"
	} else {
		Write-Warning "libcef_wn.dll.lib not found at $DistribLibcefWnDllLib"
	}

	Copy-Item -Path $WrapperLib.FullName -Destination $SourceLibDir -Force
	Copy-Item -Path (Join-Path $Distrib.FullName "Release\*") -Destination $PluginCefRuntime -Recurse -Force
	Copy-Item -Path (Join-Path $Distrib.FullName "Resources\*") -Destination $PluginCefRuntime -Recurse -Force

	# Copy renamed DLL to Source so that UE build staging picks it up.
	$RuntimeLibcefWn = Join-Path $PluginCefRuntime "libcef_wn.dll"
	if (Test-Path $RuntimeLibcefWn) {
		Copy-Item -Path $RuntimeLibcefWn -Destination $PluginCefSource -Force
	}

	Write-Host "Installed codec-enabled CEF into WebNativeBrowser (as libcef_wn)."
	Write-Host "Run build_helper_win64.ps1 afterwards so the helper links against the new CEF import libraries."
}

Write-Host "Done."
