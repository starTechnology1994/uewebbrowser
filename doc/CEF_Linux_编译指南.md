# CEF Linux 编译指南

> 基于 CEF 7559 分支 (Chromium 144.0.7559.255)，在 Ubuntu 22.04 Docker 容器中编译。编译产物供 UE5.8 WebView 插件 (WebNativeBrowser) Linux 版使用，**运行时最低要求 GLIBC 2.31**（通过 `use_sysroot=true` 使用 Debian Bullseye sysroot 编译，不依赖宿主 Ubuntu 22.04 的 GLIBC 2.35）。

---

## 一、系统环境

| 项目     | 配置                          |
| -------- | ----------------------------- |
| 操作系统 | Ubuntu 22.04.5 LTS (Jammy)    |
| 运行方式 | Docker 容器 (WSL2 backend)    |
| CPU      | 24 核                         |
| 内存     | 39 GB                         |
| 交换空间 | 16 GB                         |
| 磁盘占用 | 源码 57 GB + 编译产物 ~100 GB |

### 最小要求

- CPU: 8 核以上
- 内存: 32 GB 以上（建议 64 GB，`-j4` 并行编译）
- 磁盘: 200 GB 以上可用空间

---

## 二、系统依赖

### 2.1 基础编译工具链

```bash
apt-get install -y \
    build-essential \
    curl \
    git \
    python3 \
    python3-distutils \
    pkg-config \
    wget \
    lsb-release \
    file \
    ca-certificates
```

### 2.2 Chromium 构建依赖

Chromium 源码自带 `install-build-deps.sh` 脚本。Docker 环境建议先安装最小依赖，编译时根据报错补装：

```bash
cd /path/to/chromium/src
./build/install-build-deps.sh --no-prompt --no-arm --no-nacl
```

### 2.3 GPU / 图形相关

```bash
apt-get install -y \
    libx11-xcb-dev \
    libxcb1-dev \
    libxcb-dri3-dev \
    libxcb-dri2-0-dev \
    libxcb-glx0-dev \
    libxcb-present-dev \
    libxcb-sync-dev \
    libxcb-shape0-dev \
    libxcb-randr0-dev \
    libxcb-xfixes0-dev \
    libxshmfence-dev \
    libxxf86vm-dev \
    libdrm-dev \
    libgbm-dev \
    libwayland-dev \
    wayland-protocols \
    mesa-common-dev \
    mesa-va-drivers \
    mesa-vulkan-drivers \
    libvulkan-dev
```

### 2.4 字体与 UI

```bash
apt-get install -y \
    libfontconfig1-dev \
    libfreetype6-dev \
    libpango1.0-dev \
    libcairo2-dev \
    libgdk-pixbuf2.0-dev \
    libgtk-3-dev \
    libatk1.0-dev \
    libatspi2.0-dev \
    libdbus-1-dev \
    libnss3-dev \
    libnspr4-dev \
    libasound2-dev \
    libcups2-dev \
    libpci-dev \
    libxtst-dev \
    libxi-dev \
    libxcomposite-dev \
    libxdamage-dev \
    libxext-dev \
    libxfixes-dev \
    libxrandr-dev
```

### 2.5 libva 2.22.0（从源码编译）

> **重要**: Ubuntu 22.04 自带的 libva 2.14 不满足 Chromium 144 的要求（>= 2.20），必须从源码编译 2.22.0。

```bash
# 安装编译 libva 所需的工具
apt-get install -y meson ninja-build libdrm-dev pkg-config wget \
    libx11-xcb-dev libxcb1-dev libxcb-dri3-dev libxcb-dri2-0-dev \
    libxcb-glx0-dev libxcb-present-dev libxcb-sync-dev libxcb-shape0-dev \
    libxcb-randr0-dev libxcb-xfixes0-dev libxshmfence-dev libxxf86vm-dev

# 下载并编译 libva 2.22.0
cd /tmp
wget "https://github.com/intel/libva/releases/download/2.22.0/libva-2.22.0.tar.bz2"
tar xf libva-2.22.0.tar.bz2
cd libva-2.22.0

meson setup build --prefix=/usr --buildtype=release \
    -Dwith_glx=yes -Dwith_wayland=yes -Dwith_x11=yes
ninja -C build -j$(nproc)
ninja -C build install
ldconfig

# 验证
pkg-config --modversion libva  # 应输出 2.22.0
```

#### 2.5.1 libva 头文件修补（AV1 编码器兼容）

`libva 2.22.0` 发行版的 `/usr/include/va/va_enc_av1.h` 缺少 `_VAEncPictureParameterBufferAV1::refresh_frame_flags` 字段（该字段仅在 libva git master 中存在）。

Chromium 144 源码在 `media/gpu/vaapi/av1_vaapi_video_encoder_delegate.cc` 中使用了该字段，因此需要手动修补系统头文件：

```bash
# 在第 591 行 "uint16_t reserved16bits0;" 前插入新字段
sed -i '590a\    uint8_t refresh_frame_flags;' /usr/include/va/va_enc_av1.h
```

---

## 三、拉取的仓库

### 3.1 depot_tools

Google 的 Chromium 开发工具集，包含 `gclient`、`gn`、`ninja`、`autoninja` 等。

```bash
git clone https://chromium.googlesource.com/chromium/tools/depot_tools.git /work/depot_tools
export PATH="/work/depot_tools:$PATH"
```

### 3.2 Chromium 源码（通过 gclient sync）

`.gclient` 配置文件：

```python
solutions = [{
    'managed': False,
    'name': 'src',
    'url': 'https://chromium.googlesource.com/chromium/src.git',
    'custom_vars': {
        'checkout_pgo_profiles': False,
        'source_tarball': False,
        'siso_version': 'latest',
    },
    'deps_file': 'DEPS',
}]
```

通过 `gclient sync` 自动拉取 Chromium 及其 **200+ 个第三方依赖仓库**，主要包括：

