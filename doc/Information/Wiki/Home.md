# WebNative Browser

> 在 Unreal Engine 5 中嵌入原生级 Chromium 浏览器，把 Vue、React 与现代 Web 应用带入三维场景。
>
> **Windows · Linux x86_64 · Linux ARM64 · GLIBC ≥ 2.17**

[![GitHub](https://img.shields.io/badge/GitHub-starTechnology1994%2FUEWebNativeBrowser-181717?logo=github)](https://github.com/starTechnology1994/uewebbrowser)
[![Wiki](https://img.shields.io/badge/Docs-Wiki-0a7)](https://github.com/starTechnology1994/uewebbrowser/wiki)
[![Issues](https://img.shields.io/badge/Support-Issues-orange)](https://github.com/starTechnology1994/uewebbrowser/issues)
[![Platforms](<https://img.shields.io/badge/Platforms-Win64%20%7C%20Linux%20x86__64%20%7C%20Linux%20ARM64-blue>)]()
[![C++](https://img.shields.io/badge/C%2B%2B-17-00599C?logo=c%2B%2B)]()
[![CEF](<https://img.shields.io/badge/CEF-131%20%2F%20Chromium%20144-4285F4?logo=google-chrome>)]()

---

## 一句话定位

WebNativeBrowser 是面向 Unreal Engine 5.1–5.8 的高性能企业级跨平台 Web UI 与 Chromium 浏览器解决方案，让 Web 技术栈与 UE 三维渲染在同一画面里无缝协作。在 AI 快速发展的今天，如果你希望以最快速度把 AI 生成的前端、AI 应用界面或实时数据大屏落地到三维场景里，它是当前最高效的选择——Vue/React + UE 蓝图的双向通信、完整 Web 能力、GPU 直通渲染与多平台一致性，让你能专注于业务。

---

## 它能做什么

### 数字孪生

让 Vue/React 承载设备树、告警、工单、报表、GIS 与业务流程，UE 专注园区、产线、建筑、设备与实时状态，**可视、可查、可控的三维数字世界**。

### 游戏与运行时工具

Web 端做道具库、商城、活动页、任务面板和编辑工具，UE 端保留游戏世界、Actor、玩法和权威逻辑——**快速迭代的游戏 UI 与场景工具**。

### AI 应用界面

AI 助手、知识库、生成式页面在 Web 侧运行，结果回灌 UE 三维角色与场景——**AI 与实时三维的融合体验**。

### 报表与数据大屏

图表、表格、地图、筛选、响应式布局在 Web 侧，态势、对象状态、空间表达在 UE 侧——**数据与三维联动的驾驶舱**。

> 详细场景与架构分层参见 [数字孪生、游戏、AI 与报表解决方案](Solution-Scenarios.md)。

---

## 为什么选 WebNativeBrowser

### 高性能 GPU 加速渲染

- 基于 GPU 共享内存的跨进程纹理传输，画面直通 UE5 渲染管线，**无 CPU 拷贝开销**
- Windows D3D11/D3D12、Linux Vulkan，**多渲染后端自适应**
- 持久纹理复用，**每帧零额外显存分配**

### 智能帧率调节

- **静态画面零开销**：页面静止时自动暂停渲染
- **动态内容按需渲染**：动画、滚动实时唤醒
- **视频自适应帧率**：自动匹配视频帧率，避免无效重复合成

### 跨平台与多架构

- Windows x64、Linux x86_64、Linux ARM64 **三大主流平台统一体验**
- 同一份前端代码无需为不同平台重复适配
- 已完成砺算、摩尔线程等国产 GPU 专项适配

### 完整的现代 Web 能力

- Chromium 144 / CEF 131，**覆盖 WebRTC、WebGL 2.0、MediaSource、Canvas**
- 4K 视频，最高 8K 应用场景
- Widevine DRM、WebRTC、WebSocket、requestAnimationFrame 全部支持

### 高效双向通信

- **JS ↔ UE 消息通道**：单条 < 1ms，10 万条 ~220 ms
- 蓝图/C++ 双端 API，自动 JSON 处理
- 单条消息上限 4 MiB（JS→UE）/ 2 MiB（UE→JS）

### 企业级特性

- **同一应用多浏览器控件** + **同一打包程序多实例**
- 与 **Unreal Engine Pixel Streaming** 组合使用
- 18 项可配置的网页权限策略
- 离线授权验证机制

---

## 用户旅程

按你的角色与目标，按顺序阅读即可：

| 阶段            | 你想做的事                           | 看这一篇                                                   |
| --------------- | ------------------------------------ | ---------------------------------------------------------- |
| ① 选包与安装   | 选对 UE 版本/平台，把插件放进项目    | [安装与版本选择](Installation.md)                           |
| ② 5 分钟跑通   | 创建第一个 Widget、加载 hello.html   | [5 分钟快速开始](Quick-Start.md)                            |
| ③ 双向通信     | JS ↔ UE 消息、类型兼容、批量发送    | [JS ↔ UE 消息通信](Messaging.md)                           |
| ④ 前端工程化   | Vue/React 项目接入、AI 生成 UI       | [Vue、React 与 AI UI 工作流](Vue-React-AI.md)               |
| ⑤ 业务场景     | 数字孪生、游戏、AI、报表的典型架构   | [数字孪生、游戏、AI 与报表](Solution-Scenarios.md)          |
| ⑥ 高级交互     | Web 拖拽/点击放置到 UE 场景          | [Web → UE 场景放置](Web-to-UE-Placement.md)                |
| ⑦ 文件与剪贴板 | 文件选择、上传、下载事件             | [文件选择、上传与下载](File-Workflows.md)                   |
| ⑧ Linux 部署   | ARM64、中文输入、国产 GPU、单/多进程 | [Linux、ARM64 与中文输入](Linux.md)                         |
| ⑨ 多开与流送   | 多实例、Pixel Streaming 组合         | [多开与 Pixel Streaming](Multi-Instance-Pixel-Streaming.md) |
| ⑩ 排错与兼容   | 兼容性表、发布前测试、已知问题       | [兼容性与发布检查](Compatibility.md)                        |
| ⑪ 疑难解答     | 透明穿透、消息延迟、RSS 增长等       | [常见问题](FAQ.md)                                          |

---

## 平台与兼容性一览

| 项目          | 范围                                                                |
| ------------- | ------------------------------------------------------------------- |
| Unreal Engine | 5.1 – 5.8（每个版本独立包）                                        |
| Windows       | Win64，Windows 10+                                                  |
| Linux         | x86_64 / ARM64，**最低 GLIBC 2.17**（面向公开客户建议 2.31+） |
| 浏览器内核    | Chromium 144 / CEF 131                                              |
| 渲染后端      | D3D11 / D3D12（Windows）、Vulkan（Linux）                           |
| 最大帧率      | 120 FPS                                                             |
| 国产 GPU      | 已完成砺算、摩尔线程专项适配                                        |
| 编程语言      | C++17                                                               |

> 详细发行版兼容性表与发布前测试清单见 [兼容性与发布检查](Compatibility.md)。

---

## 获取支持与反馈

### 公开仓库

- **源码 / Issue / Release**：[https://github.com/starTechnology1994/uewebbrowser](https://github.com/starTechnology1994/uewebbrowser)
- **文档与 Wiki**：[https://github.com/starTechnology1994/uewebbrowser/wiki](https://github.com/starTechnology1994/uewebbrowser/wiki)
- **问题反馈**：[https://github.com/starTechnology1994/uewebbrowser/issues](https://github.com/starTechnology1994/uewebbrowser/issues)

### 提交问题前请准备

- WebNativeBrowser 版本（如 v1.0.0）
- Unreal Engine 版本（如 UE 5.4）
- 操作系统与架构（如 Windows 11 x64 / Ubuntu 22.04 ARM64）
- CPU、GPU 与驱动版本
- Development 或 Shipping 构建
- 最小复现步骤
- 脱敏后的日志（来自 `<Project>/Saved/Logs/cef/`）

### ⚠️ 私密问题请走商务渠道

- **机器码文件、.license 授权文件、客户业务数据、未脱敏日志** —— **不要** 提交到公开 Issue 或 Wiki
- 授权相关问题请通过购买渠道联系授权方
- 安全漏洞请通过仓库 **Security Advisories** 私密报告

---

## 🙏 尊重版权与开发者劳动

WebNativeBrowser 是商业闭源软件。看似"只是一个浏览器插件"，但每一行代码背后都凝聚了大量**国产化与跨平台底层适配**的实际工程投入——这些方向在公开社区里几乎没有人系统性做过：

- **Linux ARM64 全栈适配**：从 CEF Helper 多进程、GPU 渲染、Vulkan 共享纹理到中文输入法、剪贴板、Runtime Slate 文件对话框，逐一打通
- **国产 GPU 专项验证与适配**：砺算、摩尔线程等国产 GPU 的 GPU 进程、视频硬件解码、渲染管线兼容性问题，没有现成方案可参考，只能逐项调试
- **国产操作系统深度验证**：麒麟 V10 SP1、UOS Server 20 等系统的库版本、桌面环境、输入法集成与单/多进程切换
- **三平台统一体验**：Windows D3D11/D3D12、Linux x86_64/ARM64 Vulkan，跨平台的 JS↔UE 通信、性能监视器、权限策略保持行为一致

这些工作**没有捷径，也无法靠公开社区拼凑**——它需要长期投入、对底层系统的理解，以及对客户真实部署环境的持续跟踪。

请通过 [GitHub Releases](https://github.com/starTechnology1994/uewebbrowser/releases) 关注公开版本更新，**商业使用请购买正式授权**——这是支持我们持续维护、跟进新国产化硬件与新 UE 版本的最直接方式。

- 未经授权使用、复制、传播本插件源代码或二进制文件均属侵权
- 禁止逆向工程、反编译、反汇编本插件
- 详细授权条款、个人版/商业版定价与法律声明见仓库 README 授权章节

---

## 版本与许可

- 当前版本：**v1.0.0**（2026-07-12）
- 授权类型：个人版 / 商业版（详见 README 授权与定价章节）
- 闭源发布：Fab 商店

---

## 致谢

基于 [Chromium Embedded Framework (CEF)](https://bitbucket.org/chromiumembedded/cef) 与 Unreal Engine 5 构建。
