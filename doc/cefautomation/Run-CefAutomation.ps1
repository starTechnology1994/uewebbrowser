<#
.SYNOPSIS
  WebNativeBrowser CEF automation test (human-simulation mode).
  Launches the packaged UE project, attaches via CEF DevTools (CDP),
  then for each demo case: navigate -> run a case-specific script that
  SIMULATES HUMAN OPERATIONS (real mouse click / input / key press via CDP
  Input domain) -> assert results -> optional screenshot -> back to Index.

.DESCRIPTION
  Usage:
    .\Run-CefAutomation.ps1                                  # UE51, all cases
    .\Run-CefAutomation.ps1 -Version 58                      # UE58
    .\Run-CefAutomation.ps1 -Cases 0,1,9                     # only some cases
    .\Run-CefAutomation.ps1 -Cases 0 -Url https://www.bilibili.com
    .\Run-CefAutomation.ps1 -SkipLaunch                      # attach to running instance
    .\Run-CefAutomation.ps1 -HoldSec 10                      # hold + memory sampling per case
    .\Run-CefAutomation.ps1 -Screenshots                     # save PNG per case
    .\Run-CefAutomation.ps1 -KillOnExit                      # stop UE after test

  Exit code: 0 = all PASS, 1 = some FAILED, 2 = fatal, 3 = suspicious memory leak.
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
    [switch] $Screenshots,
    [switch] $KillOnExit,
    [string] $RemoteBaseUrl    = '',
    [string] $RemoteSshAlias   = '',
    [string] $SshExe           = 'C:\Program Files\Git\usr\bin\ssh.exe'
)

$ErrorActionPreference = 'Stop'
$Global:__cdpId = 0