| 仓库                                 | 说明                           |
| ------------------------------------ | ------------------------------ |
| `chromium/src`                     | Chromium 主仓库                |
| `third_party/llvm-project`         | Clang 编译器工具链             |
| `third_party/boringssl`            | 加密/TLS 库                    |
| `third_party/skia`                 | 2D 图形渲染引擎                |
| `third_party/angle`                | OpenGL ES → Vulkan/D3D 翻译层 |
| `third_party/vulkan-headers`       | Vulkan API 头文件              |
| `third_party/dawn`                 | WebGPU 实现                    |
| `third_party/ffmpeg`               | 音视频编解码                   |
| `third_party/icu`                  | 国际化库                       |
| `third_party/libvpx`               | VP8/VP9 编解码                 |
| `third_party/libaom`               | AV1 编解码                     |
| `third_party/libyuv`               | YUV 色彩空间转换               |
| `third_party/webrtc`               | WebRTC 实时通信                |
| `third_party/protobuf`             | Protocol Buffers               |
| `third_party/abseil-cpp`           | Google C++ 基础库              |
| `third_party/perfetto`             | 性能追踪                       |
| `third_party/leveldatabase`        | 嵌入式 KV 数据库               |
| `third_party/flatbuffers`          | 序列化库                       |
| `third_party/libdrm`               | DRM (Direct Rendering Manager) |
| `third_party/wayland`              | Wayland 显示协议               |
| `third_party/libc++`               | LLVM C++ 标准库                |
| `third_party/re2`                  | 正则表达式                     |
| `third_party/libwebp`              | WebP 图像                      |
| `third_party/libjpeg_turbo`        | JPEG 编解码                    |
| `third_party/libpng`               | PNG 编解码                     |
| `third_party/zlib`                 | 压缩库                         |
| `third_party/libxml` / `libxslt` | XML/XSLT 解析                  |
| `third_party/crashpad`             | 崩溃报告                       |

源码总大小约 **57 GB**（其中 `third_party` 约占 40 GB）。

### 3.3 CEF (Chromium Embedded Framework)

CEF 源码位于 Chromium 源码目录内的 `cef/` 子目录。

- **仓库**: https://bitbucket.org/chromiumembedded/cef.git
- **分支**: `7559` (CEF 版本号)
- **Chromium 版本**: `144.0.7559.255`
- **CEF commit**: `a64d41206` — "Update to Chromium version 144.0.7559.255"

```bash
cd /path/to/chromium/src
git clone https://bitbucket.org/chromiumembedded/cef.git
cd cef
git checkout 7559
```

> **注意**: 本项目的 CEF 编译产物已改名为 `libcef_wn.so`（而非默认的 `libcef.so`）。这是为了在 UE5 编辑器 Windows 环境下避免与引擎自带的 CEF 库（v128）发生同名 DLL 冲突。Linux 虽无此冲突，但为保持跨平台产物命名一致，同样使用改名方案。如果重新编译 CEF 源码，需要将 `cef/BUILD.gn` 中的 `shared_library("libcef")` 改为 `shared_library("libcef_wn")`，使 GN 自动输出 `libcef_wn.so`（SONAME 自动为 `libcef_wn.so`）。

---

## 四、编译参数 (GN_DEFINES)

完整的 GN 构建参数：

```gn
# === 发布配置 ===
is_debug = false
is_official_build = true
is_component_build = false
target_cpu = "x64"
symbol_level = 0
blink_symbol_level = 0
v8_symbol_level = 0

# === CEF 集成 ===
blink_heap_inside_shared_library = true
clang_use_chrome_plugins = false
disable_fieldtrial_testing_config = true
enable_background_mode = false
enable_downgrade_processing = false
enable_linux_installer = false
enable_resource_allowlist_generation = false
use_partition_alloc_as_malloc = false
use_qt5 = false
use_qt6 = false
use_siso = false
use_sysroot = true
# 重要：使用 Chromium 自带的 Debian Bullseye sysroot (GLIBC 2.31) 编译，
# 确保 libcef.so 不依赖宿主系统的 GLIBC 2.35，兼容麒麟 V10 (2.31)、
# UOS Server 20 A版 (2.31)、Ubuntu 20.04 (2.31) 等常见 Linux 发行版。
# 如需在 GLIBC 更老的系统上运行（如 CentOS 8 GLIBC 2.28），
# 请参考第十二章"GLIBC 兼容性"。
forbid_non_component_debug_builds = false

# === 视频/音频编解码 ===
proprietary_codecs = true
ffmpeg_branding = "Chrome"
media_use_ffmpeg = true
enable_ffmpeg_video_decoders = true
enable_hevc_parser_and_hw_decoder = true
enable_av1_decoder = true
enable_dav1d_decoder = true
enable_platform_hevc = true
enable_platform_ac3_eac3_audio = true
enable_hls_demuxer = true
enable_mse_mpeg2ts_stream_parser = true
enable_widevine = true

# === DRM ===
enable_cdm_storage_id = false    # Linux 不支持 CDM Storage ID

# === 内存/性能优化 ===
enable_backup_ref_ptr_support = false
enable_glic = false
chrome_pgo_phase = 0
optimize_webui = true

# === ThinLTO 关闭（节省内存） ===
use_thin_lto = false
is_cfi = false
```

**说明**：GN 系统有大量默认值无需显式设置：

- `enable_vulkan = true` (默认)
- `ozone_platform_x11 = true` (默认)
- `ozone_platform_wayland = true` (默认)
- `angle_enable_vulkan = true` (默认)
- `dawn_enable_vulkan = true` (默认)
- `use_gl = "egl"` (默认)
- `use_x11 = true` (默认)

---

## 五、编译流程

### 5.1 完整流程

```
系统依赖安装
    │
    ▼
拉取 depot_tools
    │
    ▼
创建 .gclient + gclient sync  (拉取 Chromium + 200+ 三方库, ~57GB)
    │
    ▼
克隆 CEF 源码到 chromium/src/cef/ (分支 7559)
    │
    ▼
安装系统编译依赖 + libva 2.22.0 (从源码)
    │
    ▼
修补 libva 头文件 (refresh_frame_flags)
    │
    ▼
GN gen 生成 Ninja 构建文件
    │
    ▼
autoninja / ninja 编译
    │
    ▼
产出: libcef_wn.so + cefsimple + chrome_sandbox
```

### 5.2 编译命令

