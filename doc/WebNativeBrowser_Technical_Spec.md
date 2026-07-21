# WebNativeBrowser 插件技术方案文档

> 版本：基于 UE 5.8 分支代码整理
> 插件路径：`e:\GitProjects\SmartFactory\UE5_8Webview\Plugins\WebNativeBrowser`

---

## 1. 概述

WebNativeBrowser 是一个面向 Unreal Engine 5 的 CEF（Chromium Embedded Framework）网页浏览器插件，支持在 UMG / Slate 中嵌入 Web 页面，并提供 GPU 加速渲染、鼠标穿透、高速 JS-UE 双向消息通道等能力。

### 1.1 主要特性

- **多平台**：Windows（D3D11 / D3D12 RHI）、Linux（Vulkan RHI + DMA-BUF）。
- **GPU 加速渲染**：Windows 下通过 D3D11/D3D12 共享纹理实现零拷贝合成；Linux 下通过 Vulkan DMA-BUF import。
- **CPU 回退**：当 GPU 路径不可用或崩溃时自动回退到 CEF `OnPaint` CPU 路径。
- **鼠标穿透（Alpha Hit-Test）**：根据网页像素 alpha 值决定是否将鼠标事件透传给下层 UI。
- **高速消息通道**：使用 CEF Native Helper + 共享内存批量消息，替代 `console.log` 字符串桥。
- **UMG 集成**：提供 `UWebNativeBrowserWidget` Blueprint 可用控件。

---

## 2. 架构设计

### 2.1 模块分层

```
┌─────────────────────────────────────────────────────────────┐
│  UMG / Slate 层                                              │
│  UWebNativeBrowserWidget  (WebNativeBrowserWidget.cpp/.h)           │
└───────────────────────┬─────────────────────────────────────┘
                        │ RebuildWidget()
┌───────────────────────▼─────────────────────────────────────┐
│  Slate 控件层                                                │
│  SWebNativeBrowser  (SWebNativeBrowser.cpp/.h)                      │
│  - 生命周期、尺寸管理、输入事件、渲染提交                     │
└───────────────────────┬─────────────────────────────────────┘
                        │ 内部 FImpl 实现
┌───────────────────────▼─────────────────────────────────────┐
│  CEF Browser 层                                              │
│  SWebNativeBrowser::FImpl                                        │
│  - CefBrowserHost 创建/销毁                                  │
│  - CefRenderHandler 回调 (OnPaint / OnAcceleratedPaint)     │
│  - CefLoadHandler / CefLifeSpanHandler / etc.               │
└───────────────────────┬─────────────────────────────────────┘
                        │ 共享纹理 / DMA-BUF
┌───────────────────────▼─────────────────────────────────────┐
│  RHI 适配层                                                  │
│  FWebNativeBrowserRHIHelper  (WebNativeBrowserRHIHelper.cpp/.h)     │
│  - D3D11 / D3D12 / Vulkan 资源创建与拷贝                     │
│  - WebNativeRHICompat 跨 UE 版本兼容 shim                        │
└─────────────────────────────────────────────────────────────┘
                        │ 子进程
┌───────────────────────▼─────────────────────────────────────┐
│  CEF Helper 进程                                             │
│  WebNativeBrowserHelper  (Source/WebNativeBrowserHelper/...)      │
│  - Render Process: V8 注入、消息批处理、UE->JS 派发           │
└─────────────────────────────────────────────────────────────┘
```

### 2.2 核心类职责

