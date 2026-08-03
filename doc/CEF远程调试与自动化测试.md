# WebNativeBrowser CEF 远程调试与自动化测试

> 通过 CEF 内置的 Chrome DevTools Protocol (CDP)，无需改任何代码即可对运行中的 WebView
> 进行远程调试、页面切换、JS 注入验证和自动化回归测试。适用于 Windows 打包产物。

---

## 1. 原理

CEF 启动时会自动开放一个 **DevTools HTTP/WebSocket 端口**（插件默认范围 `9223–9262`，
从 9223 起找第一个空闲端口）。通过这个端口可以：

| 能力 | CDP 接口 |
|------|----------|
| 查看所有页面 target | `GET http://127.0.0.1:<port>/json/list` |
| 查看浏览器版本信息 | `GET http://127.0.0.1:<port>/json/version` |
| 连接页面并控制 | `ws://127.0.0.1:<port>/devtools/page/<id>` |
| 导航页面 | `Page.navigate` |
| 执行任意 JS | `Runtime.evaluate` |
| 模拟鼠标/键盘/触摸 | `Input.dispatchMouseEvent` / `dispatchKeyEvent` |
| 页面截图 | `Page.captureScreenshot` |
| 性能/内存 | `Performance.enable` / `Runtime.getHeapUsage` |

本质上就是 Chrome 远程调试（`--remote-debugging-port`）的标准协议，任何支持 CDP
的工具（Chrome DevTools、puppeteer、playwright 等）都能直接对接。

---

## 2. 快速手动调试

### 2.1 启动打包后的项目

```powershell
E:\webnativebrowser\UE51_WebNative\Release\Windows51\UE51_WebNative.exe
```

### 2.2 找到调试端口

```powershell
# 依次探测 9223-9262
for ($p = 9223; $p -le 9262; $p++) {
  try {
    $r = Invoke-WebRequest "http://127.0.0.1:$p/json/version" -TimeoutSec 1 -UseBasicParsing
    if ($r.StatusCode -eq 200) { Write-Host "DevTools port = $p"; break }
  } catch { }
}
```

### 2.3 查看当前页面

```powershell
(Invoke-WebRequest "http://127.0.0.1:9223/json/list" -UseBasicParsing).Content
```

返回 JSON 数组，取 `webSocketDebuggerUrl` 即可连接对应页面。

### 2.4 通过 CDP 切换页面（示例）

```powershell
$targets = (Invoke-WebRequest "http://127.0.0.1:9223/json/list" -UseBasicParsing).Content | ConvertFrom-Json
$target  = $targets | Where-Object { $_.type -eq 'page' } | Select-Object -First 1

$ws = New-Object System.Net.WebSockets.ClientWebSocket
$null = $ws.ConnectAsync([Uri]$target.webSocketDebuggerUrl, [Threading.CancellationToken]::None).GetAwaiter().GetResult()

# 导航到 B 站
$msg = @{ id=1; method='Page.navigate'; params=@{ url='https://www.bilibili.com' } } | ConvertTo-Json -Compress
$bytes = [Text.Encoding]::UTF8.GetBytes($msg)
$ws.SendAsync([ArraySegment[byte]]::new($bytes), [Net.WebSockets.WebSocketMessageType]::Text, $true, [Threading.CancellationToken]::None).GetAwaiter().GetResult()

# 读取响应
$buf = New-Object byte[] 8192
$res = $ws.ReceiveAsync([ArraySegment[byte]]::new($buf), [Threading.CancellationToken]::None)
$res.Wait()
[Text.Encoding]::UTF8.GetString($buf, 0, $res.Result.Count)
$ws.Dispose()
```

导航后再 `GET /json/list` 可确认页面 title / url 已切换。

---

## 3. 自动化测试脚本

### 3.1 脚本位置

```
doc\cefautomation\Run-CefAutomation.ps1
```

### 3.2 用法

```powershell
# 全部 15 个案例（自动启动 UE51）
.\Run-CefAutomation.ps1

# 指定版本
.\Run-CefAutomation.ps1 -Version 58

# 只测部分案例
.\Run-CefAutomation.ps1 -Cases 0,1,9

# 案例 0 加载指定 URL（默认 bilibili）
.\Run-CefAutomation.ps1 -Cases 0 -Url https://www.bilibili.com

# 附加到已运行的实例（不启动）
.\Run-CefAutomation.ps1 -SkipLaunch

# 测试完成后杀掉 UE 进程
.\Run-CefAutomation.ps1 -KillOnExit
```

参数一览：

