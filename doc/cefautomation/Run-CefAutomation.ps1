<#
.SYNOPSIS
  WebNativeBrowser CEF automation test.
  Launches the packaged UE project, attaches via CEF DevTools (CDP),
  then for each demo case: navigate to the case -> run a case-specific JS
  verification -> navigate back to the main Index page -> next case.

.DESCRIPTION
  Usage:
    .\Run-CefAutomation.ps1                             # UE51, all cases
    .\Run-CefAutomation.ps1 -Version 58                 # UE58, all cases
    .\Run-CefAutomation.ps1 -Cases 0,1,9                # only cases 0,1,9
    .\Run-CefAutomation.ps1 -Cases 0 -Url https://www.bilibili.com
    .\Run-CefAutomation.ps1 -SkipLaunch                 # attach to running instance
    .\Run-CefAutomation.ps1 -KillOnExit                 # stop UE after test

  Exit code: 0 = all PASS, 1 = some FAILED, 2 = fatal.
#>
[CmdletBinding()]
param(
    [int]    $Version          = 51,
    [string] $Cases            = 'all',
    [string] $Url              = 'https://www.bilibili.com',
    [int]    $WaitPageSec      = 25,
    [int]    $PortMin          = 9223,
    [int]    $PortMax          = 9262,
    [int]    $StartupTimeoutSec = 90,
    [int]    $HoldSec          = 3,
    [switch] $SkipLaunch,
    [switch] $KillOnExit
)

$ErrorActionPreference = 'Stop'
$Global:__cdpId = 0

# ------------------------------------------------------------ case registry
# key: file + verification JS expression (must return a JSON string via JSON.stringify)
$CasesDef = [ordered]@{
    '0'  = @{ File = '0_WebViewLoader.html';  Verify = 'JSON.stringify({url:window.location.href, hasInput:!!document.getElementById("urlInput")})' }
    '1'  = @{ File = '1_MessageChannel.html'; Verify = 'JSON.stringify({wn:!!window.WebNative, hasOn:!!(window.WebNative&&window.WebNative.on), btns:document.querySelectorAll(".btn").length})' }
    '2'  = @{ File = '2_Interaction.html';    Verify = 'JSON.stringify({title:document.title, btns:document.querySelectorAll("button").length, canvas:!!document.querySelector("canvas")})' }
    '3'  = @{ File = '3_digitaltwin.html';    Verify = 'JSON.stringify({title:document.title, canvas:!!document.querySelector("canvas"), svg:!!document.querySelector("svg")})' }
    '4'  = @{ File = '4_PlayVideo.html';      Verify = 'JSON.stringify({title:document.title, iframes:document.querySelectorAll("iframe").length})' }
    '5'  = @{ File = '5_InputTester.html';    Verify = 'JSON.stringify({title:document.title, keys:document.querySelectorAll(".key, [data-key]").length})' }
    '6'  = @{ File = '6_IframeLoader.html';   Verify = 'JSON.stringify({title:document.title, iframes:document.querySelectorAll("iframe").length})' }
    '7'  = @{ File = '7_DataDashboard.html';  Verify = 'JSON.stringify({title:document.title, canvas:!!document.querySelector("canvas"), charts:document.querySelectorAll("[class*=chart]").length})' }
    '8'  = @{ File = '8_GISDemo.html';        Verify = 'JSON.stringify({title:document.title, canvas:!!document.querySelector("canvas")})' }
    '9'  = @{ File = '9_WebGLDemo.html';      Verify = 'JSON.stringify({title:document.title, webgl:(function(){try{var c=document.querySelector("canvas");return !!(c&&c.getContext("webgl"));}catch(e){return false;}})()})' }
    '10' = @{ File = '10_TransparentOverlay.html'; Verify = 'JSON.stringify({title:document.title, btns:document.querySelectorAll("button").length})' }
    '11' = @{ File = '11_WebSocketRealtime.html';  Verify = 'JSON.stringify({title:document.title, btns:document.querySelectorAll("button").length})' }
    '12' = @{ File = '12_PerformanceBench.html';   Verify = 'JSON.stringify({title:document.title, btns:document.querySelectorAll("button").length})' }
    '13' = @{ File = '13_WebRTCDemo.html';         Verify = 'JSON.stringify({title:document.title, btns:document.querySelectorAll("button").length})' }
    '14' = @{ File = '14_IframeBridge.html';       Verify = 'JSON.stringify({title:document.title, iframes:document.querySelectorAll("iframe").length})' }
}

