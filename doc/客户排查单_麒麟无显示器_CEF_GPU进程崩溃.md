# 客户现场排查单：麒麟 V10 无显示器服务器，程序启动即退出

> 依据日志：`Logs/NJLX1.log`、`Logs/cef/WebNativeBrowser.log`、`Logs/cef/cef.log`
> 日志时间：2026-09-18 14:06:32 ~ 14:07:04（另含 09-11、09-17 两次同现象记录）
> 排查日期：2026-09-18

---

## 0. 一句话结论

**插件和 UE 都是正常的，程序死在 CEF（Chromium）自己的 GPU 子进程上。**

CEF 的 GPU 进程连续 **9 次 segfault（SIGSEGV, `exit_code=139`）**，Chromium 判定 GPU 不可用后执行 `FATAL: GPU process isn't usable. Goodbye.`，**直接终止整个进程**，把 UE 一起带走。

最可能的根因：**无显示器环境下 CEF 的 GPU 进程拿不到 EGL 显示连接**（ANGLE/EGL 初始化阶段崩溃）。
次要可能：**当前用的是 Development 包**，UE Development 构建的信号处理器会干扰 fork 出来的 CEF 子进程（本插件文档已记录的已知限制）。

---

## 1. 客户环境

| 项目 | 值 |
| --- | --- |
| 操作系统 | 银河麒麟 **Kylin Linux Advanced Server V10 (Halberd)** |
| 内核 | `4.19.90-89.45.v2401.ky10.x86_64` |
| CPU | **Hygon C86-3G**（海光） |
| GPU | **NVIDIA RTX A5000**（DeviceID `0x2231`，Discrete） |
| GPU 驱动 | **550.78** ⚠️ UE 自身警告过旧，建议 `570.86` |
| Vulkan | 设备 API 1.3.277；**系统 loader 仅 1.1.92**（过旧，UE 改用自带 loader） |
| UE 版本 | **5.6.1**-44394996 |
| 构建配置 | **Development** |
| 启动参数 | `NJLX1 -RenderOffScreen -AudioMixer -PixelStreamingIp=localhost -PixelStreamingPort=8888` |
| 部署路径 | `/deploy/app/ue/0905ZHY_Linux_0911/NJLX1` |
| 显示环境 | `Number of monitors: 0`，SDL 使用 `dummy` video driver（真·无显示器） |

---

## 2. 死因时间线（来自日志原文）

| 时刻 | 事件 | 状态 |
| --- | --- | --- |
| 14:06:32.5 | UE 启动，SDL `dummy` driver，**`Number of monitors: 0`** | ⚠️ |
| 14:06:32.7 | Vulkan RHI 初始化成功，识别 `NVIDIA RTX A5000`；同时警告驱动过旧 | ✅ |
| 14:06:32.7 | 插件：`requested Vulkan DMA-BUF device extensions before RHI startup.` | ✅ |
| 14:06:33.5 | 插件模块启动 → **授权文件无效**（无 `.license` 文件） | ⚠️ |
| 14:06:35.0 | 创建浏览器控件 3840×1080；`Linux Vulkan DMA-BUF acceleration initialized.` | ✅ |
| 14:06:35.1 | `WebNativeBrowser: DISPLAY=:0 already set.` | ✅ |
| 14:06:35.2 | **`CefInitialize` 成功**（Chromium 144.0.28+ga64d412） | ✅ |
| 14:06:35.3 | 页面加载成功 `http://127.0.0.1:9847/` | ✅ |
| 14:06:35.4 | resize 3840×1080 → 1280×720，加速纹理重建成功 | ✅ |
| **14:06:37.7** | **`GPU process exited unexpectedly: exit_code=139`** ← 第 1 次崩溃 | ❌ |
| 14:06:37 → 14:07:04 | 共 **9 次** SIGSEGV，Chromium 反复重启 GPU 进程 | ❌ |
| **14:07:04.8** | **`FATAL: GPU process isn't usable. Goodbye.`** → 进程退出 | 💀 |

### 关键日志原文（`cef/cef.log`）

