param(
    [ValidateSet("UE51","UE52","UE53","UE54","UE55","UE56","UE57","UE58","main","All")]
    [string]$Version = "All",

    [switch]$SkipPush,
    [switch]$DryRun,
    [switch]$Force
)

$ErrorActionPreference = "Stop"
$script:GitHubDir = Resolve-Path "$PSScriptRoot\..\GitHub"
$script:FabReleaseDir = Resolve-Path "$PSScriptRoot\..\FabRelease"

$BranchMap = @{
    "UE51" = @{ Branch = "UE51_WebNative"; Source = "UE5.1\WebNativeBrowser" }
    "UE52" = @{ Branch = "UE52_WebNative"; Source = "UE5.2\WebNativeBrowser" }
    "UE53" = @{ Branch = "UE53_WebNative"; Source = "UE5.3\WebNativeBrowser" }
    "UE54" = @{ Branch = "UE54_WebNative"; Source = "UE5.4\WebNativeBrowser" }
    "UE55" = @{ Branch = "UE55_WebNative"; Source = "UE5.5\WebNativeBrowser" }
    "UE56" = @{ Branch = "UE56_WebNative"; Source = "UE5.6\WebNativeBrowser" }
    "UE57" = @{ Branch = "UE57_WebNative"; Source = "UE5.7\WebNativeBrowser" }
    "UE58" = @{ Branch = "UE58_WebNative"; Source = "UE5.8\WebNativeBrowser" }
    "main" = @{ Branch = "main";           Source = "UE5.8\WebNativeBrowser" }
}

$CommitPrefix = "sync Fab release - fix review issues (remove LICENSE, add PlatformAllowList, FilterPlugin, Bin-to-Binaries mapping, copyright header)"

# ── helpers ──────────────────────────────────────────────────

function Write-Step { param([string]$Text) Write-Host "`n══════════════════════════════════════════════════════════════════" -ForegroundColor Cyan; Write-Host "  $Text" -ForegroundColor Cyan; Write-Host "══════════════════════════════════════════════════════════════════" -ForegroundColor Cyan }

function Write-OK  { param([string]$Text) Write-Host "  [OK] $Text" -ForegroundColor Green }
function Write-Warn  { param([string]$Text) Write-Host "  [WARN] $Text" -ForegroundColor Yellow }
function Write-Err  { param([string]$Text) Write-Host "  [ERROR] $Text" -ForegroundColor Red }

function Test-SourceDir {
    param([string]$SourceRelative)
    $path = Join-Path $FabReleaseDir $SourceRelative
    if (-not (Test-Path $path)) {
        Write-Err "Source not found: $path"
        return $false
    }
    $count = (Get-ChildItem $path -Recurse -File -ErrorAction SilentlyContinue).Count
    if ($count -eq 0) {
        Write-Err "Source is empty: $path"
        return $false
    }
    Write-OK "Source: $path ($count files)"
    return $true
}

function Invoke-RobocopyMirror {
    param([string]$Source, [string]$Dest)
    Write-Host "  Syncing files..." -ForegroundColor Gray
    $result = robocopy $Source $Dest /MIR /NJH /NJS /NP /R:1 /W:1 /XD .git 2>&1
    $exitCode = $LASTEXITCODE
    # robocopy exit codes 0-7 are non-fatal
    if ($exitCode -ge 8) {
        Write-Err "Robocopy failed (exit $exitCode)"
        return $false
    }
    $match = [regex]::Match($result, "(\d+)\s+files?\s")
    $delCount = 0
    $fileCount = 0
    if ($match.Success) { $fileCount = $match.Groups[1].Value }
    Write-OK "Sync done: $fileCount file(s) updated"
    return $true
}

function Invoke-GitPush {
    param([string]$Branch)
    $maxRetry = 3
    for ($i = 1; $i -le $maxRetry; $i++) {
        Write-Host "  Push attempt $i / $maxRetry ..." -ForegroundColor Gray
        $prevEAP = $ErrorActionPreference
        $ErrorActionPreference = "Continue"
        $out = git push origin $Branch 2>&1
        $pushExit = $LASTEXITCODE
        $ErrorActionPreference = $prevEAP
        if ($pushExit -eq 0) {
            Write-OK "Pushed: $Branch"
            return $true
        }
        if ($i -lt $maxRetry) {
            Write-Warn "Push failed, retrying in 5s..."
            Start-Sleep 5
        }
    }
    Write-Err "Push failed after $maxRetry attempts"
    if ($out) { Write-Host ($out -join "`n") -ForegroundColor DarkGray }
    return $false
}

# ── main ─────────────────────────────────────────────────────

