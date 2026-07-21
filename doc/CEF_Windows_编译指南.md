# CEF Windows 编译指南

> 基于 CEF 7559 分支 (Chromium 144.0.7559.255)，供 UE5.8 WebView 插件 (WebNativeBrowser) Windows 版使用。

---

## 一、系统环境

| 项目          | 配置                                        |
| ------------- | ------------------------------------------- |
| 操作系统      | Windows 10/11 (x64)                         |
| 编译器        | Visual Studio 2022 Professional (MSVC v143) |
| Windows SDK   | 10.0.22621.0 (VS2022 自带)                  |
| CEF 版本      | 144.0.28+ga64d412 (CEF 7559)                |
| Chromium 版本 | 144.0.7559.255                              |
| 架构          | x64 only                                    |

### 最小要求

- CPU: 4 核以上
- 内存: 16 GB 以上
- 磁盘: 至少 10 GB 可用空间（CEF SDK 编译产物约 1 GB，完整 Chromium 源码编译约 200 GB）

---

## 二、Visual Studio 2022 安装

### 2.1 下载

从微软官网下载 Visual Studio 2022（Community 版免费，Professional/Enterprise 需授权）:

- https://visualstudio.microsoft.com/zh-hans/downloads/

### 2.2 必需组件

安装时在 "工作负荷" 选项卡中勾选:

- **"使用 C++ 的桌面开发"** (Desktop development with C++)

在 "单个组件" 选项卡中确认以下已勾选:

- MSVC v143 - VS 2022 C++ x64/x86 生成工具
- Windows 10 SDK (10.0.22621.0) 或更高版本
- 适用于 Windows 的 C++ CMake 工具 (可选，但推荐)
- C++ AddressSanitizer (可选，调试用)

### 2.3 环境变量配置

VS2022 安装后，`vcvars64.bat` 位于:

```
C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat
```

> `Community` 版本路径为 `C:\Program Files\Microsoft Visual Studio\2022\Community\...`

---

## 三、CEF SDK 下载与部署

### 3.1 CEF 官方分发渠道

CEF 官方提供两种 Windows 构建产物:

| 分发方式                        | 大小    | 适用场景                                             |
| ------------------------------- | ------- | ---------------------------------------------------- |
| **Standard Distribution** | ~200 MB | 运行时 DLL + 资源文件（pak、locales 等），可直接使用 |
| **Minimal Distribution**  | ~50 MB  | 仅含 libcef.dll + 核心文件，不含 locales             |
| **Sample Application**    | ~300 MB | Standard + cefclient 示例程序，用于调试测试          |

下载入口: https://cef-builds.spotifycdn.com/index.html

> 搜索 `windows64` + 版本号（如 `144` 或 `7559`）找到对应版本。

### 3.2 当前项目使用的 CEF SDK

本项目已经打包好 CEF SDK，无需重新下载。目录结构如下:

**Source 目录**（编译时引用——头文件和 .lib）:

```
Plugins/WebNativeBrowser/Source/ThirdParty/CEF/Win64/
├── include/                       # CEF C++ 头文件
│   ├── cef_app.h
│   ├── cef_browser.h
│   ├── cef_client.h
│   ├── cef_v8.h
│   ├── cef_render_process_handler.h
│   ├── ... （约 100 个头文件）
│   ├── capi/                      # C API 头文件
│   ├── internal/                  # 内部类型定义
│   ├── views/                     # Views 框架头文件
│   └── wrapper/                   # CEF 工具类头文件
├── lib/
│   ├── libcef.lib                 # libcef.dll 的导入库
│   └── libcef_dll_wrapper.lib     # CEF C++ 包装层静态库
```

**Binaries 目录**（运行时文件——打包时自动包含）:

