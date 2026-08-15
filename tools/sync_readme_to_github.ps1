$ErrorActionPreference = "Stop"

$Repo = "e:\WebNativeBrowser\GitHub"
$SrcReadme = "e:\WebNativeBrowser\UE51_WebNative\Plugins\WebNativeBrowser\README.md"
$SrcReadmeEn = "e:\WebNativeBrowser\UE51_WebNative\Plugins\WebNativeBrowser\README_EN.md"

$Branches = @("main", "UE51_WebNative", "UE52_WebNative", "UE53_WebNative", "UE54_WebNative", "UE55_WebNative", "UE56_WebNative", "UE57_WebNative", "UE58_WebNative")

foreach ($Branch in $Branches) {
    Write-Host "=== Processing branch: $Branch ==="

    git -C $Repo checkout $Branch
    if ($LASTEXITCODE -ne 0) { throw "Failed to checkout $Branch" }

    Copy-Item -Path $SrcReadme -Destination (Join-Path $Repo "README.md") -Force
    Copy-Item -Path $SrcReadmeEn -Destination (Join-Path $Repo "README_EN.md") -Force

    git -C $Repo add README.md README_EN.md
    git -C $Repo commit -m "docs: update README.md and README_EN.md"
    if ($LASTEXITCODE -ne 0) { Write-Host "  (no changes to commit or commit failed)" }

    git -C $Repo push origin $Branch
    if ($LASTEXITCODE -ne 0) { throw "Failed to push $Branch" }

    Write-Host "=== Done: $Branch ==="
}

Write-Host "ALL BRANCHES DONE"