```bash
cd /work/cefbuild/chromium/src
export PATH="/work/depot_tools:$PATH"

# GN 生成
export GN_DEFINES='...'         # 见第四章完整参数列表
gn gen out/Release_GN_x64

# Ninja 编译 (内存充足时用 -j10，不足时用 -j1)
export NINJA_CORE_ADDITION=-16
ninja -C out/Release_GN_x64 -j10 libcef_wn
```

### 5.3 编译统计

| 项目                | 数值                   |
| ------------------- | ---------------------- |
| GN 生成的目标数量   | ~29,000                |
| 总编译时间 (-j10)   | ~4-6 小时              |
| 总编译时间 (-j1)    | ~24-36 小时            |
| 内存占用 (-j10)     | 4-10 GB                |
| 内存占用 (链接阶段) | 15-25 GB (单个 linker) |
| 编译输出目录大小    | ~40 GB                 |

### 5.4 并行度建议

| -j 值    | 内存占用 | 适用场景      |
| -------- | -------- | ------------- |
| `-j1`  | ~2 GB    | 32GB 以下内存 |
| `-j4`  | ~8 GB    | 64GB 内存     |
| `-j10` | ~10 GB   | 128GB 内存    |

> **警告**: 链接阶段 (`lld`) 单个进程可占 15-25 GB。ninja 默认不会并行多个链接任务，但如果在链接时有其他编译任务并行，可能 OOM。建议使用 `ninja -j1` 保证稳定。

---

## 六、编译产物

### 6.1 产物列表

| 文件                     | 路径                                  | 说明               | 用途             |
| ------------------------ | ------------------------------------- | ------------------ | ---------------- |
| **libcef_wn.so**   | `out/Release_GN_x64/libcef_wn.so`   | CEF 核心共享库     | UE5 插件动态加载 |
| **cefsimple**      | `out/Release_GN_x64/cefsimple`      | 最简浏览器示例     | 验证 CEF 功能    |
| **chrome_sandbox** | `out/Release_GN_x64/chrome_sandbox` | Chromium SUID 沙箱 | 安全隔离（可选） |

### 6.2 在 UE5 插件中的部署

将产物复制到 UE5 项目：

```
<项目>/Binaries/ThirdParty/CEF/Linux/
├── libcef_wn.so
├── chrome_sandbox       (可选)
├── icudtl.dat
├── snapshot_blob.bin
└── v8_context_snapshot.bin
```

### 6.3 功能对照 (Linux vs Windows)

| 功能               | Windows             | Linux                     |
| ------------------ | ------------------- | ------------------------- |
| 离屏渲染 (OnPaint) | D3D11 纹理          | EGL 纹理                  |
| GPU 加速           | D3D11/D3D12         | OpenGL / Vulkan / EGL     |
| 硬件视频解码       | DXVA2 / D3D11VA     | VA-API                    |
| H.264 / H.265 解码 | 支持                | 支持                      |
| AV1 解码           | 支持 (dav1d)        | 支持 (dav1d + VA-API)     |
| Widevine DRM       | 支持                | 支持                      |
| WebGL              | 支持 (ANGLE → D3D) | 支持 (ANGLE → GL/Vulkan) |
| WebGPU             | 支持 (Dawn → D3D)  | 支持 (Dawn → Vulkan)     |
| Vulkan             | 支持                | 支持                      |

---

## 七、增量编译

### 7.1 基本原理

Ninja 是增量构建系统。首次全量编译完成后，通过检查 `.o` 文件时间戳和 `.ninja_deps` 依赖图来判断哪些文件需要重新编译。

### 7.2 常见增量编译场景

| 修改内容                      | 重编范围                  | 耗时          |
| ----------------------------- | ------------------------- | ------------- |
| 修改 CEF 源码（如 cefclient） | 只重编相关`.cc`，再链接 | 几十秒~几分钟 |
| 修改 GN 参数（如添加 codec）  | 重编受影响的 media 模块   | 几分钟        |
| 修改 Chromium 源码            | 重编修改的文件 + 重新链接 | 几十秒~几分钟 |
| **无任何修改**          | `ninja: no work to do.` | 0 秒          |

### 7.3 操作步骤

```bash
cd /work/cefbuild/chromium/src
export PATH="/work/depot_tools:$PATH"

# 如果修改了 GN 参数
gn gen out/Release_GN_x64

# 增量编译
ninja -C out/Release_GN_x64 -j10 libcef_wn
```

### 7.4 注意事项

1. **不要删除** `out/Release_GN_x64/.ninja_log` 和 `.ninja_deps`——删除会导致全量重编。
2. **不要删除** `out/Release_GN_x64/obj/` 目录下的 `.o` 文件。
3. 如果 `gclient sync` 更新了 Chromium 版本（源码变更），则需要重新全量编译。
4. 如果切换了 CEF 分支或 GN 参数大幅变化，建议 `rm -rf out/Release_GN_x64` 后重来。

---

## 八、问题与修复记录

