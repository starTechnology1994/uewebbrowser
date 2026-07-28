# CEF 文件同步指南

> 本文档说明 CEF 三平台（Windows x64 / Linux x86_64 / Linux arm64）编译产物从编译机同步到 WebNativeBrowser 插件的完整流程。
> 基于 CEF 7559 分支 (Chromium 144.0.7559.255)，CEF 版本 `144.0.28+ga64d412`。

---

## 一、编译输出目录总览

| 平台 | 编译环境 | 编译输出根目录 | 同步目标插件目录 |
|------|----------|----------------|------------------|
| Windows x64 | 本机 VS2022 + CEF 源码 | `E:\cefcb\chromium\src\cef\binary_distrib\cef_binary_144.0.28+ga64d412+chromium-144.0.7559.255_windows64\` | `Plugins\WebNativeBrowser\Source\ThirdParty\CEF\Win64\`<br>`Plugins\WebNativeBrowser\Binaries\ThirdParty\CEF\Win64\` |
| Linux x86_64 | Docker 容器 `fa-cef-build-v3` | `/work/cefbuild/chromium/src/out/Release_GN_x64/` | `Plugins\WebNativeBrowser\Source\ThirdParty\CEF\Linux\x86_64\`<br>`Plugins\WebNativeBrowser\Binaries\ThirdParty\CEF\Linux\x86_64\` |
| Linux arm64 | Docker 容器 `fa-cef-build-v3` | `/work/cefbuild/chromium/src/out/Release_GN_arm64/` | `Plugins\WebNativeBrowser\Source\ThirdParty\CEF\Linux\arm64\`<br>`Plugins\WebNativeBrowser\Binaries\ThirdParty\CEF\Linux\arm64\` |

> **重要说明（Windows）**：Windows 平台使用 `binary_distrib`（打包版）而非 `out/Release_GN_x64`（原始构建产物）。两者来自同一次编译（PE 时间戳相同），但 `make_distrib.py` 打包时会对 DLL 做 PE 校验和修正，使文件大小略小（差约 9,728 字节）。**必须使用打包版**，这是 CEF 官方推荐做法，项目安装脚本 [BuildCodecEnabledCEF.ps1](./buildhelper/BuildCodecEnabledCEF.ps1) 也是从 `binary_distrib\Release\` 复制的。

> **重要说明（Linux）**：Linux 平台直接使用 `out/Release_GN_x64` 和 `out/Release_GN_arm64` 目录的产物，因为 Linux 下没有 `make_distrib` 打包步骤，`libcef.so` 直接取自 ninja 构建输出。

---

## 二、Windows x64 同步清单

### 2.1 编译输出源

CEF 完整编译由 [BuildCodecEnabledCEF.ps1](./buildhelper/BuildCodecEnabledCEF.ps1) 完成，产出位于：

```
E:\cefcb\chromium\src\cef\binary_distrib\
└── cef_binary_144.0.28+ga64d412+chromium-144.0.7559.255_windows64\
    ├── Release\           ← 运行时 DLL + 导入库
    ├── Resources\         ← 资源文件 (.pak/.dat/.bin) + locales
    └── include\           ← CEF 头文件