| 类/文件 | 职责 |
|---------|------|
| `FWebNativeBrowserModule` (`WebNativeBrowserModule.cpp/.h`) | CEF 全局初始化、运行时选项、子进程清理、子进程路径解析。 |
| `UWebNativeBrowserWidget` (`WebNativeBrowserWidget.cpp/.h`) | UMG 包装，Blueprint 暴露的属性与方法，创建 `SWebNativeBrowser`。 |
| `SWebNativeBrowser` (`SWebNativeBrowser.cpp/.h`) | Slate 控件核心：尺寸 Tick、输入转发、渲染提交、alpha 命中测试缓存。 |
| `SWebNativeBrowser::FImpl` (`SWebNativeBrowser.cpp`) | `CefClient` 实现，处理 Browser 回调，桥接 CEF 与 Slate。 |
| `FWebNativeBrowserRHIHelper` (`WebNativeBrowserRHIHelper.cpp/.h`) | 跨 RHI 共享纹理 / DMA-BUF 创建、拷贝、读回 alpha。 |
| `FWebNativeRHICompat` (`WebNativeBrowserRHIHelper.h`) | 兼容 UE 5.1-5.8 的 RHI API 差异（`RHIRunOnQueue` 等）。 |
| `FWebNativeHelperApp` (`WebNativeBrowserHelper.cpp`) | CEF render process helper，注入 JS bridge，批量消息。 |

### 2.3 进程模型

- **Browser Process**：运行在主进程（UE Editor / Game）。
- **Render Process**：`WebNativeBrowserHelper.exe`（Win）/ `WebNativeBrowserHelper`（Linux），每个 browser 一个 render process。
- **GPU Process**：由 CEF 内部启动，负责网页的 GPU 合成与共享纹理产出。

CEF 初始化参数：

```cpp
CefSettings Settings;
Settings.no_sandbox = true;
Settings.windowless_rendering_enabled = true;
Settings.multi_threaded_message_loop = true;
Settings.remote_debugging_port = 9223;
```

---

## 3. CEF 初始化与运行时

### 3.1 启动流程

1. `FWebNativeBrowserModule::StartupModule()` 注册 `OnPreExit` 清理回调。
2. 第一次创建 `UWebNativeBrowserWidget` 时，调用 `FWebNativeBrowserModule::EnsureCefInitialized()`。
3. 解析 CEF 运行时目录：`Plugins/WebNativeBrowser/Binaries/ThirdParty/CEF/{Win64,Linux}`。
4. Windows 调用 `AddDllDirectory`；Linux 设置 `LD_LIBRARY_PATH` 并 `dlopen(libcef.so)`。
5. 构造 `CefSettings`，配置 `browser_subprocess_path`、`resources_dir_path`、`cache_path` 等。
6. 调用 `CefInitialize()`，传入 `FWebNativeBrowserBrowserApp`。

### 3.2 子进程管理

- `GetCefHelperPath()` 返回 `WebNativeBrowserHelper.exe` / `WebNativeBrowserHelper`。
- `bUsingNativeHelper` 标记使用原生 helper（而非旧版 `console.log` 桥）。
- `ShutdownModule()` / `KillResidualCefSubprocesses()` 在退出时遍历进程树，终止残留子进程。

### 3.3 运行时选项

`FWebNativeBrowserRuntimeOptions` 支持：

- `bClearCache` / `bClearLog`
- `bOffGpu`：强制关闭 CEF GPU 进程（软件渲染）。
- `bTouch`：启用触摸事件。
- `bKeyboardF5` / `bCtrlScale`：F5 刷新、Ctrl + 滚轮缩放。
- 权限开关：麦克风、摄像头、剪贴板、地理位置、通知、文件系统等。
- `CefCoreArgs` / `CefArgs`：额外命令行参数。

---

## 4. 渲染管线

### 4.1 整体流程

1. CEF GPU 进程渲染网页，产生一帧。
2. 如果启用 GPU 加速：
   - Windows：调用 `OnAcceleratedPaint`，传入 `shared_texture_handle`。
   - Linux：调用 `OnAcceleratedPaint`，传入 DMA-BUF plane fd。
3. 插件将帧拷贝到 UE Slate Texture。
4. `SWebNativeBrowser::OnPaint` 把 Texture 作为 `FSlateBrush` 绘制到 Slate。
5. 如果 GPU 路径失败且允许回退：自动销毁 browser 并以 CPU `OnPaint` 重建。

### 4.2 Windows D3D11 RHI 路径

