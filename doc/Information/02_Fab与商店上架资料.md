# WebNativeBrowser Fab 商店上架资料

> 状态：已定稿，待提交。

---

## 资产统计（Fab 硬性要求）

| 类别 | 数量 | 说明 |
|---|---|---|
| 蓝图（Blueprints） | 2 | BP_DemoScene（演示关卡逻辑）、BP_WebNative（UMG Widget 控件） |
| 关卡（Maps） | 1 | DemoMap（含 17 个演示页面的完整示例关卡） |
| 纹理（Textures） | 3 | earth-night.jpg / earth-topology.png / night-sky.png（地球仪演示用） |
| HTML 演示页面 | 17 | 覆盖消息通道、数字孪生、视频、WebGL、WebRTC、GIS 等全部场景 |

---

## 商品标题

```
WebNativeBrowser — Enterprise Web UI & Chromium Browser for UE5
```

中文渠道：

```
WebNativeBrowser — UE5 高性能企业级跨平台 Web UI 与 Chromium 浏览器
```

---

## 短描述（Fab Short Description，200 字符以内）

> 面向 UE5.1–5.8 的企业级 Chromium 浏览器控件。JS↔UE 双向消息（单条 <1ms），Web 拖拽/点击放置到 3D 场景，Vue/React 无缝接入，Windows/Linux x64/ARM64 全平台，17 个开箱即用演示页面，内置 JSON 蓝图函数库。完整 Wiki 文档 + 13 章中文教程。

---

## 长描述（Fab Long Description）

### 一句话解决什么痛点

**把网页变成 Unreal Engine 的原生界面。** 不需要用 UMG/Slate 手写复杂表单、图表和业务流程页面——直接用 Vue、React 或原生 HTML 在 UE 里跑 Web，与 3D 场景双向交互。Web 负责数据与业务体验，UE 专注实时三维渲染。

### 核心能力

- **JS ↔ UE 双向消息**：单条 <1ms，10 万条约 220ms；对象自动 JSON 序列化，蓝图/C++ 双端 API，`WebNative.send()` / `.on()` / `.off()` 三接口
- **Web 拖拽/点击放置到 3D 场景**：从 Web 道具栏、设备列表拖拽资源到 UE 世界空间。插件提供 `SetFocusToGameViewport`、`GetRawPlatformCursorPos`、`DeprojectCursorToWorld` 公开蓝图接口，项目侧控制 Actor 创建、碰撞、吸附与权限
- **GPU 加速渲染**：D3D11/D3D12/Vulkan 自适应，GPU 共享内存跨进程纹理传输，无 CPU 拷贝开销；静态画面自动暂停渲染，动画/视频按需唤醒；持久纹理复用，每帧零额外显存分配
- **17 个开箱即用演示页面**：消息通道、数字孪生、拖拽/点击放置、视频播放、WebGL、GIS 地球仪、WebRTC、WebSocket 实时推送、iframe 桥接、透明穿透叠加层、性能压测、输入测试等
- **内置 JSON 蓝图函数库**：开箱即用，无需安装 JsonBlueprintUtilities 等任何第三方插件。完整操作链（创建/解析/序列化/字段读写/数组遍历），单字段读取约 0.06 µs

### 完整功能规格

**渲染与性能：**
- D3D11/D3D12（Windows）/ Vulkan（Linux）多后端自适应
- 智能帧率调节：静态画面零 GPU 开销，视频自适应帧率
- 最大 120 FPS，支持 4K 视频与最高 8K 应用
- 透明背景 + 可配置 alpha 阈值鼠标穿透
- 内置性能监视器叠加层（实时 FPS / 内存 / 渲染模式）

**输入与交互：**
- 键盘、鼠标、触摸全输入支持
- Linux 中文输入（拼音、候选词、中英切换、受控组件）
- 键盘事件双向转发（`bForwardUEKeyEvents`，焦点在 UE 场景也转发给网页）
- 全局 alert/confirm/prompt 注入（Google 风格白色对话框，所有网页自动生效）

**文件与下载：**
- `<input type="file">`：Windows 原生系统对话框 / Linux Runtime Slate 对话框（可进 Shipping 包）
- 下载保存对话框 + 内置进度条/完成通知 toast（白色 Material 风格）
- 下载进度/完成/失败 JS 事件广播（`webNativeDownloadProgress` / `Complete` / `Failed`）

**调试与日志：**
- 远程 DevTools 调试（Ctrl+F12 快捷键 / 端口范围 9223–9262）
- 插件日志 + CEF 日志独立输出到 `<Project>/Saved/Logs/cef/`
- 控制台命令运行时切换日志级别（Error/Warning/Display/Verbose）

