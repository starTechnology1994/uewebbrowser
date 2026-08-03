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

# 案例 0 用真实打字测试（-Url "" 时走 #urlInput 逐字符输入 → 点击 Go）
.\Run-CefAutomation.ps1 -Cases 0 -Url ""

# 附加到已运行的实例（不启动）
.\Run-CefAutomation.ps1 -SkipLaunch

# 每个案例保存 PNG 截图到 doc\cefautomation\screenshots
.\Run-CefAutomation.ps1 -Screenshots

# 测试完成后杀掉 UE 进程
.\Run-CefAutomation.ps1 -KillOnExit

# 长驻单案例观察内存曲线
.\Run-CefAutomation.ps1 -Cases 1 -HoldSec 60
```

参数一览：

| 参数 | 默认 | 说明 |
|------|------|------|
| `-Version` | `51` | UE 版本（51-58） |
| `-Cases` | `all` | 案例号，逗号分隔，如 `0,1,9` |
| `-Url` | `https://www.bilibili.com` | 案例 0 的外部 URL；传空串 `""` 则改为真实打字测试 |
| `-WaitPageSec` | `25` | 单案例最长等待时间（秒） |
| `-HoldSec` | `3` | 案例加载后停留采样内存（秒） |
| `-SkipLaunch` | 关 | 不启动进程，attach 已运行的实例 |
| `-Screenshots` | 关 | 每个案例测试后保存 PNG 到 `doc\cefautomation\screenshots` |
| `-KillOnExit` | 关 | 结束时强制结束 UE 进程 |
| `-PortMin` / `-PortMax` | `9223` / `9262` | 调试端口扫描范围 |

### 3.3 执行流程

每个案例按以下流程自动测试：

```
Index.html（主界面）
   │  Ensure-Page：导航 → 校验 URL（file:// 导航会重建 DevTools target，自动重连）
   ▼
案例 N 加载 → 等待 readyState=complete
   │  等待 HoldSec 秒（期间采样内存）
   ▼
执行案例 Steps（模拟人工操作 + 断言，见 4.1）
   │  可选：Page.captureScreenshot 保存 PNG
   ▼
Ensure-Page：返回 Index.html（同样自动重连）
   ▼
确认回到主界面 → 采样进程内存 → 下一个案例
```

**核心设计：始终以 Index.html 为主界面往返。** 案例之间通过返回主界面做隔离，
不残留上一个案例的页面状态，模拟真实用户"进案例 → 测试 → 返回"的操作路径。

> 注意：导航 `file://` 页面时 CEF 会重建 DevTools target，旧 WebSocket 立即失效。
> 脚本用 `Ensure-Page` 统一处理：断言连接 → 断线自动重连 → 校验 `location.href`
> 是否为目标页面，因此导航/返回在 CEF 下是可靠的。

### 3.4 案例清单与验证项

每个案例在 `$CasesDef` 中定义自己的 `Steps`，通过 **CDP Input 域模拟真实人工操作**
（鼠标点击/拖拽/滚轮/键盘打字）后再用 JS 断言结果：

| 案例 | 文件 | 专项验证（模拟人工操作） |
|------|------|----------|
| 0 | WebView Loader | 逐字符输入 URL 并点击 Go，页面导航到输入地址 |
| 1 | Message Channel | 输入发送次数 100，点击 Send，JS→UE 循环启动 |
| 2 | Interaction | 拖拽音量滑条、打开自定义下拉选择 Beta |
| 3 | DigitalTwin | 点击 Open Video 打开视频浮层（show 类） |
| 4 | Play Video | 点击 Load 注入视频 iframe |
| 5 | Input Tester | 点击页面聚焦后按 A 键，事件列表出现 keydown |
| 6 | Iframe Loader | iframe 区域加载完成 |
| 7 | Data Dashboard | ECharts canvas 渲染 + 鼠标滚轮滚动仪表板 |
| 8 | 3D Globe GIS | 点击自动旋转 + 悬停/拖拽地球（可选） |
| 9 | WebGL 3D Demo | canvas 能取到 webgl/webgl2 上下文 |
| 10 | Transparent Overlay | 真实鼠标拖拽滑条到精确值 128 |
| 11 | WebSocket Realtime | 点击 Connect，WebSocket 连接成功 |
| 12 | Performance Bench | 点击 Run 启动基准（状态 != Idle） |
| 13 | WebRTC Demo | 摄像头/录屏能力按钮存在 |
| 14 | Iframe ↔ UE Bridge | 桥接 iframe 注入完成 |

