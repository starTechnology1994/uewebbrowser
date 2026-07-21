# WebNativeBrowser D3D12 RHI 模式问题分析

**最后更新**: 2026-06-20 20:30
**最后结论**: 根因**可能**是 D3D11 device Feature Level 不够，但**未确认**

---

## 项目状态

| RHI 模式 | 状态 |
|---------|------|
| **D3D11 RHI** | ✅ 正常（用户验证） |
| **D3D12 RHI** | ❌ 黑屏，`OpenSharedResource1` 报 `E_INVALIDARG (0x80070057)` |

## 关键事实

1. **CEF helper `WebNativeBrowserHelper.exe`** = CEF 144 minimal distribution 预编译二进制（无法修改源码）
2. **CEF 144 `OnAcceleratedPaint` 文档**：
   > `shared_texture_handle` is **process-local**. Caller should use OS-specific API (e.g. `DuplicateHandle`) to obtain a process-independent handle.
3. **D3D11 RHI 模式能工作** = helper 已经成功 `DuplicateHandle` NT HANDLE 跨进程
4. **D3D12 RHI 模式失败** = 同样的 helper，同样的 IPC，同一个 HANDLE 来源，**唯一区别是 UE RHI 类型 + 我们的 D3D11 device 创建方式**

## 已确认（日志输出）

```
OnBeforeChildProcessLaunch 注入: ... --use-angle=d3d11 --use-adapter-luid=0,72359 ...
D3D11On12 device created successfully, context=... device=...
D3D11 device created with feature level 0xXXXX (11.0=0xB000, 11.1=0xB100)  ← 关键
D3D11On12 failed to open CEF shared texture: 0x80070057, handle=0x...
OnAcceleratedPaint (Win) type=0, frame#N, handle=0x... hasSourceSize=1
```

- LUID = `0x00011AA7`（一致）
- HANDLE 每次变化（`0x2F48`, `0x2598`, `0x373C`）— helper 确实 DuplicateHandle 跨进程
- `GetHandleInformation=0`（Windows API 限制，**不能**用于 DXGI shared NT HANDLE）
- **`OpenSharedResource1` 在 D3D11 device 11.0 上永远 E_INVALIDARG**

## 尝试过的方案

| # | 方案 | 结果 |
|---|------|------|
| 1 | `ENQUEUE_RENDER_COMMAND` 推 D3D11On12 到 RHI thread | ✅ 不再崩溃，但 `OpenSharedResource1` 仍失败 |
| 2 | `OnBeforeChildProcessLaunch` 注入 `--use-adapter-luid` + `--use-angle=d3d11` 到 helper 命令行 | ✅ 注入成功，但 helper 行为未变 |
| 3 | 强制 `FeatureLevels = { 11_1 }`（不允许 11_0 fallback） | ❓ 编译通过，**未跑 PIE 验证** |
| 4 | D3D11/D3D12 RHI 线程分流（D3D11 同步，D3D12 异步） | ✅ D3D11 RHI 模式不闪烁 |

## 已做的代码修改

