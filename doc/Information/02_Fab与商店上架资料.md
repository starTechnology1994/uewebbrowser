# WebNativeBrowser Fab 与商店上架资料

> 状态：上架草案。兼容性矩阵、闭源包结构和第三方许可证确认完成后再正式提交。  
> 原则：商店页讲能力、价值、使用方式和已知边界，不公开实现路径。

## 上架前必须确认的事项

1. **闭源包结构**：Fab 当前 Code Plugin 规则要求包含 `.uplugin`、`Source`、`Content` 和 `Config`，并至少包含一个代码模块。WebNativeBrowser 的闭源、预编译交付方式需要先向 Fab 支持团队取得书面确认。
2. **版本验证**：为每个上架 UE 版本生成对应包，并完成 Editor 启动、Development/Shipping 打包与运行验证。
3. **平台验证**：Windows、Linux x86_64、Linux ARM64 分别建立真实测试记录。
4. **第三方许可**：随包提供 Chromium/CEF 等第三方组件的许可证和版权声明。
5. **宣传证据**：视频、WebRTC、中文输入、透明穿透、上传下载等卖点均需保留可复现测试。

Fab 当前官方要求参考：

- [Asset File Format and Structure Requirements in Fab](https://dev.epicgames.com/documentation/en-us/fab/asset-file-format-and-structure-requirements-in-fab)
- [Publishing Assets for Sale or Free Download in Fab](https://dev.epicgames.com/documentation/en-us/fab/publishing-assets-for-sale-or-free-download-in-fab)
- [Licenses and Pricing in Fab](https://dev.epicgames.com/documentation/en-us/fab/licenses-and-pricing-in-fab)

## 商品基础信息（中文）

### 商品标题

首选：

> WebNativeBrowser — Enterprise Web UI & Chromium Browser for UE5

中文渠道：

> WebNativeBrowser — UE5 高性能企业级跨平台 Web UI 与 Chromium 浏览器

### 一句话卖点

> 为数字孪生、游戏、AI 应用界面和数据报表连接现代 Web 与 UE5：让 Web 负责数据与业务体验，让 Unreal Engine 专注实时三维，加快从原型到交付。

### 商店短描述

WebNativeBrowser 是面向 UE5 的高性能企业级跨平台 Web UI 与 Chromium 浏览器解决方案，特别适用于数字孪生、游戏与运行时工具、AI 应用界面、报表和数据大屏。支持 Windows、Linux x86_64 与 Linux ARM64，并提供 Vue/React、JS ↔ UE 消息、场景拖拽/点击放置、中文输入、视频、文件流程与调试能力。

### 商店长描述

WebNativeBrowser 不只是一个“显示网页”的控件，而是一套连接现代 Web 前端与 Unreal Engine 的高性能企业级工作流。

它尤其面向数字孪生开发：Web 负责设备树、告警、工单、报表、地图和业务流程，UE 负责园区、产线、建筑、设备与实时三维状态。页面选择设备可以驱动 UE 镜头与对象，UE 状态也可以实时回推页面图表，帮助团队把“数据可视化”和“三维可操作”组合成一个产品体验。

当项目需要数据大屏、数字孪生面板、复杂表单、业务门户、视频页面、地图、富交互工具或频繁迭代的 UI 时，团队无需从头在 UMG/Slate 中重建成熟的 Web 组件。前端可以继续使用 Vue、React、HTML、CSS 和 JavaScript，也可以借助 AI 快速生成页面；UE 团队则专注实时三维、场景对象与业务逻辑。

在游戏工具、关卡编辑、展陈搭建和数字孪生等场景中，Web 页面还可以成为资产库、道具栏或设备目录。用户可以从 Web 直接拖拽资源到 UE 场景，或点击 Web 条目后将焦点切换到游戏视口并完成放置。插件提供公开的视口焦点、光标坐标和世界空间反投影接口，项目可在蓝图/C++ 中定义射线检测、预览、吸附、权限与 Actor 创建规则。

通过内置的双向消息接口，网页可以向 UE 发送对象、字符串、数字和布尔值，UE 可以将文本或 JSON 字符串推送回网页。蓝图与 C++ 均可参与处理，适合账号登录、设备控制、角色数据、图表更新、场景切换和实时状态同步。

插件面向真实交付场景提供完整交互支持，包括键盘、鼠标、触摸、Linux 中文输入、透明背景、透明区域鼠标穿透、网页拖拽、iframe、视频、音频、文件选择、上传、下载、权限策略和开发者调试。它支持一个 UE 应用中的多个浏览器控件以及同一打包应用多开，也可作为 UE 画面的一部分与 Pixel Streaming 组合使用。发布版本覆盖 Windows、Linux x86_64 与 Linux ARM64，并可针对国产 Linux 项目进行版本匹配。

无论你正在构建数字孪生、工业可视化、指挥中心、展厅应用、UE 桌面工具，还是希望把现有 Web 系统带入实时三维环境，WebNativeBrowser 都能显著减少重复界面开发，让原型、设计和最终产品更快衔接。

对于 AI 应用，插件可以承载 AI 辅助生成的前端界面，或把已有智能问答、知识库和生成式应用页面接入 UE；对于报表和数据大屏，可以直接复用成熟 Web 图表、表格、地图与筛选组件。AI 模型与数据服务仍由客户现有系统或项目后端提供。

## 核心功能列表

- 面向 Unreal Engine 5.1–5.8 提供对应版本包。
- 支持 Windows、Linux x86_64 和 Linux ARM64。
- 面向复杂 UI、高频业务消息、多控件和长时间运行场景优化。
- 统一的跨平台文本语义、消息顺序与完整性边界。
- Chromium 144 系列现代浏览器运行环境。
- 支持 Vue、React、HTML5、CSS 和 JavaScript 项目。
- 支持本地页面、内网应用和在线网页。
- JS ↔ UE 双向消息，支持蓝图与 C++。
- Web 资源面板到 UE 场景的拖拽放置与点击放置工作流。
- 可切换到 UE 游戏视口焦点，并获取光标和世界空间射线。
- 视频、音频、WebGL、Canvas、iframe 等网页场景。
- 透明背景与可配置的透明区域鼠标穿透。
- 键盘、鼠标、触摸、剪贴板和中文输入。
- Windows/Linux 文件选择、上传、下载及下载状态事件。
- 摄像头、麦克风、通知、剪贴板等权限策略。
- 前进、后退、刷新和 URL 导航。
- 内置调试能力与可配置日志。
- 页面静止时按需降低资源占用。
- Linux 单进程/多进程模式可配置。
- 单应用多浏览器控件与同一打包程序多开。
- 可与 Unreal Engine Pixel Streaming 项目组合使用。
- Linux 中文输入、Runtime/Shipping 文件流程及国产化环境适配。
- 已完成砺算 GPU 环境专项适配，具体型号和驱动见兼容性矩阵。
- 配套演示页面、快速入门、Wiki 与教程视频。

## 推荐使用场景

- 数字孪生和 GIS 可视化。
- 工业控制台、能源与设备监控。
- 智慧城市、交通与指挥中心。
- 企业展厅、交互大屏和沉浸式应用。
- UE 桌面工具和复杂业务软件。
- 游戏大厅、活动页、账号系统与内容门户。
- 游戏道具库、关卡搭建器、建筑/家具布置与运行时编辑工具。
- 需要复用已有 Vue/React 系统的项目。
- AI 助手、智能问答、知识库和生成式应用的 UE 可视化界面。
- 经营报表、实时监控、数据驾驶舱和多屏可视化。

## 四大方案入口

| 方向 | Web 负责 | UE 负责 | 典型成果 |
| --- | --- | --- | --- |
| 数字孪生 | 设备树、告警、工单、报表、GIS 与业务流程 | 实时三维场景、设备对象、镜头和交互 | 可视、可查、可控的数字世界 |
| 游戏与工具 | 道具库、商城、活动页、任务面板、运行时编辑器 | 游戏世界、Actor、玩法和权威逻辑 | 更快迭代的游戏 UI 与场景工具 |
| AI 应用界面 | 智能问答、知识库、AI 生成组件和结果展示 | 三维角色、场景反馈和业务动作 | AI 与实时三维融合体验 |
| 报表与大屏 | 图表、表格、地图、筛选和响应式布局 | 三维态势、对象状态和空间表达 | 数据与三维联动驾驶舱 |
- 国产 Linux 与 ARM64 部署项目。
- 云端数字孪生、远程展厅与 UE Pixel Streaming 项目。
- 多屏、多窗口、多个浏览器面板和应用多开场景。

## 技术信息字段

| 字段 | 建议填写 |
| --- | --- |
| Supported Engine Versions | 5.1–5.8；仅勾选已经完成对应包验证的版本 |
| Supported Development Platforms | Windows 10+；Linux x86_64/ARM64，建议 GLIBC 2.31+ |
| Supported Target Build Platforms | Win64、Linux、LinuxArm64 |
| Code Modules | Runtime、Editor，以及 Linux 运行时支持模块 |
| Network Replicated | No；业务可自行通过网络层同步 |
| C++ Classes | Yes |
| Blueprint Support | Yes |
| Documentation | 填写公开 Wiki URL |
| Example Project | 提供独立 Demo 工程或演示关卡 |
| Important Notes | 不支持 macOS；大型二进制数据建议走文件/HTTP；像素流送的远端本机文件选择需由项目单独实现 |

## 已知边界

公开写清边界有助于减少退款和差评：

- 当前不支持 macOS。
- Linux 发行版、CPU、GPU 和驱动组合较多，购买前应核对兼容性表。
- JS → UE 单条消息的公开支持上限为 4 MiB；UE → JS 为 2 MiB，均按 UTF-8 字节数计算。
- 大型文件、图片、视频或海量数据应使用文件、HTTP/本地服务或业务分片方案。
- 纯无桌面 Linux 仍可运行应用，但依赖交互窗口的能力需要结合项目部署方式评估。
- 像素流送中“远端用户本机选文件”属于远端浏览器上传流程，不等同于渲染服务器本机文件选择。
- Pixel Streaming 的远端键鼠、触摸和自定义输入需要按项目配置完成验证。
- 第三方网站可能受登录策略、跨域、证书、DRM 或网站自身安全策略影响。

## 商店 FAQ

### 是否支持 Vue 和 React？

支持。将前端项目构建为可部署网页后，可以加载本地、内网或在线地址。建议前端项目先在目标 Chromium 环境中完成基础验证。

### 网页能控制 UE 场景吗？

可以。网页通过 `WebNative.send()` 向 UE 发送业务消息；UE 可在蓝图或 C++ 中接收并操作场景对象。插件还提供 `SetFocusToGameViewport`、`GetRawPlatformCursorPos` 和 `DeprojectCursorToWorld` 蓝图接口，可组合实现从 Web 拖拽到场景或点击条目后在场景中放置。最终 Actor 类型、碰撞、吸附、权限和生成规则由项目控制。

### 是否需要前端开发经验？

简单页面可以直接使用现有示例或 AI 辅助生成。大型 Vue/React 项目仍建议遵循标准前端工程实践。

### 支持中文输入吗？

支持 Windows 与 Linux 中文输入。Linux 是产品重点适配场景之一，具体输入法与发行版请参考兼容性文档。

### 支持视频、iframe 和网页拖拽吗？

支持主流视频网页场景、iframe 与网页内部拖拽。第三方网站仍可能受其自身策略、编码格式或 DRM 限制。

### 支持文件上传和下载吗？

支持。Windows 使用系统交互体验，Linux 提供运行时文件选择能力；下载可广播进度、完成和失败事件，便于自定义界面。

### 支持多个浏览器控件和应用多开吗？

支持。一个 UE 应用可以创建多个浏览器控件，同一打包程序也可以启动多个独立实例。实际并发规模取决于页面复杂度、视频数量、分辨率和目标硬件，建议按交付环境完成容量测试。

### 可以和 UE Pixel Streaming 一起使用吗？

可以。WebNativeBrowser 的页面可作为 UE 最终画面的一部分通过 Pixel Streaming 输出。远端键鼠和触摸取决于项目的 Pixel Streaming 输入配置；远端用户选择自己电脑上的文件，需要由 Pixel Streaming 前端完成上传，不等同于服务器本机文件选择。

### Linux 做过哪些专项适配？

覆盖 x86_64/ARM64、中文输入、剪贴板和完整输入交互、Runtime/Shipping 文件选择与下载、单进程/多进程配置、国产 CPU/GPU 环境、多控件、多开和退出生命周期。产品已经完成砺算 GPU 环境专项适配；具体显卡型号、驱动、发行版和 CPU 组合以兼容性表与实测记录为准。

### 可以打包 Shipping 吗？

可以，需使用与 UE 版本和目标平台匹配的插件包，并按文档完成打包验证。

### 源代码是否包含在授权中？

标准产品为闭源商业插件，不包含核心源代码。具体授权、团队规模、升级和技术支持范围以购买页面/EULA 为准。

### 是否支持离线项目？

可加载本地网页和内网内容。授权激活、离线环境及续期策略以正式授权说明为准。

## 商店搜索标签

建议主标签：

- Unreal Engine
- Web Browser
- Web UI
- Chromium
- CEF
- UMG
- Blueprint
- Vue
- React
- Linux

中文渠道扩展词：

- UE5 浏览器
- UE 网页交互
- 数字孪生
- 数据大屏
- 国产化
- 麒麟 Linux
- ARM64
- 中文输入
- 文件上传下载
- AI 生成 UI

## 英文商店文案

### Short Description

WebNativeBrowser is a high-performance, enterprise-grade, cross-platform Web UI and Chromium browser solution for Unreal Engine 5. It brings Vue, React, local or online web apps into UE with efficient bidirectional JavaScript-to-Blueprint/C++ messaging, Web-to-scene drag or click placement workflows, video, transparency, iframes, file workflows, IME input, permissions, and developer tooling.

### Long Description

WebNativeBrowser is more than a widget that displays a web page. It is a high-performance, enterprise-grade workflow that connects modern Web development with Unreal Engine.

Build interfaces with Vue, React, HTML, CSS, and JavaScript, accelerate prototypes with AI-assisted front-end tools, and keep Unreal Engine focused on real-time 3D, scene objects, and product logic. A straightforward bidirectional messaging API connects JavaScript with Blueprint and C++, making it suitable for authentication, dashboards, device control, game state, scene commands, and live data updates.

It is especially suited to digital twins: use Web technology for device trees, alarms, work orders, reports, maps, and operational workflows, while Unreal Engine renders and controls the real-time 3D world. It is also a strong fit for game tools, AI application interfaces, reporting, and data dashboards that require rapid iteration.

Turn a Web page into an asset library, inventory, device catalog, or tool panel. Users can drag an item toward the Unreal scene or select it and click to place it. Public Blueprint APIs transfer focus to the game viewport, read the platform cursor, and deproject it into world space, while your project retains control over traces, previews, snapping, permissions, and Actor creation.

The plugin covers the browser interactions required by real products: keyboard, mouse, touch, Chinese IME input on Linux, transparent backgrounds, configurable mouse pass-through, in-page drag and drop, iframes, video and audio, file selection, uploads, downloads, permissions, navigation, and debugging.

Release packages target Windows, Linux x86_64, and Linux ARM64 across supported Unreal Engine 5 versions. WebNativeBrowser is a strong fit for digital twins, industrial visualization, command centers, interactive exhibitions, desktop tools, enterprise applications, and projects that need to reuse an existing Web platform inside Unreal Engine.

### Feature Bullets

- Packages for supported Unreal Engine 5.1–5.8 versions.
- Windows, Linux x86_64, and Linux ARM64 targets.
- Optimized for complex UI, high-frequency business messaging, multiple browser instances, and long-running applications.
- Chromium 144-series browser runtime.
- Vue, React, HTML, CSS, and JavaScript workflows.
- Local, intranet, and online web content.
- Bidirectional JavaScript ↔ Blueprint/C++ messaging.
- Web-to-UE scene drag-to-place and click-to-place workflows.
- Public Blueprint APIs for game-viewport focus, cursor position, and world-space deprojection.
- Video, audio, WebGL, Canvas, and iframe scenarios.
- Transparent UI and configurable mouse pass-through.
- Keyboard, mouse, touch, clipboard, and IME input.
- File selection, uploads, downloads, and download events.
- Configurable permission policies and developer tooling.
- Runtime behavior designed for interactive UE applications.
- Multiple browser widgets and multiple packaged-application instances.
- Designed to work as part of Unreal Engine Pixel Streaming experiences.
- Linux x86_64/ARM64, Chinese IME, runtime file workflows, and deployment-focused adaptations.
- Validated adaptation path for Lisuan GPU environments; exact models, drivers, and Linux distributions are documented in the compatibility matrix.

## 媒体画廊文案建议

1. **Hero**：Modern Web UI, Native to Your Unreal Experience
2. **Vue/React**：Bring Your Existing Front-End Stack into UE5
3. **AI Workflow**：From AI-Generated UI to Interactive UE Prototype
4. **Messaging**：Connect JavaScript with Blueprint and C++
5. **Cross-Platform**：Windows · Linux x86_64 · Linux ARM64
6. **Interaction**：Video · Drag & Drop · iframe · File Workflows
7. **Linux IME**：Chinese Input for Linux Product Interfaces
8. **Use Cases**：Digital Twins · Industrial UI · Command Centers
9. **Multi-Instance**：Multiple Widgets · Multiple Windows · Multiple App Instances
10. **Pixel Streaming**：Bring Enterprise Web UI to Remote UE Experiences
11. **China Platform Ready**：Linux · ARM64 · Chinese IME · Lisuan GPU

## 审核人员说明模板

> WebNativeBrowser is a commercial, closed-source Unreal Engine plugin. This review package is provided only for marketplace validation and must be handled according to the submitted license terms.  
>  
> Test steps:
> 1. Open the included demo project with the matching Unreal Engine version.
> 2. Open the supplied overview map.
> 3. Run the numbered demos for navigation, messaging, interaction, video, input, iframe, data dashboard, GIS, WebGL, transparency, WebSocket, performance, WebRTC, and iframe messaging.
> 4. Follow the attached platform-specific packaging notes.
>  
> No external account is required for local demos. Any online demo dependency is explicitly marked.

## 定价与授权

### 自有渠道建议价格

| 授权 | 1 年 | 10 年 |
| --- | ---: | ---: |
| 个人版 | ¥1,200 | ¥10,000 |
| 商业版 | ¥2,000 | ¥15,000 |

个人版仅限购买者本人；商业版仅限同一法律主体内部不限人数、设备和项目，不自动覆盖母子公司、关联公司、外包方和客户团队。详细边界见 `10_授权与定价方案.md`。

### Fab 渠道

Fab 使用 Standard License 的 Personal 与 Professional 两个价格层级，但它按买方收入划分，并不等同于自有渠道的“个人/企业”使用主体划分。不要直接把自有渠道年费表复制到 Fab 页面；先确认：

- Fab 的 Personal/Professional 定价；
- Fab 购买与自有授权系统如何衔接；
- 更新、支持与离线授权的责任边界；
- 是否允许在基础功能之外使用额外订阅或授权；
- 退款、税务和地区定价。

确认后再形成唯一正式价格表，避免商店、README 和销售口径冲突。