| 参数 | 默认 | 说明 |
|------|------|------|
| `-Version` | `51` | UE 版本（51-58） |
| `-Cases` | `all` | 案例号，逗号分隔，如 `0,1,9` |
| `-Url` | `https://www.bilibili.com` | 案例 0 加载的外部 URL |
| `-WaitPageSec` | `25` | 单案例最长等待时间（秒） |
| `-HoldSec` | `3` | 案例加载后停留采样内存（秒） |
| `-SkipLaunch` | 关 | 不启动进程，attach 已运行的实例 |
| `-KillOnExit` | 关 | 结束时强制结束 UE 进程 |
| `-PortMin` / `-PortMax` | `9223` / `9262` | 调试端口扫描范围 |

### 3.3 执行流程

每个案例按以下流程自动测试：

```
Index.html（主界面）
   │  Page.navigate → 案例 N
   ▼
案例 N 加载 → 等待 readyState=complete
   │  等待 HoldSec 秒（期间页面活跃渲染）
   ▼
运行案例专属 JS 验证（Runtime.evaluate）
   │  Page.navigate → 返回 Index.html
   ▼
确认回到主界面 → 采样进程内存 → 下一个案例
```

**核心设计：始终以 Index.html 为主界面往返。** 案例之间通过返回主界面做隔离，
不残留上一个案例的页面状态，模拟真实用户"进案例 → 测试 → 返回"的操作路径。

### 3.4 案例清单与验证项

| 案例 | 文件 | 专项验证 |
|------|------|----------|
| 0 | WebView Loader | 导航到外部 URL（默认 B 站），读取 `location.href` |
| 1 | Message Channel | `WebNative.on` 存在、按钮数量 |
| 2 | Interaction | DOM 按钮数、canvas |
| 3 | DigitalTwin | canvas（ECharts/three 渲染容器） |
| 4 | Play Video | iframe 数量 |
| 5 | Input Tester | 键盘按键 DOM |
| 6 | Iframe Loader | 4 个独立 iframe |
| 7 | Data Dashboard | canvas + 图表容器数量 |
| 8 | 3D Globe GIS | canvas（WebGL 球体） |
| 9 | WebGL 3D Demo | canvas 能否获取 webgl context |
| 10 | Transparent Overlay | 透明控制按钮 |
| 11 | WebSocket Realtime | 连接控制按钮 |
| 12 | Performance Bench | 基准按钮 |
| 13 | WebRTC Demo | 能力检测按钮 |
| 14 | Iframe ↔ UE Bridge | iframe（桥接容器） |

### 3.5 输出示例

```
[OK] CEF devtools port = 9223
[OK] attached to: file:///.../Index.html
[MEM] baseline: WS=795.7 MB procs=2
[PASS] case 0   title=哔哩哔哩 ...      backToIndex=True WS=794.9 MB
      detail: {"url":"https://www.bilibili.com/","hasInput":false}
...
[RESULT] ALL 15 CASES PASS   （退出码 0）
```

- 退出码 `0`：全部通过
- 退出码 `1`：有案例失败
- 退出码 `2`：致命错误（找不到 exe / 端口超时等）

---

## 4. 进阶用法

### 4.1 案例专项 JS 注入

在 `Run-CefAutomation.ps1` 顶部的 `$CasesDef` 里修改 `Verify` 字段即可定制每个
案例的验证逻辑。表达式必须 `returnByValue` 可序列化（推荐用 `JSON.stringify({...})`）。

### 4.2 模拟交互（手动调试示例）

```powershell
# 在页面点击坐标 (400, 300) —— 模拟真实鼠标
$msg = @{ id=2; method='Input.dispatchMouseEvent'; params=@{
  type='mousePressed'; x=400; y=300; button='left'; clickCount=1
}} | ConvertTo-Json -Compress
# ... 发送到 webSocket（同 2.4）
```

### 4.3 监控内存增长

脚本已内置内存采样（`WS_MB` / baseline / final）。配合 `-HoldSec` 加长停留时间，
可观察单案例长时间运行的内存曲线；多次运行取差值即可判断是否有泄漏。

---

## 5. 常见问题

| 问题 | 处理 |
|------|------|
| 找不到端口 | 确认项目已启动、CEF 已初始化；日志会打印 `DevTools` 相关启动信息 |
| 端口被占用 | 插件自动跳过被占用的端口（9223 起第一个空闲），改扫描范围即可 |
| 无法 attach 页面 | 应用最小化/后台时 DevTools target 仍可用；确认 `type=page` |
| 打包版本不更新 | 案例 HTML 在 `Plugins/WebNativeBrowser/Content/webnative/html`，重新打包生效 |
| 中文 title 乱码 | 控制台编码问题，脚本输出已用 UTF-8，正常显示 |
| Linux 版本 | 原理相同（端口不变），但脚本目前面向 Windows 打包产物 |

---

## 6. 配套

- 案例 HTML 源：`UE5x_WebNative/Plugins/WebNativeBrowser/Content/webnative/html/`
- 主界面：`Index.html`（演示中心，入口）
- 打包脚本：`package_ue.bat`