| 问题                                                    | 原因                                                                                                                                      | 修复                                                                                 |
| ------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------ |
| `gclient sync` 失败 (OpenGL-Registry 损坏)            | VPN 断连导致 git fetch 中断                                                                                                               | `rm -rf` 损坏目录，重新 `gclient sync`                                           |
| GN gen 失败 (CDM host verification)                     | `enable_cdm_host_verification` 仅支持 Mac/Win                                                                                           | 从 GN 参数中移除该选项                                                               |
| 编译失败 (缺少 X11/Xlib-xcb.h)                          | 缺少 XCB 开发包                                                                                                                           | `apt-get install libx11-xcb-dev`                                                   |
| libva 版本过低 (2.14 < 2.20)                            | Ubuntu 22.04 默认 libva                                                                                                                   | 从源码编译 libva 2.22.0                                                              |
| AV1 编码器`refresh_frame_flags` 缺失                  | libva 2.22.0 不含此字段                                                                                                                   | 手动修补`va_enc_av1.h`                                                             |
| `cdm_storage_id.cc` 编译失败                          | Linux 不支持 CDM Storage ID                                                                                                               | `enable_cdm_storage_id = false`                                                    |
| OOM (-j2/-j4 时)                                        | 链接器 (lld) 内存峰值 25GB                                                                                                                | 降为`-j1`，保证稳定                                                                |
| **CEF GPU 进程崩溃 (error_code=1002)**            | Helper 用`g++` 编译，链接 `libstdc++`，与 CEF 的 `libc++` ABI 不兼容                                                                | 改用 Chromium 自带的`clang++` + `libc++` 编译（见第九章）                        |
| **DMA-BUF 不跟随 resize 重分配（NVIDIA Xid 13）** | `CefVideoConsumerOSR::SizeChanged()` 只调用 `SetResolutionConstraints()` 更新 oracle，未重启 capturer → DMA-BUF 缓冲池停留在初始尺寸 | 在`SizeChanged()` 末尾添加 `Stop()` + `Start()` 强制重建缓冲池（见第十章）     |
| **麒麟/统信 GLIBC 版本过低无法启动**              | `libcef.so` 编译时依赖宿主 Ubuntu 22.04 的 GLIBC 2.35，麒麟 V10 (2.31) 等系统报 `GLIBC_X.XX not found`                                | 设置`use_sysroot=true`，用 Debian Bullseye sysroot (GLIBC 2.31) 编译（见第十二章） |
| **Helper `__libc_start_main@GLIBC_2.34` 不兼容** | Helper x86_64 编译时未指定 `--gcc-toolchain`，`crt1.o` 从宿主系统取，引入 `GLIBC_2.34` 符号，导致在麒麟/UOS 上无法启动 | 添加 `--sysroot` + `--gcc-toolchain` 指向 Debian Bullseye amd64 sysroot（见第九章 x86_64 编译命令） |
| **Vulkan Loader 被 RPATH 拦截, WSI 缺失 → 窗口创建失败** | UE 二进制 RUNPATH 包含 `Binaries/ThirdParty/CEF/`，自带 `libvulkan.so.1` 无 WSI 符号被优先加载 | 三层修复：① Build.cs 移出 RPATH 目录 ② VulkanBootstrap dlsym WSI 验证 + LD_PRELOAD 纠正 ③ Docker 重新编译含 WSI 符号的 loader（x86_64 + arm64）（见第十一章） |

---

## 九、WebNativeBrowserHelper 编译 (关键!)

### 9.1 背景

`WebNativeBrowserHelper` 是 UE5 插件的 CEF 子进程可执行文件，运行在所有 CEF 子进程（GPU 进程、渲染进程、网络进程等）中。它负责注入 JS 双向通信桥 (`WebNative` API)，实现 UE ↔ Web 页面的消息传递。

### 9.2 C++ ABI 兼容性问题 (必须注意!)

> **这是最容易出错的地方！错一步整个 Linux 打包版本直接崩溃。**

CEF 的 `libcef_wn.so` 是 Chromium 源码树的产物，使用 **Chromium 自带的 `clang++` 编译器**和 **Chromium 的 `libc++` 标准库**编译。其中 `libc++` 使用了 `__Cr` 命名空间（ABI 隔离），与系统默认的 `libstdc++` 完全不兼容。

| 编译器              | 标准库                                 | 与 libcef_wn.so 兼容?                  |
| ------------------- | -------------------------------------- | ------------------------------------- |
| 系统`g++`         | `libstdc++.so.6`                     | **不兼容** → GPU 进程 segfault |
| 系统`clang++`     | `libstdc++.so.6`                     | **不兼容** → GPU 进程 segfault |
| Chromium`clang++` | Chromium`libc++.a` / `libc++abi.a` | **兼容**                        |

**错误症状**（使用 g++ 编译时）：

- 日志出现 `CEF processes started` 后立即 `ERROR: Process sent bad CefProcessType value: 1002`
- GPU 进程退出码 `error_code=1002` (`LAUNCH_RESULT_PROCESS_EXITED_BEFORE_CONNECTION`)
- 最终 FATAL: `GPU process isn't usable. Goodbye.`
- 所有 CEF 子进程（renderer、GPU、network、utility）全部崩溃

**验证方法** —— 检查编译产物的依赖：

```bash
# 正确的产物（使用 Chromium clang++ + libc++）:
$ readelf -d WebNativeBrowserHelper | grep NEEDED
 0x0000000000000001 (NEEDED)  共享库: [libcef_wn.so]
 0x0000000000000001 (NEEDED)  共享库: [libdl.so.2]
 0x0000000000000001 (NEEDED)  共享库: [libpthread.so.0]
 0x0000000000000001 (NEEDED)  共享库: [libc.so.6]
# ✅ 没有 libstdc++.so.6 —— 正确

# 错误的产物（使用 g++）:
$ readelf -d WebNativeBrowserHelper | grep NEEDED
 0x0000000000000001 (NEEDED)  共享库: [libcef.so]
 0x0000000000000001 (NEEDED)  共享库: [libstdc++.so.6]   # ❌ 不应该存在
 0x0000000000000001 (NEEDED)  共享库: [libc.so.6]
```

### 9.3 源码位置

```
Plugins/WebNativeBrowser/Source/WebNativeBrowserHelper/Private/WebNativeBrowserHelper.cpp
```

该文件 Windows/Linux 共用一套代码，通过 `#if defined(_WIN32)` 区分平台入口点（Win32 用 `wWinMain`，Linux 用 `main`）。

### 9.4 编译环境

Helper 编译**不需要独立的 CEF SDK**，而是直接利用 Chromium 编译树中的产物：

- **编译器**: Chromium 源码树自带的 `clang++`（`third_party/llvm-build/Release+Asserts/bin/clang++`）
- **头文件**: CEF 头文件（`cef/include/`）+ Chromium 生成的头文件（`out/Release_GN_x64/gen/`）
- **链接库**:
  - `libcef_dll_wrapper.a` — CEF C++ 包装层（**必须是 Chromium 编译产物**，不能用 CEF SDK 中的 CMake 版本）
  - `libcef_wn.so` — CEF 核心库（动态链接）
  - `libc++.a` + `libc++abi.a` — Chromium 的 libc++（静态链接，保证 ABI 兼容）

### 9.5 编译命令

编译脚本位于 `Plugins/WebNativeBrowser/Intermediate/build_helper_docker.bat`，需要在 **Docker 容器内部**执行。

