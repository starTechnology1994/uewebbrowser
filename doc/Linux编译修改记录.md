# Linux 编译修改记录

> 仓库位置：Docker 镜像 `fa-cef-linux-env:7559`，数据卷 `fa_cef_linux_7559` → `/work`（历史容器名 `fa-cef-build-v3` / `fa-cef-build`）
> Chromium 源码：`/work/cefbuild/chromium/src`（commit `0489183c5c`）
> CEF 源码：`/work/cefbuild/chromium/src/cef`（commit `a64d41206`，分支 `7559`）
> Chromium 版本：`144.0.7559.255`
> 记录日期：2026-07-17（初版） / 2026-10-31（增补修改 2、修改 3）

---

## 概述

Linux 编译在 Docker 容器中进行，与 Windows 不同，**修改没有提交到 git**——直接编辑文件后编译。因此无法通过 `git log` 查看提交记录，只能通过 `git diff` / `git status` 查看当前工作区变更。

### 修改来源分析

| 仓库                 | 修改文件数         | 性质                                                         |
| -------------------- | ------------------ | ------------------------------------------------------------ |
| `chromium/src`     | 439 个文件         | **全部是 CEF 官方 adapter patches**（与 Windows 一致） |
| `chromium/src/cef` | **3 个文件** | **自定义修改**：DMA-BUF resize 修复、`libcef_wn` 改名、加速帧失败可观测 |
| `chromium/src`（非官方补丁部分） | 1 个文件 | **自定义修改**：捕获结果 `gmb_populated` 判定与日志 |

---

## 一、CEF 官方补丁（不需要维护）

`chromium/src` 下 439 个已修改文件全部来自 CEF 官方 99 个 patch 文件（位于 `cef/patch/patches/`），通过 `cef_create_projects` 步骤自动应用。**不是自定义修改，与 Windows 版本完全一致的 CEF 标准补丁**。

---

## 二、自定义源代码修改

### 修改 1：DMA-BUF 缓冲池不跟随 resize 重建（核心修复）

| 项目               | 内容                                              |
| ------------------ | ------------------------------------------------- |
| **仓库**     | `chromium/src/cef`（CEF 官方仓库）              |
| **文件**     | `libcef/browser/osr/video_consumer_osr.cc`      |
| **函数**     | `CefVideoConsumerOSR::SizeChanged()`            |
| **改动量**   | +10 行（插入到第 73 行后）                        |
| **补丁脚本** | `doc/buildhelper/patch_video_consumer.py`（项目仓库内） |
| **修复日期** | 2026-06-26                                        |

#### 问题

CEF OSR 模式下使用 `ClientFrameSinkVideoCapturer` 捕获渲染帧。Linux 上帧数据通过 DMA-BUF (NativePixmap) 共享给 UE5。

**症状**：UE5 调整 widget 大小后，CEF GPU 进程崩溃，NVIDIA Xid 13 GPU engine fault。

**根因**：`SizeChanged()` 只调用了 `SetResolutionConstraints()` 更新 capture oracle 的尺寸约束，但 DMA-BUF 缓冲池是在 `Start()` 时分配的。不重启 capturer，旧尺寸的缓冲区无法容纳新尺寸的渲染内容 → 越界写入 → GPU 崩溃。

```
调用链：
WasResized() → SynchronizeVisualProperties() → 渲染器更新（按新尺寸渲染）
               → OnRenderFrameMetadataChangedAfterActivation()
                 → video_consumer_->SizeChanged(new_size)
                   → SetResolutionConstraints()  ← 只更新 oracle，不重建缓冲池 ❌
```

#### 修改代码

```cpp
// 文件: cef/libcef/browser/osr/video_consumer_osr.cc
// 函数: CefVideoConsumerOSR::SizeChanged()
// 位置: 第 73 行后

void CefVideoConsumerOSR::SizeChanged(const gfx::Size& size_in_pixels) {
  if (size_in_pixels_ == size_in_pixels) {
    return;
  }
  size_in_pixels_ = size_in_pixels;

  // Capture resolution will be held constant.
  video_capturer_->SetResolutionConstraints(size_in_pixels, size_in_pixels,
                                            true /* use_fixed_aspect_ratio */);

  // ====== 新增开始 ======
  // Restart capturer to force DMA-BUF buffer pool reallocation at the new
  // resolution.  SetResolutionConstraints() only updates the capture oracle;
  // the actual buffer pool is allocated during Start() and will not reflect
  // the new size until the capturer is restarted.
  video_capturer_->Stop();
  video_capturer_->Start(
      this, use_shared_texture_
                ? viz::mojom::BufferFormatPreference::kPreferGpuMemoryBuffer
                : viz::mojom::BufferFormatPreference::kDefault);
  // ====== 新增结束 ======
}
```