function Sync-OneVersion {
    param([string]$Key)
    $info = $BranchMap[$Key]
    $branch = $info.Branch
    $sourceRel = $info.Source
    $sourceFull = Join-Path $FabReleaseDir $sourceRel

    Write-Step "Processing $Key  →  branch: $branch"

    # 1. verify source exists
    if (-not (Test-SourceDir $sourceRel)) { return $false }

    # 2. checkout branch
    if ($DryRun) {
        Write-Warn "[DRY-RUN] Would checkout $branch"
    } else {
        Write-Host "  Checking out $branch ..." -ForegroundColor Gray
        Push-Location $GitHubDir
        try {
            # stash any local changes before switching
            $prevEAP = $ErrorActionPreference
            $ErrorActionPreference = "Continue"
            git stash --quiet 2>$null
            $ErrorActionPreference = $prevEAP
            $env:GIT_LFS_SKIP_SMUDGE = "1"
            $prevEAP = $ErrorActionPreference
            $ErrorActionPreference = "Continue"
            git checkout -f $branch 2>&1 | Out-Null
            $exit = $LASTEXITCODE
            $ErrorActionPreference = $prevEAP
            if ($exit -ne 0) {
                Write-Err "Failed to checkout $branch"
                return $false
            }
            # clean any unstaged / untracked leftovers (robocopy /MIR handles everything else)
            $prevEAP = $ErrorActionPreference
            $ErrorActionPreference = "Continue"
            git clean -fd 2>$null
            git reset --hard HEAD 2>$null
            $ErrorActionPreference = $prevEAP
            Write-OK "Checked out: $branch (commit $(git rev-parse --short HEAD))"
        } finally {
            Pop-Location
        }
    }

    # 3. sync files
    if ($DryRun) {
        Write-Warn "[DRY-RUN] Would robocopy $sourceFull → $GitHubDir"
    } else {
        if (-not (Invoke-RobocopyMirror -Source $sourceFull -Dest $GitHubDir)) { return $false }
    }

    # 4. commit
    if ($DryRun) {
        Write-Warn "[DRY-RUN] Would git add -A && git commit"
    } else {
        Push-Location $GitHubDir
        try {
            $stat = git status --short 2>&1
            if (-not $stat -or $stat.Count -eq 0) {
                Write-OK "No changes to commit"
                return $true
            }

            $changed = ($stat | Where-Object { $_ -match '\S' }).Count
            Write-Host "  $changed changed file(s)" -ForegroundColor Gray

            git add -A
            $commitMsg = "$Key`: $CommitPrefix"
            $prevEAP = $ErrorActionPreference
            $ErrorActionPreference = "Continue"
            git commit -m $commitMsg 2>&1 | Out-Null
            $commitExit = $LASTEXITCODE
            $ErrorActionPreference = $prevEAP
            if ($commitExit -ne 0) {
                Write-Err "Commit failed"
                return $false
            }
            Write-OK "Committed: $commitMsg"
        } finally {
            Pop-Location
        }
    }

    # 5. push
    if ($SkipPush) {
        Write-Warn "Push skipped (--SkipPush)"
    } elseif ($DryRun) {
        Write-Warn "[DRY-RUN] Would push $branch"
    } else {
        Push-Location $GitHubDir
        try {
            if (-not (Invoke-GitPush $branch)) { return $false }
        } finally {
            Pop-Location
        }
    }

    return $true
}

# ── entry ────────────────────────────────────────────────────

Push-Location $PSScriptRoot

Write-Host @"

╔══════════════════════════════════════════════╗
║  WebNativeBrowser  Fab → GitHub  Sync Tool  ║
╚══════════════════════════════════════════════╝

  GitHub  : $GitHubDir
  FabRelease: $FabReleaseDir
  Version : $Version
  SkipPush: $SkipPush
  DryRun  : $DryRun

"@ -ForegroundColor White

if (-not (Test-Path "$GitHubDir\.git")) {
    Write-Err "Not a git repo: $GitHubDir"
    Write-Err "Please run: git init in GitHub folder and add remote origin"
    exit 1
}

$versions = if ($Version -eq "All") {
    @("UE51", "UE52", "UE53", "UE54", "UE55", "UE56", "UE57", "UE58", "main")
} else {
    @($Version)
}

$total = $versions.Count
$ok = 0
$fail = 0

foreach ($v in $versions) {
    $result = Sync-OneVersion $v
    if ($result) { $ok++ } else { $fail++ }
}

Write-Host "`n══════════════════════════════════════════════════════════════════" -ForegroundColor Cyan
Write-Host "  Done.  OK: $ok  |  Failed: $fail  |  Total: $total" -ForegroundColor $(if ($fail -eq 0) { "Green" } else { "Yellow" })
Write-Host "══════════════════════════════════════════════════════════════════" -ForegroundColor Cyan
if ($SkipPush -or $DryRun) {
    Write-Warn "Pushes were skipped. Run without --SkipPush / --DryRun to push."
}

Pop-Location
exit $(if ($fail -gt 0) { 1 } else { 0 })