```
Plugins/WebNativeBrowser/Binaries/ThirdParty/CEF/Win64/
├── libcef.dll                     # CEF 核心动态库 (~200 MB)
├── chrome_elf.dll                 # Chromium ELF 初始化
├── libEGL.dll                     # ANGLE EGL 后端
├── libGLESv2.dll                  # ANGLE GLES 后端
├── d3dcompiler_47.dll             # Direct3D 着色器编译器
├── dxcompiler.dll                 # DirectX 编译器
├── dxil.dll                       # DirectX IL 库
├── vulkan-1.dll                   # Vulkan loader
├── vk_swiftshader.dll             # SwiftShader 软件渲染器
├── vk_swiftshader_icd.json        # SwiftShader ICD 配置
├── icudtl.dat                     # ICU 国际化数据 (~10 MB)
├── v8_context_snapshot.bin        # V8 上下文快照
├── chrome_100_percent.pak         # 资源包 (1x DPI)
├── chrome_200_percent.pak         # 资源包 (2x DPI)
├── resources.pak                  # 资源包 (通用)
├── libcef.lib                     # 导入库（编译用，运行时不必要）
├── bootstrap.exe                  # CEF 启动辅助程序
├── bootstrapc.exe                 # CEF 启动辅助程序(控制台)
├── debug.log                      # 调试日志（空文件占位）
├── WebNativeBrowserHelper.exe        # 本项目 CEF 子进程
└── locales/                       # 语言包（每种语言 4 个 .pak 文件）
    ├── en-US.pak
    ├── zh-CN.pak
    └── ... （约 50 种语言）
```

### 3.3 如果重新获取 CEF SDK

```bash
# 1. 从 Spotify 下载 CEF Standard Distribution for Windows 64-bit
#    URL 示例 (版本号以实际为准):
#    https://cef-builds.spotifycdn.com/cef_binary_144.0.28%2Bga64d412%2Bchromium-144.0.7559.255_windows64.tar.bz2

# 2. 解压后复制文件到项目:
#    Release/libcef.dll          → Binaries/ThirdParty/CEF/Win64/
#    Release/chrome_elf.dll      → Binaries/ThirdParty/CEF/Win64/
#    Release/libEGL.dll          → Binaries/ThirdParty/CEF/Win64/
#    Release/libGLESv2.dll       → Binaries/ThirdParty/CEF/Win64/
#    Resources/icudtl.dat        → Binaries/ThirdParty/CEF/Win64/
#    Resources/*.bin             → Binaries/ThirdParty/CEF/Win64/
#    Resources/*.pak             → Binaries/ThirdParty/CEF/Win64/
#    Resources/locales/          → Binaries/ThirdParty/CEF/Win64/locales/
#
#    libcef.lib (导入库)         → Binaries/ThirdParty/CEF/Win64/libcef.lib
#                                 → Source/ThirdParty/CEF/Win64/lib/libcef.lib
#
#    头文件 include/              → Source/ThirdParty/CEF/Win64/include/
```

> **注意**: `libcef_dll_wrapper.lib` 不在 CEF 官方分发中，需要从 CEF 源码用 CMake 编译（或从 Chromium 完整编译树提取）。本项目当前使用预先编译好的版本，位于 `Source/ThirdParty/CEF/Win64/lib/`。

---

## 四、WebNativeBrowserHelper 编译

### 4.1 背景

`WebNativeBrowserHelper.exe` 是 CEF 子进程可执行文件。CEF 的多进程架构下，Browser 进程由 UE5 启动，而 Renderer / GPU / Network / Utility 等子进程都需要一个独立的可执行文件。Windows 下这个文件就是 `WebNativeBrowserHelper.exe`。

它负责在每个 CEF 子进程中:

- 注入 JS 双向通信桥 (`WebNative` API)
- 处理 Browser → Renderer 的 IPC 消息
- 批量合并 JS → UE 的消息以减少 IPC 开销

### 4.2 源码

```
Plugins/WebNativeBrowser/Source/WebNativeBrowserHelper/Private/WebNativeBrowserHelper.cpp
```

Windows/Linux 共用一套代码，通过 `#if defined(_WIN32)` 区分平台:

- Windows: `wWinMain()` 入口，`/SUBSYSTEM:WINDOWS`（无控制台窗口）
- Linux: `main()` 入口

### 4.3 编译依赖