```
[14575:14740:0918/140637.653564:ERROR:content/browser/gpu/gpu_process_host.cc:1004] GPU process exited unexpectedly: exit_code=139
[14575:14740:0918/140637.653621:WARNING:content/browser/gpu/gpu_process_host.cc:1446] The GPU process has crashed 1 time(s)
...
[14575:14740:0918/140659.255793:WARNING:content/browser/gpu/gpu_process_host.cc:1026] Reinitialized the GPU process after a crash. The reported initialization time was 0 ms
...
[14575:14740:0918/140704.791084:FATAL:content/browser/gpu/gpu_data_manager_impl_private.cc:415] GPU process isn't usable. Goodbye.
```

两个要点：

- `exit_code=139` = `128 + 11` = **SIGSEGV**（进程跑起来之后才崩）
- `initialization time was 0 ms` = **GPU 进程在完成初始化之前就死了**，说明崩在极早期（库加载 / ANGLE-EGL 初始化阶段）

### 稳定的复现性

`WebNativeBrowser.log` 覆盖 09-11 / 09-17 / 09-18 三次现场记录，**每次插件日志都停在完全相同的位置**（`accelerated texture created` 之后没有任何后续）。这是稳定的环境问题，不是偶发。

---

## 3. 已排除的原因

| 怀疑方向 | 结论 | 依据 |
| --- | --- | --- |
| 授权文件缺失导致拒绝启动 | ❌ 不是 | 授权失败后插件仍继续，`CefInitialize` 和浏览器创建均成功 |
| 插件 DMA-BUF / 渲染路径故障 | ❌ 不是 | `Linux Vulkan DMA-BUF acceleration initialized.`、纹理创建全部成功 |
| 缺少 X server（`Missing X server or $DISPLAY`） | ❌ 不是这个报错 | `cef.log` 中**没有** ozone/X11 报错，浏览器进程正常启动 |
| Helper 用 g++ 编译导致 libc++ ABI 不兼容 | ⚠️ 大概率不是 | 该问题的特征是 `error_code=1002` / `Process sent bad CefProcessType value: 1002`；本日志是 `exit_code=139`，属不同失败模式。可用第 4.3 节命令一键排除 |
| PixelStreaming 信令服务器连不上 | ⚠️ 独立问题 | 不导致启动失败，但即使 CEF 修好画面也推不出去，见第 6.2 节 |

---

## 4. 处置步骤（按见效速度排序）

### 4.1 实验 A：关闭 CEF 的 GPU 进程（最快，5 分钟）

在项目配置中追加：

```ini
; Config/DefaultGame.ini
; 或（仅本机生效，优先级更高）Saved/Config/Linux/Game.ini
[WebNative]
offgpu=1
```

效果：CEF 走软件渲染（内部追加 `--disable-gpu` / `--disable-gpu-compositing`），
**UE 自身的 Vulkan 渲染和插件的 DMA-BUF 加速路径不受影响**。
代价：网页内容为软件渲染，视频 / WebGL / 复杂动画性能下降。

- **能起来了** → 确证是 CEF GPU 进程 / EGL 问题 → 继续第 4.4 节根治
- **还是不行** → 做实验 B

### 4.2 实验 B：确认是否为 Development 构建导致

```ini
[WebNative]
linux_single_process=true
```

本插件文档已记录的已知限制：**UE Development 构建会安装信号处理器（用于崩溃上报），被 fork 出的 CEF Helper 子进程继承，导致 GPU 进程无法正常启动。**

| 构建配置 | `linux_single_process` | 结果 |
| --- | --- | --- |
| **Shipping** | `false`（默认） | ✅ 正常（多进程 + GPU 硬件解码） |
| **Dev** | `false` | ❌ 可能失效（GPU 进程被信号处理器干扰） |
| **Dev** | `true` | ⚠️ 单进程软件渲染（可运行，无硬件加速） |

- **能起来了** → 就是 Dev 构建问题 → **优先给客户换 Shipping 包**