### 3.5 输出示例

```
[OK] CEF devtools port = 9223
[OK] attached to: file:///.../Index.html
[MEM] baseline: WS=795.7 MB procs=2
[PASS] case 0   title=哔哩哔哩 ...      backToIndex=True WS=794.9 MB  trend=+0.8 MB  (0.11 MB/s)
      detail: {"url":"https://www.bilibili.com/","hasInput":false}
...
[RESULT] ALL 15 CASES PASS   （退出码 0）
```

- 退出码 `0`：全部通过
- 退出码 `1`：有案例失败
- 退出码 `2`：致命错误（找不到 exe / 端口超时等）
- 退出码 `3`：检测到可疑内存增长（LEAK?）

### 内存监控说明

脚本在每个案例的 `HoldSec` 停留期间按秒采样主进程 WorkingSet：

| 输出字段 | 含义 |
|----------|------|
| `baseline` | 测试开始时内存 |
| `trend` / `Rate_MBs` | 案例停留期间的增量与每秒增长率 |
| `final` | 全部案例结束后内存 |

- 增长率 `> 10 MB/s` 且采样点 ≥ 5 时标记为 **LEAK?**（洋红色），退出码 3
- 配合 `-HoldSec 60` 可对单个案例长时间驻留观察内存曲线，用于泄漏定位：
  ```powershell
  .\Run-CefAutomation.ps1 -Cases 1 -HoldSec 60 -Url https://www.bilibili.com
  ```

---

## 4. 进阶用法

### 4.1 案例 Steps 定义（模拟人工测试）

在 `Run-CefAutomation.ps1` 顶部的 `$CasesDef` 里为每个案例配置 `Steps` 数组。
每一步都是"模拟人工操作 + 断言"，脚本用 CDP `Input` 域发出**真实鼠标/键盘事件**
（不是 JS 注入），页面收到的就是用户真实操作：

| 步骤类型 | 参数 | 行为 |
|----------|------|------|
| `wait` | `Selector` | 等待元素出现 |
| `waitJs` | `Expr` | 轮询 JS 表达式为真（表达式须为纯表达式/IIFE，勿用顶层 `var` 语句） |
| `click` | `Selector` | 真实鼠标点击（`ClickCount` 双击、`Button` 右键） |
| `dblclick` | `Selector` | 真实双击 |
| `rightclick` | `Selector` | 真实右键 |
| `hover` | `Selector` | 悬停并停留 250ms |
| `scroll` | `DeltaY` | 鼠标滚轮分 6 步滚动 |
| `drag` | `Selector;Dx;Dy` | 分 8 步带抖动拖拽（模拟人手轨迹） |
| `slider` | `Selector;Value` | 两段式把 range 滑块精确拖到指定值（含 thumb 半宽修正） |
| `type` | `Selector;Value` | 点击聚焦 → Ctrl+A → 逐字符真实打字（带人类随机延迟） |
| `input` | `Selector;Value` | JS 赋值兜底（不触发真实按键） |
| `key` | `Code;Key;Vk` | 真实按键（`rawKeyDown` 保证页面收到 keydown） |
| `assert` | `Expr;Msg` | 断言 JS 表达式为真 |
| `js` | `Expr` | 执行 JS 并打印返回值 |
| `sleep` | `Ms` | 等待 |

- 步骤加 `Optional=1` 时失败只记 WARN，不判 FAIL
- `waitJs` 的表达式必须是合法表达式（`var` 声明语句被 `!!()` 包裹会产生 SyntaxError，
  脚本检测到会立刻标红并在控制台打印异常文本）