#### 修复原理

```
修复前：
┌──────────────────────────────────────┐
│ WasResized(1920x1080 → 800x600)      │
│   ↓                                  │
│ SizeChanged(800x600)                  │
│   ├─ SetResolutionConstraints()  ✓    │
│   └─ DMA-BUF pool STILL at 1920x1080 │ ← 越界写入 → Xid 13 ❌
└──────────────────────────────────────┘

修复后：
┌──────────────────────────────────────┐
│ WasResized(1920x1080 → 800x600)      │
│   ↓                                  │
│ SizeChanged(800x600)                  │
│   ├─ SetResolutionConstraints()  ✓    │
│   ├─ Stop()  释放旧 DMA-BUF 缓冲池    │
│   └─ Start() 按 800x600 重新分配  ✓  │
└──────────────────────────────────────┘
```

#### 自动化补丁

补丁脚本 `doc/buildhelper/patch_video_consumer.py` 使用 Python 精确替换 `SizeChanged()` 方法体：

```bash
docker cp doc/buildhelper/patch_video_consumer.py fa-cef-build-v3:/tmp/
docker exec fa-cef-build-v3 python3 /tmp/patch_video_consumer.py
```

脚本逻辑：

1. 读取 `video_consumer_osr.cc`
2. 查找原始 `SizeChanged()` 方法体
3. 替换为带 `Stop()` + `Start()` 的新版本
4. 验证替换成功

#### 增量编译

修改仅 1 个 `.cc` 文件，增量编译约 **1-2 分钟**：

```bash
cd /work/cefbuild/chromium/src
ninja -C out/Release_GN_x64 -j8 cefsimple chrome_sandbox
```

---

### 修改 2：`libcef` → `libcef_wn` 改名（2026-10-31）

| 项目               | 内容                                              |
| ------------------ | ------------------------------------------------- |
| **仓库**     | `chromium/src/cef`                              |
| **文件**     | `BUILD.gn`                                      |
| **改动量**   | 1 个 target 名 + 8 处依赖                         |
| **补丁**     | `WNB_CEF_repo_20261031.patch`                   |
| **修复日期** | 2026-10-31                                        |

#### 问题

插件按 `libcef_wn.so` 加载，产物文件名与 ELF `SONAME` 必须一致，否则 Helper 的
`NEEDED` 条目和插件 `dlopen` 都会落空。

#### 坑

只改 `shared_library("libcef")` 这一处、不改 8 处依赖时，`gn gen` 直接失败：

```
ERROR Unresolved dependencies.
//cef:cefclient   needs //cef:libcef
//cef:cefsimple   needs //cef:libcef
//cef:cefsimple_capi needs //cef:libcef
//cef:ceftests    needs //cef:libcef
```

#### 修改

```gn
-  shared_library("libcef") {
+  shared_library("libcef_wn") {

-      ":libcef",
+      ":libcef_wn",
```

8 处 `":libcef"` 全部替换。**只匹配带闭合引号的精确串**，不要碰 `":libcef_dll_wrapper"`。

#### 验证

```bash
readelf -d libcef_wn.so | grep SONAME     # 期望 libcef_wn.so
```

---

### 修改 3：加速帧失败可观测 + 不再硬崩（2026-10-31）

| 项目               | 内容 |
| ------------------ | ---- |
| **仓库**     | `chromium/src/cef` + `chromium/src` |
| **文件**     | `libcef/browser/osr/video_consumer_osr.cc`、`components/viz/service/frame_sinks/video_capture/frame_sink_video_capturer_impl.cc` |
| **改动量**   | +56 / −7 |
| **补丁**     | `WNB_CEF_repo_20261031.patch`、`WNB_Chromium_capture_20261031.patch` |
| **修复日期** | 2026-10-31 |

#### 问题 1：`CHECK` 直接杀进程

`OnFrameCaptured()` 的 `use_shared_texture_` 分支入口原本是：

```cpp
CHECK(data->is_gpu_memory_buffer_handle() &&
      (info->pixel_format == media::PIXEL_FORMAT_ARGB ||
       info->pixel_format == media::PIXEL_FORMAT_ABGR));
```

加速捕获一旦失败、结果退化成系统内存，或 `pixel_format` 不是 ARGB/ABGR，
**整个浏览器进程被 CHECK 杀死**（不是丢一帧，是进程级崩溃）。

#### 问题 2：全零 dma-buf 被当成成功，且无任何日志

旧代码：

```cpp
if (result->IsEmpty()) { CaptureFailed(...); } else { CaptureSucceeded(); }
```

`CopyOutputResult::destination()` 文档写明"通常但不总是"与请求的 destination 一致。
当 compositor 没把像素写进 pool 的那块 SharedImage、退化为 `kSystemMemory` 时，
结果非空但内容是零，旧逻辑判成功 → 交付给插件一块**全零 dma-buf**。