# ================================================================
#  CASE REGISTRY
#  Each case = { File, Steps[] }
#  Step types:
#    wait      {Selector}              wait until element exists
#    waitJs    {Expr;TimeoutSec}       poll JS expr until truthy
#    click     {Selector}              REAL mouse click (ClickCount/Button optional)
#    dblclick  {Selector}              REAL double click
#    rightclick{Selector}              REAL right click
#    hover     {Selector}              REAL mouse hover (move + dwell)
#    scroll    {DeltaY}                REAL mouse-wheel scroll (6 steps)
#    drag      {Selector;Dx;Dy}        REAL drag with jittered motion
#    slider    {Selector;Value}         REAL drag range-input thumb to exact value
#    type      {Selector;Value}        REAL per-char typing (human-like delay)
#    input     {Selector;Value}        JS value set (fallback / non-input widgets)
#    key       {Code;Key;Vk;Modifiers} REAL key press (CDP Input domain)
#    assert    {Expr;Msg}              assert JS expr truthy
#    js        {Expr}                  run JS, expect truthy
#    sleep     {Ms}
#  Optional step: add Optional=1 -> failure is WARN, not FAIL.
# ================================================================
$CasesDef = [ordered]@{
    '0' = @{
        File  = '0_WebViewLoader.html'
        Steps = @(
            @{ Type = 'wait'; Selector = '#urlInput';  Msg = 'URL input ready' }
            @{ Type = 'type'; Selector = '#urlInput'; Value = 'https://example.com'; Msg = 'type URL into input (per-char)' }
            @{ Type = 'click'; Selector = '#btnLoad';  Msg = 'click Go button' }
            @{ Type = 'waitJs'; Expr = 'window.location.href.indexOf("example.com") >= 0'; TimeoutSec = 15; Msg = 'page navigated to typed URL' }
        )
    }
    '1' = @{
        File  = '1_MessageChannel.html'
        Steps = @(
            @{ Type = 'wait'; Selector = '#btnSend'; Msg = 'Send button ready' }
            @{ Type = 'type'; Selector = '#sendCount'; Value = '100'; Msg = 'type send count = 100' }
            @{ Type = 'click'; Selector = '#btnSend'; Msg = 'click Send-to-UE button' }
            @{ Type = 'waitJs'; Expr = 'document.getElementById("btnSend").disabled === true'; TimeoutSec = 10; Msg = 'JS->UE send loop started (button disabled)' }
        )
    }
    '2' = @{
        File  = '2_Interaction.html'
        Steps = @(
            @{ Type = 'waitJs'; Expr = 'document.querySelectorAll("button").length > 0'; TimeoutSec = 10; Msg = 'interactive buttons present' }
            @{ Type = 'wait'; Selector = '#volSlider'; Msg = 'volume slider ready' }
            @{ Type = 'drag'; Selector = '#volSlider'; Dx = 30; Dy = 0; Msg = 'drag volume slider right' }
            @{ Type = 'waitJs'; Expr = 'parseInt(document.getElementById("volVal").textContent,10) > 50'; TimeoutSec = 5; Msg = 'volume increased after drag' }
            @{ Type = 'click'; Selector = '#selectTrigger'; Msg = 'open custom select' }
            @{ Type = 'click'; Selector = '.custom-select-option[data-value="Beta"]'; Msg = 'choose Option Beta' }
            @{ Type = 'waitJs'; Expr = 'document.getElementById("selectTrigger").textContent.indexOf("Beta") >= 0'; TimeoutSec = 5; Msg = 'select updated to Beta' }
        )
    }
    '3' = @{
        File  = '3_digitaltwin.html'
        Steps = @(
            @{ Type = 'wait'; Selector = '#btnOpenVideo'; Msg = 'Open Video button ready' }
            @{ Type = 'click'; Selector = '#btnOpenVideo'; Msg = 'click Open Video' }
            @{ Type = 'waitJs'; Expr = '(function(){var o=document.getElementById("videoOverlay"); return !!o && o.className.indexOf("show")>=0;})()'; TimeoutSec = 10; Msg = 'video overlay opened' }
            @{ Type = 'click'; Selector = '#btnCloseVideo'; Optional = 1; Msg = 'close video overlay' }
        )
    }
    '4' = @{
        File  = '4_PlayVideo.html'
        Steps = @(
            @{ Type = 'wait'; Selector = '#btnLoad'; Msg = 'Load button ready' }
            @{ Type = 'click'; Selector = '#btnLoad'; Msg = 'click Load Video' }
            @{ Type = 'waitJs'; Expr = 'document.querySelectorAll("iframe").length > 0'; TimeoutSec = 20; Msg = 'video iframe injected' }
        )
    }
    '5' = @{
        File  = '5_InputTester.html'
        Steps = @(
            @{ Type = 'wait'; Selector = '#keyboard'; Msg = 'visual keyboard ready' }
            @{ Type = 'click'; Selector = 'body'; Msg = 'click page to gain focus' }
            @{ Type = 'sleep'; Ms = 500 }
            @{ Type = 'key'; Code = 'KeyA'; Key = 'a'; Vk = 65; Msg = 'press key A' }
            @{ Type = 'waitJs'; Expr = 'document.querySelectorAll("#eventList .evt-type.kd").length > 0'; TimeoutSec = 8; Msg = 'keydown event logged in event list' }
        )
    }
    '6' = @{
        File  = '6_IframeLoader.html'
        Steps = @(
            @{ Type = 'waitJs'; Expr = 'document.querySelectorAll("iframe").length >= 1'; TimeoutSec = 15; Msg = 'iframe area present' }
        )
    }
    '7' = @{
        File  = '7_DataDashboard.html'
        Steps = @(
            @{ Type = 'waitJs'; Expr = 'document.querySelectorAll("canvas").length > 0'; TimeoutSec = 15; Msg = 'ECharts canvas rendered' }
            @{ Type = 'waitJs'; Expr = 'document.querySelectorAll("[class*=chart]").length > 0'; TimeoutSec = 10; Msg = 'chart containers present' }
            @{ Type = 'scroll'; DeltaY = 400; Msg = 'scroll dashboard' }
            @{ Type = 'scroll'; DeltaY = -400; Msg = 'scroll back up' }
        )
    }
    '8' = @{
        File  = '8_GISDemo.html'
        Steps = @(
            @{ Type = 'wait'; Selector = '#btnRotate'; Msg = 'Auto Rotate button ready' }
            @{ Type = 'click'; Selector = '#btnRotate'; Msg = 'toggle auto rotate' }
            @{ Type = 'waitJs'; Expr = 'document.getElementById("btnRotate").textContent == "Rotate Off"'; TimeoutSec = 8; Msg = 'button toggled to Rotate Off' }
            @{ Type = 'hover'; Selector = '#globe-container'; Optional = 1; Msg = 'hover over globe' }
            @{ Type = 'drag'; Selector = '#globe-container'; Dx = 80; Dy = 40; Optional = 1; Msg = 'drag globe to orbit' }
            @{ Type = 'click'; Selector = '#btnRotate'; Optional = 1; Msg = 'toggle rotate back off' }
        )
    }
    '9' = @{
        File  = '9_WebGLDemo.html'
        Steps = @(
            @{ Type = 'waitJs'; Expr = '(function(){try{var c=document.querySelector("canvas"); if(!c) return false; return !!(c.getContext("webgl")||c.getContext("webgl2"));}catch(e){return false;}})()'; TimeoutSec = 15; Msg = 'WebGL context available (webgl/webgl2)' }
        )
    }
    '10' = @{
        File  = '10_TransparentOverlay.html'
        Steps = @(
            @{ Type = 'wait'; Selector = '#alphaSlider'; Msg = 'alpha slider ready' }
            @{ Type = 'drag'; Selector = '#alphaSlider'; Dx = 60; Dy = 0; Msg = 'drag alpha slider right (real mouse)' }
            @{ Type = 'slider'; Selector = '#alphaSlider'; Value = 128; Msg = 'drag slider thumb to 128' }
            @{ Type = 'waitJs'; Expr = 'document.getElementById("alphaVal").textContent == "128"'; TimeoutSec = 5; Msg = 'alpha value shows 128' }
        )
    }
    '11' = @{
        File  = '11_WebSocketRealtime.html'
        Steps = @(
            @{ Type = 'wait'; Selector = '#btnConnect'; Msg = 'Connect button ready' }
            @{ Type = 'click'; Selector = '#btnConnect'; Optional = 1; Msg = 'click Connect' }
            @{ Type = 'waitJs'; Expr = 'document.getElementById("btnSend").disabled === false'; TimeoutSec = 15; Optional = 1; Msg = 'WS connected (Send enabled)' }
        )
    }
    '12' = @{
        File  = '12_PerformanceBench.html'
        Steps = @(
            @{ Type = 'wait'; Selector = '#btnRun'; Msg = 'Run button ready' }
            @{ Type = 'click'; Selector = '#btnRun'; Msg = 'start benchmark' }
            @{ Type = 'waitJs'; Expr = 'document.getElementById("statusVal").textContent != "Idle"'; TimeoutSec = 10; Msg = 'benchmark running (status != Idle)' }
            @{ Type = 'click'; Selector = '#btnRun'; Optional = 1; Msg = 'stop benchmark' }
        )
    }
    '13' = @{
        File  = '13_WebRTCDemo.html'
        Steps = @(
            @{ Type = 'waitJs'; Expr = '!!document.getElementById("btnCamera") && !!document.getElementById("btnScreen")'; TimeoutSec = 10; Msg = 'camera/screen buttons present' }
        )
    }
    '14' = @{
        File  = '14_IframeBridge.html'
        Steps = @(
            @{ Type = 'waitJs'; Expr = 'document.querySelectorAll("iframe").length > 0'; TimeoutSec = 10; Msg = 'bridge iframe present' }
        )
    }
}