# ------------------------------------------------------------ paths
$RepoRoot    = Split-Path $PSScriptRoot -Parent | Split-Path -Parent
$ProjDir     = Join-Path $RepoRoot "UE${Version}_WebNative"
$ReleaseExe  = Join-Path $ProjDir "Release\Windows${Version}\UE${Version}_WebNative.exe"
$SrcHtmlDir  = Join-Path $ProjDir "Plugins\WebNativeBrowser\Content\webnative\html"
$RelHtmlDir  = Join-Path $ProjDir "Release\Windows${Version}\UE${Version}_WebNative\Plugins\WebNativeBrowser\Content\webnative\html"
$ProcName    = "UE${Version}_WebNative"

if (-not (Test-Path $ProjDir)) { Write-Host "[FATAL] Project dir not found: $ProjDir" -ForegroundColor Red; exit 2 }
$HtmlDir = if (Test-Path $RelHtmlDir) { $RelHtmlDir } else { $SrcHtmlDir }
if (-not (Test-Path $HtmlDir)) { Write-Host "[FATAL] HTML dir not found: $HtmlDir" -ForegroundColor Red; exit 2 }

# ------------------------------------------------------------ CDP helpers
function Send-Cdp {
    param($Ws, [int]$Id, [string]$Method, $Params = $null)
    $obj = @{ id = $Id; method = $Method }
    if ($null -ne $Params) { $obj.params = $Params }
    $json = $obj | ConvertTo-Json -Compress -Depth 12
    $bytes = [System.Text.Encoding]::UTF8.GetBytes($json)
    $seg = [System.ArraySegment[byte]]::new($bytes)
    $ws.SendAsync($seg, [System.Net.WebSockets.WebSocketMessageType]::Text, $true,
        [System.Threading.CancellationToken]::None).GetAwaiter().GetResult()

    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($sw.Elapsed.TotalSeconds -lt 15) {
        $buf  = New-Object byte[] 262144
        $seg2 = [System.ArraySegment[byte]]::new($buf)
        $task = $ws.ReceiveAsync($seg2, [System.Threading.CancellationToken]::None)
        if (-not $task.Wait(3000)) { continue }
        $txt  = [System.Text.Encoding]::UTF8.GetString($buf, 0, $task.Result.Count)
        try { $resp = $txt | ConvertFrom-Json } catch { continue }
        if ($resp.id -eq $Id) { return $resp }
    }
    return $null
}

function Invoke-Cdp {
    param($Ws, [string]$Method, $Params = $null)
    $Global:__cdpId++
    return Send-Cdp -Ws $Ws -Id $Global:__cdpId -Method $Method -Params $Params
}

function Get-PageState {
    param($Ws)
    $resp = Invoke-Cdp -Ws $Ws -Method 'Runtime.evaluate' -Params @{
        expression    = 'JSON.stringify({s:document.readyState,t:document.title,u:window.location.href})'
        returnByValue = $true
    }
    if ($null -ne $resp -and $resp.result -and $resp.result.result -and $resp.result.result.value) {
        try { return ($resp.result.result.value | ConvertFrom-Json) } catch { return $null }
    }
    return $null
}

function Wait-PageReady {
    param($Ws, [int]$TimeoutSec)
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $last = @{ s = 'timeout'; t = ''; u = '' }
    while ($sw.Elapsed.TotalSeconds -lt $TimeoutSec) {
        $st = Get-PageState -Ws $Ws
        if ($st -and $st.s) {
            $last = $st
            if ($st.s -eq 'complete' -and $st.t -ne '') { return $st }
        }
        Start-Sleep -Milliseconds 300
    }
    return $last
}

function Invoke-Js {
    param($Ws, [string]$Expression, [int]$TimeoutMs = 8000)
    $resp = Invoke-Cdp -Ws $Ws -Method 'Runtime.evaluate' -Params @{
        expression    = $Expression
        returnByValue = $true
    }
    if ($resp -and $resp.result -and $resp.result.result -and $resp.result.result.value) {
        return $resp.result.result.value
    }
    return $null
}

