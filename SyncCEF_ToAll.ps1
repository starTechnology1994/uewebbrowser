$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$Backup = Join-Path $Root "backup\WebNativeBrowser\Source\ThirdParty"

if (-not (Test-Path $Backup)) {
    Write-Host "[ERROR] Backup ThirdParty not found: $Backup" -ForegroundColor Red
    exit 1
}

Write-Host "=== Sync CEF ThirdParty to all UE projects ==="
Write-Host "Source: $Backup"
Write-Host ""

$Success = 0
$Failed = 0

$Projects = Get-ChildItem $Root -Directory | Where-Object { $_.Name -match "^UE5\d_WebNative$" } | Sort-Object Name

foreach ($Proj in $Projects) {
    $Target = Join-Path $Proj.FullName "Plugins\WebNativeBrowser\Source\ThirdParty"
    $Name = $Proj.Name

    Write-Host "[$Name] Syncing..."

    if (-not (Test-Path $Target)) {
        New-Item -ItemType Directory -Path $Target -Force | Out-Null
    }

    $Result = robocopy $Backup $Target /MIR /NP /NDL /NFL /NJH /NJS 2>&1
    $ExitCode = $LASTEXITCODE

    if ($ExitCode -le 7) {
        Write-Host "[$Name] OK" -ForegroundColor Green
        $Success++
    } else {
        Write-Host "[$Name] FAILED (exit code: $ExitCode)" -ForegroundColor Red
        $Failed++
    }
}

Write-Host ""
Write-Host "=== Done: $Success succeeded, $Failed failed ==="