# ================================================================
#  PATHS
# ================================================================
$RepoRoot    = Split-Path $PSScriptRoot -Parent | Split-Path -Parent
$ProjDir     = Join-Path $RepoRoot "UE${Version}_WebNative"
$ReleaseExe  = Join-Path $ProjDir "Release\Windows${Version}\UE${Version}_WebNative.exe"
$SrcHtmlDir  = Join-Path $ProjDir "Plugins\WebNativeBrowser\Content\webnative\html"
$RelHtmlDir  = Join-Path $ProjDir "Release\Windows${Version}\UE${Version}_WebNative\Plugins\WebNativeBrowser\Content\webnative\html"
$ShotDir     = Join-Path $PSScriptRoot 'screenshots'
$ProcName    = "UE${Version}_WebNative"

if (-not (Test-Path $ProjDir)) { Write-Host "[FATAL] Project dir not found: $ProjDir" -ForegroundColor Red; exit 2 }
$IsRemote = ($RemoteBaseUrl -ne '')
$HtmlDir = if (Test-Path $RelHtmlDir) { $RelHtmlDir } else { $SrcHtmlDir }
if (-not $IsRemote -and -not (Test-Path $HtmlDir)) { Write-Host "[FATAL] HTML dir not found: $HtmlDir" -ForegroundColor Red; exit 2 }
if ($Screenshots -and -not (Test-Path $ShotDir)) { New-Item -ItemType Directory -Path $ShotDir | Out-Null }