1. **`FWebNativeBrowserRHIHelper::FWebNativeBrowserRHIHelper()`** ([WebNativeBrowserRHIHelper.cpp:536-569](file:///e:/GitProjects/SmartFactory/UE5_8Webview/Plugins/WebNativeBrowser/Source/WebNativeBrowser/Private/WebNativeBrowserRHIHelper.cpp#L536-L569))
   - 强制 `D3D_FEATURE_LEVEL_11_1` 单元素（**不**降级到 11.0）
   - 加 `D3D11DeviceFeatureLevel` 成员 + log 输出实际创建后的 FL

2. **`SWebNativeBrowser::CopyAcceleratedFrame()`** ([SWebNativeBrowser.cpp:4575-4659](file:///e:/GitProjects/SmartFactory/UE5_8Webview/Plugins/WebNativeBrowser/Source/WebNativeBrowser/Private/SWebNativeBrowser.cpp#L4575-L4659))
   - D3D11 RHI：CEF IPC 线程同步调用
   - D3D12 RHI：`ENQUEUE_RENDER_COMMAND` 推到 RHI thread

3. **`FWebNativeBrowserBrowserApp::OnBeforeChildProcessLaunch`** ([WebNativeBrowserModule.cpp:296-310](file:///e:/GitProjects/SmartFactory/UE5_8Webview/Plugins/WebNativeBrowser/Source/WebNativeBrowser/Private/WebNativeBrowserModule.cpp#L296-L310))
   - 继承 `CefBrowserProcessHandler`，`GetBrowserProcessHandler()` 返回 this
   - 注入 `--enable-gpu --enable-gpu-compositing --use-angle=d3d11 --use-adapter-luid`

4. **独立日志系统 `LogWebNative`**
   - `WebNativeLog.h` 用 `DECLARE_LOG_CATEGORY_EXTERN`
   - `WebNativeBrowserModule.cpp` / `SWebNativeBrowser.cpp` / `WebNativeBrowserRHIHelper.cpp` 用 `DEFINE_LOG_CATEGORY`

## 明天该怎么做

### 方案 A：跑 PIE 验证 feature level 是真问题

1. 打开 UE 编辑器，PIE
2. 看日志里 `D3D11 device created with feature level 0xXXXX`
3. 如果 `0xB000` (11.0) → 真的 FL 不足，强制 11.1 单元素会失败
4. 如果 `0xB100` (11.1) → FL 不是根因，需要查其他

### 方案 B：直接绕开 D3D11 NT HANDLE，用 D3D12 NT HANDLE

`ID3D12Device::OpenSharedHandle(HANDLE)` 接收 NT HANDLE，跨 API 也能打开 D3D11 NT HANDLE 共享资源。

**改动**：
- 不创建独立 D3D11 device
- 在 `CopySharedTextureSync` 里用 `GDynamicRHI->RHIGetDevice(0)` 拿 UE D3D12 device
- 调 `ID3D12Device::OpenSharedHandle(SharedHandle, IID_PPV_ARGS(&CefTexture12))`
- 然后 wrap 成 D3D12-compatible 资源（不需要 D3D11On12）

**风险**：
- helper 创建的是 D3D11 texture，跨 API 打开可能不支持（需要 D3D11_RESOURCE_MISC_SHARED_NTHANDLE）
- D3D12 → D3D11 NT HANDLE 共享**理论支持**但可能**实际不能**

### 方案 C：CPU `OnPaint` fallback（最稳）

强制 helper 走 software 渲染，让 CEF 走 CPU `OnPaint`：
```cpp
CommandLine->AppendSwitch("disable-gpu");
CommandLine->AppendSwitch("disable-gpu-compositing");
CommandLine->AppendSwitch("disable-software-rasterizer");  // 让 helper 用真正的 CPU 路径
```

**优点**：零共享，绝对 work
**缺点**：CPU 渲染（性能差，但 web view 一般 OK）

**改动**：
- `AppendCommonCommandLineSwitches` 加 `disable-gpu`
- `RHIHelper->CopySharedTextureSync` 完全不用（D3D11 路径调 CPU OnPaint）

### 方案 D：换 CEF distribution

| Distribution | 体积 | D3D12 ANGLE 支持 |
|-------------|------|------------------|
| minimal | ~30MB | ❌ |
| standard | ~80MB | ✅ |
| full | ~200MB | ✅ |

换 `WebNativeBrowserHelper.exe` 到 standard 或 full distribution。这样 helper 进程用 D3D12 backend，跟 UE D3D12 RHI 同 API 直接共享。

### 方案 E：自建 helper binary

把 CEF 144 helper 源码拿出来，编译自己的版本 + 自定义 shared texture 创建逻辑。完全可控。

## 给大模型的总结

```
核心问题: UE 5.8 D3D12 RHI + CEF 144 minimal helper (D3D11 only) 跨进程共享 texture 失败
- D3D11 RHI 模式: UE D3D11 device 通过 OpenSharedResource1 成功打开 helper 的 D3D11 NT HANDLE ✓
- D3D12 RHI 模式: 我们创建独立 D3D11 device (用 D3D12RHI's LUID) 试图 OpenSharedResource1 失败 ✗
- 失败原因: E_INVALIDARG (0x80070057) - OpenSharedResource1 一定是 D3D11 device FL >= 11.1
- 可能的真正根因: D3D11CreateDevice + EnumAdapterByLuid(D3D12RHI's LUID) + D3D_DRIVER_TYPE_UNKNOWN
  实际创建出来的是 FL 11.0, 不支持 OpenSharedResource1
- 我们的强制 FL 11.1 单元素修复**可能** work, 但没跑 PIE 验证
- 如果 FL 修复不行, 备选: D3D12 跨 API NT HANDLE 共享 / CPU OnPaint fallback / 换 CEF distribution / 自建 helper
```

## 涉及文件

| 文件 | 作用 |
|------|------|
| [WebNativeBrowserRHIHelper.cpp](file:///e:/GitProjects/SmartFactory/UE5_8Webview/Plugins/WebNativeBrowser/Source/WebNativeBrowser/Private/WebNativeBrowserRHIHelper.cpp) | 跨 RHI 共享 texture 处理，D3D11 device 创建 |
| [WebNativeBrowserRHIHelper.h](file:///e:/GitProjects/SmartFactory/UE5_8Webview/Plugins/WebNativeBrowser/Source/WebNativeBrowser/Private/WebNativeBrowserRHIHelper.h) | RHIHelper class 声明 |
| [WebNativeBrowserModule.cpp](file:///e:/GitProjects/SmartFactory/UE5_8Webview/Plugins/WebNativeBrowser/Source/WebNativeBrowser/Private/WebNativeBrowserModule.cpp) | CEF 初始化 + helper args 注入 + `OnBeforeChildProcessLaunch` |
| [SWebNativeBrowser.cpp](file:///e:/GitProjects/SmartFactory/UE5_8Webview/Plugins/WebNativeBrowser/Source/WebNativeBrowser/Private/SWebNativeBrowser.cpp) | Slate widget + `OnAcceleratedPaint` + D3D11/D3D12 线程分流 |
| [WebNativeLog.h](file:///e:/GitProjects/SmartFactory/UE5_8Webview/Plugins/WebNativeBrowser/Source/WebNativeBrowser/Public/WebNativeLog.h) | 独立日志类别 |

## 用户操作步骤

1. **明天早上**打开 UE 编辑器（PIE 跑一下）
2. 找日志里 `D3D11 device created with feature level 0xXXXX`
3. 找日志里 `D3D11On12 failed to open CEF shared texture: 0x...`
4. 把日志发给我或者发给大模型
5. 根据日志结果选 方案 A/B/C/D/E