function Navigate {
    param($Ws, [string]$Url)
    $r = Invoke-Cdp -Ws $Ws -Method 'Page.navigate' -Params @{ url = $Url }
    return ($null -ne $r -and $null -ne $r.result)
}

function Get-DevToolsPort {
    for ($p = $PortMin; $p -le $PortMax; $p++) {
        try {
            $r = Invoke-WebRequest -Uri "http://127.0.0.1:$p/json/version" -TimeoutSec 1 -UseBasicParsing -ErrorAction Stop
            if ($r.StatusCode -eq 200) { return $p }
        } catch { }
    }
    return 0
}

function Get-MainProcessMem {
    $ps = Get-Process -Name $ProcName -ErrorAction SilentlyContinue
    if (-not $ps) { return @{ WS = 0; Count = 0 } }
    $main = $ps | Sort-Object WorkingSet64 -Descending | Select-Object -First 1
    return @{ WS = $main.WorkingSet64; Count = $ps.Count }
}

function Format-Mb { param([int64]$Bytes) return '{0:N1} MB' -f ($Bytes / 1MB) }

# ------------------------------------------------------------ case selection
if ($Cases -eq 'all') {
    $selected = @($CasesDef.Keys | Sort-Object { [int]$_ })
} else {
    $selected = @()
    foreach ($c in ($Cases -split ',')) {
        $c = $c.Trim()
        if ($CasesDef.Contains($c)) { $selected += $c } else { Write-Host "[WARN] skip unknown case '$c'" -ForegroundColor Yellow }
    }
    $selected = @($selected | Sort-Object { [int]$_ })
}
if ($selected.Count -eq 0) { Write-Host "[FATAL] no valid cases" -ForegroundColor Red; exit 2 }

# ------------------------------------------------------------ launch / attach
$port = Get-DevToolsPort
if ($port -eq 0 -and -not $SkipLaunch) {
    if (-not (Test-Path $ReleaseExe)) {
        Write-Host "[FATAL] packaged exe not found: $ReleaseExe" -ForegroundColor Red
        Write-Host "        build first, or run with -SkipLaunch to attach."
        exit 2
    }
    Write-Host "[LAUNCH] $ReleaseExe"
    Start-Process -FilePath $ReleaseExe -WorkingDirectory (Split-Path $ReleaseExe)
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($sw.Elapsed.TotalSeconds -lt $StartupTimeoutSec -and $port -eq 0) {
        Start-Sleep -Seconds 2
        $port = Get-DevToolsPort
    }
    if ($port -eq 0) { Write-Host "[FATAL] devtools port not found in ${StartupTimeoutSec}s" -ForegroundColor Red; exit 2 }
}
if ($port -eq 0) { Write-Host "[FATAL] no devtools port (app not running?)" -ForegroundColor Red; exit 2 }
Write-Host "[OK] CEF devtools port = $port" -ForegroundColor Green

$targets = (Invoke-WebRequest -Uri "http://127.0.0.1:$port/json/list" -UseBasicParsing).Content | ConvertFrom-Json
$target  = $targets | Where-Object { $_.type -eq 'page' } | Select-Object -First 1
if (-not $target) { Write-Host "[FATAL] no page target" -ForegroundColor Red; exit 2 }
Write-Host "[OK] attached to: $($target.url)"

$ws = New-Object System.Net.WebSockets.ClientWebSocket
try {
    $null = $ws.ConnectAsync([System.Uri]$target.webSocketDebuggerUrl,
        [System.Threading.CancellationToken]::None).GetAwaiter().GetResult()
} catch { Write-Host "[FATAL] ws connect failed: $_" -ForegroundColor Red; exit 2 }

