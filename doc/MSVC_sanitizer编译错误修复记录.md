# MSVC sanitizer 头文件引发的 __has_feature 编译错误修复记录

> 记录时间：2026-08-24
> 相关引擎：UE 5.1 ~ 5.8（本机 5.1/5.2/5.3/5.8 在 `C:\Program Files\Epic Games`，5.4~5.7 在 `D:\Program Files\Epic Games`）
> 关键词：C4668 / C4067 / `__has_feature` / `__has_include` / sanitizer / MSVC 工具链

---

## 1. 问题现象

在 **Visual Studio 中"重新生成"解决方案** 时构建失败，报错如下：

```
[5/26] Compile SharedPCH.UnrealEd.ShadowErrors.cpp
C:\Program Files\Epic Games\UE_5.1\Engine\Source\Runtime\Core\Public\Experimental\ConcurrentLinearAllocator.h(29):
  error C4668: 没有将"__has_feature"定义为预处理器宏，用"0"替换"#if/#elif"
  error C4067: 预处理器指令后有意外标记 - 应输入换行符

error MSB3073: 命令""C:\Program Files\Epic Games\UE_5.1\Engine\Build\BatchFiles\Rebuild.bat" ..."已退出，代码为 -1。
========== 全部重新生成: 0 成功，1 失败 ==========
```