#### x86_64 编译

> **重要**: 必须添加 `--sysroot` 和 `--gcc-toolchain` 指向 Chromium 自带的 Debian Bullseye sysroot（GLIBC 2.31），否则 `crt1.o` 会从宿主 Ubuntu 22.04 引入 `__libc_start_main@GLIBC_2.34`，导致 Helper 无法在 GLIBC 2.28/2.31 的国产系统上运行。

```bash
# 在 Docker 容器内执行
LLVM_BIN=/work/cefbuild/chromium/src/third_party/llvm-build/Release+Asserts/bin
OUTDIR=/work/cefbuild/chromium/src/out/Release_GN_x64
CEF_SDK=/work/cefbuild/fa_sdk
X64_SYSROOT=../chromium/src/build/linux/debian_bullseye_amd64-sysroot

cd $CEF_SDK
$LLVM_BIN/clang++ --sysroot=$X64_SYSROOT --gcc-toolchain=$X64_SYSROOT/usr -std=c++17 -O2 -g0 \
  -fno-exceptions -fno-rtti \
  -nostdinc++ -nostdlib++ \
  -isystem ../chromium/src/third_party/libc++/src/include \
  -isystem ../chromium/src/third_party/libc++abi/src/include \
  -I../chromium/src -I$OUTDIR/gen -I../chromium/src/buildtools/third_party/libc++ \
  -I../cef -I../cef/include -I$OUTDIR/gen/cef \
  -DWRAPPING_CEF_SHARED \
  -D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_EXTENSIVE \
  -D_LIBCPP_DISABLE_VISIBILITY_ANNOTATIONS \
  -D_LIBCXXABI_DISABLE_VISIBILITY_ANNOTATIONS \
  -D_GNU_SOURCE -DNDEBUG \
  -o WebNativeBrowserHelper \
  WebNativeBrowserHelper.cpp \
  $OUTDIR/obj/cef/libcef_dll_wrapper.a \
  -L$OUTDIR -l:libcef_wn.so \
  $OUTDIR/obj/buildtools/third_party/libc++/libc++.a \
  $OUTDIR/obj/buildtools/third_party/libc++abi/libc++abi.a \
  -lpthread -ldl \
  -Wl,-rpath,'$ORIGIN' \
  -fuse-ld=lld \
  -pthread -fPIC
```

#### arm64 交叉编译

与 x86_64 基本相同，额外添加 `--target=aarch64-linux-gnu`，并使用 arm64 的构建输出目录：

```bash
LLVM_BIN=/work/cefbuild/chromium/src/third_party/llvm-build/Release+Asserts/bin
OUTDIR_ARM64=/work/cefbuild/chromium/src/out/Release_GN_arm64

$LLVM_BIN/clang++ --target=aarch64-linux-gnu -std=c++17 -O2 -g0 \
  -fno-exceptions -fno-rtti \
  -nostdinc++ -nostdlib++ \
  -isystem ../chromium/src/third_party/libc++/src/include \
  -isystem ../chromium/src/third_party/libc++abi/src/include \
  -I../chromium/src -I$OUTDIR_ARM64/gen \
  -I../chromium/src/buildtools/third_party/libc++ \
  -I../cef -I../cef/include -I$OUTDIR_ARM64/gen/cef \
  -DWRAPPING_CEF_SHARED \
  -D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_EXTENSIVE \
  -D_LIBCPP_DISABLE_VISIBILITY_ANNOTATIONS \
  -D_LIBCXXABI_DISABLE_VISIBILITY_ANNOTATIONS \
  -D_GNU_SOURCE -DNDEBUG \
  -o WebNativeBrowserHelper_arm64 \
  WebNativeBrowserHelper.cpp \
  $OUTDIR_ARM64/obj/cef/libcef_dll_wrapper.a \
  -L$OUTDIR_ARM64 -l:libcef_wn.so \
  $OUTDIR_ARM64/obj/buildtools/third_party/libc++/libc++.a \
  $OUTDIR_ARM64/obj/buildtools/third_party/libc++abi/libc++abi.a \
  -lpthread -ldl \
  -Wl,-rpath,'$ORIGIN' \
  -fuse-ld=lld \
  -pthread -fPIC
```

### 9.6 关键编译参数说明

| 参数                                         | 说明                                                                             |
| -------------------------------------------- | -------------------------------------------------------------------------------- |
| `--sysroot=...`                            | **关键!** 指定 Chromium 自带的 Debian Bullseye sysroot，确保链接 GLIBC 2.31 的 `libc.so.6`，而非宿主 Ubuntu 22.04 的 GLIBC 2.35 |
| `--gcc-toolchain=...`                      | **关键!** 配合 `--sysroot` 使用，强制 clang 从 sysroot 内取 `crt1.o`/`crtbegin.o` 等 CRT 启动文件，避免从宿主系统引入 `__libc_start_main@GLIBC_2.34` |
| `-nostdinc++ -nostdlib++`                  | **关键!** 禁用系统默认的 C++ 标准库头文件和库，强制使用 Chromium 的 libc++ |
| `-fno-exceptions -fno-rtti`                | Chromium 代码风格：禁用异常和 RTTI（减小体积，与 libcef.so 一致）                |
| `-isystem .../libc++/src/include`          | 使用 Chromium 源码树中的 libc++ 头文件                                           |
| `-isystem .../libc++abi/src/include`       | 使用 Chromium 源码树中的 libc++abi 头文件                                        |
| `-DWRAPPING_CEF_SHARED`                    | CEF 动态链接模式标志                                                             |
| `-D_LIBCPP_HARDENING_MODE=...`             | 与 Chromium 编译时一致的安全加固级别                                             |
| `-D_LIBCPP_DISABLE_VISIBILITY_ANNOTATIONS` | 避免 libc++ 符号可见性冲突                                                       |
| `-Wl,-rpath,'$ORIGIN'`                     | 运行时从可执行文件所在目录查找`libcef.so`                                      |

### 9.7 一键编译（从 Windows 宿主机）

在 Windows 上通过 Docker 一键编译两个架构：