```
CEF GPU D3D11 shared texture (legacy shared handle)
        ↓ OpenSharedResource
Private D3D11 device
        ↓ CopySubresourceRegion
UE D3D11 Slate texture
```

关键代码：`FWebNativeBrowserRHIHelper::CopySharedTextureSync()`。

- UE Slate texture 创建时带 `TexCreate_Shared` flag。
- `EnsureShareable()` 调用 `IDXGIResource::GetSharedHandle()` 获取 legacy handle。
- 私有 D3D11 设备打开 CEF 与 UE 的共享纹理后执行 `CopySubresourceRegion`。
- copy box 被 clamp 到源/目标纹理实际尺寸，避免越界。

### 4.3 Windows D3D12 RHI 路径（当前实现）

```
CEF GPU D3D11 shared texture (NT handle)
        ↓ ID3D12Device::OpenSharedHandle
ID3D12Resource (on UE D3D12 device)
        ↓ RHICreateTexture2DFromResource → FRHITexture
        ↓ ENQUEUE_RENDER_COMMAND + RHICmdList.CopyTexture
UE D3D12 Slate texture
```

关键代码：`FWebNativeBrowserRHIHelper::CopySharedTextureD3D12RHI()`。

- UE Slate texture 创建时带 `TexCreate_Shared` flag，使底层 heap 支持 `CreateSharedHandle`。
- `EnsureShareable()` 调用 `ID3D12Device::CreateSharedHandle()` 导出 NT handle。
- CEF 的 NT handle 在 `OnAcceleratedPaint` 返回后会被回收，因此在回调线程先 `DuplicateHandle()`。
- 在 CEF IPC 线程：
  1. `OpenSharedHandle` 打开 CEF D3D11 共享纹理。
  2. `RHICreateTexture2DFromResource` 包装为 `FRHITexture`。
  3. 读取 `D3D12_RESOURCE_DESC` 获取实际源尺寸，将 copy region clamp 到源尺寸。
  4. `ENQUEUE_RENDER_COMMAND` 提交 `RHICmdList.CopyTexture()`，由 UE D3D12 RHI 自动管理 barrier。
- 此路径不直接向 UE D3D12 command queue 插 barrier，避免了之前 D3D12 native copy 崩溃。

### 4.4 Linux Vulkan RHI 路径

```
CEF GPU native pixmap (DMA-BUF fd)
        ↓ dup(fd) + vkGetMemoryFdPropertiesKHR
VkImage + VkDeviceMemory (import)
        ↓ Vulkan command buffer blit
UE Vulkan Slate texture
```

关键代码：`FWebNativeBrowserRHIHelper::CopyDmaBufTextureSync()`。

- 从 `IVulkanDynamicRHI` 公共接口获取 device / queue / physical device。
- 动态加载 Vulkan 函数（UE 定义 `VK_NO_PROTOTYPES`）。
- 对 DMA-BUF fd 调用 `dup()`，避免 CEF 关闭 fd 与 Vulkan import 冲突。
- 创建 `VkImage`（带 `VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT`），import memory。
- 使用临时 command buffer：
  - source layout undefined → `TRANSFER_SRC_OPTIMAL`
  - dest layout undefined → `TRANSFER_DST_OPTIMAL`
  - `vkCmdBlitImage`
  - dest layout → `SHADER_READ_ONLY_OPTIMAL`
- `vkQueueSubmit` + `vkWaitForFences` 同步完成。

### 4.5 CPU 回退路径

当 `FWebNativeBrowserRHIHelper::IsSupported()` 返回 false、或 GPU copy 连续失败、或命令行带 `-nodtcefaccelpaint` 时：

- `CefRenderHandler::OnPaint()` 接收 CPU 端 BGRA buffer。
- 将 buffer 上传到 UE Slate texture（`CreateTexture` + full/partial upload）。
- 自动触发条件：
  - `CopySharedTextureSync` 失败且 `bAllowCpuRenderFallback == true`。
  - D3D11 private device 被移除（`bD3DDeviceRemoved`）。
  - Linux DMA-BUF import 失败。