示例：

```powershell
'5' = @{
    File  = '5_InputTester.html'
    Steps = @(
        @{ Type = 'wait';  Selector = '#keyboard'; Msg = 'visual keyboard ready' }
        @{ Type = 'click'; Selector = 'body';      Msg = 'click page to gain focus' }
        @{ Type = 'key';   Code = 'KeyA'; Key = 'a'; Vk = 65; Msg = 'press key A' }
        @{ Type = 'waitJs'; Expr = 'document.querySelectorAll("#eventList .evt-type.kd").length > 0'; TimeoutSec = 8; Msg = 'keydown logged' }
    )
}
```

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

### 4.4 远程调试（SSH 隧道操控远程机器）

**原理**：CDP 走 HTTP/WebSocket，端口可被 SSH 隧道转发到本机。脚本 attach 本地隧道
端口，用与本地完全相同的 **CDP 真实鼠标/键盘事件**操控远程 UE 页面——事件由远程 CEF
分发，等价于在远程机器上模拟人工测试（Linux/Windows 产物均可）。

**远程机器准备**：

```bash
# 1. 部署 UE Linux 打包产物（确保 15 个案例 HTML 齐全）
# 2. 启动 UE（GUI 会话下），确认 DevTools 端口在监听
ss -tln | grep 92           # 应看到 922x
```

**本机建隧道**（把远程 9223 转发到本地 9223，保持运行）：

```powershell
ssh -N -L 9223:127.0.0.1:9223 kylin-pc
```

**运行脚本**（必须 `-SkipLaunch`）：

```powershell
.\Run-CefAutomation.ps1 -SkipLaunch `
  -RemoteBaseUrl "file:///home/pc/TestWeb/Linux51/UE51_WebNative/Plugins/WebNativeBrowser/Content/webnative/html" `
  -RemoteSshAlias kylin-pc
```

新增参数：

| 参数 | 说明 |
|------|------|
| `-RemoteBaseUrl` | 远程 HTML 目录的 `file:///` 前缀，脚本据此构造案例 URL（必填启用远程模式） |
| `-RemoteSshAlias` | SSH 别名；提供后内存监控改为 ssh 采样远程进程 RSS |
| `-SshExe` | ssh 可执行文件路径（默认 `C:\Program Files\Git\usr\bin\ssh.exe`） |

注意事项：

- 远程模式必须 `-SkipLaunch`（脚本无法远程启动进程，需先在远程手动启动 UE）
- 不提供 `-RemoteSshAlias` 时内存监控显示 0（本地无进程）
- `-KillOnExit` 在远程模式不生效（不会杀远程进程）
- 隧道建议固定用本地 9223（脚本端口扫描从 9223 起）；若本地也在跑 UE，
  改用 `-L 9224:127.0.0.1:9223` 并把本地 UE 停掉或换个端口段

---

## 5. 常见问题

| 问题 | 处理 |
|------|------|
| 找不到端口 | 确认项目已启动、CEF 已初始化；日志会打印 `DevTools` 相关启动信息 |
| 端口被占用 | 插件自动跳过被占用的端口（9223 起第一个空闲），改扫描范围即可 |
| 无法 attach 页面 | 应用最小化/后台时 DevTools target 仍可用；确认 `type=page` |
| 打包版本不更新 | 案例 HTML 在 `Plugins/WebNativeBrowser/Content/webnative/html`，重新打包生效 |
| 中文 title 乱码 | 控制台编码问题，脚本输出已用 UTF-8，正常显示 |
| Linux 版本 | 原理相同（端口不变）。Windows 脚本已支持远程模式：SSH 隧道转发 + `-RemoteBaseUrl`/`-RemoteSshAlias`（见 4.4） |

---

## 6. 配套

- 案例 HTML 源：`UE5x_WebNative/Plugins/WebNativeBrowser/Content/webnative/html/`
- 主界面：`Index.html`（演示中心，入口）
- 打包脚本：`package_ue.bat`
