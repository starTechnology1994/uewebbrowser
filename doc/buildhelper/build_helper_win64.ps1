param(
	[string]$Configuration = "Development"
)

$ErrorActionPreference = "Stop"

# ============================================================
# Build WebNativeBrowserHelper.bin — CEF subprocess for Win64
# Uses Visual Studio 2022 + CEF SDK from the plugin's ThirdParty directory.
# (.bin 扩展名用于 Fab 上架，禁止分发 .exe)
#
# Usage:
#   .\build_helper_win64.ps1
#   .\build_helper_win64.ps1 -Configuration Debug
#
# Output: Plugins/WebNativeBrowser/Binaries/ThirdParty/CEF/Win64/WebNativeBrowserHelper.bin
# ============================================================

# Resolve plugin root from script location: Resources/buildhelper/ -> ../../../
$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$PluginRoot = Resolve-Path (Join-Path $ScriptDir "..\..\")

$SourceFile = Join-Path $PluginRoot "Source\WebNativeBrowserHelper\Private\WebNativeBrowserHelper.cpp"
$CefRoot = Join-Path $PluginRoot "Source\ThirdParty\CEF\Win64"
$CefInclude = Join-Path $CefRoot "include"
$CefLib = Join-Path $CefRoot "lib"
$OutputDir = Join-Path $PluginRoot "Binaries\ThirdParty\CEF\Win64"
$OutputFile = Join-Path $OutputDir "WebNativeBrowserHelper.bin"
$IntermediateDir = Join-Path $PluginRoot "Intermediate\Helper"

if (!(Test-Path $SourceFile)) {
	throw "Missing helper source: $SourceFile"
}

if (!(Test-Path (Join-Path $CefLib "libcef_wn.lib"))) {
	throw "Missing CEF libraries: $CefLib"
}

# Find Visual Studio
$VsWhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (!(Test-Path $VsWhere)) {
	throw "vswhere.exe was not found. Install Visual Studio C++ build tools."
}

$VsInstall = & $VsWhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$VsInstall) {
	throw "Visual Studio C++ build tools were not found."
}

$VcVars = Join-Path $VsInstall "VC\Auxiliary\Build\vcvars64.bat"
if (!(Test-Path $VcVars)) {
	throw "vcvars64.bat was not found: $VcVars"
}

New-Item -ItemType Directory -Force $OutputDir | Out-Null
New-Item -ItemType Directory -Force $IntermediateDir | Out-Null

$OptimizeFlags = if ($Configuration -eq "Debug") { "/Od /Zi /D_DEBUG" } else { "/O2 /DNDEBUG" }
$RuntimeFlag = if ($Configuration -eq "Debug") { "/MDd" } else { "/MD" }

Write-Host ""
Write-Host "==========================================" -ForegroundColor Cyan
Write-Host "Building WebNativeBrowserHelper.bin (Win64)..." -ForegroundColor Cyan
Write-Host "==========================================" -ForegroundColor Cyan
Write-Host "Source:  $SourceFile"
Write-Host "CEF SDK: $CefRoot"
Write-Host "Output:  $OutputFile"
Write-Host "Config:  $Configuration"
Write-Host ""

$Command = @"
call "$VcVars" && cl /nologo /std:c++20 /EHsc /utf-8 /wd4819 $RuntimeFlag $OptimizeFlags /DWIN32 /D_WINDOWS /DNOMINMAX /I"$CefRoot" /I"$CefInclude" /Fo"$IntermediateDir\\" /Fe:"$OutputFile" "$SourceFile" /link /LIBPATH:"$CefLib" libcef_wn.lib libcef_dll_wrapper.lib delayimp.lib user32.lib shell32.lib ole32.lib gdi32.lib advapi32.lib /DELAYLOAD:libcef_wn.dll /SUBSYSTEM:WINDOWS
"@

cmd /c $Command
if ($LASTEXITCODE -ne 0) {
	throw "WebNativeBrowserHelper build failed with exit code $LASTEXITCODE."
}

Write-Host ""
Write-Host "[OK] WebNativeBrowserHelper.bin built successfully." -ForegroundColor Green
Write-Host "     Location: $OutputFile"