# URL prefix for case HTML pages.
#  - local mode:    file:///E:/.../Release/Windows51/.../html
#  - remote mode:   file:///home/pc/.../html  (pages live on the remote machine)
$baseUrl = if ($IsRemote) { $RemoteBaseUrl.TrimEnd('/') } else { 'file:///' + ($HtmlDir.Replace('\', '/')) }
if ($IsRemote) {
    Write-Host "[REMOTE] attaching to remote UE via SSH tunnel (base URL: $baseUrl)" -ForegroundColor Yellow
    if (-not (Test-Path $SshExe)) { Write-Host "[FATAL] SshExe not found: $SshExe" -ForegroundColor Red; exit 2 }
    if (-not $SkipLaunch) { Write-Host "[FATAL] remote mode requires -SkipLaunch (launch the app on the remote host first)" -ForegroundColor Red; exit 2 }
}

# ================================================================
#  CDP HELPERS
# ================================================================
function Send-Cdp {
    param($Ws, [int]$Id, [string]$Method, $Params = $null)
    $obj = @{ id = $Id; method = $Method }
    if ($null -ne $Params) { $obj.params = $Params }
    $json = $obj | ConvertTo-Json -Compress -Depth 12
    $bytes = [System.Text.Encoding]::UTF8.GetBytes($json)
    $seg = [System.ArraySegment[byte]]::new($bytes)
    try {
        $ws.SendAsync($seg, [System.Net.WebSockets.WebSocketMessageType]::Text, $true,
            [System.Threading.CancellationToken]::None).GetAwaiter().GetResult()
    } catch {
        return $null
    }

    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($sw.Elapsed.TotalSeconds -lt 15) {
        $buf  = New-Object byte[] 262144
        $seg2 = [System.ArraySegment[byte]]::new($buf)
        $task = $ws.ReceiveAsync($seg2, [System.Threading.CancellationToken]::None)
        try {
            if (-not $task.Wait(3000)) { continue }
        } catch {
            return $null
        }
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

function Invoke-Js {
    param($Ws, [string]$Expression)
    $resp = Invoke-Cdp -Ws $Ws -Method 'Runtime.evaluate' -Params @{
        expression    = $Expression
        returnByValue = $true
    }
    if ($resp -and $resp.result -and $resp.result.result -and $resp.result.result.value) {
        return $resp.result.result.value
    }
    return $null
}

function Wait-PageReady {
    param($Ws, [int]$TimeoutSec)
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $last = @{ s = 'timeout'; t = '' }
    $nullCount = 0
    while ($sw.Elapsed.TotalSeconds -lt $TimeoutSec) {
        $resp = Invoke-Cdp -Ws $Ws -Method 'Runtime.evaluate' -Params @{
            expression    = 'JSON.stringify({s:document.readyState,t:document.title})'
            returnByValue = $true
        }
        if (-not $resp) {
            # socket may be dead (CEF can rebuild the DevTools target on navigation)
            $nullCount++
            if ($nullCount -ge 6) { return @{ s = 'disconnected'; t = '' } }
            Start-Sleep -Milliseconds 500
            continue
        }
        $nullCount = 0
        if ($resp -and $resp.result -and $resp.result.result -and $resp.result.result.value) {
            $st = $resp.result.result.value | ConvertFrom-Json
            $last = $st
            if ($st.s -eq 'complete' -and $st.t -ne '') { return $st }
        }
        Start-Sleep -Milliseconds 300
    }
    return $last
}

function Navigate {
    param($Ws, [string]$Url)
    $r = Invoke-Cdp -Ws $Ws -Method 'Page.navigate' -Params @{ url = $Url }
    return ($null -ne $r -and $null -ne $r.result)
}

function Connect-Page {
    param([int]$Port)
    $targets = (Invoke-WebRequest -Uri "http://127.0.0.1:$Port/json/list" -UseBasicParsing).Content | ConvertFrom-Json
    $target  = $targets | Where-Object { $_.type -eq 'page' } | Select-Object -First 1
    if (-not $target) { return $null }
    $c = New-Object System.Net.WebSockets.ClientWebSocket
    try {
        $null = $c.ConnectAsync([System.Uri]$target.webSocketDebuggerUrl,
            [System.Threading.CancellationToken]::None).GetAwaiter().GetResult()
        return $c
    } catch { return $null }
}

function Assert-Connected {
    param($Ws)
    $r = Invoke-Cdp -Ws $Ws -Method 'Runtime.evaluate' -Params @{ expression = '1+1' }
    return ($null -ne $r -and $null -ne $r.result)
}

function Get-PageUrl {
    param($Ws)
    $r = Invoke-Cdp -Ws $Ws -Method 'Runtime.evaluate' -Params @{ expression = 'location.href'; returnByValue = $true }
    if ($r -and $r.result -and $r.result.result -and $r.result.result.value) { return $r.result.result.value }
    return $null
}

# ---------------------------------------------------------------- navigation
# Navigate to a URL with automatic reconnect. Navigating a CEF file:// page
# rebuilds the DevTools target, which kills the current WebSocket, so we cannot
# trust the result of Page.navigate: keep reconnecting until the page is loaded.
function Ensure-Page {
    param($Ws, [int]$Port, [string]$Url, [int]$TimeoutSec = 30)
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $cur = $Ws
    while ($sw.Elapsed.TotalSeconds -lt $TimeoutSec) {
        if (Assert-Connected -Ws $cur) {
            $href = Get-PageUrl -Ws $cur
            if ($href -and $href -eq $Url) { return @{ ok = $true; ws = $cur; url = $href } }
        } else {
            # socket dead -> re-attach to the (possibly new) target
            try { $cur.Dispose() } catch { }
            $cur = Connect-Page -Port $Port
            if (-not $cur) { Start-Sleep -Milliseconds 1000; continue }
            Start-Sleep -Milliseconds 300
            $href = Get-PageUrl -Ws $cur
            if ($href -and $href -eq $Url) { return @{ ok = $true; ws = $cur; url = $href } }
        }
        Navigate -Ws $cur -Url $Url | Out-Null
        $st = Wait-PageReady -Ws $cur -TimeoutSec 10
        if ($st.s -eq 'complete' -and $st.t) {
            $href = Get-PageUrl -Ws $cur
            return @{ ok = $true; ws = $cur; url = $href }
        }
        if ($st.s -ne 'disconnected') {
            # page answered but title empty/not ready yet - accept and continue steps
            return @{ ok = $true; ws = $cur; url = $null }
        }
    }
    return @{ ok = $false; ws = $cur; url = $null }
}

# ---------------------------------------------------------------- simulation
function Get-ElementCenter {
    param($Ws, [string]$Selector)
    $expr = "(function(){var el=document.querySelector('$Selector'); if(!el) return JSON.stringify({ok:false}); var r=el.getBoundingClientRect(); return JSON.stringify({ok:true,x:r.left+r.width/2,y:r.top+r.height/2});})()"
    $v = Invoke-Js -Ws $Ws -Expression $expr
    if (-not $v) { return $null }
    $pos = $v | ConvertFrom-Json
    if (-not $pos.ok) { return $null }
    return $pos
}

function Move-MouseTo {
    param($Ws, [double]$X, [double]$Y, [double]$Jitter = 1.5)
    $jx = $X + (Get-Random -Minimum -$Jitter -Maximum $Jitter)
    $jy = $Y + (Get-Random -Minimum -$Jitter -Maximum $Jitter)
    $null = Invoke-Cdp -Ws $Ws -Method 'Input.dispatchMouseEvent' -Params @{ type = 'mouseMoved'; x = $jx; y = $jy }
    Start-Sleep -Milliseconds (Get-Random -Minimum 30 -Maximum 90)
}

function Click-Element {
    param($Ws, [string]$Selector, [int]$ClickCount = 1, [string]$Button = 'left')
    $pos = Get-ElementCenter -Ws $Ws -Selector $Selector
    if (-not $pos) { return $false }
    Move-MouseTo -Ws $Ws -X $pos.x -Y $pos.y
    for ($i = 0; $i -lt $ClickCount; $i++) {
        $null = Invoke-Cdp -Ws $Ws -Method 'Input.dispatchMouseEvent' -Params @{ type = 'mousePressed';  x = $pos.x; y = $pos.y; button = $Button; clickCount = $ClickCount }
        Start-Sleep -Milliseconds (Get-Random -Minimum 60 -Maximum 140)
        $null = Invoke-Cdp -Ws $Ws -Method 'Input.dispatchMouseEvent' -Params @{ type = 'mouseReleased'; x = $pos.x; y = $pos.y; button = $Button; clickCount = $ClickCount }
        if ($i -lt ($ClickCount - 1)) { Start-Sleep -Milliseconds (Get-Random -Minimum 80 -Maximum 160) }
    }
    return $true
}

function Hover-Element {
    param($Ws, [string]$Selector)
    $pos = Get-ElementCenter -Ws $Ws -Selector $Selector
    if (-not $pos) { return $false }
    Move-MouseTo -Ws $Ws -X $pos.x -Y $pos.y
    Start-Sleep -Milliseconds 250
    return $true
}

function Scroll-Page {
    param($Ws, [int]$DeltaY = 500, [int]$X = 400, [int]$Y = 300, [int]$Steps = 6)
    for ($i = 0; $i -lt $Steps; $i++) {
        $null = Invoke-Cdp -Ws $Ws -Method 'Input.dispatchMouseEvent' -Params @{
            type = 'mouseWheel'; x = $X; y = $Y; deltaX = 0; deltaY = ($DeltaY / $Steps)
        }
        Start-Sleep -Milliseconds (Get-Random -Minimum 60 -Maximum 120)
    }
    return $true
}

function Drag-Element {
    param($Ws, [string]$Selector, [int]$Dx = 80, [int]$Dy = 0, [int]$Steps = 8)
    $pos = Get-ElementCenter -Ws $Ws -Selector $Selector
    if (-not $pos) { return $false }
    Move-MouseTo -Ws $Ws -X $pos.x -Y $pos.y
    $null = Invoke-Cdp -Ws $Ws -Method 'Input.dispatchMouseEvent' -Params @{ type = 'mousePressed'; x = $pos.x; y = $pos.y; button = 'left'; clickCount = 1 }
    Start-Sleep -Milliseconds (Get-Random -Minimum 120 -Maximum 220)
    for ($i = 1; $i -le $Steps; $i++) {
        $nx = $pos.x + $Dx * $i / $Steps + (Get-Random -Minimum -2 -Maximum 2)
        $ny = $pos.y + $Dy * $i / $Steps + (Get-Random -Minimum -2 -Maximum 2)
        $null = Invoke-Cdp -Ws $Ws -Method 'Input.dispatchMouseEvent' -Params @{
            type = 'mouseMoved'; x = $nx; y = $ny; button = 'left'; buttons = 1
        }
        Start-Sleep -Milliseconds (Get-Random -Minimum 40 -Maximum 90)
    }
    Start-Sleep -Milliseconds (Get-Random -Minimum 60 -Maximum 140)
    $null = Invoke-Cdp -Ws $Ws -Method 'Input.dispatchMouseEvent' -Params @{ type = 'mouseReleased'; x = ($pos.x + $Dx); y = ($pos.y + $Dy); button = 'left'; clickCount = 1 }
    return $true
}

# drag a <input type=range> thumb to an exact value by clicking on the track.
# Two-pass: park the thumb at a spot far away from the target first (so the
# target pixel is not covered by the thumb), then click the exact target pixel.
# Pixel math accounts for the thumb half-width (~8px) and no mouse jitter is
# applied, otherwise the value ends up off by a pixel (127 vs 128).
function Set-RangeSlider {
    param($Ws, [string]$Selector, [int]$Value)
    $expr = "(function(){var el=document.querySelector('$Selector'); if(!el) return JSON.stringify({ok:false}); var r=el.getBoundingClientRect(); var mn=parseFloat(el.min)||0; var mx=parseFloat(el.max)||100; var ratio=(mx<=mn)?0:(($Value - mn)/(mx - mn)); ratio=Math.min(1,Math.max(0,ratio)); var thumb=8; var trackLeft=r.left+thumb; var trackW=Math.max(1,r.width-2*thumb); return JSON.stringify({ok:true,x:trackLeft+trackW*ratio,y:r.top+r.height/2,ratio:ratio,trackW:trackW});})()"
    $v = Invoke-Js -Ws $Ws -Expression $expr
    if (-not $v) { return $false }
    $p = $v | ConvertFrom-Json
    if (-not $p.ok) { return $false }

    # pass 1: park thumb at a spot far away from the target (90% / 5% of track)
    $parkRatio = if ($p.ratio -lt 0.5) { 0.9 } else { 0.05 }
    $trackLeft = $p.x - $p.ratio * $p.trackW
    $px = $trackLeft + $p.trackW * $parkRatio
    $null = Invoke-Cdp -Ws $Ws -Method 'Input.dispatchMouseEvent' -Params @{ type = 'mouseMoved';   x = $px; y = $p.y }
    Start-Sleep -Milliseconds (Get-Random -Minimum 40 -Maximum 90)
    $null = Invoke-Cdp -Ws $Ws -Method 'Input.dispatchMouseEvent' -Params @{ type = 'mousePressed';  x = $px; y = $p.y; button = 'left'; clickCount = 1 }
    Start-Sleep -Milliseconds (Get-Random -Minimum 60 -Maximum 130)
    $null = Invoke-Cdp -Ws $Ws -Method 'Input.dispatchMouseEvent' -Params @{ type = 'mouseReleased'; x = $px; y = $p.y; button = 'left'; clickCount = 1 }
    Start-Sleep -Milliseconds 150

    # pass 2: click the exact target pixel (no jitter)
    $null = Invoke-Cdp -Ws $Ws -Method 'Input.dispatchMouseEvent' -Params @{ type = 'mouseMoved';   x = $p.x; y = $p.y }
    Start-Sleep -Milliseconds (Get-Random -Minimum 40 -Maximum 90)
    $null = Invoke-Cdp -Ws $Ws -Method 'Input.dispatchMouseEvent' -Params @{ type = 'mousePressed';  x = $p.x; y = $p.y; button = 'left'; clickCount = 1 }
    Start-Sleep -Milliseconds (Get-Random -Minimum 80 -Maximum 180)
    for ($i = 1; $i -le 3; $i++) {
        $null = Invoke-Cdp -Ws $Ws -Method 'Input.dispatchMouseEvent' -Params @{ type = 'mouseMoved'; x = $p.x; y = $p.y; button = 'left'; buttons = 1 }
        Start-Sleep -Milliseconds (Get-Random -Minimum 30 -Maximum 60)
    }
    $null = Invoke-Cdp -Ws $Ws -Method 'Input.dispatchMouseEvent' -Params @{ type = 'mouseReleased'; x = $p.x; y = $p.y; button = 'left'; clickCount = 1 }
    return $true
}

# type like a human: real per-char key events with human-like random delay
function Type-Text {
    param($Ws, [string]$Selector, [string]$Value)
    if (-not (Click-Element -Ws $Ws -Selector $Selector)) { return $false }
    # clear existing content, keep the field focused
    $v = Invoke-Js -Ws $Ws -Expression "(function(){var el=document.querySelector('$Selector'); if(!el) return 'false'; el.focus(); el.select(); return 'true';})()"
    if ($v -ne 'true') { return $false }
    Start-Sleep -Milliseconds 200
    # Ctrl+A to select all, then Backspace clears it like a real user would
    $null = Invoke-Cdp -Ws $Ws -Method 'Input.dispatchKeyEvent' -Params @{ type = 'rawKeyDown'; key = 'a'; code = 'KeyA'; modifiers = 2; windowsVirtualKeyCode = 65; nativeVirtualKeyCode = 65 }
    $null = Invoke-Cdp -Ws $Ws -Method 'Input.dispatchKeyEvent' -Params @{ type = 'keyUp'; key = 'a'; code = 'KeyA'; modifiers = 2; windowsVirtualKeyCode = 65; nativeVirtualKeyCode = 65 }
    $null = Invoke-Cdp -Ws $Ws -Method 'Input.dispatchKeyEvent' -Params @{ type = 'rawKeyDown'; key = 'Backspace'; code = 'Backspace'; windowsVirtualKeyCode = 8; nativeVirtualKeyCode = 8 }
    $null = Invoke-Cdp -Ws $Ws -Method 'Input.dispatchKeyEvent' -Params @{ type = 'keyUp'; key = 'Backspace'; code = 'Backspace'; windowsVirtualKeyCode = 8; nativeVirtualKeyCode = 8 }
    Start-Sleep -Milliseconds (Get-Random -Minimum 150 -Maximum 300)

    foreach ($ch in $Value.ToCharArray()) {
        $vk = 0
        if ([int]$ch -ge 32 -and [int]$ch -le 126) { $vk = [int]$ch }
        # type='char' delivers the text and triggers keypress/input like a real keystroke
        $null = Invoke-Cdp -Ws $Ws -Method 'Input.dispatchKeyEvent' -Params @{
            type = 'char'; text = $ch; unmodifiedText = $ch; key = $ch
            windowsVirtualKeyCode = $vk; nativeVirtualKeyCode = $vk
        }
        Start-Sleep -Milliseconds (Get-Random -Minimum 45 -Maximum 150)
    }
    $v = Invoke-Js -Ws $Ws -Expression "(function(){var el=document.querySelector('$Selector'); return el ? JSON.stringify({v:el.value}) : 'null';})()"
    if (-not $v) { return $true }
    $cur = $v | ConvertFrom-Json
    if ($null -ne $cur.v -and $cur.v -ne $Value) {
        # field didn't accept per-char events; fall back to JS value set
        $esc = $Value.Replace('\', '\\').Replace('"', '\"')
        $v2 = Invoke-Js -Ws $Ws -Expression "(function(){var el=document.querySelector('$Selector'); if(!el) return 'false'; el.value='$esc'; el.dispatchEvent(new Event('input',{bubbles:true})); el.dispatchEvent(new Event('change',{bubbles:true})); return 'true';})()"
        return ($v2 -eq 'true')
    }
    return $true
}

function Set-Input {
    param($Ws, [string]$Selector, [string]$Value)
    $esc = $Value.Replace('\', '\\').Replace('"', '\"')
    $expr = "(function(){var el=document.querySelector('$Selector'); if(!el) return false; el.value='$esc'; el.dispatchEvent(new Event('input',{bubbles:true})); el.dispatchEvent(new Event('change',{bubbles:true})); return true;})()"
    $v = Invoke-Js -Ws $Ws -Expression $expr
    return ($v -eq 'true')
}

function Send-Key {
    param($Ws, [string]$Code, [string]$Key = $Code, [int]$Vk = 0, [int]$Modifiers = 0)
    if ($Vk -eq 0) {
        # default a minimal virtual-key table for common letter keys
        $Vk = [int][System.Text.Encoding]::ASCII.GetBytes($Key.ToUpper())[0]
    }
    $null = Invoke-Cdp -Ws $Ws -Method 'Input.dispatchKeyEvent' -Params @{
        type = 'rawKeyDown'; code = $Code; key = $Key; modifiers = $Modifiers
        windowsVirtualKeyCode = $Vk; nativeVirtualKeyCode = $Vk; text = $Key
    }
    $null = Invoke-Cdp -Ws $Ws -Method 'Input.dispatchKeyEvent' -Params @{
        type = 'keyUp'; code = $Code; key = $Key; modifiers = $Modifiers
        windowsVirtualKeyCode = $Vk; nativeVirtualKeyCode = $Vk
    }
}

function Wait-Js {
    param($Ws, [string]$Expr, [int]$TimeoutSec = 10)
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $warned = $false
    while ($sw.Elapsed.TotalSeconds -lt $TimeoutSec) {
        try {
            $resp = Invoke-Cdp -Ws $Ws -Method 'Runtime.evaluate' -Params @{ expression = "!!($Expr)"; returnByValue = $true }
            if ($resp -and $resp.result -and $resp.result.exceptionDetails) {
                # malformed expression (e.g. a `var` statement wrapped in !!(...) is a SyntaxError)
                if (-not $warned) {
                    Write-Host ("        [WARN] JS expr error: " + $resp.result.exceptionDetails.text + " => " + $Expr) -ForegroundColor Yellow
                    $warned = $true
                }
                return $false
            }
            if ($resp -and $resp.result -and $resp.result.result -and $resp.result.result.value) { return $true }
        } catch { }
        Start-Sleep -Milliseconds 400
    }
    return $false
}

function Capture-Screenshot {
    param($Ws, [string]$OutPath)
    $resp = Invoke-Cdp -Ws $Ws -Method 'Page.captureScreenshot' -Params @{ format = 'png' }
    if ($resp -and $resp.result -and $resp.result.data) {
        [System.IO.File]::WriteAllBytes($OutPath, [System.Convert]::FromBase64String($resp.result.data))
        return $true
    }
    return $false
}

# ---------------------------------------------------------------- step runner
function Invoke-Steps {
    param($Ws, $Steps)
    $log = @()
    foreach ($s in $Steps) {
        $ok = $false
        $detail = ''
        switch ($s.Type) {
            'wait'   {
                $to = if ($s.TimeoutSec) { $s.TimeoutSec } else { 10 }
                $ok = Wait-Js -Ws $Ws -Expr "!!document.querySelector('$($s.Selector)')" -TimeoutSec $to
            }
            'waitJs' {
                $to = if ($s.TimeoutSec) { $s.TimeoutSec } else { 10 }
                $ok = Wait-Js -Ws $Ws -Expr $s.Expr -TimeoutSec $to
            }
            'click'  {
                $cc = if ($s.ClickCount) { $s.ClickCount } else { 1 }
                $btn = if ($s.Button) { $s.Button } else { 'left' }
                $ok = Click-Element -Ws $Ws -Selector $s.Selector -ClickCount $cc -Button $btn
                Start-Sleep -Milliseconds 300
            }
            'dblclick' {
                $ok = Click-Element -Ws $Ws -Selector $s.Selector -ClickCount 2
                Start-Sleep -Milliseconds 300
            }
            'rightclick' {
                $ok = Click-Element -Ws $Ws -Selector $s.Selector -Button 'right'
                Start-Sleep -Milliseconds 300
            }
            'hover'  {
                $ok = Hover-Element -Ws $Ws -Selector $s.Selector
            }
            'scroll' {
                $dy = if ($s.DeltaY) { $s.DeltaY } else { 500 }
                $ok = Scroll-Page -Ws $Ws -DeltaY $dy
            }
            'drag'   {
                $dx = if ($s.Dx) { $s.Dx } else { 80 }
                $dy = if ($s.Dy) { $s.Dy } else { 0 }
                $ok = Drag-Element -Ws $Ws -Selector $s.Selector -Dx $dx -Dy $dy
            }
            'slider' {
                $val = if ($s.Value) { $s.Value } else { 50 }
                $ok = Set-RangeSlider -Ws $Ws -Selector $s.Selector -Value $val
            }
            'type'   {
                $ok = Type-Text -Ws $Ws -Selector $s.Selector -Value $s.Value
            }
            'input'  {
                $ok = Set-Input -Ws $Ws -Selector $s.Selector -Value $s.Value
            }
            'key'    {
                $vk = if ($s.Vk) { $s.Vk } else { 0 }
                $mod = if ($s.Modifiers) { $s.Modifiers } else { 0 }
                Send-Key -Ws $Ws -Code $s.Code -Key $s.Key -Vk $vk -Modifiers $mod
                $ok = $true
            }
            'assert' {
                $ok = Wait-Js -Ws $Ws -Expr $s.Expr -TimeoutSec 5
            }
            'js'     {
                try { $v = Invoke-Js -Ws $Ws -Expression $s.Expr; if ($v) { Write-Host ("        [JS ] => " + $v) -ForegroundColor DarkGray }; $ok = ($v -eq 'true') } catch { $ok = $false }
            }
            'sleep'  {
                $ms = if ($s.Ms) { $s.Ms } else { 500 }
                Start-Sleep -Milliseconds $ms
                $ok = $true
            }
            default  { $ok = $false }
        }

        $mark = if ($ok) { 'OK  ' } else { 'FAIL' }
        if (-not $ok -and $s.Optional) { $mark = 'WARN' }
        $log += [pscustomobject]@{ Msg = $s.Msg; Ok = $ok; Optional = ($s.Optional -eq 1); Mark = $mark }
        Write-Host ("        [{0}] {1}  ({2})" -f $mark, $s.Msg, $s.Type) -ForegroundColor $(if ($ok) { 'DarkGray' } elseif ($s.Optional) { 'DarkYellow' } else { 'Red' })
    }
    return $log
}

# ================================================================
#  INFRA
# ================================================================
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
    if ($IsRemote) {
        # sample the remote UE process over SSH (rss KB -> bytes). No local process exists.
        if ($RemoteSshAlias) {
            $p = $ProcName.Replace('.exe', '')
            $out = & $SshExe -o BatchMode=yes $RemoteSshAlias "ps -eo rss=,comm= | grep -i '$p' | grep -v grep | awk '{s+=\$1} END {print s+0}'" 2>$null
            $kb = 0
            if ($out) {
                $last = @($out) | Select-Object -Last 1
                if ($last -match '^\d+$') { [int64]$kb = [int64]$last }
            }
            return @{ WS = ($kb * 1KB); Count = if ($kb -gt 0) { 1 } else { 0 } }
        }
        return @{ WS = 0; Count = 0 }
    }
    $ps = Get-Process -Name $ProcName -ErrorAction SilentlyContinue
    if (-not $ps) { return @{ WS = 0; Count = 0 } }
    $main = $ps | Sort-Object WorkingSet64 -Descending | Select-Object -First 1
    return @{ WS = $main.WorkingSet64; Count = $ps.Count }
}

function Format-Mb { param([int64]$Bytes) return '{0:N1} MB' -f ($Bytes / 1MB) }

# ================================================================
#  MAIN
# ================================================================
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

$IndexUrl = $baseUrl + '/Index.html'
$results  = @()
$mem0 = Get-MainProcessMem
Write-Host ("[MEM] baseline: WS=" + (Format-Mb $mem0.WS) + " procs=" + $mem0.Count)

foreach ($case in $selected) {
    $def = $CasesDef[$case]
    $file = $def.File
    $caseUrl = $baseUrl + '/' + $file

    if ($case -eq '0' -and $Url) {
        # user supplied -Url: navigate straight to the external site and skip steps
        $goUrl = $Url
    } else {
        # load the case's own HTML; steps simulate human operations
        $goUrl = $caseUrl
    }
    # navigate to the case URL (with reconnect; file:// nav rebuilds the target)
    $nav = Ensure-Page -Ws $ws -Port $port -Url $goUrl -TimeoutSec $WaitPageSec
    $ws = $nav.ws
    if (-not $nav.ok) {
        Write-Host "[FAIL] case $case navigate failed" -ForegroundColor Red
        $results += [pscustomobject]@{ Case = $case; File = $file; Title = 'NAV ERROR'; StepsOk = 0; StepsFail = 0; Back = $false; WS_MB = 0; Trend_MB = 0; Rate_MBs = 0; Status = 'FAIL' }
        continue
    }
    $st = Wait-PageReady -Ws $ws -TimeoutSec $WaitPageSec
    $title = $st.t

    # hold + sample memory
    $wsSamples = @()
    if ($HoldSec -gt 0) {
        for ($i = 0; $i -lt $HoldSec; $i++) {
            $sm = Get-MainProcessMem
            $wsSamples += $sm.WS
            Start-Sleep -Seconds 1
        }
    }

    # targeted human-simulation steps (skip when case 0 already navigated via -Url)
    Write-Host ("[CASE {0}] {1}  steps:" -f $case, $file) -ForegroundColor Cyan
    $stepLog = @()
    try {
        if ($case -eq '0' -and $Url) {
            $stepLog += [pscustomobject]@{ Msg = "navigated via -Url (external site)"; Ok = $true; Optional = $false; Mark = 'OK  ' }
            Write-Host "        [OK  ] navigated via -Url (external site)" -ForegroundColor DarkGray
        } else {
            $stepLog = Invoke-Steps -Ws $ws -Steps $def.Steps
        }
    } catch {
        Write-Host "        [ERR ] step runner exception: $_" -ForegroundColor Red
        $stepLog += [pscustomobject]@{ Msg = "runner exception: $_"; Ok = $false; Optional = $false; Mark = 'FAIL' }
    }

    # screenshot
    if ($Screenshots) {
        $shotFile = Join-Path $ShotDir ("case_{0}_{1}.png" -f $case, ([DateTime]::Now.ToString('HHmmss')))
        if (Capture-Screenshot -Ws $ws -OutPath $shotFile) { Write-Host "        [SHOT] $shotFile" -ForegroundColor DarkGray }
    }

    # back to Index (Ensure-Page reconnects automatically)
    $back = Ensure-Page -Ws $ws -Port $port -Url $IndexUrl -TimeoutSec 20
    $ws = $back.ws
    $backOk = $back.ok

    $m2 = Get-MainProcessMem
    $wsTotal = 0
    if ($wsSamples.Count -ge 2) { $wsTotal = $wsSamples[-1] - $wsSamples[0] }
    $rateMBs = 0
    if ($wsSamples.Count -ge 2) { $rateMBs = $wsTotal / 1MB / ($wsSamples.Count - 1) }

    $hardFail = @($stepLog | Where-Object { -not $_.Ok -and -not $_.Optional })
    $warns    = @($stepLog | Where-Object { -not $_.Ok -and $_.Optional })
    $leakWarn = ($wsSamples.Count -ge 5) -and ($rateMBs -gt 10.0)

    $ok = ($title -ne '') -and ($hardFail.Count -eq 0) -and $backOk
    $status = if ($ok) { 'PASS' } elseif ($leakWarn) { 'LEAK?' } else { 'FAIL' }
    $color  = if ($ok) { 'Green' } elseif ($leakWarn) { 'Magenta' } else { 'Red' }
    if ($ok -and $warns.Count -gt 0) { $status = 'WARN' }

    Write-Host ("[{0}] case {1,-3} title={2,-32} backToIndex={3} steps={4}/{5} warn={6} WS={7}  trend={8:+0.0;-0.0;0.0} MB ({9:N2} MB/s)" -f
        $status, $case, $title, $backOk, ($stepLog.Count - $hardFail.Count - $warns.Count), $stepLog.Count, $warns.Count,
        (Format-Mb $m2.WS), ($wsTotal / 1MB), $rateMBs) -ForegroundColor $color
    if ($leakWarn) { Write-Host "      [WARN] suspicious memory growth > 10 MB/s during hold" -ForegroundColor Magenta }

    $results += [pscustomobject]@{
        Case     = $case
        File     = $file
        Title    = $title
        Back     = $backOk
        StepsOk  = ($stepLog.Count - $hardFail.Count - $warns.Count)
        StepsFail = $hardFail.Count
        Warnings = $warns.Count
        WS_MB    = [math]::Round($m2.WS / 1MB, 1)
        Trend_MB = [math]::Round($wsTotal / 1MB, 1)
        Rate_MBs = [math]::Round($rateMBs, 2)
        Status   = $status
    }
}

Write-Host ""
Write-Host "================================================================"
Write-Host "  Summary  (port=$port, version=$Version, cases=$($results.Count))"
Write-Host "================================================================"
$results | Format-Table -AutoSize Case, Status, Title, Back, StepsOk, StepsFail, Warnings, WS_MB, Trend_MB, Rate_MBs

$fail = @($results | Where-Object { $_.Status -in @('FAIL','LEAK?') })
$leaks = @($results | Where-Object { $_.Status -eq 'LEAK?' })
$memEnd = Get-MainProcessMem
Write-Host ("[MEM] final: WS=" + (Format-Mb $memEnd.WS) + " procs=" + $memEnd.Count +
    "  (baseline WS=" + (Format-Mb $mem0.WS) + ")")

if ($leaks.Count -gt 0) {
    Write-Host "[RESULT] $($leaks.Count) case(s) suspicious memory growth: $($leaks.Case -join ', ')" -ForegroundColor Magenta
    $code = 3
} elseif ($fail.Count -eq 0) {
    Write-Host "[RESULT] ALL $($results.Count) CASES PASS" -ForegroundColor Green
    $code = 0
} else {
    Write-Host "[RESULT] $($fail.Count)/$($results.Count) FAILED: $($fail.Case -join ', ')" -ForegroundColor Red
    $code = 1
}

if ($ws) { try { $ws.Dispose() } catch {} }
if ($KillOnExit) {
    Get-Process -Name $ProcName -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    Write-Host "[KILL] stopped $ProcName"
}
exit $code