```

> `libcef_dll_wrapper.lib` 不在 CEF 官方分发中，需用 CMake 单独编译，产物位于：
> `cef_binary_..._windows64_minimal\build_libcef_wrapper\libcef_dll_wrapper\Release\libcef_dll_wrapper.lib`

### 2.2 文件同步映射表

#### A. 头文件 → Source\ThirdParty\CEF\Win64\include\

| 源文件（编译机） | 目标文件（插件） | 数量 |
|------------------|------------------|------|
| `binary_distrib\...\include\**` | `Source\ThirdParty\CEF\Win64\include\**` | 287 个文件 |

包含 `cef_app.h`、`cef_browser.h`、`cef_client.h`、`cef_version.h`、`cef_api_hash.h`、`capi/`、`internal/`、`views/`、`wrapper/` 等子目录。

#### B. 静态库 → Source\ThirdParty\CEF\Win64\lib\

| 源文件（编译机） | 目标文件（插件） | 说明 | 当前大小 |
|------------------|------------------|------|----------|
| `binary_distrib\...\Release\libcef.lib` | `Source\ThirdParty\CEF\Win64\lib\libcef.lib` | libcef.dll 导入库 | 65,492 B |
| `binary_distrib\..._minimal\build_libcef_wrapper\...\Release\libcef_dll_wrapper.lib` | `Source\ThirdParty\CEF\Win64\lib\libcef_dll_wrapper.lib` | CEF C++ 包装层（CMake 编译版） | 74,630,490 B |

#### C. 运行时文件 → Binaries\ThirdParty\CEF\Win64\

| 源文件（编译机） | 目标文件（插件） | 说明 | 当前大小 |
|------------------|------------------|------|----------|
| `binary_distrib\...\Release\libcef.dll` | `Binaries\ThirdParty\CEF\Win64\libcef.dll` | CEF 核心动态库 | 268,225,024 B |
| `binary_distrib\...\Release\chrome_elf.dll` | `Binaries\ThirdParty\CEF\Win64\chrome_elf.dll` | Chromium 进程初始化 | 1,444,352 B |
| `binary_distrib\...\Release\libEGL.dll` | `Binaries\ThirdParty\CEF\Win64\libEGL.dll` | ANGLE EGL 后端 | 507,904 B |
| `binary_distrib\...\Release\libGLESv2.dll` | `Binaries\ThirdParty\CEF\Win64\libGLESv2.dll` | ANGLE GLES 后端 | 8,636,416 B |
| `binary_distrib\...\Release\d3dcompiler_47.dll` | `Binaries\ThirdParty\CEF\Win64\d3dcompiler_47.dll` | D3D 着色器编译器 | 4,741,504 B |
| `binary_distrib\...\Release\dxcompiler.dll` | `Binaries\ThirdParty\CEF\Win64\dxcompiler.dll` | DirectX 编译器 | 24,176,128 B |
| `binary_distrib\...\Release\dxil.dll` | `Binaries\ThirdParty\CEF\Win64\dxil.dll` | DirectX IL 库 | 1,509,720 B |
| `binary_distrib\...\Release\vulkan-1.dll` | `Binaries\ThirdParty\CEF\Win64\vulkan-1.dll` | Vulkan loader | 958,464 B |
| `binary_distrib\...\Release\vk_swiftshader.dll` | `Binaries\ThirdParty\CEF\Win64\vk_swiftshader.dll` | SwiftShader 软件渲染器 | 5,565,440 B |
| `binary_distrib\...\Release\vk_swiftshader_icd.json` | `Binaries\ThirdParty\CEF\Win64\vk_swiftshader_icd.json` | SwiftShader ICD 配置 | 106 B |
| `binary_distrib\...\Release\bootstrap.exe` | `Binaries\ThirdParty\CEF\Win64\bootstrap.exe` | CEF 启动辅助程序 | 1,847,808 B |
| `binary_distrib\...\Release\bootstrapc.exe` | `Binaries\ThirdParty\CEF\Win64\bootstrapc.exe` | CEF 启动辅助程序(控制台) | 1,850,368 B |
| `binary_distrib\...\Resources\icudtl.dat` | `Binaries\ThirdParty\CEF\Win64\icudtl.dat` | ICU 国际化数据 | 10,822,192 B |
| `binary_distrib\...\Resources\resources.pak` | `Binaries\ThirdParty\CEF\Win64\resources.pak` | 资源包(通用) | 12,654,676 B |
| `binary_distrib\...\Resources\chrome_100_percent.pak` | `Binaries\ThirdParty\CEF\Win64\chrome_100_percent.pak` | 资源包(1x DPI) | 708,425 B |
| `binary_distrib\...\Resources\chrome_200_percent.pak` | `Binaries\ThirdParty\CEF\Win64\chrome_200_percent.pak` | 资源包(2x DPI) | 1,175,641 B |
| `binary_distrib\...\Resources\snapshot_blob.bin` | `Binaries\ThirdParty\CEF\Win64\snapshot_blob.bin` | V8 上下文快照 | 339,863 B |
| `binary_distrib\...\Resources\v8_context_snapshot.bin` | `Binaries\ThirdParty\CEF\Win64\v8_context_snapshot.bin` | V8 上下文快照 | 713,034 B |
| `binary_distrib\...\Resources\locales\**` | `Binaries\ThirdParty\CEF\Win64\locales\**` | 语言包(约 50 种语言) | — |

#### D. WebNativeBrowserHelper.exe（单独编译）

Helper 不是 CEF 编译产物，需用 [build_helper_win64.ps1](./buildhelper/build_helper_win64.ps1) 单独编译：

| 源 | 目标文件（插件） | 说明 | 当前大小 |
|----|------------------|------|----------|
| 本机 VS2022 编译 | `Binaries\ThirdParty\CEF\Win64\WebNativeBrowserHelper.exe` | CEF 子进程 | 449,024 B |

编译命令（简化）：

```powershell
.\doc\buildhelper\build_helper_win64.ps1
```

### 2.3 Windows 一键安装

推荐使用 [BuildCodecEnabledCEF.ps1](./buildhelper/BuildCodecEnabledCEF.ps1) 的 `-InstallToPlugin` 参数自动完成 CEF 库同步：

```powershell
.\doc\buildhelper\BuildCodecEnabledCEF.ps1 -InstallToPlugin
# 然后编译 Helper
.\doc\buildhelper\build_helper_win64.ps1
```

该脚本会自动完成上面 A/B/C 三类文件的复制（见脚本第 208-219 行），但 **Helper.exe 需单独执行 `build_helper_win64.ps1` 编译**。

---

## 三、Linux x86_64 同步清单

### 3.1 编译输出源

在 Docker 容器 `fa-cef-build-v3` 中编译，输出位于：

```
/work/cefbuild/chromium/src/out/Release_GN_x64/
├── libcef.so                          ← CEF 核心库
├── icudtl.dat                         ← ICU 数据
├── resources.pak                      ← 资源包
├── chrome_100_percent.pak
├── chrome_200_percent.pak
├── snapshot_blob.bin
├── v8_context_snapshot.bin
├── headless_command_resources.pak
├── locales/                           ← 语言包
├── chrome_sandbox                     ← SUID 沙箱
├── chrome_crashpad_handler            ← 崩溃处理
├── libEGL.so                          ← ANGLE EGL
├── libGLESv2.so                       ← ANGLE GLES
├── libvulkan.so.1                     ← Vulkan loader (含 WSI)
├── libvk_swiftshader.so               ← SwiftShader
├── libVkICD_mock_icd.so
├── libVkLayer_khronos_validation.so   ← Vulkan 验证层
├── vk_swiftshader_icd.json
├── obj/cef/libcef_dll_wrapper.a       ← CEF 包装层静态库
├── obj/buildtools/third_party/libc++/libc++.a       ← Chromium libc++
└── obj/buildtools/third_party/libc++abi/libc++abi.a ← Chromium libc++abi
```

### 3.2 文件同步映射表

#### A. 头文件 → Source\ThirdParty\CEF\Linux\x86_64\include\

| 源文件（容器内） | 目标文件（插件） | 数量 |
|------------------|------------------|------|
| `/work/cefbuild/chromium/src/cef/include/**` + `out/Release_GN_x64/gen/cef/**` | `Source\ThirdParty\CEF\Linux\x86_64\include\**` | 289 个文件 |

#### B. 静态库 → Source\ThirdParty\CEF\Linux\x86_64\lib\

| 源文件（容器内） | 目标文件（插件） | 说明 | 当前大小 |
|------------------|------------------|------|----------|
| `out/Release_GN_x64/obj/cef/libcef_dll_wrapper.a` | `Source\ThirdParty\CEF\Linux\x86_64\lib\libcef_dll_wrapper.a` | CEF 包装层（Chromium 编译版） | 5,938,480 B |
| `out/Release_GN_x64/obj/buildtools/third_party/libc++/libc++.a` | `Source\ThirdParty\CEF\Linux\x86_64\lib\libc++.a` | Chromium libc++ 静态库 | 1,874,282 B |

> **必须使用 Chromium 编译产物的 `.a`，不能用 CMake 版**。两者符号不同，CMake 版约 4.5MB，Chromium 版包含完整符号。详见 [CEF_Linux_编译指南.md](./CEF_Linux_编译指南.md) 第 9.9 节。

#### C. 运行时文件 → Source\ThirdParty\CEF\Linux\x86_64\（同时也是 Binaries 源）

| 源文件（容器内） | 目标文件（插件） | 说明 | 当前大小 |
|------------------|------------------|------|----------|
| `out/Release_GN_x64/libcef.so` | `Source\ThirdParty\CEF\Linux\x86_64\libcef.so` | CEF 核心库 | 414,634,816 B |
| `out/Release_GN_x64/libEGL.so` | `Source\ThirdParty\CEF\Linux\x86_64\libEGL.so` | ANGLE EGL | 403,752 B |
| `out/Release_GN_x64/libGLESv2.so` | `Source\ThirdParty\CEF\Linux\x86_64\libGLESv2.so` | ANGLE GLES | 9,010,600 B |
| `out/Release_GN_x64/libvulkan.so.1` | `Source\ThirdParty\CEF\Linux\x86_64\libvulkan.so.1` | Vulkan loader（含 WSI） | 598,760 B |
| `out/Release_GN_x64/libvk_swiftshader.so` | `Source\ThirdParty\CEF\Linux\x86_64\libvk_swiftshader.so` | SwiftShader | 5,961,944 B |
| `out/Release_GN_x64/libVkICD_mock_icd.so` | `Source\ThirdParty\CEF\Linux\x86_64\libVkICD_mock_icd.so` | Vulkan Mock ICD | 665,992 B |
| `out/Release_GN_x64/libVkLayer_khronos_validation.so` | `Source\ThirdParty\CEF\Linux\x86_64\libVkLayer_khronos_validation.so` | Vulkan 验证层 | 24,003,224 B |
| `out/Release_GN_x64/vk_swiftshader_icd.json` | `Source\ThirdParty\CEF\Linux\x86_64\vk_swiftshader_icd.json` | SwiftShader ICD 配置 | 107 B |
| `out/Release_GN_x64/icudtl.dat` | `Source\ThirdParty\CEF\Linux\x86_64\icudtl.dat` | ICU 国际化数据 | 10,822,192 B |
| `out/Release_GN_x64/resources.pak` | `Source\ThirdParty\CEF\Linux\x86_64\resources.pak` | 资源包 | 12,698,343 B |
| `out/Release_GN_x64/chrome_100_percent.pak` | `Source\ThirdParty\CEF\Linux\x86_64\chrome_100_percent.pak` | 资源包(1x) | 708,332 B |
| `out/Release_GN_x64/chrome_200_percent.pak` | `Source\ThirdParty\CEF\Linux\x86_64\chrome_200_percent.pak` | 资源包(2x) | 1,175,633 B |
| `out/Release_GN_x64/snapshot_blob.bin` | `Source\ThirdParty\CEF\Linux\x86_64\snapshot_blob.bin` | V8 快照 | 339,863 B |
| `out/Release_GN_x64/v8_context_snapshot.bin` | `Source\ThirdParty\CEF\Linux\x86_64\v8_context_snapshot.bin` | V8 上下文快照 | 713,034 B |
| `out/Release_GN_x64/headless_command_resources.pak` | `Source\ThirdParty\CEF\Linux\x86_64\headless_command_resources.pak` | Headless 资源 | 2,923 B |
| `out/Release_GN_x64/chrome_sandbox` | `Source\ThirdParty\CEF\Linux\x86_64\chrome_sandbox` | SUID 沙箱 | 19,152 B |
| `out/Release_GN_x64/chrome_crashpad_handler` | `Source\ThirdParty\CEF\Linux\x86_64\chrome_crashpad_handler` | 崩溃处理 | 2,065,016 B |
| `out/Release_GN_x64/locales/**` | `Source\ThirdParty\CEF\Linux\x86_64\locales\**` | 语言包 | — |

#### D. WebNativeBrowserHelper（容器内编译）

| 源（容器内） | 目标文件（插件） | 说明 | 当前大小 |
|--------------|------------------|------|----------|
| `/work/cefbuild/fa_sdk/WebNativeBrowserHelper` | `Source\ThirdParty\CEF\Linux\x86_64\WebNativeBrowserHelper` | CEF 子进程 | 1,664,096 B |

编译方法见 [build_helper_linux.sh](./buildhelper/build_helper_linux.sh)。

---

## 四、Linux arm64 同步清单

### 4.1 编译输出源

在 Docker 容器中交叉编译，输出位于：

```
/work/cefbuild/chromium/src/out/Release_GN_arm64/
├── libcef.so
├── icudtl.dat
├── resources.pak
├── ... (与 x86_64 结构相同)
├── obj/cef/libcef_dll_wrapper.a
└── obj/buildtools/third_party/libc++/libc++.a
```

### 4.2 文件同步映射表

#### A. 头文件 → Source\ThirdParty\CEF\Linux\arm64\include\

| 源文件（容器内） | 目标文件（插件） | 数量 |
|------------------|------------------|------|
| `/work/cefbuild/chromium/src/cef/include/**` + `out/Release_GN_arm64/gen/cef/**` | `Source\ThirdParty\CEF\Linux\arm64\include\**` | 289 个文件 |

#### B. 静态库 → Source\ThirdParty\CEF\Linux\arm64\lib\

| 源文件（容器内） | 目标文件（插件） | 说明 | 当前大小 |
|------------------|------------------|------|----------|
| `out/Release_GN_arm64/obj/cef/libcef_dll_wrapper.a` | `Source\ThirdParty\CEF\Linux\arm64\lib\libcef_dll_wrapper.a` | CEF 包装层 | 4,727,700 B |

> arm64 目录当前没有单独存放 `libc++.a`，因为 arm64 Helper 编译时直接引用 `out/Release_GN_arm64/` 下的 libc++（见 [build_helper_linux.sh](./buildhelper/build_helper_linux.sh) 第 72-73 行）。

#### C. 运行时文件 → Source\ThirdParty\CEF\Linux\arm64\

| 源文件（容器内） | 目标文件（插件） | 说明 | 当前大小 |
|------------------|------------------|------|----------|
| `out/Release_GN_arm64/libcef.so` | `Source\ThirdParty\CEF\Linux\arm64\libcef.so` | CEF 核心库 | 429,384,200 B |
| `out/Release_GN_arm64/libEGL.so` | `Source\ThirdParty\CEF\Linux\arm64\libEGL.so` | ANGLE EGL | 444,744 B |
| `out/Release_GN_arm64/libGLESv2.so` | `Source\ThirdParty\CEF\Linux\arm64\libGLESv2.so` | ANGLE GLES | 9,443,456 B |
| `out/Release_GN_arm64/libvulkan.so.1` | `Source\ThirdParty\CEF\Linux\arm64\libvulkan.so.1` | Vulkan loader（含 WSI） | 644,536 B |
| `out/Release_GN_arm64/libvk_swiftshader.so` | `Source\ThirdParty\CEF\Linux\arm64\libvk_swiftshader.so` | SwiftShader | 24,173,104 B |
| `out/Release_GN_arm64/libVkICD_mock_icd.so` | `Source\ThirdParty\CEF\Linux\arm64\libVkICD_mock_icd.so` | Vulkan Mock ICD | 694,544 B |
| `out/Release_GN_arm64/libVkLayer_khronos_validation.so` | `Source\ThirdParty\CEF\Linux\arm64\libVkLayer_khronos_validation.so` | Vulkan 验证层 | 24,432,720 B |
| `out/Release_GN_arm64/vk_swiftshader_icd.json` | `Source\ThirdParty\CEF\Linux\arm64\vk_swiftshader_icd.json` | SwiftShader ICD 配置 | 107 B |
| `out/Release_GN_arm64/icudtl.dat` | `Source\ThirdParty\CEF\Linux\arm64\icudtl.dat` | ICU 数据 | 10,822,192 B |
| `out/Release_GN_arm64/resources.pak` | `Source\ThirdParty\CEF\Linux\arm64\resources.pak` | 资源包 | 10,501,212 B |
| `out/Release_GN_arm64/chrome_100_percent.pak` | `Source\ThirdParty\CEF\Linux\arm64\chrome_100_percent.pak` | 资源包(1x) | 708,332 B |
| `out/Release_GN_arm64/chrome_200_percent.pak` | `Source\ThirdParty\CEF\Linux\arm64\chrome_200_percent.pak` | 资源包(2x) | 1,175,633 B |
| `out/Release_GN_arm64/snapshot_blob.bin` | `Source\ThirdParty\CEF\Linux\arm64\snapshot_blob.bin` | V8 快照 | 339,863 B |
| `out/Release_GN_arm64/v8_context_snapshot.bin` | `Source\ThirdParty\CEF\Linux\arm64\v8_context_snapshot.bin` | V8 上下文快照 | 713,034 B |
| `out/Release_GN_arm64/headless_command_resources.pak` | `Source\ThirdParty\CEF\Linux\arm64\headless_command_resources.pak` | Headless 资源 | 2,923 B |
| `out/Release_GN_arm64/chrome_sandbox` | `Source\ThirdParty\CEF\Linux\arm64\chrome_sandbox` | SUID 沙箱 | 25,096 B |
| `out/Release_GN_arm64/chrome_crashpad_handler` | `Source\ThirdParty\CEF\Linux\arm64\chrome_crashpad_handler` | 崩溃处理 | 2,163,856 B |
| `out/Release_GN_arm64/locales/**` | `Source\ThirdParty\CEF\Linux\arm64\locales\**` | 语言包 | — |

#### D. WebNativeBrowserHelper（容器内交叉编译）

| 源（容器内） | 目标文件（插件） | 说明 | 当前大小 |
|--------------|------------------|------|----------|
| `/work/cefbuild/fa_sdk/WebNativeBrowserHelper_arm64` | `Source\ThirdParty\CEF\Linux\arm64\WebNativeBrowserHelper` | CEF 子进程 | 1,851,736 B |

---

## 五、从 Docker 容器同步到本机的命令

### 5.1 Linux x86_64

```bat
REM 运行时文件
docker cp fa-cef-build-v3:/work/cefbuild/chromium/src/out/Release_GN_x64/libcef.so     Plugins\WebNativeBrowser\Source\ThirdParty\CEF\Linux\x86_64\
docker cp fa-cef-build-v3:/work/cefbuild/chromium/src/out/Release_GN_x64/libEGL.so      Plugins\WebNativeBrowser\Source\ThirdParty\CEF\Linux\x86_64\
docker cp fa-cef-build-v3:/work/cefbuild/chromium/src/out/Release_GN_x64/libGLESv2.so   Plugins\WebNativeBrowser\Source\ThirdParty\CEF\Linux\x86_64\
docker cp fa-cef-build-v3:/work/cefbuild/chromium/src/out/Release_GN_x64/libvulkan.so.1 Plugins\WebNativeBrowser\Source\ThirdParty\CEF\Linux\x86_64\
docker cp fa-cef-build-v3:/work/cefbuild/chromium/src/out/Release_GN_x64/icudtl.dat     Plugins\WebNativeBrowser\Source\ThirdParty\CEF\Linux\x86_64\
docker cp fa-cef-build-v3:/work/cefbuild/chromium/src/out/Release_GN_x64/resources.pak  Plugins\WebNativeBrowser\Source\ThirdParty\CEF\Linux\x86_64\
REM ... 其余 pak/bin 文件同理

REM 静态库
docker cp fa-cef-build-v3:/work/cefbuild/chromium/src/out/Release_GN_x64/obj/cef/libcef_dll_wrapper.a Plugins\WebNativeBrowser\Source\ThirdParty\CEF\Linux\x86_64\lib\
docker cp fa-cef-build-v3:/work/cefbuild/chromium/src/out/Release_GN_x64/obj/buildtools/third_party/libc++/libc++.a Plugins\WebNativeBrowser\Source\ThirdParty\CEF\Linux\x86_64\lib\

REM Helper
docker cp fa-cef-build-v3:/work/cefbuild/fa_sdk/WebNativeBrowserHelper Plugins\WebNativeBrowser\Source\ThirdParty\CEF\Linux\x86_64\
```

### 5.2 Linux arm64

```bat
docker cp fa-cef-build-v3:/work/cefbuild/chromium/src/out/Release_GN_arm64/libcef.so     Plugins\WebNativeBrowser\Source\ThirdParty\CEF\Linux\arm64\
docker cp fa-cef-build-v3:/work/cefbuild/chromium/src/out/Release_GN_arm64/libEGL.so      Plugins\WebNativeBrowser\Source\ThirdParty\CEF\Linux\arm64\
REM ... 其余文件同理，路径中 x86_64 → arm64，Release_GN_x64 → Release_GN_arm64

REM 静态库
docker cp fa-cef-build-v3:/work/cefbuild/chromium/src/out/Release_GN_arm64/obj/cef/libcef_dll_wrapper.a Plugins\WebNativeBrowser\Source\ThirdParty\CEF\Linux\arm64\lib\

REM Helper
docker cp fa-cef-build-v3:/work/cefbuild/fa_sdk/WebNativeBrowserHelper_arm64 Plugins\WebNativeBrowser\Source\ThirdParty\CEF\Linux\arm64\WebNativeBrowserHelper
```

> **locales 目录**：需整体复制，命令为：
> `docker cp fa-cef-build-v3:/work/cefbuild/chromium/src/out/Release_GN_x64/locales/. Plugins\WebNativeBrowser\Source\ThirdParty\CEF\Linux\x86_64\locales\`

---

## 六、版本一致性校验

同步完成后，用以下方法验证三平台版本一致：

### 6.1 检查 cef_version.h

三平台的 `include\cef_version.h` 应包含完全相同的版本字符串：

```c
#define CEF_VERSION "144.0.28+ga64d412+chromium-144.0.7559.255"
#define CEF_COMMIT_HASH "a64d41206d68114a48352e43996e8d66baf9b64e"
#define CHROME_VERSION_BUILD 7559
#define CHROME_VERSION_PATCH 255
```

### 6.2 文件数量校验

| 目录 | 预期文件数 |
|------|-----------|
| `Win64\include\` | 287 |
| `Linux\x86_64\include\` | 289 |
| `Linux\arm64\include\` | 289 |

### 6.3 SHA256 校验（Windows）

对以下关键文件做 SHA256 校验，确保与编译机一致：

```powershell
Get-FileHash libcef.lib -Algorithm SHA256
Get-FileHash libcef_dll_wrapper.lib -Algorithm SHA256
Get-FileHash chrome_elf.dll -Algorithm SHA256
Get-FileHash libEGL.dll -Algorithm SHA256
Get-FileHash libGLESv2.dll -Algorithm SHA256
```

> `libcef.dll` 的 SHA256 会因 `make_distrib` 打包时的 PE 校验和修正而变化，**属正常现象**，以文件大小（268,225,024 B）和 PE 时间戳一致为准。

---

## 七、插件内部目录结构（同步后最终状态）

```
Plugins/WebNativeBrowser/Source/ThirdParty/CEF/
├── Win64/
│   ├── include/                    # 287 个头文件
│   ├── lib/
│   │   ├── libcef.lib              # 导入库
│   │   └── libcef_dll_wrapper.lib  # C++ 包装层 (CMake 版)
│   ├── libcef.dll                  # 运行时（打包时复制到 Binaries）
│   ├── chrome_elf.dll
│   ├── libEGL.dll
│   ├── libGLESv2.dll
│   ├── d3dcompiler_47.dll
│   ├── dxcompiler.dll
│   ├── dxil.dll
│   ├── vulkan-1.dll
│   ├── vk_swiftshader.dll
│   ├── vk_swiftshader_icd.json
│   ├── bootstrap.exe
│   ├── bootstrapc.exe
│   ├── icudtl.dat
│   ├── resources.pak
│   ├── chrome_100_percent.pak
│   ├── chrome_200_percent.pak
│   ├── snapshot_blob.bin
│   ├── v8_context_snapshot.bin
│   ├── WebNativeBrowserHelper.exe   # 本机 VS2022 编译
│   └── locales/
├── Linux/
│   ├── x86_64/
│   │   ├── include/                # 289 个头文件
│   │   ├── lib/
│   │   │   ├── libcef_dll_wrapper.a
│   │   │   └── libc++.a
│   │   ├── libcef.so
│   │   ├── libEGL.so
│   │   ├── libGLESv2.so
│   │   ├── libvulkan.so.1
│   │   ├── libvk_swiftshader.so
│   │   ├── libVkICD_mock_icd.so
│   │   ├── libVkLayer_khronos_validation.so
│   │   ├── vk_swiftshader_icd.json
│   │   ├── icudtl.dat
│   │   ├── resources.pak
│   │   ├── chrome_100_percent.pak
│   │   ├── chrome_200_percent.pak
│   │   ├── snapshot_blob.bin
│   │   ├── v8_context_snapshot.bin
│   │   ├── headless_command_resources.pak
│   │   ├── chrome_sandbox
│   │   ├── chrome_crashpad_handler
│   │   ├── WebNativeBrowserHelper   # 容器内 clang++ 编译
│   │   └── locales/
│   └── arm64/
│       ├── include/                # 289 个头文件
│       ├── lib/
│       │   └── libcef_dll_wrapper.a
│       ├── libcef.so
│       ├── libEGL.so
│       ├── libGLESv2.so
│       ├── libvulkan.so.1
│       ├── libvk_swiftshader.so
│       ├── libVkICD_mock_icd.so
│       ├── libVkLayer_khronos_validation.so
│       ├── vk_swiftshader_icd.json
│       ├── icudtl.dat
│       ├── resources.pak
│       ├── chrome_100_percent.pak
│       ├── chrome_200_percent.pak
│       ├── snapshot_blob.bin
│       ├── v8_context_snapshot.bin
│       ├── headless_command_resources.pak
│       ├── chrome_sandbox
│       ├── chrome_crashpad_handler
│       ├── WebNativeBrowserHelper   # 容器内交叉编译
│       └── locales/
```

---

## 八、注意事项

1. **Windows libcef.dll 必须用打包版**（`binary_distrib\Release\`），不能用 `out\Release_GN_x64\` 的原始构建产物。两者同源但打包版经过 PE 校验和处理，是 CEF 官方推荐做法。

2. **Linux libcef_dll_wrapper.a 必须用 Chromium 编译版**（`out/.../obj/cef/libcef_dll_wrapper.a`），不能用 CMake 版。两者符号不同，CMake 版会导致链接失败或运行时崩溃。

3. **每次修改 WebNativeBrowserHelper.cpp 后必须重新编译 Helper**，三平台均需重新编译并覆盖对应目录下的 Helper 文件。

4. **不要把构建工具复制到插件目录**。例如 `v8_context_snapshot_generator`（174 MB）是 V8 构建工具，非运行时文件，不应同步。

5. **locales 目录需完整复制**，包含约 50 种语言的 `.pak` 文件（Windows 还含 `_FEMININE`/`_MASCULINE`/`_NEUTER` 变体）。

6. **升级 CEF 版本时**，`libcef.lib`/`libcef.dll`/`libcef.so`/`libcef_dll_wrapper.*` 以及所有头文件都必须同步更新，并重新编译三平台的 WebNativeBrowserHelper。

---

## 九、相关文档

- [CEF_Windows_编译指南.md](./CEF_Windows_编译指南.md) — Windows 完整编译流程
- [CEF_Linux_编译指南.md](./CEF_Linux_编译指南.md) — Linux Docker 编译流程
- [Windows编译修改记录.md](./Windows编译修改记录.md) — Windows 编译问题记录
- [Linux编译修改记录.md](./Linux编译修改记录.md) — Linux 编译问题记录
- [buildhelper/BuildCodecEnabledCEF.ps1](./buildhelper/BuildCodecEnabledCEF.ps1) — Windows CEF 一键编译+安装脚本
- [buildhelper/build_helper_win64.ps1](./buildhelper/build_helper_win64.ps1) — Windows Helper 编译脚本
- [buildhelper/build_helper_linux.sh](./buildhelper/build_helper_linux.sh) — Linux Helper 编译脚本（容器内）