---

## 5. 输入与交互

### 5.1 鼠标事件

`SWebNativeBrowser` 重写了 Slate 鼠标回调：

| Slate 回调 | CEF API | 说明 |
|------------|---------|------|
| `OnMouseButtonDown` | `SendMouseClickEvent(..., MBT_LEFT, false, count)` | 左键按下，count 区分单击/双击 |
| `OnMouseButtonDoubleClick` | `SendMouseClickEvent(..., MBT_LEFT, false, 2)` | 双击 |
| `OnMouseButtonUp` | `SendMouseClickEvent(..., MBT_LEFT, true, 1)` | 左键释放 |
| `OnMouseMove` | `SendMouseMoveEvent` | 鼠标移动 |
| `OnMouseLeave` | `SendMouseMoveEvent(x=-1, y=-1, leave=true)` | 离开控件 |
| `OnMouseWheel` | `SendMouseWheelEvent` | 滚轮，delta × 120 |

坐标转换：`GetBrowserPoint()` 将屏幕空间坐标转换为控件本地坐标，再按 `ViewSize / LocalSize` 比例映射到 CEF 视图坐标，并 clamp 到 `[0, ViewSize-1]`。

```cpp
const FVector2D Local = MyGeometry.AbsoluteToLocal(ScreenPosition);
const float ScaleX = static_cast<float>(ViewSize.X) / LocalSize.X;
const float ScaleY = static_cast<float>(ViewSize.Y) / LocalSize.Y;
return FIntPoint(
    FMath::Clamp(FMath::RoundToInt(Local.X * ScaleX), 0, ViewSize.X - 1),
    FMath::Clamp(FMath::RoundToInt(Local.Y * ScaleY), 0, ViewSize.Y - 1));
```

Modifier 转换：`GetMouseModifiers()` 将 UE 的 Shift/Ctrl/Alt/Meta 映射为 CEF `EVENTFLAG_*`。

### 5.2 键盘事件

- `OnKeyDown` / `OnKeyUp`：转换为 CEF `CefKeyEvent`，设置 `windows_key_code` / `native_key_code` / `modifiers` / `is_system_key`。
- `OnCharacter`：转换为 `KEYEVENT_CHAR`，设置 `character` / `unmodified_character`。
- `SupportsKeyboardFocus()` 返回 true，支持聚焦。
- `OnFocusChanging` / `SetFocus` 调用 `CefBrowserHost::SetFocus(true/false)`。

### 5.3 透明点击穿透（Mouse Transparency）

实现类：`SWebNativeBrowser` 中的 `HitTestAlphaCache`。

#### CPU 路径

`StoreHitTestAlpha()` 从 `OnPaint` 的 BGRA buffer 提取 alpha：

- 按 `HitTestAlphaBlockSize` 分块（默认 1-16）。
- 每块取最大 alpha 值，存入 `HitTestAlpha` 数组。
- 仅更新 dirty rects，避免全量重建。

#### GPU 路径

`ReadAcceleratedHitTestAlpha()`：

- 维护 `HitTestAlpha` / `HitTestAlphaKnown` 缓存。
- 未知块通过 `RHIHelper->ReadTextureAlpha()` 读回该块 alpha（D3D11 staging texture + Map）。
- 限制读回频率：每块最多 240 Hz。
- `InvalidateAcceleratedHitTestAlpha()` 在收到新帧 dirty rects 时标记对应缓存块失效。

#### 命中判断

`ShouldMouseEventPassThrough()`：

- 如果 `bEnableMouseTransparency == false` 或当前捕获了鼠标，不透传。
- 否则读取该点 alpha，若 `Alpha <= MouseTransparencyAlphaThreshold`（默认 0-255）则透传。

---

## 6. 高速消息通道

### 6.1 两种模式

