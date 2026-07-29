# WebNativeBrowser Bilibili 视频规划与首批脚本

## 频道定位

用真实、连续、可复现的 UE 操作证明高性能企业级产品能力。营销片负责建立兴趣，教程负责建立信任，案例片负责建立购买理由。

栏目名建议：

> WebNativeBrowser：用 Web 与 AI 构建 UE5 产品界面

## 21 期首季规划

| EP | 标题 | 时长 | 核心结果 |
| --- | --- | ---: | --- |
| 00 | 45 秒看懂 WebNativeBrowser | 0:45 | 品牌预告 |
| 01 | 5 分钟在 UE5 加载第一个网页 | 5:00 | 安装与入门 |
| 02 | 把 AI 生成的 React 页面放进 UE5 | 8:00 | AI 工作流 |
| 03 | JS 与蓝图双向通信完整演示 | 10:00 | 消息 |
| 04 | 用 Vue 做一个 UE5 数字孪生面板 | 12:00 | 业务案例 |
| 05 | 透明 Web HUD 与鼠标穿透 | 8:00 | 透明交互 |
| 06 | 视频、WebGL 与 iframe 演示 | 10:00 | 浏览器能力 |
| 07 | Windows/Linux 文件上传与下载 | 10:00 | 文件流程 |
| 08 | Linux 中文输入与国产化环境 | 10:00 | 差异化 |
| 09 | Linux x86_64/ARM64 打包检查 | 12:00 | 跨平台 |
| 10 | WebSocket 实时数据大屏 | 12:00 | 实时数据 |
| 11 | UMG、Slate 与 Web UI 怎么选 | 10:00 | 技术选型 |
| 12 | 多浏览器控件与同一应用多开实测 | 10:00 | 企业多实例 |
| 13 | WebNativeBrowser + UE Pixel Streaming | 12:00 | 云端与远程交付 |
| 14 | 砺算 GPU + 国产 Linux 实机适配演示 | 12:00 | 国产化适配 |
| 15 | 从 Web 资产库拖拽模型到 UE5 场景 | 10:00 | 拖拽放置 |
| 16 | 点击网页道具，在 UE5 场景预览并放置 | 8:00 | 点击放置 |
| 17 | 一套数字孪生：设备树、告警、报表与 UE 场景联动 | 15:00 | 数字孪生方案 |
| 18 | 用 Web 快速构建 UE5 游戏道具库与运行时工具 | 12:00 | 游戏开发 |
| 19 | 把 AI 助手与知识库界面接入 UE5 | 12:00 | AI 应用界面 |
| 20 | Vue/React 报表与 UE 三维数据驾驶舱 | 12:00 | 报表与大屏 |

## 统一视频结构

1. 0–10 秒直接展示最终效果。
2. 10–25 秒说明本期解决什么问题。
3. 展示环境：UE、插件、系统与架构版本。
4. 连续操作完成核心步骤。
5. 演示一个常见错误或边界。
6. 回到最终效果。
7. 结尾指向 Wiki、Demo 和下一期。

## 封面规范

- 大字不超过 10 个汉字。
- 左侧真实 UE 画面，右侧功能结果。
- 固定 Logo 和 EP 编号。
- 避免“史上最强”“百分百兼容”等标题党。

推荐封面标题：

```text
AI 网页直接进 UE5
JS 与蓝图双向通信
Linux 也能输入中文
Vue 做数字孪生界面
UE5 网页上传下载
```

---

# EP00：45 秒品牌预告片脚本

## 分镜

### 0–3 秒

画面：黑场中 Logo 出现，快速切入 UE 数字孪生场景。

字幕：

> WebNativeBrowser

口播：

> 如果 UE 界面也能直接使用现代 Web 与 AI，会发生什么？

### 3–9 秒

画面：React/Vue 页面在普通浏览器与 UE 中并排展示。

字幕：

> Vue · React · HTML5

口播：

> 把 Vue、React 和 AI 生成的页面带进 Unreal Engine 5。

### 9–16 秒

画面：从 Web 资产库拖出道具，输入焦点自然进入 UE 场景，预览体跟随光标并完成放置。

字幕：

> JavaScript ↔ Blueprint/C++

口播：

> 想加快游戏与三维交互开发？从 Web 拖拽或点击资源，直接进入 UE 场景放置流程。

### 16–26 秒

画面：视频、iframe、WebGL、拖拽、文件选择快速切换。

字幕：

> Video · iframe · Drag & Drop · Files

口播：

> 覆盖视频、iframe、拖拽、上传下载和现代浏览器交互。

### 26–33 秒

画面：透明 HUD 覆盖 UE 场景，鼠标点击穿过透明区域。

字幕：

> Transparent Interactive UI

口播：

> 让 Web UI 真正融入实时三维体验。

### 33–39 秒

画面：Windows、Linux x86_64、Linux ARM64；Linux 中文输入实录。

字幕：

> Windows · Linux · ARM64

口播：

> 支持 Windows、Linux x86 和 ARM64，并适配 Linux 中文输入。

### 39–45 秒

画面：数字孪生、游戏工具、AI 助手、数据报表四宫格，最后回 Logo。

字幕：

> Build Faster. Deliver More.

口播：

> WebNativeBrowser。用熟悉的 Web 技术，构建下一代 UE 产品界面。

---

# EP01：5 分钟加载第一个网页

## 标题

> UE5 浏览器插件入门：5 分钟加载 Vue/React 页面

## 开场 0:00–0:20