```bat
REM 1. 复制最新源码到 Docker 容器
docker cp Plugins\WebNativeBrowser\Source\WebNativeBrowserHelper\Private\WebNativeBrowserHelper.cpp fa-cef-build-v3:/work/cefbuild/fa_sdk/

REM 2. 执行编译
docker exec fa-cef-build-v3 bash /work/cefbuild/fa_sdk/build_helper.sh
```

> 注意: `build_helper.sh` 的内容就是上面两个架构的编译命令合并。实际使用的脚本是 `build_helper_docker.bat`（bat 语法但运行在容器 Linux 环境中）。

### 9.8 部署位置

编译产物需要复制到插件的两个目录（两处保持同步）：

**Binaries 目录**（打包时自动包含）:

```
Plugins/WebNativeBrowser/Binaries/ThirdParty/CEF/Linux/
├── x86_64/
│   └── WebNativeBrowserHelper    (1.6 MB)
├── arm64/
│   └── WebNativeBrowserHelper    (1.8 MB)
```

**Source 目录**（源码形式也可访问）:

```
Plugins/WebNativeBrowser/Source/ThirdParty/CEF/Linux/
├── x86_64/
│   └── WebNativeBrowserHelper
├── arm64/
│   └── WebNativeBrowserHelper
```

从 Docker 容器复制到本机:

```bat
docker cp fa-cef-build-v3:/work/cefbuild/fa_sdk/WebNativeBrowserHelper Binaries\ThirdParty\CEF\Linux\x86_64\
docker cp fa-cef-build-v3:/work/cefbuild/fa_sdk/WebNativeBrowserHelper_arm64 Binaries\ThirdParty\CEF\Linux\arm64\
```

### 9.9 注意事项

1. **每次编译覆盖上一次即可**，输出文件名固定为 `WebNativeBrowserHelper`（x86_64）和 `WebNativeBrowserHelper_arm64`（arm64），不要添加版本后缀。
2. **`libcef_dll_wrapper.a` 必须使用 Chromium 编译产物**（`out/Release_GN_x64/obj/cef/libcef_dll_wrapper.a`），不能使用 CEF 官方 SDK 中 CMake 编译的版本——两者内部符号不同，CMake 版本大小为 ~4.5MB，Chromium 产物为 ~22KB。
3. 如果更新了 CEF 版本（如从 7559 升级到更高版本），必须重新编译 Helper，因为 `libcef_dll_wrapper.a` 和 `libcef_wn.so` 接口可能不兼容。
4. arm64 编译需要 Docker 容器中有对应架构的 `libcef_dll_wrapper.a` 和 `libc++.a`/`libc++abi.a`——即需要先完成 arm64 的 Chromium/CEF 交叉编译。

---

## 十、DMA-BUF Resize 修复 (2026-06-26)

### 10.1 问题背景

CEF OSR 模式下使用 `ClientFrameSinkVideoCapturer` 捕获渲染帧。在 Linux 上，帧数据通过 DMA-BUF (NativePixmap) 共享给 UE5 宿主进程。

**问题**：CEF browser 创建时 DMA-BUF 缓冲池按初始 ViewSize 分配。当 UE5 调整 widget 大小后调用 `WasResized()`，只有渲染器按新尺寸渲染，但 DMA-BUF 缓冲池**不会重分配**。导致 CEF GPU 进程尝试将大尺寸内容写入小尺寸缓冲区 → NVIDIA Xid 13 GPU engine fault 崩溃。

**调用链**：

```
WasResized() → SynchronizeVisualProperties() → 渲染器更新
               → OnRenderFrameMetadataChangedAfterActivation()
                 → video_consumer_->SizeChanged(new_size)
                   → SetResolutionConstraints()  ← 只更新 oracle，不重启 capturer
```

### 10.2 根因

`CefVideoConsumerOSR::SizeChanged()` 只调用了 `SetResolutionConstraints()` 更新 capture oracle 的尺寸约束，但 DMA-BUF 缓冲池是在 `Start()` 时分配的。**不重启 capturer，缓冲池永远不会重分配**。

### 10.3 修复方案

**修改文件**：`cef/libcef/browser/osr/video_consumer_osr.cc`

在 `SizeChanged()` 末尾添加 `Stop()` + `Start()` 重启 capturer，强制按新尺寸重建 DMA-BUF 缓冲池：

```cpp
void CefVideoConsumerOSR::SizeChanged(const gfx::Size& size_in_pixels) {
  if (size_in_pixels_ == size_in_pixels) {
    return;
  }
  size_in_pixels_ = size_in_pixels;

  // Capture resolution will be held constant.
  video_capturer_->SetResolutionConstraints(size_in_pixels, size_in_pixels,
                                            true /* use_fixed_aspect_ratio */);

  // Restart capturer to force DMA-BUF buffer pool reallocation at the new
  // resolution.  SetResolutionConstraints() only updates the capture oracle;
  // the actual buffer pool is allocated during Start() and will not reflect
  // the new size until the capturer is restarted.
  video_capturer_->Stop();
  video_capturer_->Start(
      this, use_shared_texture_
                ? viz::mojom::BufferFormatPreference::kPreferGpuMemoryBuffer
                : viz::mojom::BufferFormatPreference::kDefault);
}
```

### 10.4 增量编译

修改仅涉及 1 个 `.cc` 文件，增量编译只需重编该文件 + 重新链接 `libcef_wn.so`：

```bash
cd /work/cefbuild/chromium/src
export PATH="/work/depot_tools:$PATH"
ninja -C out/Release_GN_x64 -j8 libcef_wn
```

增量编译耗时约 **1-2 分钟**（全量编译为 4-6 小时）。

### 10.5 自动化补丁脚本

`doc/buildhelper/patch_video_consumer.py` — 使用 Python 精确替换 `SizeChanged()` 方法，附带验证步骤。

```bash
docker cp doc/buildhelper/patch_video_consumer.py fa-cef-build-v3:/tmp/
docker exec fa-cef-build-v3 python3 /tmp/patch_video_consumer.py
```

---

## 十一、Vulkan Loader RPATH 冲突修复 (2026-07-23)

### 11.1 问题背景