| 模式 | 机制 | 路径 |
|------|------|------|
| Legacy Console Bridge | JS `console.log` 输出前缀字符串，主进程解析 | `window.WebNative.send` → `console.log(__FA_CEF_WEBVIEW_MESSAGE__:...) → OnConsoleMessage` |
| Native Helper Bridge | CEF `CefProcessMessage` + 共享内存批量消息 | `window.WebNativeNativeFlush` → V8 handler → `CefSharedProcessMessageBuilder` |

`bUseNativeMessageBridge` 由 `FWebNativeBrowserModule::IsUsingNativeHelper()` 决定；只要 helper 可执行即启用 native bridge。

### 6.2 JS → UE

#### Native bridge 注入

Helper render process 在 `OnContextCreated` 中：

1. 注册 V8 函数 `WebNativeNativeFlush`。
2. 注入 `WNNativeBridgeScript`，创建 `window.WebNative`：
   - `on/off/send/__receive`
   - `send()` 将消息加入 pending 队列，通过 `queueMicrotask` 批量 flush。
   - 批量上限：`maxMessagesPerFlush = 4096`，`maxCharsPerFlush = 4 MB`。

#### 批量共享内存消息格式

`BuildSharedMessage()` 构造二进制消息：

```
[uint32 Magic=0x42464346]  // 'FACB'
[uint32 Version=1]
[uint32 Count]
for each message:
  [uint32 NameLength]
  [uint32 BodyLength]
  [Name bytes]
  [Body bytes]
```

- 使用 `CefSharedProcessMessageBuilder` 分配共享内存。
- 上限 `WNMaxSharedBatchBytes = 64 MB`。
- 超出大小时 fallback 为单条 `WN::JS_TO_UE` 消息。

#### 主进程接收

`FImpl::OnProcessMessageReceived()`：

- 处理 `WN::JS_TO_UE` 单条消息。
- 处理 `WN::JS_TO_UE_SHARED` 批量消息：`HandleSharedBatchMessage()` 解析二进制并 `EnqueueMessage()`。
- `DrainQueuedMessages()` 每帧最多分发 `MessageDispatchBudgetPerFrame` 条（默认 512），避免单帧阻塞。

### 6.3 UE → JS

主进程：`SendMessageToJavaScript()`：

- Native bridge：构造 `WN::UE_TO_JS` process message，传 `FunctionName` 和 `MessageBody`。
- Helper render process 收到后执行 `MakeDispatchScript()`，调用 `window.WebNative.__receive(payload)`。

### 6.4 Legacy Console Bridge

当 native helper 不可用时启用：

- JS `window.WebNative.send()` 输出 `__FA_CEF_WEBVIEW_MESSAGE__:<json>`。
- 主进程 `OnConsoleMessage()` 解析前缀，提取 functionName / messageBody。
- 性能低于 native bridge，主要用于兼容/调试。

---

## 7. UMG 集成

### 7.1 蓝图控件

`UWebNativeBrowserWidget` 继承 `UWidget`，主要暴露：

| 属性/方法 | 说明 |
|-----------|------|
| `InitialURL` | 初始 URL |
| `ViewSize` | 渲染/控件尺寸 |
| `FrameRate` | CEF 渲染帧率 |
| `bUseGpuAcceleratedRendering` | 是否启用 GPU 加速 |
| `bAllowCpuRenderFallback` | GPU 失败是否允许 CPU 回退 |
| `bEnableMouseTransparency` / `MouseTransparencyAlphaThreshold` | 鼠标穿透 |
| `bAutoResizeToWidget` | 是否跟随 UMG 容器尺寸 |
| `MessageDispatchBudgetPerFrame` | 每帧最大分发消息数 |
| `LoadURL` / `ExecuteJavaScript` / `SendMessageToJavaScript` | Blueprint 可调 |
| `ShowDevTools` / `CloseDevTools` / `ToggleDevTools` | 调试工具 |
| `OnMessageReceived` / `OnLoadStateChanged` / `OnUrlChanged` / `OnBeforePopup` | 事件委托 |

