# Windows 编译修改记录

> 仓库：`E:\cefcb\chromium\src`
> 基础版本：Chromium `0489183c5c` + CEF branch `7559`
> 记录日期：2026-07-17

---

## 概述

该仓库基于 Chromium M144 + CEF M144，所有提交由用户 `sunrui` 操作，共 5 个提交：

| # | 提交 ID | 日期 | 说明 | 性质 |
|---|--------|------|------|------|
| 1 | `3674a3914a` | 2026-07-10 | Initial commit: CEF M144 adapter patches (439 个文件，+4317/-720) | **CEF 官方补丁** |
| 2 | `4cfa0fd61e` | 2026-07-10 | Add .gitignore | 构建管理 |
| 3 | `92e27a94d1` | 2026-07-10 | Improve .gitignore | 构建管理 |
| 4 | `c4ebb32f6c` | 2026-07-10 | gitignore: exclude generated test data | 构建管理 |
| 5 | `ca5ead27a6` | 2026-07-10 | **Fix IME composition character bounds** | **自定义修改** |

---

## 一、CEF 官方补丁（不需要维护）

初始提交 `3674a3914a` 包含 CEF 官方的 99 个 patch 文件（位于 `cef/patch/patches/`），覆盖 441 个文件。这些是 CEF 官方提供的 Chromium 适配补丁，**不是自定义修改，不需要单独维护**。

CEF 官方补丁通过 `cef/patch/patch.cfg` 配置文件管理，在执行 `cef_create_projects` 构建步骤时自动应用。

**关键补丁列表（部分）：**
- `gn_config.patch` — GN 构建配置、VS 版本、SDK 配置
- `runhooks.patch` — 自定义 VS 工具链、GYP_MSVS_VERSION 环境变量
- `base_logging_3951.patch` — bootstrap.exe 崩溃日志处理
- `content_2015.patch` — Content 层 CEF 适配
- `base_test_4396276.patch` — 测试依赖移除
- 等共 99 个

---

## 二、自定义源代码修改

### 修改 1：修复 iframe 中输入法候选窗口坐标偏移

| 项目 | 内容 |
|------|------|
| **提交** | `ca5ead27a6` |
| **作者** | sunrui <1109330354@qq.com> |
| **日期** | 2026-07-10 12:55 |
| **文件** | `third_party/blink/renderer/core/frame/web_frame_widget_impl.cc` |
| **改动量** | +9 行 |
| **问题** | 当 CEF 页面加载 iframe 时，在 iframe 内使用输入法（IME），候选词窗口位置不正确（使用了 iframe 局部坐标而非根 frame 全局坐标） |
| **作用** | 将 IME 候选字符边界坐标从子 frame 的局部坐标系转换到根 frame 坐标系 |

#### 修改代码

```cpp
// 文件: third_party/blink/renderer/core/frame/web_frame_widget_impl.cc
// 函数: WebFrameWidgetImpl::GetCompositionCharacterBoundsInWindow()
// 位置: 约第 4130 行，在 for 循环内部

void WebFrameWidgetImpl::GetCompositionCharacterBoundsInWindow(
    Vector<gfx::Rect>* bounds_in_dips) {
  // ... 前置代码 ...

  for (auto& rect : bounds_from_blink) {
    // ====== 新增开始 ======
    // If the focused frame is a child frame (iframe), convert coordinates from
    // the child frame's local coordinate system to the root frame's coordinate
    // system so the IME candidate window appears at the correct screen position.
    if (focused_frame->LocalRoot() != focused_frame) {
      rect = To<WebLocalFrameImpl>(focused_frame)
                 ->GetFrame()
                 ->View()
                 ->ConvertToRootFrame(rect);
    }
    // ====== 新增结束 ======
    bounds_in_dips->push_back(widget_base_->BlinkSpaceToEnclosedDIPs(rect));
  }
}
```

#### 修复原理

```
修复前：
┌─────────────────────────┐
│  主 Frame (Root)        │
│                         │
│  ┌──────────────┐       │  IME 候选窗口出现在 iframe 的 (x,y)
│  │ iframe       │       │  但 Blink 返回的是相对于 iframe 的局部坐标
│  │              │       │  ← 候选窗口出现在错误位置
│  │  [输入框]    │       │
│  └──────────────┘       │
└─────────────────────────┘

修复后：
┌─────────────────────────┐
│  主 Frame (Root)        │
│                         │
│  ┌──────────────┐       │  先通过 ConvertToRootFrame() 转换坐标
│  │ iframe       │       │  IME 候选窗口正确出现在输入框下方
│  │              │       │
│  │ [输入框]     │       │  ← 候选窗口在正确位置 ✓
│  └──────────────┘       │
└─────────────────────────┘
```

关键判断条件：
- `focused_frame->LocalRoot() != focused_frame` — 当焦点所在 frame 的 LocalRoot 不等于自身时，说明在 iframe 内部
- `ConvertToRootFrame(rect)` — 将局部坐标系下的矩形转换到根 frame 坐标系

---

## 三、构建管理修改（非源代码）

以下 3 个提交仅涉及 `.gitignore` 文件，用于管理构建产物的版本控制排除：

| 提交 | 内容 |
|------|------|
| `4cfa0fd61e` | 添加 `.gitignore`，排除 `/cef/`（单独维护）、`/python311/`、`/depot_tools/`、构建产物等 |
| `92e27a94d1` | 完善排除规则：增加 IDE 文件（.vs/.vscode/.idea）、Chromium 构建输出 (*.pak, *.bin, .ninja*) |
| `c4ebb32f6c` | 排除生成测试数据 `base/tracing/test/data/` 和 ChromeOS 文件 |

---

## 四、维护指南

### 如果 CEF 版本升级
当升级到新版 CEF 时，CEF 官方补丁会自动更新（通过 `cef/patch/` 目录）。但自定义的 IME 修复（`web_frame_widget_impl.cc`）需要确认是否仍然适用：
1. 检查新版 Chromium 的 `GetCompositionCharacterBoundsInWindow()` 函数是否已原生修复此问题
2. 如果未修复，需要将自定义代码重新应用到新版文件

### 如果 Chromium 版本升级
1. 重新应用所有 CEF 官方补丁
2. 重新应用 IME 修复到 `web_frame_widget_impl.cc`
3. 编译验证
