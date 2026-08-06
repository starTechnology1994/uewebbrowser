[CmdletBinding()]
param(
    [string]$ProjectPath = ''
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path

function Sync-ProjectCef
{
    param([string]$ProjectDir)

    $SourceCef = Join-Path $ProjectDir "Plugins\WebNativeBrowser\Source\ThirdParty\CEF"
    $BinaryCef = Join-Path $ProjectDir "Plugins\WebNativeBrowser\Binaries\ThirdParty\CEF"

    if (-not (Test-Path $SourceCef)) {
        return @{ Status = "skip"; Files = 0 }
    }

    $Copied = 0
    $PlatformDirs = Get-ChildItem $SourceCef -Directory

    foreach ($PlatformDir in $PlatformDirs) {
        $Platform = $PlatformDir.Name

        if ($Platform -eq "Linux") {
            $ArchDirs = Get-ChildItem $PlatformDir.FullName -Directory
            foreach ($ArchDir in $ArchDirs) {
                $Arch = $ArchDir.Name
                $DestArch = Join-Path $BinaryCef "Linux\$Arch"

                if (Test-Path $DestArch) { Remove-Item $DestArch -Recurse -Force }
                Copy-Item $ArchDir.FullName $DestArch -Recurse -Force
                $Copied += (Get-ChildItem $DestArch -Recurse -File).Count
            }
        } else {
            $DestPlatform = Join-Path $BinaryCef $Platform

            if (Test-Path $DestPlatform) { Remove-Item $DestPlatform -Recurse -Force }
            Copy-Item $PlatformDir.FullName $DestPlatform -Recurse -Force
            $Copied += (Get-ChildItem $DestPlatform -Recurse -File).Count
        }
    }

    return @{ Status = "ok"; Files = $Copied }
}

if ($ProjectPath) {
    $Result = Sync-ProjectCef -ProjectDir $ProjectPath
    $Name = Split-Path $ProjectPath -Leaf
    if ($Result.Status -eq "skip") {
        Write-Host "[$Name] SKIP - Source/ThirdParty/CEF not found"
    } else {
        Write-Host "[$Name] CEF sync OK - $($Result.Files) file(s)"
    }
    exit 0
}

Write-Host "=== Sync CEF Runtime: Source/ThirdParty/CEF -> Binaries/ThirdParty/CEF ==="
Write-Host ""

$Success = 0
$Skipped = 0

$Projects = Get-ChildItem $Root -Directory |
    Where-Object { $_.Name -match "^UE5\d_WebNative$" } |
    Sort-Object Name

foreach ($Proj in $Projects) {
    $Name = $Proj.Name
    $Result = Sync-ProjectCef -ProjectDir $Proj.FullName

    if ($Result.Status -eq "skip") {
        Write-Host "[$Name] SKIP - Source/ThirdParty/CEF not found" -ForegroundColor Yellow
        $Skipped++
    } elseif ($Result.Files -gt 0) {
        Write-Host "[$Name] OK - $($Result.Files) file(s) copied" -ForegroundColor Green
        $Success++
    } else {
        Write-Host "[$Name] OK - no files to copy" -ForegroundColor Green
        $Success++
    }
}

Write-Host ""
Write-Host "=== Done: $Success succeeded, $Skipped skipped ==="