### 7.2 尺寸策略

- `bAutoResizeToWidget = true`（默认）：`Tick()` 读取 `AllottedGeometry.GetLocalSize()`，调用 `SetViewSize()`。
- `bAutoResizeToWidget = false`：保持固定 `ViewSize`。
- `SetViewSize()`：
  1. 更新 `ViewSize`。
  2. 重新创建 `AcceleratedTexture` / CPU texture。
  3. 调用 `CefBrowserHost::WasResized()`。
  4. `GetViewRect()` 在 CEF 回调中返回新的 `ViewSize`。

### 7.3 设计时（Designer）

`RebuildWidget()` 检测到 `IsDesignTime()` 时不创建真实 CEF browser，返回一个固定尺寸的 `SBox`，避免在编辑器内启动子进程。

---

## 8. 跨平台兼容性

### 8.1 RHI 分发

`FWebNativeBrowserRHIHelper::IsSupported()`：

```cpp
#if PLATFORM_WINDOWS
    return RHIType == D3D11 || RHIType == D3D12;
#elif PLATFORM_LINUX
    return RHIType == Vulkan;
#else
    return false;
#endif
```

### 8.2 Windows D3D11 vs D3D12 差异

| 项目 | D3D11 | D3D12 |
|------|-------|-------|
| 共享句柄类型 | Legacy shared handle (`IDXGIResource::GetSharedHandle`) | NT handle (`ID3D12Device::CreateSharedHandle`) |
| 打开方式 | `ID3D11Device::OpenSharedResource` | `ID3D12Device::OpenSharedHandle` + `RHICreateTexture2DFromResource` |
| Copy API | `CopySubresourceRegion` (private D3D11 device) | `RHICmdList.CopyTexture` via UE RHI |
| 同步 | D3D11 runtime 隐式 | `ENQUEUE_RENDER_COMMAND` 让 UE queue 执行 |
| 稳定性 | 高 | 跨 API，依赖驱动 |

### 8.3 Linux Vulkan DMA-BUF 条件

- 需要 CEF 支持 native pixmap `OnAcceleratedPaint`（CEF 144+）。
- 需要 Vulkan 扩展：`VK_EXT_external_memory_dma_buf`。
- 使用公共 `IVulkanDynamicRHI` 接口，兼容 UE 5.1-5.8。
- 若初始化失败自动回退 CPU `OnPaint`。

### 8.4 WebNativeRHICompat shim

处理 UE 版本差异：

- D3D12：`RHIGetDevice_NoMGPU()` (5.5+) vs `RHIGetDevice(0)` (旧)。
- Vulkan：`RHIRunOnQueue()` (5.5+) vs 直接 `vkQueueSubmit` (旧)。
- Vulkan：`RHIGetLoadedDeviceExtensions()` (5.5+) vs `RHIGetAllDeviceExtensions()` (旧)。

---

## 9. 性能与分辨率

### 9.1 带宽估算

假设 BGRA 8888：

| 分辨率 | 每帧像素 | 每帧显存 | 60fps 带宽 |
|--------|----------|----------|-----------|
| 1080p | 2.07 M | 8 MB | 480 MB/s |
| 2K (2560×1440) | 3.69 M | 14.8 MB | 886 MB/s |
| 4K (3840×2160) | 8.29 M | 33.2 MB | 1.99 GB/s |

### 9.2 渲染分辨率 vs 显示分辨率

当前 `ViewSize` 同时控制：

- CEF 渲染分辨率（`GetViewRect`）。
- Slate 控件期望尺寸（`ComputeDesiredSize`）。
- 鼠标坐标映射基准。

若要实现“容器 4K 显示但 CEF 2K 渲染以降低 GPU 压力”，需要引入独立的 `RenderSize`：

- `RenderSize` → `GetViewRect` / texture 创建 / 鼠标坐标映射。
- `ViewSize` → Slate 显示尺寸。
- Slate brush 会自动拉伸 texture，实现低分辨率渲染高分辨率显示。