WebNativeBrowser 插件需要一个新的 UE 模块 (VulkanBootstrap)，在 VulkanRHI 初始化前预加载 Vulkan loader。为了让 GLIBC 2.28 以下的老 Linux 系统也能运行，插件附带了一个 GLIBC 2.17 兼容的 `libvulkan.so.1`（Docker 编译）。该 loader 存放在插件目录中，打包时随 CEF 运行时文件一同 stage 到 release 目录。

**症状**：在原本能正常运行的 Deepin 25 (haier-PC, NVIDIA RTX 3060) 上，打包后的 UE5 程序崩溃：

```
LogLinux: Error: Unable to create a Vulkan window - make sure an up-to-date libvulkan.so.1 is installed.
```

`vulkaninfo` 正常、`vkCreateXlibSurfaceKHR` 可用，但 UE5 窗口创建失败。

### 11.2 根因：RPATH 优先级

UE5 Linux 二进制的 `RUNPATH`（类似 `RPATH`）中包含插件 CEF 文件的目录：

```
$ORIGIN/../../Plugins/WebNativeBrowser/Binaries/ThirdParty/CEF/Linux/x86_64
```

我们的 `libvulkan.so.1` 曾被 stage 到这个目录。Linux 动态链接器搜索顺序为：

```
LD_LIBRARY_PATH → RUNPATH → /etc/ld.so.cache → /usr/lib
```

**RUNPATH 优先于系统路径**，动态链接器在 RUNPATH 目录中找到了我们的 GLIBC 2.17 loader，就不再搜索系统目录。而我们当时的 loader **没有 WSI 符号**（`vkCreateXlibSurfaceKHR`、`vkCreateXcbSurfaceKHR` 等），导致 Vulkan 窗口创建失败。

注意：`LD_LIBRARY_PATH` 方式也同样有这个问题——只要我们的 loader 被 linker 优先找到，就会替代系统 loader。

### 11.3 修复方案（三层防护）

#### 第一层：Build.cs — RPATH 隔离

`WebNativeBrowser.Build.cs` 中，`libvulkan.so.1` 不再 stage 到 RPATH 目录 (`Binaries/ThirdParty/CEF/`)，改为独立的 `Binaries/ThirdParty/VulkanLoader/` 目录：

```csharp
// Stage our bundled libvulkan.so.1 to a SEPARATE directory OUTSIDE
// the CEF RPATH (Binaries/ThirdParty/CEF is in the linker's RUNPATH,
// which takes priority over system paths and would shadow the system
// loader on distributions that already ship one).
// VulkanBootstrap.cpp will add this directory to LD_LIBRARY_PATH at
// runtime ONLY when the system has no working loader.
{
    string VulkanSource = Path.Combine(CefStageSource, "libvulkan.so.1");
    if (File.Exists(VulkanSource))
    {
        string VulkanDest = Path.Combine("$(PluginDir)/Binaries/ThirdParty/VulkanLoader", CefArch, "libvulkan.so.1");
        RuntimeDependencies.Add(VulkanDest, VulkanSource, StagedFileType.NonUFS);
    }
}
```

#### 第二层：VulkanBootstrap.cpp — 三态探测

在 `StartupModule()` 中（UE 5.1-5.5），实现三步探测：

1. `dlopen("libvulkan.so.1", RTLD_NOW|RTLD_LOCAL)` — 探测系统 loader
2. `dlsym(handle, "vkCreateXlibSurfaceKHR")` — **验证 WSI 符号**，排除被 RUNPATH 意外捕获的残缺 loader
3. 根据结果决定策略：

| 探测结果                | 处理                                                     |
| ----------------------- | -------------------------------------------------------- |
| 找到 + 有 WSI           | 使用系统 loader，不做任何干预                             |
| 找到 + 无 WSI（意外）   | `LD_PRELOAD` 指向 `/usr/lib/*/libvulkan.so.1` 强制纠正 |
| 未找到（无系统 loader） | `LD_LIBRARY_PATH` 添加 `VulkanLoader` 目录，使用自带 loader |

#### 第三层：Docker 重新编译 — WSI 符号补全

之前 Docker 编译的 `libvulkan.so.1` 虽然传了 `-DBUILD_WSI_XCB_SUPPORT=ON` 和 `-DBUILD_WSI_XLIB_SUPPORT=ON`，但产物缺乏 WSI 符号。两个原因：

**x86_64**：构建脚本 bug。产物位于 `out/x86_64/loader/libvulkan.so.1.3.280`（有 WSI），脚本的 `find` 命令先找到了 `out/x86_64/libvulkan.so.1`（旧副本，无 WSI）。修复：直接用固定路径 `out/x86_64/loader/libvulkan.so.1.3.280`。

**arm64**：Chromium sysroot 不含 X11 开发头文件，cmake 无法检测到 X11。修复：
- 安装 arm64 多架构 X11/XCB 包：`libx11-dev:arm64 libxcb1-dev:arm64`（从 `ports.ubuntu.com`）
- 设置 `PKG_CONFIG_PATH=/usr/lib/aarch64-linux-gnu/pkgconfig`
- 去掉 `--sysroot` 参数，使用系统 multiarch 路径编译

### 11.4 最终状态

| 架构   | 大小   | WSI 符号                                | GLIBC  | 用途                            |
| ------ | ------ | --------------------------------------- | ------ | ------------------------------- |
| x86_64 | 598 KB | vkCreateXlibSurfaceKHR / XcbSurfaceKHR ✓ | 2.17   | 无系统 loader 时兜底            |
| arm64  | 644 KB | vkCreateXlibSurfaceKHR / XcbSurfaceKHR ✓ | 2.17   | 无系统 loader 时兜底            |

**运行时策略**：系统有 loader 且 WSI 完整 → 用系统的；系统无 loader → 用我们的。两者均能正确创建 Vulkan 窗口。

### 11.5 验证方法

在目标机器上检查实际加载的 loader：

```bash
cd <Release目录>/UE51_WebNative/Binaries/Linux
LD_DEBUG=libs ./UE51_WebNative --help 2>&1 | grep libvulkan
# 应该看到 /usr/lib/x86_64-linux-gnu/libvulkan.so.1（系统 loader）
# 不应该是 Binaries/ThirdParty/.../libvulkan.so.1（我们的）
```