**权限与安全：**
- 18 项可配置权限策略（麦克风、摄像头、桌面捕获、剪贴板、通知、地理位置、WebXR、MIDI 等）
- 全局策略 `media_permission_policy` / `permission_prompt_policy`（allow / deny / prompt）
- CEF 命令行参数注入（透明背景、跨域调试等）

**多开与云渲染：**
- 单应用多浏览器控件 + 同一打包程序多实例
- 多开模式（`multi_open`）：每实例独立缓存/日志目录，避免 SQLite 锁冲突
- 与 UE Pixel Streaming 组合，Web UI 作为画面输出
- 开发/生产/云渲染三套 ini 配置预设

**Linux 专项适配：**
- x86_64 / ARM64 双架构，GLIBC ≥ 2.17
- 单进程/多进程可配置（国产 CPU/GPU 兼容性优先建议单进程）
- 已完成砺算、摩尔线程 GPU 专项适配
- 麒麟 V10、UOS Server 20 等国产系统实测兼容
- 长时间运行内存增长解决方案（`-vmapoolevict` 参数，RSS 增长率降低 78%）

### 跨平台

| 平台 | 架构 | 图形后端 |
|---|---|---|
| Windows 10+ | x64 | D3D11 / D3D12 |
| Linux | x86_64 | Vulkan |
| Linux | ARM64 | Vulkan |

### 面向哪些场景

- **数字孪生**：Web 承载设备树、告警、报表和业务流程，UE 承载 3D 园区/产线/建筑
- **游戏与运行时工具**：道具库、商城、关卡编辑器、任务面板
- **AI 应用界面**：承载 AI 生成的 Vue/React 页面或智能问答前端
- **报表与数据大屏**：ECharts、地图、实时监控仪表盘
- **云渲染交付**：与 UE Pixel Streaming 组合，Web UI 作为画面输出
- **国产化部署**：麒麟、统信、ARM64 信创环境

---

## 文档与支持

**完整 Wiki 文档（13 章中文教程）：**
[https://github.com/starTechnology1994/uewebbrowser/wiki](https://github.com/starTechnology1994/uewebbrowser/wiki)

从快速开始到 API 参考，覆盖安装、消息协议、参数配置、高级交互、案例介绍、CEF 配置、文件工作流、平台兼容性、云渲染、Linux 中文支持、FAQ、API 参考、授权说明。

**仓库与 Issue：**
[https://github.com/starTechnology1994/uewebbrowser](https://github.com/starTechnology1994/uewebbrowser)

**授权咨询 / 商务合作：**
[startechnology1994@163.com](mailto:startechnology1994@163.com)

---

## 技术信息字段

| 字段 | 填写 |
|---|---|
| Supported Engine Versions | 5.1, 5.2, 5.3, 5.4, 5.5, 5.6, 5.7, 5.8 |
| Supported Development Platforms | Windows 10+ ; Linux x86_64/ARM64 (GLIBC ≥ 2.17) |
| Supported Target Build Platforms | Win64, Linux, LinuxArm64 |
| Code Modules | WebNativeBrowser (Runtime), WebNativeBrowserCore (Runtime), WebNativeBrowserEditor (Editor), WebNativeBrowserVulkanBootstrap (Runtime), WebNativeBrowserFileDialog (Runtime) |
| C++ Classes | Yes |
| Blueprint Support | Yes |
| Network Replicated | No |
| Documentation | https://github.com/starTechnology1994/uewebbrowser/wiki |
| Example Project | 含 DemoMap 关卡 + 17 个开箱即用演示页面 |

---

## 搜索标签

```
Unreal Engine, Web Browser, Chromium, CEF, UMG, Blueprint,
Vue, React, Digital Twin, Web UI, Linux, ARM64,
中文输入, 数字孪生, 数据大屏, 国产化, Pixel Streaming
```

---

## 审核说明模板

> WebNativeBrowser is a commercial, closed-source Unreal Engine code plugin. This package is submitted for Fab validation. Full documentation: https://github.com/starTechnology1994/uewebbrowser/wiki
>
> **Test steps:**
> 1. Open DemoMap with matching UE version.
> 2. Run the numbered demos from `Content/webnative/html/`: messaging, interaction (drag/click to scene), video, input, iframe, data dashboard, GIS, WebGL, transparent overlay, WebSocket, performance benchmark, WebRTC, and iframe bridge.
> 3. Test Blueprint API: bind `OnMessageReceived` → call `SendMessageToJS`.
> 4. Test `SetFocusToGameViewport` + `DeprojectCursorToWorld` for drag-to-place workflow.
> 5. Verify built-in JSON Blueprint library: `Create Json Object` → `Set Json Fields` → `Json Object To String`.
> 6. Verify download events: click a download link → check `webNativeDownloadProgress` / `Complete` JS events.
>
> No external account or internet access is required for local demos.
>
> Licensing & business inquiries: startechnology1994@163.com