### 9.3 CEF 分辨率上限

- CEF/Chromium 本身无硬编码上限。
- D3D11/D3D12/Vulkan texture 最大通常为 16384×16384。
- 实际限制来自显存、GPU 合成能力、copy 带宽。

---

## 10. 调试与日志

### 10.1 日志分类

- `LogWebNative`：主日志，browser 生命周期、渲染模式切换、URL 加载等。
- `LogTemp`：RHIHelper 内部日志，共享纹理打开/拷贝失败、设备移除等。
- CEF 日志：`Saved/Logs/cef/cef.log`。

### 10.2 关键日志

```text
WebNativeBrowser: CEF initialized, Chromium ..., subprocess=..., native bridge=...
WebNativeBrowser: OnAcceleratedPaint (Win) type=0, frame#N, handle=..., hasSourceSize=1
WebNativeBrowser: unable to create the GPU WebView texture. Browser will fall back to CPU rendering when possible.
WebNativeBrowser: CEF accelerated frame copy failed and CPU fallback is disabled.
WebNativeBrowser: D3D12 OpenSharedHandle failed: hr=...
```

### 10.3 调试工具

- `ShowDevTools()`：打开 CEF DevTools。
- `remote_debugging_port = 9223`：可通过 `http://localhost:9223` 外部访问。
- 命令行开关：
  - `-nodtcefaccelpaint`：强制禁用 GPU 加速。
  - `-d3d11`：强制 UE 使用 D3D11 RHI。

---

## 11. 已知问题与限制

### 11.1 D3D12 跨 API 共享

- CEF 内部使用 D3D11，UE 使用 D3D12，共享纹理依赖 NT handle。
- 部分驱动/硬件组合下可能出现 `DXGI_ERROR_DEVICE_HUNG`（`0x887a0006`）或 `DEVICE_REMOVED`。
- 当前解决方案：D3D12 下通过 `RHICreateTexture2DFromResource` + `RHICmdList.CopyTexture` 让 UE RHI 管理 barrier，避免插件直接操作 D3D12 command queue。

### 11.2 CEF 异步 resize

- `WasResized()` 后 CEF 可能仍用旧尺寸渲染一两帧。
- 当前处理：在 `CopySharedTextureD3D12RHI` 中 clamp copy region 到实际源尺寸，避免越界 assert。
- 理想方案：`OnAcceleratedPaint` 中校验 `source_size` 与 `ViewSize` 一致，否则跳过该帧。

### 11.3 Linux 限制

- 仅支持单平面 BGRA DMA-BUF；多平面 YUV 格式未实现。
- 依赖 Vulkan RHI 公共接口，未来 UE 版本需验证兼容性。

### 11.4 鼠标坐标缩放

- 当前 `GetBrowserPoint` 基于 `ViewSize / LocalSize` 等比缩放。
- 引入独立 `RenderSize` 后，鼠标坐标需要按比例从显示坐标映射到渲染坐标。

---

## 12. 附录：关键文件清单

| 文件 | 说明 |
|------|------|
| `Source/WebNativeBrowser/Private/SWebNativeBrowser.cpp/.h` | Slate 控件与 CEF browser 实现 |
| `Source/WebNativeBrowser/Private/WebNativeBrowserWidget.cpp/.h` | UMG 包装 |
| `Source/WebNativeBrowser/Private/WebNativeBrowserModule.cpp/.h` | CEF 全局初始化与子进程管理 |
| `Source/WebNativeBrowser/Private/WebNativeBrowserRHIHelper.cpp/.h` | 跨 RHI 共享纹理 / DMA-BUF |
| `Source/WebNativeBrowserHelper/Private/WebNativeBrowserHelper.cpp` | CEF render process helper |
| `Source/WebNativeBrowser/Public/WebNativeLog.h` | 日志分类 |

---

*文档由代码直接整理生成，关键函数名、类名、宏、日志标签均来自源码，可作为团队技术交接与后续优化参考。*
