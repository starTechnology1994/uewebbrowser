$ErrorActionPreference = "Continue"
$Repo = "e:\WebNativeBrowser\GitHub"
$FabRelease = "e:\WebNativeBrowser\FabRelease"

$Branches = @(
    @{ Key = "UE52"; Branch = "UE52_WebNative"; Source = "UE5.2\WebNativeBrowser" },
    @{ Key = "UE53"; Branch = "UE53_WebNative"; Source = "UE5.3\WebNativeBrowser" },
    @{ Key = "UE54"; Branch = "UE54_WebNative"; Source = "UE5.4\WebNativeBrowser" },
    @{ Key = "UE55"; Branch = "UE55_WebNative"; Source = "UE5.5\WebNativeBrowser" },
    @{ Key = "UE56"; Branch = "UE56_WebNative"; Source = "UE5.6\WebNativeBrowser" },
    @{ Key = "UE57"; Branch = "UE57_WebNative"; Source = "UE5.7\WebNativeBrowser" },
    @{ Key = "UE58"; Branch = "UE58_WebNative"; Source = "UE5.8\WebNativeBrowser" },
    @{ Key = "main"; Branch = "main";           Source = "UE5.8\WebNativeBrowser" }
)

$CommitMsg = "rebuild precompiled binaries - fix LNK2019 WebNativeJsonLibrary, add MarketplaceURL, add 3D widgets"

Write-Host "=== PHASE 1: local commit for all branches ==="
foreach ($b in $Branches) {
    Write-Host "`n--- Commit: $($b.Branch) ---"
    git -C $Repo checkout -f $b.Branch 2>&1 | Out-Null
    if ($LASTEXITCODE -ne 0) { Write-Host "  FAIL checkout"; continue }

    $src = Join-Path $FabRelease $b.Source
    robocopy $src $Repo /MIR /NJH /NJS /NP /R:1 /W:1 /XD .git 2>&1 | Out-Null

    git -C $Repo add -A 2>&1 | Out-Null
    $stat = git -C $Repo status --short 2>&1
    if ($stat -and ($stat | Where-Object { $_ -match '\S' })) {
        git -C $Repo commit -m "$($b.Key): $CommitMsg" 2>&1 | Out-Null
        Write-Host "  committed: $($b.Branch)"
    } else {
        Write-Host "  no changes: $($b.Branch)"
    }
}

Write-Host "`n=== PHASE 2: push all branches ==="
$results = @()
foreach ($b in $Branches) {
    Write-Host "`n--- Push: $($b.Branch) ---"
    $ok = $false
    for ($i = 1; $i -le 3; $i++) {
        Write-Host "  attempt $i/3 ..."
        $out = git -C $Repo push origin $b.Branch 2>&1
        if ($LASTEXITCODE -eq 0) { $ok = $true; break }
        Write-Host "  failed, retry in 5s"
        Start-Sleep 5
    }
    $results += [PSCustomObject]@{ Branch = $b.Branch; Pushed = $ok }
}

Write-Host "`n=== SUMMARY ==="
$results | ForEach-Object { Write-Host ("  {0,-20} {1}" -f $_.Branch, $(if ($_.Pushed) { "OK" } else { "FAILED" })) }