| 依赖                       | 位置                                     | 说明                 |
| -------------------------- | ---------------------------------------- | -------------------- |
| MSVC 编译器 (`cl.exe`)   | VS2022 安装目录                          | C++17 标准           |
| CEF 头文件                 | `Source/ThirdParty/CEF/Win64/include/` | CEF C++ API          |
| `libcef.lib`             | `Source/ThirdParty/CEF/Win64/lib/`     | libcef.dll 导入库    |
| `libcef_dll_wrapper.lib` | `Source/ThirdParty/CEF/Win64/lib/`     | CEF C++ 包装层静态库 |

Windows 平台使用 MSVC，不存在 Linux 上的 `libstdc++` vs `libc++` ABI 不兼容问题。`libcef.dll` 和 `WebNativeBrowserHelper.exe` 都使用 MSVC 编译，天然 ABI 兼容。

### 4.4 编译命令

编译脚本位于 `Plugins/WebNativeBrowser/Intermediate/build_helper.bat`:

```bat
@echo off
REM 初始化 VS2022 编译环境
call "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat" x64 >nul 2>&1

REM 路径配置
set SRC=e:\GitProjects\SmartFactory\UE5_8Webview\Plugins\WebNativeBrowser\Source\WebNativeBrowserHelper\Private\WebNativeBrowserHelper.cpp
set CEF=e:\GitProjects\SmartFactory\UE5_8Webview\Plugins\WebNativeBrowser\Source\ThirdParty\CEF\Win64
set OUT=e:\GitProjects\SmartFactory\UE5_8Webview\Plugins\WebNativeBrowser\Binaries\ThirdParty\CEF\Win64
set BIN=e:\GitProjects\SmartFactory\UE5_8Webview\Plugins\WebNativeBrowser\Intermediate\Helper

REM 编译
cl /nologo /std:c++17 /O2 /MD /EHsc ^
  /D_WINDOWS /DNDEBUG /DNOMINMAX /DUNICODE /D_UNICODE ^
  /DWIN32_LEAN_AND_MEAN ^
  /I"%CEF%" /I"%CEF%\include" ^
  /Fo"%BIN%\" ^
  /Fe"%OUT%\WebNativeBrowserHelper.exe" ^
  "%SRC%" ^
  /link /SUBSYSTEM:WINDOWS /MACHINE:x64 ^
  "%CEF%\lib\libcef.lib" ^
  "%CEF%\lib\libcef_dll_wrapper.lib" ^
  kernel32.lib user32.lib gdi32.lib advapi32.lib ^
  shell32.lib ole32.lib oleaut32.lib comdlg32.lib ^
  ws2_32.lib dbghelp.lib
```

### 4.5 关键编译参数说明

| 参数                      | 说明                                                                 |
| ------------------------- | -------------------------------------------------------------------- |
| `/std:c++17`            | C++17 标准                                                           |
| `/O2`                   | 发布版优化（速度优先）                                               |
| `/MD`                   | 动态链接 MSVC 运行时 (`vcruntime140.dll` / `msvcp140.dll`)       |
| `/EHsc`                 | C++ 异常处理                                                         |
| `/D_WINDOWS`            | Windows 平台宏                                                       |
| `/DNOMINMAX`            | 禁止`windows.h` 定义 `min`/`max` 宏（与 `<algorithm>` 冲突） |
| `/DWIN32_LEAN_AND_MEAN` | 精简`windows.h` 包含                                               |
| `/SUBSYSTEM:WINDOWS`    | **关键!** 无控制台窗口（CEF 子进程不需要终端）                 |
| `/MACHINE:x64`          | 64 位目标                                                            |

### 4.6 Windows 系统库依赖

链接时必须的 Windows 系统库:

| 库               | 用途                                       |
| ---------------- | ------------------------------------------ |
| `kernel32.lib` | 进程/线程/内存管理                         |
| `user32.lib`   | 窗口管理                                   |
| `gdi32.lib`    | GDI 图形                                   |
| `advapi32.lib` | 注册表/安全                                |
| `shell32.lib`  | Shell API                                  |
| `ole32.lib`    | COM 基础                                   |
| `oleaut32.lib` | COM 自动化                                 |
| `comdlg32.lib` | 通用对话框                                 |
| `ws2_32.lib`   | Winsock 网络                               |
| `dbghelp.lib`  | 调试符号/崩溃堆栈（Chromium 崩溃报告需要） |