现场表现就是插件状态栏 `DMA-BUF(ERR)`，而且无法区分：

- 一帧都没交付（GBM / modeset 链路不通）
- 交付了但内容为空（NVIDIA 压缩缓冲对外部上下文不可见）

#### 修改

**(1) `CHECK` → 容错丢帧**

```cpp
if (!data->is_gpu_memory_buffer_handle() ||
    (info->pixel_format != media::PIXEL_FORMAT_ARGB &&
     info->pixel_format != media::PIXEL_FORMAT_ABGR)) {
  LOG(WARNING) << "[WNB-CAP] accelerated frame rejected: ...";
  return;   // ScopedVideoFrameDone 仍会调用 Done()
}
```

**(2) 成功判定收紧为"真的落进 SharedImage"**

```cpp
const bool gmb_populated =
    !result->IsEmpty() &&
    (result->destination() == CopyOutputResult::Destination::kSharedImage ||
     AllowUnpopulatedGmb());

if (!gmb_populated) { ...CaptureFailed... }
UMA_HISTOGRAM_CAPTURE_SUCCEEDED("RGBA", gmb_populated);
```

**(3) 逃生开关**

`CEF_ALLOW_UNPOPULATED_GMB=1` 或 `--cef-allow-unpopulated-gmb` 恢复旧行为
（不落到 SharedImage 也算成功），便于现场 A/B 对比。
用环境变量而非命令行开关，是因为 CEF 的命令行开关不会转发到 GPU 进程。

#### 日志（均已限流，每 60 次一条）

```
[WNB-CAP] accelerated frame rejected: gmb_handle=0 pixel_format=... coded_size=... count=...
[WNB-CAP] RGBA capture result not populated: dest=... empty=... size=... count=...
```

#### 与插件侧回退逻辑的配合

丢弃而非崩溃，使插件的加速路径 watchdog 能正常判"无加速帧"并回退 CPU，
而不是整个进程一起死。这是 CEF 侧与 `WNB_UE57_改动` 的接口约定。

#### 2026-11-01 增补：resize 期旧尺寸帧过滤

| 项目               | 内容 |
| ------------------ | ---- |
| **文件**     | `libcef/browser/osr/video_consumer_osr.cc` / `.h` |
| **改动量**   | +52 / −0 |
| **来源**     | `最新版的修改/CEF_1_cef仓库.patch` |
| **补丁**     | `WNB_CEF_repo_20261031.patch`（2026-11-01 重编） |

**原因**：`SizeChanged()` 里的 `Stop()+Start()` 之后，合成面仍会在旧尺寸上停留若干帧。
插件按 `coded_size` 判定纹理尺寸，收到旧尺寸帧就会请求重建纹理——720 ↔ 1080 来回切换时
每帧都会新建纹理 + `vkMapMemory`，既漏帧又浪费。

**改动**：

1. `SizeChanged()` 末尾追加 `video_capturer_->RequestRefreshFrame()`，并重置丢帧预算；
2. `OnFrameCaptured()` 开头：`info->coded_size != size_in_pixels_` 时丢帧并请求刷新；
3. 预算 **90 帧 / 3 秒**，超预算后放弃过滤（防止永久尺寸不符导致黑屏）。

第 2 条是核心；第 1 条虽属重复请求（`Start()` 内部已 `RefreshEntireSourceNow()`），
保留它是为了覆盖"surface 尚未完成 resize"的窗口。

**验收**：`SONAME=libcef_wn.so`、GLIBC 最高 `2.25`；
本次 x64 `ca338c5efa915028f0978d3cfd197b64`（414,635,488 B）、
arm64 `5fba0d71c38ee8cb07d887a914e55f56`（429,385,008 B）。

#### 刻意没有采纳的改动

来自另一台机器整理的 `00_CEF源码改动/patch_*.patch`：

| 未采纳                                                       | 原因 |
| ------------------------------------------------------------ | ---- |
| `kPreferSharedImageWithNativeHandle` 偏好切换                 | 对方实测「换了全 0，tiled/linear 都是 0」；且必须同时放宽 CHECK 才不崩，收益 0 / 风险非零 |
| 放宽 `CHECK(pixel_format_ != RGBAF16 ...)`、`populates_gpu_memory_buffer` 条件化 | 与上一条同组，离开偏好切换没有意义 |

---

## 三、系统依赖修改（非源代码）

### libva 2.22.0 + 头文件修补

Ubuntu 22.04 自带的 libva 2.14 不满足 Chromium 144 要求（>= 2.20），需要从源码编译：

