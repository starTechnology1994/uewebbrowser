# Linux 编译修改记录

> 仓库位置：Docker 容器 `fa-cef-build-v3` 内
> Chromium 源码：`/work/cefbuild/chromium/src`（commit `0489183c5c`）
> CEF 源码：`/work/cefbuild/chromium/src/cef`（commit `a64d41206`，分支 `7559`）
> Chromium 版本：`144.0.7559.255`
> 记录日期：2026-07-17

---

## 概述

Linux 编译在 Docker 容器中进行，与 Windows 不同，**修改没有提交到 git**——直接编辑文件后编译。因此无法通过 `git log` 查看提交记录，只能通过 `git diff` / `git status` 查看当前工作区变更。

### 修改来源分析

| 仓库                 | 修改文件数         | 性质                                                         |
| -------------------- | ------------------ | ------------------------------------------------------------ |
| `chromium/src`     | 439 个文件         | **全部是 CEF 官方 adapter patches**（与 Windows 一致） |
| `chromium/src/cef` | **1 个文件** | **自定义修改**：DMA-BUF resize 修复                    |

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

### 如果 CEF 版本升级

1. 确认新版 CEF 的 `video_consumer_osr.cc` 是否已原生修复 DMA-BUF resize 问题
2. 如果未修复，将 `Stop()` + `Start()` 重新应用到新版文件
3. 检查编译参数和系统依赖是否需要更新

### 如果 Chromium 版本升级

1. 重新拉取新版 Chromium + CEF
2. 重新应用所有 CEF 补丁
3. 重新应用 DMA-BUF 修复
4. 检查 libva 版本要求是否变更