### 4.7 部署位置

编译产物需部署到两个位置:

```
Binaries/ThirdParty/CEF/Win64/WebNativeBrowserHelper.exe   ← 打包时自动包含（主位置）
Source/ThirdParty/CEF/Win64/WebNativeBrowserHelper.exe     ← 源码引用（可选，保持同步）
```

> `Binaries/` 目录下的文件会被 UE5 的 `RuntimeDependencies` 机制在打包时自动复制到输出目录。

### 4.8 注意事项

1. **每次修改 `WebNativeBrowserHelper.cpp` 后必须重新编译**，否则线上打包版本不会包含最新的 JS Bridge 逻辑。
2. **输出文件始终覆盖上一个版本**，不要改文件名或添加版本后缀。
3. 如果从 CEF 7559 升级到新版本，`libcef.lib` 和 `libcef_dll_wrapper.lib` 都需要同步更新，并重新编译 Helper。
4. `/MD` (动态运行时) 要求目标机器上安装有 **Visual C++ Redistributable (VC_redist.x64.exe)**。UE5 通常会将运行时 DLL 打包进去，但通过 Steam/EPIC 等平台分发的游戏需要自行处理。

---

## 五、CEF 完整源码编译 (可选)

如果需要修改 CEF 源码或 Chromium 底层行为，可以从源码编译完整的 CEF。

### 5.1 完整 Chromium 源码编译

这是和 Linux 编译类似的完整流程，但因为 Windows 下的 Chromium 编译非常消耗资源（200 GB+ 磁盘、64 GB+ 内存、8 小时+ 编译时间），一般不推荐在 Windows 上做完整编译。大部分场景下，使用 CEF 官方分发的 **Standard Distribution** 即可。

如需完整编译，流程和 Linux 基本相同（参考 [CEF_Linux_编译指南.md](./CEF_Linux_编译指南.md) 的第三到七章），区别在于:

- 宿主 OS 为 Windows（而非 Docker/Ubuntu）
- 使用 `depot_tools` 的 Windows 版本
- GN 参数不同（Windows 不需要 libva、EGL 等 Linux 特有的依赖）

### 5.2 libcef_dll_wrapper.lib 编译 (CMake 方式)

如果只需要编译 `libcef_dll_wrapper.lib`（而不需要编译整个 Chromium）:

```bash
# 1. 下载 CEF Standard Distribution，解压到某目录（如 D:\cef_binary）

# 2. 使用 CMake 生成 VS 工程
cd D:\cef_binary
mkdir build && cd build
cmake .. -G "Visual Studio 17 2022" -A x64

# 3. 编译 libcef_dll_wrapper
cmake --build . --config Release --target libcef_dll_wrapper

# 4. 产物位于 build/libcef_dll_wrapper/Release/libcef_dll_wrapper.lib
```

> **注意**: CMake 编译的 `libcef_dll_wrapper.lib` (~4.5 MB) 与 Chromium 完整编译树中的版本 (~22 KB) 不同。前者包含完整的 CEF 包装层实现，后者只是 Chromium 构建系统的薄包装。**对于本项目的 `WebNativeBrowserHelper.exe` 编译，两者均可使用**（Windows MSVC 不像 Linux 有 libc++ 兼容问题）。当前项目使用的是 CEF SDK 中的 CMake 版本。

---

## 六、CEF 运行时环境

### 6.1 必需运行时 DLL

CEF 子进程启动时需要以下 DLL 在同一目录（或系统 PATH 中）:

| 文件               | 说明                    | 大小    |
| ------------------ | ----------------------- | ------- |
| `libcef.dll`     | CEF 核心库              | ~200 MB |
| `chrome_elf.dll` | Chromium 进程初始化     | ~1 MB   |
| `libEGL.dll`     | OpenGL ES → D3D 翻译层 | ~1 MB   |
| `libGLESv2.dll`  | GLES 2.0 实现           | ~10 MB  |