画面先展示最终页面、点击按钮、UE 收到消息。

口播：

> 这期不讲复杂概念。我们从一个空 Widget 开始，在 UE5 中加载网页，并发送第一条 JavaScript 消息。你只需要准备与 UE 版本匹配的 WebNativeBrowser 插件包。

## 环境 0:20–0:40

屏幕角落显示：

```text
Unreal Engine:
WebNativeBrowser:
OS:
Build:
```

不要打开源码目录或内部终端。

## 安装 0:40–1:20

画面：

1. 关闭编辑器。
2. 把插件复制到项目 `Plugins`。
3. 重新启动并确认插件启用。

口播强调：

> 升级时不要覆盖旧目录。完整删除旧版本再复制新版本，可以避免遗留二进制造成难以判断的问题。

## 创建控件 1:20–2:10

画面：

1. 新建 Widget Blueprint。
2. 搜索 WebNative Browser。
3. 拖入并铺满。
4. 设置 InitialURL。
5. Add to Viewport。

## 页面演示 2:10–3:00

展示最小 HTML：

```html
<button onclick="WebNative.send('Demo.Click', { value: 1 })">
  发送到 UE
</button>
```

不展示任何插件内部源码。

## 蓝图接收 3:00–4:00

绑定 `OnMessageReceived`，打印：

```text
Demo.Click
{"value":1}
```

解释：

> JS 可以直接发送对象，UE 收到的是 JSON 字符串。字符串、数字和布尔值也兼容。

## 结尾 4:00–5:00

快速展示 Vue/React、视频、透明界面和 Linux 中文输入。

口播：

> 下一期我们把 AI 生成的 React 数据面板接入 UE，并让页面按钮真正控制场景对象。完整步骤和示例代码放在 Wiki。

---

# EP02：把 AI 生成的 React 页面放进 UE5

## 视频目标

观众最终获得一个可在普通浏览器独立预览、也可在 UE 内通过消息控制场景的 React 数据面板。

## 章节

### 0:00–0:20 最终效果

- AI 生成页面。
- 普通 Chrome 中 Mock 预览。
- UE 中加载。
- 点击设备，UE 镜头聚焦。

### 0:20–1:30 提示词

展示安全的通用提示词，不包含插件内部实现：

```text
创建 React + TypeScript 工业设备面板。
不使用外网 CDN。
提供独立 ueBridge.ts。
点击设备发送 Scene.Device.Select。
window.WebNative 不存在时使用 Mock 数据。
```

### 1:30–3:00 人工审查

逐项检查依赖、CDN、密钥、组件卸载、字体、响应式和离线运行。

### 3:00–4:30 Bridge 封装

只展示公开 API：

```javascript
window.WebNative?.send(name, body);
window.WebNative?.on(name, handler);
window.WebNative?.off(name, handler);
```

### 4:30–6:00 UE 接入

展示蓝图接收业务事件、校验设备 ID、执行镜头操作、回传结果。

### 6:00–7:00 性能

演示错误方式：每条数据都重画整个表格。  
演示正确方式：合并状态后按帧更新。

### 7:00–8:00 发布检查

- 生产构建；
- 静态资源；
- Windows/Linux；
- Development/Shipping；
- 不公开 Source Map；
- 不在前端放长期密钥。

---

# EP03：JS 与蓝图双向通信

## 必讲内容

1. FunctionName + MessageBody。
2. JS 对象、字符串、数字、布尔值。
3. UE → JS 始终是原始字符串。
4. `JSON.parse()` 由业务决定。
5. `requestId` 关联请求。
6. `on/off` 的生命周期。
7. 4 MiB / 2 MiB 单条支持范围。
8. 文件和二进制使用文件/HTTP。
9. 高频消息合并 DOM 更新。

## 现场演示顺序

```text
1. JS 发中文 + emoji
2. JS 发对象
3. UE 蓝图收到并解析
4. UE 回复纯文本
5. UE 回复 JSON 字符串
6. JS 分别处理
7. 同时发起 3 个带 requestId 的请求
8. 组件卸载时 off()
```

## 结尾口播

> 消息接口越简单，越需要业务协议清晰。命名、版本、requestId、错误结构和生命周期做好后，前端与 UE 就可以真正并行开发。

## B站简介模板

```text
WebNativeBrowser 是面向 Unreal Engine 5 的高性能企业级跨平台 Web UI 与 Chromium 浏览器解决方案。

本期内容：
00:00 最终效果
00:20 环境
...

支持范围：Windows / Linux x86_64 / Linux ARM64
文档：【待填写：Wiki URL】
产品页：【待填写：商店或官网 URL】
问题反馈：【待填写：Issue/工单 URL】

说明：视频仅展示公开功能与 API，不涉及插件内部实现。具体兼容性以当前 Release 文档为准。
```

## 标签

```text
虚幻引擎
UE5
UnrealEngine
数字孪生
Web前端
Vue
React
Linux
国产化
AI编程
```

## 视频发布检查

- [ ] 前 10 秒展示最终结果。
- [ ] 屏幕显示真实 UE、插件、OS 版本。
- [ ] 不出现源码、内部目录、私有日志和授权信息。
- [ ] 不出现客户项目与数据。
- [ ] 代码只使用公开 API。
- [ ] 功能演示尽量连续，不用剪辑掩盖失败。
- [ ] 字幕校对 FunctionName、产品名与平台名。
- [ ] 简介链接为正式入口。
- [ ] 评论区置顶当前版本和已知边界。