报错点位于引擎头文件 [ConcurrentLinearAllocator.h](<file:///C:/Program%20Files/Epic%20Games/UE_5.1/Engine/Source/Runtime/Core/Public/Experimental/ConcurrentLinearAllocator.h#L27-35>) 第 29 行：

```cpp
#if PLATFORM_HAS_ASAN_INCLUDE
#include <sanitizer/asan_interface.h>
#if defined(__SANITIZE_ADDRESS__)
#define IS_ASAN_ENABLED 1
#elif __has_feature(address_sanitizer)   // ← 报错点：MSVC 不识别 __has_feature
```

---

## 2. 关键矛盾现象

| 场景                                       | 结果                            |
| ------------------------------------------ | ------------------------------- |
| 终端直接跑`Rebuild.bat`（打包/命令行）   | **成功**                  |
| VS 里"重新生成"（MSBuild 路径）            | **失败**（C4668 + C4067） |
| 本机 VS 构建                               | 失败                            |
| 另一台电脑（无 14.33+ 工具链）编译同一插件 | **成功**                  |
| 以前打包                                   | 成功                            |

这串看似矛盾的现象，根因是同一个：**本机 MSVC 工具链环境里存在 `sanitizer/asan_interface.h`**。

---

## 3. 根因分析

### 3.1 触发机制链

1. 引擎 [Platform.h](<file:///C:/Program%20Files/Epic%20Games/UE_5.1/Engine/Source/Runtime/Core/Public/HAL/Platform.h#L118-120>) 定义：

   ```cpp
   #define PLATFORM_HAS_ASAN_INCLUDE __has_include(<sanitizer/asan_interface.h>)
   ```
2. **MSVC 14.33 及更高版本** 的 C++ 工具链自带 `include\sanitizer\asan_interface.h`（14.29 / 14.31 没有）。本机装有 8 个 MSVC 版本，其中 6 个带 sanitizer 头。
3. 一旦 cl 的搜索路径里能看到该头，`__has_include` 返回 1 → `ConcurrentLinearAllocator.h` 进入 `#if PLATFORM_HAS_ASAN_INCLUDE` 分支 → 求值裸写的 `#elif __has_feature(address_sanitizer)`。
4. MSVC 不识别 `__has_feature`（这是 clang 内置宏）：

   - C4668：未定义宏被替换为 0（UE 5.1 UBT 通过 `/we4668` 把该警告**升级为错误**，见 [VCToolChain.cs](<file:///C:/Program%20Files/Epic%20Games/UE_5.1/Engine/Source/Programs/UnrealBuildTool/Platform/Windows/VCToolChain.cs#L760-764>)）；
   - C4067：`#elif __has_feature(...)` 替换后的意外标记被 MSVC 按**硬错误**处理（UBT 没有对应的 `/wd4067` 开关，无法降级）。

### 3.2 为什么终端打包成功、VS 构建失败

- **终端/打包路径**：UBT 启动编译器前会主动清空 `INCLUDE` 环境变量（[VCToolChain.cs](<file:///C:/Program%20Files/Epic%20Games/UE_5.1/Engine/Source/Programs/UnrealBuildTool/Platform/Windows/VCToolChain.cs#L61-69>) 注释："Don't allow the INCLUDE environment variable to propagate"）。cl 只能看到 UBT 传入的 `/I` 路径（所选工具链 14.29 的 include，无 sanitizer）→ `__has_include` 返回 0 → 不进入 ASAN 分支 → 不报错。
- **VS"重新生成"路径**：VS → MSBuild → vcvars（默认用**最新**工具链 14.43/14.44）→ Rebuild.bat → cl。MSBuild 进程的 `INCLUDE` 环境变量残留了 14.43 的路径，cl 在 `/I` 找不到 sanitizer 后去 `INCLUDE` 里找到了它（失败构建的 `SharedPCH.UnrealEd.ShadowErrors.h.dep.json` 中实际解析到了 `14.43.34808\include\sanitizer\asan_interface.h`）→ 触发报错。

### 3.3 为什么另一台电脑成功

那台电脑没有安装 MSVC 14.33+ 工具链（或 VS 默认工具链不带 sanitizer 头），`__has_include` 返回 0，永不进入 `__has_feature` 分支——这是绝大多数机器的"默认状态"。

### 3.4 各 UE 版本受影响程度

| UE 版本 | ASAN 探测代码                   | UBT 首选工具链（自带 sanitizer？） | 终端打包 | VS 构建 |
| ------- | ------------------------------- | ---------------------------------- | -------- | ------- |
| 5.1     | 裸用`__has_feature`           | 14.29（无）                        | ✅       | ❌      |
| 5.2     | 裸用`__has_feature`           | 同 5.1                             | ✅       | ❌      |
| 5.3     | 裸用`__has_feature`           | 同 5.1                             | ✅       | ❌      |
| 5.4     | 裸用`__has_feature`           | 14.38→14.34（**有**）       | ❌       | ❌      |
| 5.5     | `defined(__has_feature)` 保护 | 14.44（有）                        | ✅       | ✅      |
| 5.6     | 同上                            | 14.44（有）                        | ✅       | ✅      |
| 5.7     | 同上                            | 14.44（有）                        | ✅       | ✅      |
| 5.8     | 同上                            | 14.50/14.44（有）                  | ✅       | ✅      |

要点：

- **5.1~5.4** 代码是裸用 `__has_feature`，只要 cl 看得到 sanitizer 头就会报错；
- **5.4 特例**：其 UBT 首选 14.34~14.38（全部自带 sanitizer 头），所以**一旦本机装了这些工具链，5.4 连终端打包都会报错**（不再只是 VS）；
- **5.5 起** 引擎代码已修复（`#elif defined(__has_feature)`），无论环境如何都不会报错；
- 引擎代码修复的提交时机是 **5.5 版本**。

---

## 4. 解决方案

### 4.1 原则

不修改引擎源码、不修改工程 Target.cs、不依赖全局 BuildConfiguration.xml（插件须客户零改动）。本质是**本机 MSVC 环境问题**，因此在工具链层面解决。

### 4.2 操作：改名移走 sanitizer 头目录

在 **管理员 PowerShell** 中执行（会把本机所有带 sanitizer 头的工具链目录改为 `sanitizer.disabled`）：

```powershell
Get-ChildItem "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Tools\MSVC" -Directory |
  Where-Object { Test-Path "$($_.FullName)\include\sanitizer" } |
  ForEach-Object { Rename-Item "$($_.FullName)\include\sanitizer" "sanitizer.disabled" }
```

（普通权限会被拒绝，提示 `Access to the path ... is denied`，需以管理员运行或用 UAC 提权。）

本机实际处理的目录（6 个）：

```
14.33.31629 / 14.34.31933 / 14.36.32532 / 14.38.33130 / 14.43.34808 / 14.44.35207
```

### 4.3 效果

- 所有 UE 版本回归"干净机器"状态：`__has_include(<sanitizer/asan_interface.h>)` 返回 0，永不进入 `__has_feature` 分支；
- 5.1~5.4 的 VS 构建 / 终端打包 **全部修复**；
- 5.5~5.8 **完全不受影响**（代码本就有保护）；
- 唯一代价：**本机无法做 ASAN（AddressSanitizer）内存检测构建**，但日常开发/打包/发布均不使用 ASAN。

### 4.4 验证结果

1. **VS 等价路径（MSBuild 重新生成）**：执行 `MSBuild UE51_WebNative.sln /t:Rebuild ...` 之前必现失败，修复后 **18 actions 全部完成，退出码 0**，`SharedPCH.UnrealEd.ShadowErrors.cpp` 与 `SharedPCH.Engine.ShadowErrors.cpp` 均编译通过。
2. **打包路径**：`BuildFabV2.bat UE51 All` 成功，Win64 / Linux x86_64 / Linux arm64 各库全部编译通过并生成 ZIP。

---

## 5. 注意事项 / 还原

1. **还原**：把 `sanitizer.disabled` 改回 `sanitizer` 即可：

   ```powershell
   Rename-Item "C:\...\MSVC\14.43.34808\include\sanitizer.disabled" "sanitizer"
   ```
2. **VS 更新 / 修复可能恢复这些目录**——如果以后再次出现 C4668/C4067，重新执行第 4.2 节的改名命令即可。
3. **其他项目影响**：移除的只是 ASAN 头文件，普通 C++ 项目不使用它，无影响。
4. **打包机 / 客户机器**：只要机器上没有 14.33+ 工具链（或 VS 默认工具链不带 sanitizer 头），就不会触发此问题，无需处理。

---

## 6. 排查要点速查（供以后参考）

- 报错特征：`C4668 __has_feature` + `C4067 意外标记`，报错文件是引擎 `ConcurrentLinearAllocator.h`，编译单元是 `SharedPCH.*.ShadowErrors.cpp`。
- 判定依据：失败构建的 `*.dep.json` 是否解析到 `sanitizer\asan_interface.h`；`include\sanitizer` 目录是否存在于本机 MSVC 工具链。
- 快速临时绕过（不推荐长期）：终端命令行构建（UBT 会清 INCLUDE）可以绕过 VS/MSBuild 的问题，但 **5.4 除外**（其首选工具链自带 sanitizer）。
- 终极判定：能编译的机器 = 没有 14.33+ MSVC 工具链；报错机器 = 装了 14.33+ 且 VS 默认用它。