### 6.2 可选运行时文件

| 文件                              | 说明                                    |
| --------------------------------- | --------------------------------------- |
| `d3dcompiler_47.dll`            | WebGL 着色器编译                        |
| `dxcompiler.dll` / `dxil.dll` | WebGPU (Dawn) 着色器编译                |
| `vulkan-1.dll`                  | Vulkan 后端（WebGPU/Vulkan 渲染）       |
| `vk_swiftshader.dll`            | 软件 Vulkan 实现（无 GPU 时的回退方案） |

### 6.3 子进程定位机制

`WebNativeBrowserHelper.exe` 的定位方式:

1. UE5 启动时在 `WebNativeBrowserModule::StartupModule()` 中检测 exe 位置
2. 优先查找 `Binaries/ThirdParty/CEF/Win64/WebNativeBrowserHelper.exe`
3. 回退到 `Binaries/Win64/WebNativeBrowserHelper.exe`（UE 打包输出目录）
4. 通过 CEF 的 `CefSettings.browser_subprocess_path` 将绝对路径传给 `libcef.dll`

---

## 七、常见问题

| 问题                                       | 原因                                     | 修复                                                                          |
| ------------------------------------------ | ---------------------------------------- | ----------------------------------------------------------------------------- |
| `cl` 不是内部或外部命令                  | 未初始化 VS 编译环境                     | 先运行`vcvars64.bat` 或通过 "Developer Command Prompt for VS 2022" 打开终端 |
| `无法打开 include 文件: "cef_app.h"`     | CEF 头文件路径不正确                     | 检查`/I` 参数中的 CEF 路径                                                  |
| `LNK1104: cannot open file 'libcef.lib'` | 导入库路径不正确                         | 确认`Source/ThirdParty/CEF/Win64/lib/libcef.lib` 存在                       |
| `应用程序无法正常启动(0xc000007b)`       | 32/64 位不匹配或缺少 DLL                 | 确认编译时`/MACHINE:x64`，检查运行时 DLL 是否齐备                           |
| `LNK2019: unresolved external symbol`    | 缺少系统库链接                           | 检查是否遗漏 kernel32.lib 等 Windows 系统库                                   |
| `libcef.dll not found` 或加载失败        | 运行时 DLL 未在 exe 目录或 PATH 中       | 确认`libcef.dll` 和 `WebNativeBrowserHelper.exe` 在同一目录               |
| 打包后 CEF 子进程不启动                    | Helper.exe 未被 RuntimeDependencies 包含 | 检查 Build.cs 中的`RuntimeDependencies.Add()` 逻辑和文件路径                |

---

## 八、与 Linux 编译的对比

| 项目              | Windows                     | Linux                                   |
| ----------------- | --------------------------- | --------------------------------------- |
| 编译器            | MSVC (cl.exe)               | Chromium clang++                        |
| C++ 标准库        | MSVC STL (静态链接)         | Chromium libc++ (静态链接)              |
| ABI 兼容风险      | 无（同一编译器体系）        | **有**（必须用 Chromium clang++） |
| 完整源码编译      | 不推荐（资源消耗巨大）      | Docker 容器中完成                       |
| Helper 编译方式   | 本地 VS 终端运行 bat 脚本   | Docker 容器内运行 bash 脚本             |
| 架构支持          | x64 only                    | x86_64 + arm64                          |
| 辅助工具          | `vcvars64.bat` 初始化环境 | depot_tools + GN + Ninja                |
| GPU 后端          | D3D11/D3D12                 | OpenGL / Vulkan / EGL                   |
| 硬件视频解码      | DXVA2 (内置于 Chromium)     | VA-API (需要 libva 2.22+)               |
| UI 依赖           | 无需 GUI 库                 | GTK3 + X11 + Wayland                    |
| 编译耗时 (Helper) | < 10 秒                     | < 30 秒                                 |