日志中应有：

```
LogTemp: Display: WebNativeBrowser: system libvulkan.so.1 found with WSI support, using system loader (UE 5.1).
```

### 11.6 经验教训

1. **不要将非 CEF 的 .so 放入 RUNPATH 目录**。打包脚本 `Builds.cs` 中的 `RuntimeDependencies` 的 `$(PluginDir)/Binaries/ThirdParty/CEF/` 目录已经编入了 RUNPATH，任何放入此目录的共享库都可能被动态链接器优先加载。
2. **dlopen 无法绕过 RUNPATH**。`dlopen` 和直接链接的搜索顺序一致，RPATH/RUNPATH 都会优先生效。
3. **交叉编译需要完整的 sysroot 或 multiarch 包**。arm64 交叉编译 X11 相关库时，必须通过 `ports.ubuntu.com` + `dpkg --add-architecture` 或完整的 sysroot 获取目标架构的 X11 开发文件。

---
## 十二、GLIBC 兼容性 (2026-07-21)

### 12.1 背景

最早编译时 `use_sysroot=false`，`libcef_wn.so` 直接链接宿主 Ubuntu 22.04 的 GLIBC 2.35 符号。在麒麟 V10 (GLIBC 2.31) 上运行时报错：

```
/lib/x86_64-linux-gnu/libm.so.6: version `GLIBC_2.35' not found
/lib/x86_64-linux-gnu/libc.so.6: version `GLIBC_2.32' not found
/lib/x86_64-linux-gnu/libc.so.6: version `GLIBC_2.33' not found
/lib/x86_64-linux-gnu/libc.so.6: version `GLIBC_2.34' not found
```

**根因**：GLIBC 向前兼容（新版兼容旧版），但**不向后兼容**——新版 GLIBC 上编译的二进制无法在旧版 GLIBC 系统上运行。

### 12.2 解决方案：`use_sysroot=true`

将 GN 参数 `use_sysroot` 从 `false` 改为 `true`，Chromium 会自动使用源码自带的 `debian_bullseye_amd64-sysroot`（GLIBC **2.31**）进行编译，编译出的 `libcef_wn.so` 不依赖宿主 Ubuntu 22.04 的 GLIBC 2.35。

| 参数                     | 改前                | 改后                           |
| ------------------------ | ------------------- | ------------------------------ |
| `use_sysroot`          | `false`           | `true`                       |
| 编译用 GLIBC             | Ubuntu 22.04 (2.35) | Debian Bullseye sysroot (2.31) |
| `libcef_wn.so` 最高 GLIBC 需求 | 2.35 | **2.25** |
| 麒麟 V10 (2.31)          | ❌                  | ✅                             |
| UOS Server 20 A版 (2.31) | ❌                  | ✅                             |

> **注意**：修改 `use_sysroot` 后 **必须全量重编**（`rm -rf out/Release_GN_x64 && gn gen && ninja`），无法增量编译。
>
> 实际验证结果：x86\_64 和 arm64 的 `libcef_wn.so` **最高仅需 GLIBC 2.25**，低于 sysroot 的 GLIBC 2.31，原因是 CEF/Chromium 实际调用的 GLIBC 符号函数版本上限即 2.25（`GLIBC_2.18` 的 `getrandom` 和 `GLIBC_2.25` 的 `getentropy`）。

### 12.3 验证 GLIBC 版本

编译完成后，检查 `libcef_wn.so` 依赖的最高 GLIBC 版本：

```bash
readelf -V out/Release_GN_x64/libcef_wn.so | grep GLIBC_ | sort -Vu
```

预期输出**最高只到 `GLIBC_2.25`**，不应出现 `GLIBC_2.28` 及以上版本。

> **验证记录**（2026-07-21）：
> - **x86\_64**: GLIBC 2.2.5~2.25，最高 2.25
> - **arm64**: GLIBC 2.17~2.25，最高 2.25

### 12.4 兼容的 Linux 发行版

| 发行版                               | GLIBC          | 兼容？              |
| ------------------------------------ | -------------- | ------------------- |
| Ubuntu 22.04 / 24.04                 | 2.35+          | ✅                  |
| Ubuntu 20.04                         | 2.31           | ✅                  |
| Debian 11 (Bullseye)                 | 2.31           | ✅                  |
| Debian 12 (Bookworm)                 | 2.36           | ✅                  |
| CentOS Stream 9 / RHEL 9             | 2.34           | ✅                  |
| 麒麟 V10 SP1 (2503)                  | 2.31           | ✅                  |
| UOS Server 20 (A版/Debian系)         | 2.31           | ✅                  |
| CentOS 8 / RHEL 8                    | 2.28           | ✅（仅需 2.25）     |
| 麒麟 V10 SP1 (基础版)                | 2.28           | ✅（仅需 2.25）     |
| UOS Server 20 (E版/欧拉版)           | 2.28           | ✅（仅需 2.25）     |
| **CentOS 7 / RHEL 7**          | **2.17** | **❌ 不支持** |

### 12.5 CentOS 7 / RHEL 7 (GLIBC 2.17) 的兼容方案

CentOS 7 的 GLIBC 2.17 低于 `getentropy`（2.25）和 `getrandom`（2.18）的要求，无法直接运行。有以下选项：

1. **隔离安装 GLIBC 2.25+**：在 `/opt/glibc-2.25` 编译安装新 GLIBC，通过 `LD_LIBRARY_PATH` 指向运行，不影响系统。
2. **升级系统版本**：迁移至 CentOS Stream 9 / RHEL 9 或 Rocky Linux 9。
3. **容器化部署**：在 Docker 容器中使用较新的基础镜像（如 `ubuntu:20.04`）运行。

### 12.6 Docker 编译环境说明

当前 `Dockerfile` 基于 `ubuntu:22.04`，其 GLIBC 2.35 仅影响**编译宿主**的运行时。通过 `use_sysroot=true` 隔离后，编译产物与宿主 GLIBC 新版本**完全解耦**。宿主系统只需足够新以运行 Chromium 工具链（clang 22），无需与目标运行时 GLIBC 一致。