### 4.3 实验 C：排除 Helper 的 libc++ ABI 问题

```bash
readelf -d <部署路径>/NJLX1/Plugins/WebNativeBrowser/Binaries/ThirdParty/CEF/Linux/x86_64/WebNativeBrowserHelper | grep NEEDED
```

期望输出中**不能出现** `libstdc++.so.6`：

```
 0x0000000000000001 (NEEDED)   共享库: [libcef_wn.so]
 0x0000000000000001 (NEEDED)   共享库: [libdl.so.2]
 0x0000000000000001 (NEEDED)   共享库: [libpthread.so.0]
 0x0000000000000001 (NEEDED)   共享库: [libc.so.6]
# ✅ 没有 libstdc++.so.6 即为正确
```

若出现 `libstdc++.so.6` → 需要按《CEF Linux 编译指南》第 9 章用 Chromium `clang++` + `libc++` 重新编译 Helper。

### 4.4 根治：部署 GPU-backed headless Xorg

CEF 的子进程走 ozone/x11，**必须连到一个真正的 X server**。

```bash
# 1) :0 上到底有没有 X server？
ls -l /tmp/.X11-unix/
DISPLAY=:0 xdpyinfo | head -5
ps -ef | grep -E 'Xorg|Xvfb' | grep -v grep

# 2) 图形栈是否真的走 NVIDIA（而不是软件光栅）
DISPLAY=:0 glxinfo -B | grep -E 'OpenGL renderer|OpenGL version|direct rendering'
#    必须是 "NVIDIA .../PCIe/SSE2"；出现 llvmpipe 即为软件光栅，CEF GPU 进程必然崩溃

# 3) DMA-BUF 的硬前提
cat /sys/module/nvidia_drm/parameters/modeset
#    必须是 Y

# 4) GPU 与驱动
nvidia-smi
```

**判定标准**

- `modeset` 输出 `Y`
- `OpenGL renderer string` 为 `NVIDIA xxx/PCIe/SSE2`
- 程序启动后 `nvidia-smi pmon -c 5` 能看到 `WebNativeBrowserHelper` 进程

**若 `:0` 上没有真 X server（或走的是 llvmpipe），按 `doc/疑难解答.md` 的一键脚本部署：**

- 真 Xorg + NVIDIA 驱动 + `Option "AllowEmptyInitialConfiguration" "True"` + `Option "UseDisplayDevice" "None"`
- **`nvidia-drm modeset=1` 是硬前提**（`renderD128` 存在**不代表** modeset 已开）
- **Xvfb 不适用**：它是 llvmpipe 纯软件光栅，CEF 的 GPU 进程依然会崩
- 这是像素流 / 云渲染服务器的标准部署方式

### 4.5 升级 NVIDIA 驱动

**550.78 → 570.86+**。UE 日志自身已给出警告：

```
LogRHI: Warning: Out of date driver found. Using: '550.78' Suggested: '570.86'
```

550.x 在 headless + EGL/GBM 组合上有已知问题，升级本身可能即解决问题。

### 4.6 升级系统 Vulkan loader

日志显示 `Installed Vulkan Loader instance version 1.1.92`（约 2018 年版本，麒麟 V10 SP1 原始基线），过旧。
`环境检测/Linux环境检测安装/` 下已有对应发行版的 rpm / deb（RHEL 8.6、RHEL 8.10、Ubuntu 20.04/22.04/24.04），按客户发行版安装。

---

## 5. 需要客户反馈的信息（关键分叉点）

请客户完成并回传：

1. **实验 A 结果**：`offgpu=1` 后能否启动
2. **实验 B 结果**：`linux_single_process=true` 后能否启动
3. **换 Shipping 包**后能否启动
4. 第 4.4 节 4 组命令的完整输出（`xdpyinfo` / `glxinfo -B` / `modeset` / `nvidia-smi`）
5. `readelf -d WebNativeBrowserHelper | grep NEEDED` 的输出
6. 若以上均未解决，带 CEF 详细日志重启一次：

```ini
[WebNative]
cef_args=--enable-logging=stderr --v=1
```

