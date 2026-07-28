# CEF Linux 编译环境

在任意安装了 Docker 的 Windows/Linux 机器上,从零还原与当前完全一致的 CEF 7559 / Chromium 144.0.7559.255 编译环境。

## 文件说明

| 文件 | 作用 |
|---|---|
| `Dockerfile.cefbuilder` | 基础镜像:Ubuntu 22.04 + 系统依赖 + depot_tools(约 4.6GB) |
| `setup_cef_build_env.sh` | 容器内执行:拉取 CEF/Chromium 源码,锁定 commit,应用补丁,配置编译 |
| `build_cef.sh` | 容器内执行:编译 libcef.so (x64 + arm64) |
| `build_helper.sh` | 容器内执行:编译 WebNativeBrowserHelper 子进程(已在上级目录) |

## 快速开始(3 步)

### 第 1 步:构建基础镜像(约 10 分钟)

```powershell
cd e:\GitProjects\SmartFactory\UE51_Webview\Plugins\WebNativeBrowser\Resources\buildhelper\docker-env
docker build -t fa-cef-linux-env:7559 -f Dockerfile.cefbuilder .
```

### 第 2 步:启动容器并初始化源码(首次约 1-2 小时)

```powershell
# 创建数据卷(持久化源码和编译产物,避免容器删除后丢失)
docker volume create fa_cef_linux_7559

# 启动容器
docker run -d --name fa-cef-build-new -v fa_cef_linux_7559:/work fa-cef-linux-env:7559 sleep infinity

# 复制初始化脚本进容器
docker cp setup_cef_build_env.sh fa-cef-build-new:/work/
docker cp ../build_helper_linux.sh fa-cef-build-new:/work/cefbuild/fa_sdk/build_helper.sh

# 执行初始化(拉取 67GB 源码,耗时较长)
docker exec fa-cef-build-new bash -c "cd /work && bash setup_cef_build_env.sh"
```

初始化完成后,容器内会有:
```
/work/cefbuild/cef/                      CEF 源码 (a64d41206)
/work/cefbuild/chromium/src/             Chromium 源码 (0489183c5c)
/work/cefbuild/chromium/src/out/Release_GN_x64/    x64 编译配置
/work/cefbuild/chromium/src/out/Release_GN_arm64/  arm64 编译配置
/work/cefbuild/fa_sdk/                   helper 编译目录
```

### 第 3 步:编译 CEF 和 helper

```powershell
# 复制 helper 源码进容器
docker cp ../../../../Source/WebNativeBrowserHelper/Private/WebNativeBrowserHelper.cpp fa-cef-build-new:/work/cefbuild/fa_sdk/

# 编译 libcef.so (x64 + arm64,首次约 2-4 小时/架构)
docker exec fa-cef-build-new bash -c "cd /work && bash build_cef.sh all"

# 编译 WebNativeBrowserHelper (x64 + arm64,约 1 分钟)
docker exec fa-cef-build-new bash -c "cd /work/cefbuild/fa_sdk && bash build_helper.sh"
```

## 版本锁定信息

所有版本号已硬编码在脚本中,确保与当前环境完全一致:

| 组件 | 版本 | Commit |
|---|---|---|
| CEF | 138 | `a64d41206d68114a48352e43996e8d66baf9b64e` |
| Chromium | 144.0.7559.255 | `0489183c5c12c7eee284f68ab0c815ca1001ddf2` |
| depot_tools | - | `c46c2e905741fa94ce6870f9c95978117b8a7917` |
| clang/llvm | 22.0.0git | (由 gclient sync 自动下载) |
| Ubuntu | 22.04.5 LTS | (Dockerfile 基础镜像) |

## 编译配置 (args.gn)

两个架构的编译配置已内置在 `setup_cef_build_env.sh` 中,关键选项:

| 选项 | x64 | arm64 | 说明 |
|---|---|---|---|
| `target_cpu` | `"x64"` | `"arm64"` | 目标架构 |
| `is_official_build` | `true` | `true` | 官方构建优化 |
| `use_sysroot` | `true` | `true` | x64/arm64 皆使用 Chromium 自带 Debian Bullseye sysroot (GLIBC 2.31) |
| `proprietary_codecs` | `true` | `true` | 启用 H.264/HEVC/AAC |
| `enable_hevc_parser_and_hw_decoder` | `true` | `true` | HEVC 硬件解码 |
| `use_thin_lto` | `false` | `false` | 禁用 ThinLTO(加速编译) |
| `is_cfi` | `false` | `false` | 禁用 CFI(加速编译) |

## 增量编译

后续修改 CEF 源码后,只需重新编译改动的部分:

```powershell
# 修改 CEF 源码(例如修复 file_dialog_manager.cc)
docker exec fa-cef-build-new bash -c "nano /work/cefbuild/cef/libcef/browser/file_dialog_manager.cc"

# 增量编译(只编译改动的 .cc + 重新链接,约 5-30 分钟)
docker exec fa-cef-build-new bash -c "cd /work/cefbuild/chromium/src && ninja -C out/Release_GN_x64 libcef"
```