# ------------------------------------------------------------ main loop
$IndexUrl = 'file:///' + ($HtmlDir.Replace('\', '/')) + '/Index.html'
$results  = @()
$mem0 = Get-MainProcessMem
Write-Host ("[MEM] baseline: WS=" + (Format-Mb $mem0.WS) + " procs=" + $mem0.Count)

foreach ($case in $selected) {
    $def = $CasesDef[$case]
    $file = $def.File
    $caseUrl = 'file:///' + ($HtmlDir.Replace('\', '/')) + '/' + $file

    # ---- 1. go to the case
    if ($case -eq '0') { $goUrl = $Url } else { $goUrl = $caseUrl }
    if (-not (Navigate -Ws $ws -Url $goUrl)) {
        Write-Host "[FAIL] case $case navigate failed" -ForegroundColor Red
        $results += [pscustomobject]@{ Case = $case; File = $file; Status = 'FAIL'; Detail = 'navigate no response' }
        continue
    }
    $st = Wait-PageReady -Ws $ws -TimeoutSec $WaitPageSec
    $title = $st.t

    # ---- 2. hold + sample memory (page active)
    $wsSamples = @()
    if ($HoldSec -gt 0) {
        for ($i = 0; $i -lt $HoldSec; $i++) {
            $sm = Get-MainProcessMem
            $wsSamples += $sm.WS
            Start-Sleep -Seconds 1
        }
    }

    # ---- 3. case-specific JS verification
    $detail = ''
    try {
        $v = Invoke-Js -Ws $ws -Expression $def.Verify
        if ($null -ne $v) { $detail = $v } else { $detail = 'verify: no return' }
    } catch { $detail = "verify error: $_" }

    # ---- 4. back to main Index page
    Navigate -Ws $ws -Url $IndexUrl | Out-Null
    $stIdx = Wait-PageReady -Ws $ws -TimeoutSec 15
    $backOk = ($stIdx.t -like '*Demo Suite*')

    $m2 = Get-MainProcessMem
    $wsTotal = ($wsSamples.Count -ge 2) ? ($wsSamples[-1] - $wsSamples[0]) : 0
    $rateMBs  = if ($wsSamples.Count -ge 2) { $wsTotal / 1MB / ($wsSamples.Count - 1) } else { 0 }
    $leakWarn = ($wsSamples.Count -ge 5) -and ($rateMBs -gt 10.0)
    $ok = ($title -ne '') -and $backOk
    $status = if ($ok) { 'PASS' } else { 'FAIL' }
    $color  = if ($ok) { 'Green' } else { 'Red' }
    if ($leakWarn) { $color = 'Magenta'; $status = 'LEAK?' }
    Write-Host ("[{0}] case {1,-3} title={2,-32} backToIndex={3} WS={4}  trend={5:+0.0;-0.0;0.0} MB  ({6:N2} MB/s)" -f
        $status, $case, $title, $backOk, (Format-Mb $m2.WS), ($wsTotal / 1MB), $rateMBs) -ForegroundColor $color
    if ($leakWarn) { Write-Host "      [WARN] suspicious memory growth > 10 MB/s during hold" -ForegroundColor Magenta }
    Write-Host ("      detail: $detail")

    $results += [pscustomobject]@{
        Case     = $case
        File     = $file
        Title    = $title
        Back     = $backOk
        Detail   = $detail
        WS_MB    = [math]::Round($m2.WS / 1MB, 1)
        Trend_MB = [math]::Round($wsTotal / 1MB, 1)
        Rate_MBs = [math]::Round($rateMBs, 2)
        Status   = $status
    }
}

# ------------------------------------------------------------ summary
Write-Host ""
Write-Host "================================================================"
Write-Host "  Summary  (port=$port, version=$Version, cases=$($results.Count))"
Write-Host "================================================================"
$results | Format-Table -AutoSize Case, Status, Title, Back, WS_MB, Detail

$fail = @($results | Where-Object { $_.Status -ne 'PASS' })
$memEnd = Get-MainProcessMem
Write-Host ("[MEM] final: WS=" + (Format-Mb $memEnd.WS) + " procs=" + $memEnd.Count +
    "  (baseline WS=" + (Format-Mb $mem0.WS) + ")")

if ($fail.Count -eq 0) {
    Write-Host "[RESULT] ALL $($results.Count) CASES PASS" -ForegroundColor Green
} else {
    Write-Host "[RESULT] $($fail.Count)/$($results.Count) FAILED: $($fail.Case -join ', ')" -ForegroundColor Red
}

if ($ws) { try { $ws.Dispose() } catch {} }
if ($KillOnExit) {
    Get-Process -Name $ProcName -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    Write-Host "[KILL] stopped $ProcName"
}
if ($fail.Count -gt 0) { exit 1 }
exit 0