```bash
# 编译安装 libva 2.22.0
cd /tmp
wget https://github.com/intel/libva/releases/download/2.22.0/libva-2.22.0.tar.bz2
tar xf libva-2.22.0.tar.bz2 ; cd libva-2.22.0
meson setup build --prefix=/usr --buildtype=release -Dwith_glx=yes -Dwith_wayland=yes -Dwith_x11=yes
ninja -C build -j$(nproc) ; ninja -C build install ; ldconfig
```

**libva 头文件修补**：`/usr/include/va/va_enc_av1.h` 缺少 `refresh_frame_flags` 字段（仅在 git master 中存在，2.22.0 发行版不含），而 Chromium 144 的 `media/gpu/vaapi/av1_vaapi_video_encoder_delegate.cc` 使用了该字段：

```bash
sed -i '590a\    uint8_t refresh_frame_flags;' /usr/include/va/va_enc_av1.h
```

---

## 四、与 Windows 版本的差异

| 修改项                                             | Windows              | Linux                 |
| -------------------------------------------------- | -------------------- | --------------------- |
| CEF 官方 patches（439 文件）                       | 已 commit            | 直接编辑（未 commit） |
| IME iframe 坐标修复 (`web_frame_widget_impl.cc`) | **已应用** ✅  | **未应用** ❌   |
| DMA-BUF resize 修复 (`video_consumer_osr.cc`)    | 不适用               | **已应用** ✅   |
| git 提交记录                                       | 5 个 commit (sunrui) | 无 commit（直接编辑） |
| 系统依赖修补                                       | VS 工具链配置        | libva 2.22.0 + 头文件 |
| `libcef` → `libcef_wn` 改名（`BUILD.gn`）         | 不适用               | **已应用** ✅   |
| 加速帧失败可观测 (`gmb_populated` / `[WNB-CAP]`) | 不适用               | **已应用** ✅   |

---

## 五、维护指南

### 应用补丁（新环境/容器重建后）

1. CEF 补丁随 `cef_create_projects` 自动应用
2. 执行 DMA-BUF 修复：
   ```bash
   docker cp Scripts/patch_video_consumer.py fa-cef-build-v3:/tmp/
   docker exec fa-cef-build-v3 python3 /tmp/patch_video_consumer.py
   ```
3. 如果使用 iframe + 输入法场景，需要手动应用 IME 修复（见 Windows编译修改记录.md 第二章）

### 容器内改动状态与回滚（2026-10-31）

- 镜像 / 卷：`fa-cef-linux-env:7559` / `fa_cef_linux_7559`（挂载到 `/work`）
- 导出补丁：`00_CEF源码改动/WNB_CEF_repo_20261031.patch`、`WNB_Chromium_capture_20261031.patch`
- 卷内备份：`/work/wnb_patches/`
- 本次编译产物：`out/Release_GN_x64/libcef_wn.so` 414,635,488 B（2026-11-01 09:01）、
  `out/Release_GN_arm64/libcef_wn.so` 429,385,008 B（2026-11-01 09:05）；
  验收 `SONAME=libcef_wn.so`、GLIBC 最高 `2.25`、`WNB-CAP` 字符串 ×2、`CEF_ALLOW_UNPOPULATED_GMB` 存在

回滚：

```bash
cd /work/cefbuild/cef
git checkout -- BUILD.gn libcef/browser/osr/video_consumer_osr.cc
cd /work/cefbuild/chromium/src
git checkout -- components/viz/service/frame_sinks/video_capture/frame_sink_video_capturer_impl.cc
```

> 不要用 `git clean -fd` / `git reset --hard`：这棵树有 439 个历史构建适配改动，会被一起毁掉。

增量编译：

```bash
cd /work/cefbuild/chromium/src
./buildtools/linux64/gn gen out/Release_GN_x64
ninja -C out/Release_GN_x64 -j8 libcef_wn
```

`BUILD.gn` 改过 target 名，**必须先 `gn gen`**，否则 ninja 找不到 `libcef_wn` 目标。

运行时开关（CEF 侧）：

| 环境变量 | 作用 |
| --- | --- |
| `CEF_ALLOW_UNPOPULATED_GMB=1` | 恢复"不落 SharedImage 也算成功"的旧行为（现场 A/B 排查用） |

### 如果 CEF 版本升级

1. 确认新版 CEF 的 `video_consumer_osr.cc` 是否已原生修复 DMA-BUF resize 问题
2. 如果未修复，将 `Stop()` + `Start()` 重新应用到新版文件
3. 检查编译参数和系统依赖是否需要更新

### 如果 Chromium 版本升级

1. 重新拉取新版 Chromium + CEF
2. 重新应用所有 CEF 补丁
3. 重新应用 DMA-BUF 修复
4. 检查 libva 版本要求是否变更