会输出 GPU 进程崩溃前的最后动作（ANGLE/EGL 初始化到哪一步），可精确定位崩溃点。

---

## 6. 顺带发现的两个独立问题

### 6.1 授权文件无效：需要补授权文件

```
Saved/licenses/ found 0 .license files
Plugin Content/webnative/licenses/ found 0 .license files
未找到构建标记: ../../../NJLX1/Plugins/WebNativeBrowser/Content/webnative/licenses/webnative_bridge.dat
授权状态: 授权文件无效
```

`Saved/licenses/` 和插件 `Content/webnative/licenses/` **两个位置都是 0 个 `.license` 文件**，构建标记 `.dat` 也不存在。

当前构建**未因此阻塞**（授权失败后浏览器照常创建、页面照常加载），所以这不是启动失败的原因。
但需按《13-授权说明》为客户出具授权文件，并确认未授权状态是否存在功能降级。

### 6.2 PixelStreaming 信令服务器连不上

```
LogPixelStreamingSS: Failed to connect to SS ws://localhost:8888 - signalling server may not be up yet. Message: "connect failed"
```

从 14:06:36 起每 2 秒重试一次直至日志结束。启动参数为 `-PixelStreamingIp=localhost -PixelStreamingPort=8888`，
说明信令服务器应在本机 `8888` 端口监听但未启动。

**这是云渲染链路的问题，即使 CEF 问题修复，画面依然无法推送。** 需确认：

- `SignallingWebServer` 是否已启动
- `8888` 端口是否被占用或被防火墙拦截

---

## 7. 附：日志关键行速查

```text
# UE 侧（NJLX1.log）
LogCsvProfiler: Metadata set : config="Development"
LogCsvProfiler: Metadata set : commandline="" NJLX1 -RenderOffScreen -AudioMixer -PixelStreamingIp=localhost -PixelStreamingPort=8888""
LogInit: Hinting SDL to use 'dummy' video driver.
LogInit: Using SDL video driver 'dummy'
LogInit:   Number of monitors: 0
LogRHI:             Name: NVIDIA RTX A5000
LogRHI:   Driver Version: 550.78 (internal:550.78, unified:)
LogRHI: Warning: Out of date driver found. Using: '550.78' Suggested: '570.86'
LogVulkanRHI: Display: Installed Vulkan Loader instance version 1.1.92.
LogVulkanRHI: Display: Using included Vulkan loader.
LogWebNative: Display: WebNativeBrowser: Linux Vulkan DMA-BUF acceleration initialized.
LogWebNative: Display: WebNativeBrowser: DISPLAY=:0 already set.
LogWebNative: Display: WebNativeBrowser: CEF initialized, Chromium 144.0.28+ga64d412+chromium-144.0.7559.255
LogWebNative: Display: WebNativeBrowser: BrowserCreated browser_id=1 url='http://127.0.0.1:9847'

# CEF 侧（cef/cef.log）—— 死因
GPU process exited unexpectedly: exit_code=139          (× 9)
Reinitialized the GPU process after a crash. The reported initialization time was 0 ms
FATAL: GPU process isn't usable. Goodbye.
```

---

## 8. 附录：给插件侧的日志改进建议（内部）

`WebNativeBrowserCoreModule.cpp` 的 `runtime options loaded` 日志**未打印 `linux_single_process`**：

```cpp
UE_LOG(LogWebNative, Display, TEXT("WebNativeBrowser: runtime options loaded: clear_cache=%d, clear_log=%d, multi_open=%d, offgpu=%d, touch_events=%d, keyboard_f5=%d, ctrl_scale=%d, cefcore='%s', cef_args='%s'."), ...);
```

而 `linux_single_process` 在 Linux 上是决定启动成败的关键开关（`bLinuxSingleProcess` 被多处代码引用，最终调用 `wnb::WNBSetSingleProcessMode()`）。当前只能靠反推，建议补上；同时建议一并打印 `DISPLAY` 实际值与检测到的显示器数量，可显著降低后续现场排查成本。