## 备份与迁移

### 备份编译环境

```powershell
# 导出 volume(包含所有源码和编译产物,约 133GB)
docker run --rm -v fa_cef_linux_7559:/work -v ${PWD}:/backup ubuntu \
    tar czf /backup/fa_cef_volume.tar.gz -C /work .

# 导出基础镜像(约 4.6GB)
docker save fa-cef-linux-env:7559 -o fa-cef-linux-env.tar
```

### 在新机器上恢复

```powershell
# 加载镜像
docker load -i fa-cef-linux-env.tar

# 恢复 volume
docker volume create fa_cef_linux_7559
docker run --rm -v fa_cef_linux_7559:/work -v ${PWD}:/backup ubuntu \
    tar xzf /backup/fa_cef_volume.tar.gz -C /work

# 启动容器
docker run -d --name fa-cef-build -v fa_cef_linux_7559:/work fa-cef-linux-env:7559 sleep infinity
```

## 常见问题

### Q: gclient sync 失败,提示网络错误?

A: 需要能访问 `chromium.googlesource.com`。如果在国内,可能需要配置代理:
```bash
# 在容器内配置 git 代理
git config --global http.proxy http://your-proxy:port
git config --global https.proxy http://your-proxy:port
```

### Q: 编译时内存不足?

A: ninja 默认用所有 CPU 核心,每个 job 约 2-4GB 内存。如果内存不够,限制并发数:
```bash
ninja -j4 -C out/Release_GN_x64 libcef   # 限制 4 个并发
```

### Q: arm64 编译报错找不到 libc.so.6?

A: 确认 `args.gn` 里 `use_sysroot = true`,并且 `gclient sync` 已下载了 sysroot:
```bash
ls /work/cefbuild/chromium/src/build/linux/debian_bullseye_arm64-sysroot/lib/aarch64-linux-gnu/libc.so.6
```

### Q: 如何修改 CEF 源码并重新编译?

A: 修改后直接 ninja 增量编译,ninja 会自动检测改动:
```bash
# 修改源码
docker exec fa-cef-build-new bash -c "vi /work/cefbuild/cef/libcef/browser/file_dialog_manager.cc"
# 增量编译(只编译改动的文件)
docker exec fa-cef-build-new bash -c "cd /work/cefbuild/chromium/src && ninja -C out/Release_GN_x64 libcef"
```

### Q: 如何还原 CEF/Chromium 源码到修改前?

A: 用 git 还原(已打了 tag 作为还原点):
```bash
# 还原 CEF
docker exec fa-cef-build-new bash -c "cd /work/cefbuild/cef && git checkout -- ."
# 还原 Chromium
docker exec fa-cef-build-new bash -c "cd /work/cefbuild/chromium/src && git checkout -- ."
```

## 与当前环境的一致性验证

初始化完成后,可以在容器内执行以下命令验证版本一致性:

```bash
echo "=== CEF ===" && cd /work/cefbuild/cef && git rev-parse HEAD
# 应输出: a64d41206d68114a48352e43996e8d66baf9b64e

echo "=== Chromium ===" && cd /work/cefbuild/chromium/src && git rev-parse HEAD
# 应输出: 0489183c5c12c7eee284f68ab0c815ca1001ddf2

echo "=== depot_tools ===" && cd /work/depot_tools && git rev-parse HEAD
# 应输出: c46c2e905741fa94ce6870f9c95978117b8a7917

echo "=== clang ===" && /work/cefbuild/chromium/src/third_party/llvm-build/Release+Asserts/bin/clang --version | head -1
# 应输出: clang version 22.0.0git
```

---

## WebNativeBrowserHelper 编译 (关键!)

### C++ ABI 兼容性问题 (必须注意!)

> **这是最容易出错的地方!错一步整个 Linux 打包版本直接崩溃。**

CEF 的 `libcef.so` 使用 **Chromium 自带的 `clang++`** 和 **Chromium 的 `libc++` 标准库**编译。`libc++` 使用了 `__Cr` 命名空间(ABI 隔离),与系统默认的 `libstdc++` 完全不兼容。

| 编译器 | 标准库 | 与 libcef.so 兼容? |
|---|---|---|
| 系统 `g++` | `libstdc++.so.6` | **不兼容** → GPU 进程 segfault |
| 系统 `clang++` | `libstdc++.so.6` | **不兼容** → GPU 进程 segfault |
| Chromium `clang++` | Chromium `libc++.a` / `libc++abi.a` | **兼容** |

**错误症状**(使用 g++ 编译时):
- 日志出现 `CEF processes started` 后立即 `ERROR: Process sent bad CefProcessType value: 1002`
- GPU 进程退出码 `error_code=1002`
- 最终 `FATAL: GPU process isn't usable. Goodbye.`
- 所有 CEF 子进程全部崩溃

**验证方法** —— 检查编译产物的依赖:

```bash
# 正确的产物(使用 Chromium clang++ + libc++):
$ readelf -d WebNativeBrowserHelper | grep NEEDED
 0x0000000000000001 (NEEDED)  共享库: [libcef.so]
 0x0000000000000001 (NEEDED)  共享库: [libdl.so.2]
 0x0000000000000001 (NEEDED)  共享库: [libpthread.so.0]
 0x0000000000000001 (NEEDED)  共享库: [libc.so.6]
# ✅ 没有 libstdc++.so.6 —— 正确

# 错误的产物(使用 g++):
$ readelf -d WebNativeBrowserHelper | grep NEEDED
 0x0000000000000001 (NEEDED)  共享库: [libcef.so]
 0x0000000000000001 (NEEDED)  共享库: [libstdc++.so.6]   # ❌ 不应该存在
```

### 关键编译参数

| 参数 | 说明 |
|---|---|
| `-nostdinc++ -nostdlib++` | **关键!** 禁用系统 C++ 标准库,强制使用 Chromium 的 libc++ |
| `-fno-exceptions -fno-rtti` | Chromium 代码风格:禁用异常和 RTTI |
| `-isystem .../libc++/src/include` | 使用 Chromium 的 libc++ 头文件 |
| `-DWRAPPING_CEF_SHARED` | CEF 动态链接模式标志 |
| `-Wl,-rpath,'$ORIGIN'` | 运行时从可执行文件所在目录查找 `libcef.so` |

### 部署位置

编译产物需要复制到插件目录:

```
Plugins/WebNativeBrowser/Binaries/ThirdParty/CEF/Linux/
├── x86_64/
│   └── WebNativeBrowserHelper    (1.6 MB)
├── arm64/
│   └── WebNativeBrowserHelper    (1.8 MB)
```

```powershell
docker cp fa-cef-build:/work/cefbuild/fa_sdk/WebNativeBrowserHelper Binaries\ThirdParty\CEF\Linux\x86_64\
docker cp fa-cef-build:/work/cefbuild/fa_sdk/WebNativeBrowserHelper_arm64 Binaries\ThirdParty\CEF\Linux\arm64\
```

### 注意事项

1. **`libcef_dll_wrapper.a` 必须使用 Chromium 编译产物**(`out/Release_GN_x64/obj/cef/libcef_dll_wrapper.a`),不能用 CEF SDK 中的 CMake 版本——两者内部符号不同。
2. 每次编译覆盖上一次即可,输出文件名固定为 `WebNativeBrowserHelper`(x86_64)和 `WebNativeBrowserHelper_arm64`(arm64)。
3. 如果更新了 CEF 版本,必须重新编译 Helper。

---

## 编译统计

| 项目 | 数值 |
|---|---|
| GN 生成的目标数量 | ~29,000 |
| 总编译时间 (-j10) | ~4-6 小时 |
| 总编译时间 (-j1) | ~24-36 小时 |
| 内存占用 (-j10) | 4-10 GB |
| 内存占用 (链接阶段) | 15-25 GB (单个 linker) |
| 编译输出目录大小 | ~40 GB |

### 并行度建议

| -j 值 | 内存占用 | 适用场景 |
|---|---|---|
| `-j1` | ~2 GB | 32GB 以下内存 |
| `-j4` | ~8 GB | 64GB 内存 |
| `-j10` | ~10 GB | 128GB 内存 |

> **警告**: 链接阶段 (`lld`) 单个进程可占 15-25 GB。建议内存不足时用 `ninja -j1` 保证稳定。

---

## 增量编译注意事项

1. **不要删除** `out/Release_GN_x64/.ninja_log` 和 `.ninja_deps`——删除会导致全量重编。
2. **不要删除** `out/Release_GN_x64/obj/` 目录下的 `.o` 文件。
3. 如果 `gclient sync` 更新了 Chromium 版本,需要重新全量编译。
4. 如果切换了 CEF 分支或 GN 参数大幅变化,建议 `rm -rf out/Release_GN_x64` 后重来。

---

## 已知修复记录

以下修复已内置在 `setup_cef_build_env.sh` 中,会在初始化时自动应用:

| 问题 | 原因 | 修复 |
|---|---|---|
| AV1 编码器 `refresh_frame_flags` 缺失 | libva 2.14 的 `va_enc_av1.h` 不含此字段 | 在 `uint16_t reserved16bits0;` 前插入 `uint8_t refresh_frame_flags;` |
| DMA-BUF 不跟随 resize 重分配 (NVIDIA Xid 13) | `CefVideoConsumerOSR::SizeChanged()` 只更新 oracle,不重启 capturer | 在 `SizeChanged()` 末尾添加 `Stop()` + `Start()` 强制重建缓冲池 |
| CEF GPU 进程崩溃 (error_code=1002) | Helper 用 `g++` 编译,与 CEF 的 `libc++` ABI 不兼容 | 改用 Chromium 自带 `clang++` + `libc++` 编译 |

---

## 最小系统要求

| 项目 | 要求 |
|---|---|
| CPU | 8 核以上 |
| 内存 | 32 GB 以上(建议 64 GB,`-j4` 并行编译) |
| 磁盘 | 200 GB 以上可用空间 |
| 网络 | 能访问 `chromium.googlesource.com` |
