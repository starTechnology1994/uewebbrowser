# WebNativeBrowser Bilibili 视频规划与首批脚本

## 频道定位

用真实、连续、可复现的 UE 操作证明高性能企业级产品能力。营销片负责建立兴趣，教程负责建立信任，案例片负责建立购买理由。

栏目名：

> WebNativeBrowser：用 Web 与 AI 构建 UE5 产品界面

## 10 期首季规划（精简版）

| EP  | 类型     | 标题                                     | 时长    | 核心目标               |
| --- | -------- | ---------------------------------------- | ------- | ---------------------- |
| 01  | 营销     | 2 分钟看懂 WebNativeBrowser              | 2:00    | 品牌介绍 + 功能总览    |
| 02  | 教程     | 5 分钟快速入门：加载第一个网页           | 5:00    | 安装 + 首条消息        |
| 03  | 教程     | JS 与蓝图双向消息通道完整演示             | 10:00   | 通信机制深入           |
| 04  | 教程     | 插件参数配置完全指南                     | 10:00   | 所有配置项详解         |
| 05  | 案例     | 把 AI 生成的 React 页面放进 UE5          | 12:00   | AI 工作流卖点          |
| 06  | 教程     | 透明 Web UI 覆盖与鼠标穿透               | 8:00    | 视觉冲击力             |
| 07  | 案例     | 数字孪生实战：设备树 + 告警 + 场景联动   | 15:00   | 企业级业务案例         |
| 08  | 教程     | 文件上传下载全流程（Windows + Linux）    | 10:00   | 文件操作闭环           |
| 09  | 案例     | Linux 跨平台部署与中文输入               | 12:00   | 差异化竞争力           |
| 10  | 案例     | 视频 / WebGL / WebSocket 实时数据大屏    | 12:00   | 浏览器能力全面展示     |

## 统一视频结构

1. 前 10 秒直接展示最终效果。
2. 10–25 秒口播说明本期解决什么问题。
3. 屏幕角落展示环境信息：UE 版本、插件版本、OS、Build 配置。
4. 连续操作完成核心步骤，不跳剪。
5. 演示一个常见错误或边界情况。
6. 回到最终效果总结。
7. 结尾指向 Wiki、Demo 和下一期预告。

## 封面规范

- 大字不超过 10 个汉字。
- 左侧真实 UE 画面截图，右侧功能结果。
- 固定 Logo 和 EP 编号。
- 避免"史上最强""100% 兼容"等标题党。

推荐封面标题：

```text
AI 网页直接进 UE5
JS 与蓝图双向通信
Linux 也能输入中文
Vue 做数字孪生界面
UE5 网页上传下载
参数调优全攻略
```

---

# EP01：2 分钟看懂 WebNativeBrowser（品牌介绍）

## 视频目标

观众在 2 分钟内理解：这是什么、能干什么、为什么比现有方案好。

## 分镜脚本

### 0:00–0:08  钩子

画面：UE 场景中几块 Web 面板同时运行——设备树、数据报表、视频监控、AI 对话窗口。

口播：

> UE 里能不能直接跑 Vue、React 和 AI 生成的网页？能，而且和原生一样快。

### 0:08–0:25  问题

画面：切到传统 UE UI 开发——UMG 拖控件、写 C++、调样式，满屏代码。

口播：

> 传统 UE 界面开发：拖 UMG 控件、手写 C++ 逻辑、调半天样式，做一个数据面板可能要一周。而 Web 前端生态有现成的图表库、UI 框架和 AI 生成能力——能不能直接用？

### 0:25–0:50  方案

画面：插件 Logo + 四宫格：Chrome 里的 React 页面 → UE 里完全一致的画面；UE 发 JSON → 网页实时更新图表；网页点按钮 → UE 镜头飞过去。

口播：

> WebNativeBrowser 把完整的 Chromium 内核嵌入 UE5。你在浏览器里能跑的——Vue、React、ECharts、Three.js、WebRTC——全都能直接在 UE 材质上渲染，GPU 加速，零 CPU 拷贝。JavaScript 和蓝图之间还能双向发消息。

### 0:50–1:15  能力速览

画面：六连切——视频播放、iframe 嵌入、WebGL 地球、透明 HUD、文件上传、Linux 中文输入。

字幕对应：

```text
4K 视频  ·  iframe  ·  WebGL
透明叠加  ·  文件上传  ·  Linux 中文输入
```

口播：

> 4K 视频流畅播放。iframe 嵌入外部系统。Three.js 三维地球。透明 UI 覆盖场景。文件上传下载。Linux 下完整支持中文输入。Windows、Linux x86_64、Linux ARM64 全覆盖。

### 1:15–1:40  四大场景

画面：四宫格——数字孪生工厂 / 游戏道具商城 / AI 对话面板 / 数据驾驶舱。

口播：

> 数字孪生：设备树、告警、工单，Web 承载业务，UE 承载场景，消息联动。
> 游戏工具：道具商城、活动页、任务面板，前端快速迭代，UE 负责玩法。
> AI 应用界面：AI 生成的页面直接当 UE 界面用，后续还能通过 MCP 让大模型直接操作场景。
> 数据大屏：ECharts 图表 + UE 三维场景联动，指挥中心级别的效果。

### 1:40–2:00  行动号召

画面：GitHub 页面 + Wiki 快速滚动。

口播：

> 插件支持 UE 5.1 到 5.8。GitHub 开源仓库有完整文档和 Demo。Fab 商城可购买商业授权。链接在简介里。下期教你 5 分钟跑通第一个网页。

---

# EP02：5 分钟快速入门（加载第一个网页）

## 标题

> UE5 浏览器插件入门：5 分钟加载网页 + 发送第一条消息

## 开场 0:00–0:20

画面先展示最终结果：网页在 UE 里渲染，点按钮，UE 打印收到消息。

口播：

> 这期不讲复杂概念。从一个空 Widget 开始，在 UE5 中加载网页，然后发送第一条 JavaScript 消息。只需要与 UE 版本匹配的 WebNativeBrowser 插件包。

## 环境 0:20–0:40

屏幕左下角固定显示：

```text
UE 5.x  |  WebNativeBrowser v1.0.0  |  Windows 11  |  Development
```

不要打开源码目录或内部终端。

## 安装 0:40–1:20

画面：

1. 关闭编辑器。
2. 打开项目目录，进入 `Plugins/`。
3. 把 `WebNativeBrowser` 文件夹整个复制进去。
4. 启动编辑器 → Edit → Plugins → 搜索 "WebNative" → 确认已启用。

口播强调：

> 升级时不要覆盖旧目录。先完整删除旧版，再复制新版。否则遗留的二进制会导致难以排查的问题。

## 创建控件 1:20–2:10

画面：

1. Content Browser → 右键 → User Interface → Widget Blueprint。
2. 命名 `WBP_MainUI`。
3. 打开，Palette 搜索 "WebNative Browser"。
4. 拖入 Canvas Panel，四角锚定铺满。
5. Details 面板设置 `InitialURL` 为：
   ```
   file:///C:/YourProject/Plugins/WebNativeBrowser/Content/webnative/html/Index.html
   ```

## 加载演示页面 2:10–3:00

画面：插件自带的 Index.html Demo 页面出现。

口播：

> 插件自带了一组 Demo HTML 页面，包括消息通道、交互测试、数字孪生示例、视频播放等。我们先看消息通道的 Demo。

画面：切换到 `1_MessageChannel.html`，展示页面上的发送按钮和 UE 接收区。

## 蓝图接收消息 3:00–4:00

画面：

1. 打开 `WBP_MainUI` 的 Event Graph。
2. 选中 WebNative Browser 控件。
3. Details → Events → 点击 `OnMessageReceived` 旁边的 `+`。
4. 从 Event 节点拉出 → Print String。
5. 把 `FunctionName` 和 `MessageBody` 拼成字符串打印。

口播：

> JS 调用 `WebNative.send('Demo.Click', {value: 1})`，UE 这边 `OnMessageReceived` 就会触发。第一个参数是函数名，第二个是消息体。JS 可以传对象，UE 收到的是 JSON 字符串。

画面：编译 → 运行 → 在网页点按钮 → UE 左上角打印 `Demo.Click | {"value":1}`。

## 结尾 4:00–5:00

快速闪过后续剧集预告画面：消息通道深度、AI 生成页面、透明 UI、Linux 中文输入。

口播：

> 5 分钟跑通了第一个网页和第一条消息。下期我们深入消息通道——JS 对象怎么传、UE 怎么回、多个请求怎么区分。完整 Demo 和文档在 Wiki。

---

# EP03：JS 与蓝图双向消息通道完整演示

## 视频目标

观众掌握全部 7 种消息场景，理解类型兼容性和生命周期。

## 开场 0:00–0:20

画面：分屏——左 Chrome 开发者工具，右 UE 蓝图 Print String。两边同时显示一样的 JSON。

口播：

> WebNativeBrowser 的消息通道就两条原语：`send` 和 `on/off`。简单到只有三个 API，但能覆盖你所有通信需求。这期我们逐个演示。

## 环境 0:20–0:30

屏幕左下角：`UE 5.x | WebNativeBrowser v1.0.0 | Windows`

## 演示顺序 0:30–8:30

### 1. JS 发字符串 + 中文 + emoji（0:30–1:10）

```javascript
WebNative.send('Chat.Message', '你好世界 🌍');
```

UE 端打印：`Chat.Message | 你好世界 🌍`

口播：

> 字符串直接传，中文和 emoji 都支持。UE 收到的就是原始字符串。

### 2. JS 发对象，自动序列化（1:10–2:00）

```javascript
WebNative.send('Player.Score', { name: 'Player1', score: 9999, combo: 42 });
```

UE 端打印：`Player.Score | {"name":"Player1","score":9999,"combo":42}`

口播：

> 传 JS 对象时，插件自动调用 `JSON.stringify()`。UE 收到的是 JSON 字符串，用 `FJsonSerializer` 解析就行。注意不要在 JS 侧自己 `JSON.stringify()` 再传，会变成双重转义的字符串。

### 3. JS 发数字和布尔值（2:00–2:40）

```javascript
WebNative.send('Game.Level', 42);    // UE 收到 "42"
WebNative.send('Game.Paused', true); // UE 收到 "true"
```

口播：

> 数字和布尔值会被 `String()` 转成字符串。UE 端如果用整型，记得 `FCString::Atoi` 转回来。

### 4. UE → JS 发纯文本（2:40–3:30）

蓝图：`SendMessageToJS` 节点，FunctionName = `"Tips"`，MessageBody = `"新的挑战者出现了!"`

JS 端：
```javascript
WebNative.on('Tips', function(body) {
    console.log(body); // "新的挑战者出现了!"
});
```

口播：

> UE 发消息到 JS 也很简单。蓝图里调 `SendMessageToJS`，JS 端用 `on` 监听同一个函数名就行。UE 发的始终是字符串，不会自动 JSON.parse。

### 5. UE → JS 发 JSON 字符串（3:30–4:30）

蓝图构造 JSON：
```text
{"success": true, "message": "登录成功", "token": "abc123"}
```

JS 端：
```javascript
WebNative.on('Login.Result', function(body) {
    const data = JSON.parse(body);
    if (data.success) { /* 跳转主页 */ }
});
```

口播：

> UE 发 JSON 字符串，JS 端自己 `JSON.parse()`。插件不会替你解析——因为不是所有消息都是 JSON。这个边界很重要。

### 6. 同时发起多个带 requestId 的请求（4:30–6:00）

```javascript
// 同时查 3 个设备的状态
WebNative.send('Device.Query', { requestId: 1, deviceId: 'A001' });
WebNative.send('Device.Query', { requestId: 2, deviceId: 'A002' });
WebNative.send('Device.Query', { requestId: 3, deviceId: 'A003' });

WebNative.on('Device.Status', function(body) {
    const data = JSON.parse(body);
    // 根据 requestId 匹配请求
    console.log(`设备 ${data.deviceId} 状态: ${data.status}`);
});
```

口播：

> 异步通信的关键——requestId。JS 发请求时带一个唯一 ID，UE 回复时原样带回。JS 端靠 requestId 匹配请求和响应。不要用全局变量存状态，用 Map 按 requestId 管理。

### 7. on/off 生命周期管理（6:00–7:00）

```javascript
// 组件挂载时注册
function mount() {
    WebNative.on('Data.Update', handleUpdate);
}

// 组件卸载时必须注销
function unmount() {
    WebNative.off('Data.Update', handleUpdate);
}
```

口播：

> `on()` 注册了监听，一定要在组件卸载时 `off()` 注销。否则页面切换后旧的回调还在，造成内存泄漏和重复处理。如果你用 React，在 useEffect 的 return 里 off。Vue 在 onUnmounted 里 off。

### 8. 错误处理演示（7:00–8:30）

展示常见错误：

- 在 UE 还没初始化完成时就 send → 消息丢失。
- 忘记 off → 重复触发。
- 传超大 JSON（超过 4MB）→ 会被截断。

口播：

> 三个常见坑。一：在网页 load 事件里等 100ms 再发第一条消息，确保 UE 端初始化完成。二：组件卸载一定要 off。三：单条消息控制在 2MB 以内，大文件走 HTTP 下载，不要塞进消息通道。

## 结尾 8:30–10:00

回顾 7 种场景，强调协议规范的重要性。

口播：

> 消息接口就三个 API：send、on、off。越简单越要规范。命名约定、版本号、requestId、错误结构、生命周期——这五件事定好之后，前端和 UE 可以真正并行开发。下期讲插件的所有参数配置：帧率、透明、权限、调试开关，一次讲透。

---

# EP04：插件参数配置完全指南

## 视频目标

观众掌握 WebNativeBrowser 控件的全部可配置参数，知道每个参数什么时候改、改成什么值。

## 开场 0:00–0:20

画面：UE Details 面板，WebNative Browser 控件的属性区高亮。

口播：

> 上期学会了通信，这期我们把插件所有参数过一遍。你不需要每个都改，但要知道每个是干什么的，出了问题才能定位。

## 环境 0:20–0:30

屏幕左下角：`UE 5.x | WebNativeBrowser v1.0.0 | Windows`

## 参数详解 0:30–8:00

### 一、基础参数

#### InitialURL（0:30–1:00）

口播：

> `InitialURL` 是控件创建时加载的第一个页面。支持三种格式：
> - `http://` 或 `https://` ——远程网页
> - `file:///` ——本地绝对路径
> - 相对路径会从项目 Content 目录查找
>
> 注意：如果页面加载失败，控件会显示空白。DevTools 可以看具体错误。

#### bForwardUEKeyEvents（1:00–1:40）

口播：

> 默认情况下，键盘事件只在焦点在网页上时转发给 CEF。开启 `bForwardUEKeyEvents` 后，即使焦点在 UE 场景中，键盘事件也会同时转发给网页。什么场景需要？比如你做了一个编辑器的撤销重做——Ctrl+Z 既要撤销 UE 操作，也要撤销网页里的文本编辑。这就是双重处理场景。

### 二、渲染与性能

#### 帧率相关（1:40–3:00）

口播：

> 插件有三层帧率控制，不需要你手动调，但你得理解它的行为：
>
> - **静态页面零开销**：页面没有动画、视频、滚动时，渲染自动暂停。GPU 和 CPU 不做额外工作。
> - **动态内容按需渲染**：CSS 动画、Canvas 绘制、滚动条拖动时，自动恢复渲染。
> - **视频自适应帧率**：播放 30fps 视频就按 30fps 合成，播放 60fps 就按 60fps，不会浪费算力。
>
> 如果你发现页面动画卡顿，先检查是不是页面本身的性能问题（F12 看 FPS），再检查 UE 的帧率限制。
>
> Config 文件可配置：
> ```ini
> [WebNative]
> show_download_notification=true
> ```

### 三、透明与叠加

#### 透明背景（3:00–4:30）

口播：

> 透明 Web UI 是挂载 HUD、浮窗、字幕的常用方案。两步：
>
> 1. 在 HTML 里设置：
> ```css
> html, body { background: transparent !important; }
> ```
>
> 2. 在控件的 Details 面板里找到 Appearance → Brush → 确保没有不透明背景。
>
> 效果：网页的内容正常显示，没有内容的地方——直接透出 UE 场景。你可以用这个做游戏内的 UI 浮层。

#### 鼠标穿透（4:30–5:30）

口播：

> 和透明配合的还有鼠标穿透。配置 alpha 阈值后，网页上透明度低于阈值的像素——鼠标点击会穿透，由 UE 场景响应。场景：你做了一个半透明的 HUD，希望点击 HUD 空白处时能选中 UE 场景里的 Actor。

### 四、权限管理（5:30–6:30）

口播：

> 插件支持 18 项权限策略：摄像头、麦克风、剪贴板、通知、地理位置等。默认大部分权限是询问或拒绝。如果你的网页需要某个权限（比如 WebRTC 需要摄像头），要在 CEF 配置里显式开启。这和 Chrome 的权限弹窗逻辑一致。

### 五、调试工具（6:30–7:30）

#### DevTools 远程调试器

口播：

> 插件内置了 Chromium DevTools。开启了就能像调试普通网页一样调试 UE 里的页面。这个调试器不需要额外安装任何东西，和 Chrome F12 完全一样——Elements、Console、Network、Performance 全都有。

#### 网页加载占位动画

口播：

> 首帧到达之前，控件会显示一个旋转加载圈。如果你不需要它，可以通过配置关闭。如果你的 InitialURL 加载很快（本地文件通常 100ms 内），这个动画几乎看不到。

### 六、Config 文件配置（7:30–8:00）

```ini
[WebNative]
show_download_notification=true   ; 显示内置下载进度条
; show_download_notification=false ; 关闭内置 UI，自己监听事件绘制
```

口播：

> 部分全局参数在 `DefaultEngine.ini` 的 `[WebNative]` 段里配置。目前主要是下载通知的开关。更多配置项会随着版本更新开放。

## 常见配置问题 8:00–9:00

口播：

> 几个高频问题：
>
> 1. **网页一片白**：检查 InitialURL 路径，Windows 用反斜杠或正斜杠都行，但 `file:///` 后面必须是绝对路径。
> 2. **中文显示乱码**：HTML 里加 `<meta charset="utf-8">`，确保文件编码是 UTF-8。
> 3. **视频播放黑屏**：检查 CEF 的编解码支持，部分编码需要系统安装了对应解码器。
> 4. **JS 消息发不出去**：确认 `window.WebNative` 对象存在（`typeof WebNative !== 'undefined'`），UE 端初始化有 100ms 左右延迟。

## 结尾 9:00–10:00

口播：

> 配置项不多，重点记住：InitialURL 三种格式、bForwardUEKeyEvents 的双重处理场景、透明+穿透的叠加层用法、DevTools 调试。下期是最重磅的一期——我们用 AI 生成一个完整的 React 数据面板，直接放进 UE5，然后让页面按钮控制场景里的 Actor。

---

# EP05：把 AI 生成的 React 页面放进 UE5

## 视频目标

观众看完能自己用 AI 生成一个 React 面板，在 Chrome 里预览调试，然后无缝放进 UE，并通过消息控制场景。

## 开场 0:00–0:25

画面：左 Chrome，右 UE——同一个 React 页面在两处显示完全一致。点击页面上的设备按钮，UE 镜头飞过去。

口播：

> AI 写前端已经非常成熟了。这一期我们让 AI 生成一个工业设备面板，然后在 Chrome 里调试，最后直接放进 UE5。点击页面上的设备——UE 镜头就飞过去。前端和 UE 完全解耦，并行开发。

## 环境 0:25–0:40

屏幕左下角：`UE 5.x | WebNativeBrowser v1.0.0 | Windows | AI: 任意 LLM`

## 第一步：AI 生成页面 0:40–3:00

### 提示词

展示提示词（屏幕叠加半透明文字）：

```text
创建一个 React + TypeScript 单页应用：工业设备状态面板。

功能要求：
1. 左侧设备列表（树形结构），右侧设备详情
2. 点击设备后，右侧显示设备名称、状态、温度、运行时长
3. 设备状态用绿色（正常）/ 黄色（警告）/ 红色（故障）
4. 使用 localStorage 模拟数据持久化

技术要求：
- 不使用任何外网 CDN，所有依赖本地化
- 不包含任何 API 密钥或敏感信息
- 纯静态页面，build 后可直接用 file 协议打开
- 提供独立的 ueBridge.ts 文件，封装对 WebNative 的调用
- 当 window.WebNative 不存在时，自动使用 Mock 数据

Bridge 接口：
- 点击设备 → send('Scene.Device.Select', { deviceId, deviceName })
- 监听 UE 返回 → on('Scene.Device.Status', handler)
```

口播：

> 提示词的要点：明确技术栈、限制 CDN、要求 Mock 回退、定义消息协议。AI 不知道你的插件 API，你要在提示词里把 send 和 on 的用法写清楚。

### AI 生成过程

画面：展示 AI 生成代码的过程（快放），然后打开生成的文件夹结构。

### 人工审查清单

逐项展示：

```text
✓ 没有 CDN 依赖
✓ 没有硬编码密钥
✓ 有 Mock 回退
✓ React 组件有卸载清理
✓ 字体正常渲染
✓ build 后能离线打开
```

口播：

> AI 生成的代码必须人工审查。重点查：外网依赖、密钥泄露、组件卸载、离线可用。这一步不能省。

## 第二步：封装 Bridge 3:00–5:00

展示 `ueBridge.ts`：

```typescript
// ueBridge.ts —— 前端与 UE 通信的唯一入口

type MessageHandler = (body: string) => void;

const UE = (window as any).WebNative;

export function sendToUE(functionName: string, body: unknown): void {
  if (UE) {
    UE.send(functionName, typeof body === 'string' ? body : JSON.stringify(body));
  } else {
    console.log('[Mock] send:', functionName, body);
  }
}

export function onUEMessage(functionName: string, handler: MessageHandler): void {
  if (UE) {
    UE.on(functionName, handler);
  }
}

export function offUEMessage(functionName: string, handler: MessageHandler): void {
  if (UE) {
    UE.off(functionName, handler);
  }
}
```

口播：

> 封装一个 Bridge 层有三个好处：一、Chrome 调试时自动走 Mock，不需要连 UE。二、换通信方式只改这一处。三、类型安全。

## 第三步：Chrome 调试 5:00–5:40

画面：`npm run dev` → Chrome 打开 → Mock 数据显示正常 → 点设备切换 → Console 打印 `[Mock] send: Scene.Device.Select ...`

口播：

> 在浏览器里把功能调通，Mock 数据尽量逼真。UE 接入之前，前端开发完全不受阻碍。

## 第四步：放进 UE 5:40–7:30

画面：

1. `npm run build` → 生成 `dist/` 静态文件。
2. 把 `dist/` 复制到项目的 `Content/webnative/html/AIPanel/`。
3. UE 里创建新的 WebNative Browser 控件。
4. InitialURL 设为 `file:///...Content/webnative/html/AIPanel/index.html`。
5. 运行——页面在 UE 里完美显示。

口播：

> 从 npm run build 到 UE 里跑起来，就一步：复制 dist 文件夹。不需要改任何 UE 代码。

## 第五步：蓝图响应设备选择 7:30–9:30

画面：

1. 在蓝图里绑定 `OnMessageReceived`。
2. Switch on `FunctionName` → `Scene.Device.Select`。
3. 解析 JSON → 获取 `deviceId`。
4. 根据 deviceId 查找场景中对应 Actor。
5. `Set View Target with Blend` → 镜头飞到设备前。

口播：

> JS 发来设备 ID，蓝图解析后找到场景里的 Actor，控制镜头飞过去。这就是 Web 驱动 UE 场景的核心模式。

## 第六步：UE 回传设备状态 9:30–10:30

画面：

蓝图查询设备状态 → 构造 JSON → `SendMessageToJS('Scene.Device.Status', jsonString)` → JS 端 `on('Scene.Device.Status', ...)` 更新 UI。

口播：

> 双向闭环：前端点设备 → UE 飞镜头 → UE 查状态 → 回传前端 → 前端更新面板。前端和 UE 完全解耦。

## 性能提示 10:30–11:00

口播：

> 两个性能要点：一、数据更新用 requestAnimationFrame 合并，不要每条消息都触发 render。二、大列表用虚拟滚动（react-window），几百个设备也不卡。

## 结尾 11:00–12:00

口播：

> AI 生成前端 + WebNativeBrowser 渲染 + 消息联动 UE 场景。这就是下一代 UE 产品界面开发范式。下期演示透明 Web UI 叠加——把网页浮在 UE 场景上面，鼠标还能穿透。

---

# EP06：透明 Web UI 覆盖与鼠标穿透

## 视频目标

演示透明网页 HUD 叠加在 UE 场景上，鼠标在网页空白区域能穿透到场景，在有内容区域正常交互。

## 开场 0:00–0:15

画面：UE 场景中，顶部悬浮半透明状态栏，左侧悬浮聊天框。鼠标在状态栏空白处点击 → 选中了后面的 Actor。鼠标在聊天框按钮上点击 → 正常触发网页交互。

口播：

> 这一期做两件事：把网页变成透明的，浮在 UE 场景上面；鼠标在网页空白区域能直接穿透到场景。

## 环境 0:15–0:25

屏幕左下角：`UE 5.x | WebNativeBrowser v1.0.0 | Windows`

## 第一步：HTML 透明背景 0:25–1:30

展示 CSS：

```css
html, body {
    margin: 0;
    padding: 0;
    background: transparent !important;
    overflow: hidden;
}

/* 有内容的区域给个半透明背景 */
.panel {
    background: rgba(0, 0, 0, 0.6);
    border-radius: 8px;
    padding: 16px;
}

/* 空白区域完全透明 */
```

口播：

> 关键就是 `background: transparent !important` 在 html 和 body 上都设置。有内容的 div 单独给背景色。空白区域保持透明。

## 第二步：UE 端设置 1:30–2:30

画面：

1. WebNative Browser 控件的 Details → Appearance → Brush → Draw As 改为 None 或确认无背景。
2. 控件放在 Canvas Panel 最上层（ZOrder 最高）。
3. 运行——场景正常渲染，网页内容浮在上面，空白处透出场景。

口播：

> UE 端不需要特殊设置，确保控件 Brush 不挡画面就行。透明的部分会自动透过 UE 渲染管线。

## 第三步：鼠标穿透 2:30–4:30

口播：

> 光透明不够，还要让鼠标在透明区域能点到 UE 场景。插件支持基于 Alpha 阈值的鼠标穿透。设置一个 alpha 值后，网页上透明度高于这个阈值的像素正常响应鼠标，低于阈值的——鼠标事件穿透到 UE 场景。

**演示一：穿透区域**

画面：鼠标移到网页空白处 → 点击 → UE 场景里的 Actor 被选中。屏幕提示 "点击穿透到了场景"。

**演示二：非穿透区域**

画面：鼠标移到网页按钮上 → 点击 → 按钮正常响应。屏幕提示 "点击被网页处理"。

口播：

> 注意：穿透只对点击和移动有效。键盘输入不会穿透——如果你需要 UE 也接收键盘，开启 `bForwardUEKeyEvents`。

## 第四步：实战——游戏 HUD 4:30–6:00

画面：做一个完整的游戏 HUD 示例：

- 顶部：血量条、蓝量条、小地图（网页 Canvas 绘制）
- 底部：技能栏（按钮）
- 右侧：聊天框

口播：

> 把游戏 HUD 用 Web 技术做：Canvas 画血条和蓝量、CSS 做技能图标布局、div 做聊天框。改样式不用重新编译 UE，改 HTML 刷新就行。

演示：修改 CSS 改变血条颜色 → 在 UE 里刷新网页 → 颜色立即变化。

## 第五步：常见问题 6:00–7:00

口播：

> 三个注意事项：
> 1. 完全透明的像素才能穿透，半透明的不会穿透。
> 2. 穿透阈值设太低会导致网页按钮点不动，设太高会让本该遮挡的区域穿透了。需要调试。
> 3. 如果场景里有 UI 元素在网页下面，穿透后的事件会传递给那个 UI。

## 结尾 7:00–8:00

口播：

> 透明叠加 + 鼠标穿透，是做 HUD、浮窗、字幕、通知系统的理想方案。下期是数字孪生实战——一套完整的设备监控系统。WebNativeBrowser 的 Wiki 和 Demo 在简介里。

---

# EP07：数字孪生实战——设备树 + 告警 + 场景联动

## 视频目标

演示一套完整的工业数字孪生场景：Web 端设备树、告警列表、数据报表，与 UE 三维场景实时联动。

## 开场 0:00–0:25

画面：分屏——左边是完整的工业数字孪生界面（设备树、告警面板、运行数据），右边是 UE 三维工厂场景。点击 Web 上的设备 → UE 镜头飞到对应设备 → 设备高亮 → 数据面板更新。

口播：

> 这一期做一个完整的数字孪生 Demo。Web 承载业务系统，UE 承载三维场景，消息通道做桥梁。从头搭完，你可以直接改造成自己的项目。

## 环境 0:25–0:40

屏幕左下角：`UE 5.x | WebNativeBrowser v1.0.0 | Windows`

## 场景搭建 0:40–2:00

画面：

1. 使用 UE 自带的工厂场景模板或简单摆放几个设备模型。
2. 给每个设备 Actor 添加 Tag，如 `Device_A001`、`Device_A002`。
3. 创建一个 Actor 蓝图 `BP_Device`，包含属性：设备名、状态（正常/警告/故障）、温度、运行时长。
4. 场景中放置 8-10 个设备。

口播：

> 场景不追求精美，重点是逻辑跑通。每个设备有唯一 ID、名称、状态、温度和运行时长。实际项目里这些数据从后端 API 或物联网平台来。

## Web 面板 2:00–6:00（加速展示）

画面：快速搭建 Web 面板（可以预先做好，视频中只讲解关键部分）：

**左侧设备树**：树形结构按区域分组，点击展开。

**中间 UE 视口**：WebNativeBrowser 控件占据主要区域。

**右侧详情面板**：选中设备后显示运行参数和趋势图。

**底部告警条**：滚动显示当前告警。

口播：

> Web 面板用了 Vue 3 + Element Plus。设备树是 el-tree，数据表格是 el-table，趋势图是 ECharts。这些组件在普通 Web 项目里天天用，现在直接在 UE 里跑。

## 消息联动 6:00–9:00

### 演示一：点击设备 → UE 飞镜头（6:00–7:00）

```javascript
// Web 端
function onDeviceClick(device) {
    WebNative.send('Scene.Device.Focus', {
        deviceId: device.id,
        deviceName: device.name
    });
}
```

蓝图：收到消息 → 解析 deviceId → `Get All Actors with Tag` → `Set View Target with Blend`。

口播：

> 消息协议提前约定：`Scene.Device.Focus` 表示聚焦设备。蓝图收到后，根据 deviceId 找到场景里的 Actor，镜头平滑飞过去。

### 演示二：设备告警 → Web 通知（7:00–7:40）

蓝图：定时检测设备状态 → 发现故障 → `SendMessageToJS('Scene.Device.Alarm', alarmJson)` → Web 端弹出告警通知 + 底部告警条更新。

### 演示三：双向数据流（7:40–9:00）

Web 端定时轮询 → UE 返回设备实时数据 → Web 更新图表和表格。

口播：

> 完整的数据流：Web 发查询 → UE 查设备数据 → 返回 JSON → Web 更新 ECharts。频率控制在 2Hz 足够，不需要 60fps 更新表格数据。

## 性能表现 9:00–10:30

画面：打开 UE 的 `stat fps` 和 `stat gpu`。

口播：

> 8 个设备、实时数据刷新、ECharts 趋势图、设备树交互——整个场景稳定在 60fps 以上。GPU 占用不超 15%。因为 Web 页面在静态时不渲染，只有数据更新时才重绘。

## 实际项目改造建议 10:30–12:00

口播：

> 这个 Demo 可以直接改造成实际项目：
>
> 1. 换掉 Mock 数据 → 对接 IoT 平台或后端 API。
> 2. 替换设备模型 → 导入真实的工业设备资产。
> 3. 增加工艺流程图 → iframe 嵌入组态软件。
> 4. 接入视频监控 → 用 WebRTC 在面板中播放监控流。
> 5. 增加工单系统 → 告警自动生成工单，指派维修人员。
>
> 插件本身不限制你用什么前端框架——Vue、React、Angular 都行，只要最后产出静态 HTML。

## 结尾 12:00–15:00

口播：

> 数字孪生的核心价值是"可视、可查、可控"。Web 做查和控，UE 做可视，消息通道做联动。下期讲文件上传下载——网页里拖个文件直接传到 UE 项目里。

---

# EP08：文件上传下载全流程（Windows + Linux）

## 视频目标

演示 `<input type="file">` 文件选择、下载保存、进度事件，覆盖 Windows 和 Linux。

## 开场 0:00–0:15

画面：Web 页面里点"选择文件"→ 弹出系统原生文件对话框 → 选文件 → 文件信息传到 UE。点下载链接 → 弹出保存对话框 → 下载进度条 → 下载完成通知。

口播：

> 文件上传和下载是企业应用的基础能力。这一期演示完整的文件操作流程。

## 环境 0:15–0:25

屏幕左下角：`UE 5.x | WebNativeBrowser v1.0.0 | Windows/Linux`

## 文件上传 0:25–4:00

### 基础用法

```html
<input type="file" id="fileInput" />
```

口播：

> 和普通网页一样，`<input type="file">` 就能弹出文件选择对话框。Windows 上弹出原生 Windows 对话框，Linux 上弹出插件自带的 Slate 对话框。用户体验完全一致。

### 获取文件信息并发送到 UE

```javascript
document.getElementById('fileInput').addEventListener('change', function(e) {
    const file = e.target.files[0];
    if (file) {
        WebNative.send('File.Selected', {
            name: file.name,
            size: file.size,
            type: file.type,
            lastModified: file.lastModified
        });
    }
});
```

蓝图收到文件名、大小、类型 → 执行后续业务逻辑。

口播：

> 注意：JS 只能拿到文件的元信息（名称、大小、类型）。文件的实际内容需要通过 FormData 上传到服务器。UE 这边拿到文件信息后，根据业务需求决定后续流程。

## 文件下载 4:00–7:00

### 触发下载

```html
<a href="/path/to/file.pdf" download>下载 PDF</a>
```

口播：

> 任何触发浏览器下载的行为——`<a download>`、`blob:` URL、HTTP `Content-Disposition`——插件都会拦截并弹出保存对话框。

### 下载进度事件

```javascript
WebNative.on('webNativeDownloadProgress', function(body) {
    const data = JSON.parse(body);
    // data: { filename, received, total, percent }
    updateProgressBar(data.percent);
});

WebNative.on('webNativeDownloadComplete', function(body) {
    const data = JSON.parse(body);
    // data: { filename, path, size }
    showToast(`下载完成: ${data.filename}`);
});

WebNative.on('webNativeDownloadFailed', function(body) {
    const data = JSON.parse(body);
    showToast(`下载失败: ${data.filename}`);
});
```

口播：

> 三个事件：进度（每个百分点触发一次）、完成（返回保存路径）、失败。你可以用这些事件自定义下载 UI——进度条、通知、完成后打开文件夹等。

### 内置 UI 开关

```ini
[WebNative]
show_download_notification=true   ; 默认开启，显示内置进度条和 toast
; show_download_notification=false ; 关闭内置 UI，自己监听事件画 UI
```

口播：

> 插件自带白色 Material 风格的下载进度条和完成通知。如果你需要自定义 UI，把 `show_download_notification` 设为 false，然后监听三个事件自己画。

## Linux 特殊说明 7:00–8:00

口播：

> Linux 下的文件选择对话框是插件自带的 Runtime Slate 窗口，不是系统原生。功能完全一致——多选、文件类型过滤、记忆上次目录。下载时也是使用 Linux 原生保存对话框。

## 安全与权限 8:00–9:00

口播：

> 几个安全要点：
> 1. 网页只能访问用户通过对话框选择的文件，不能随意读取本地文件系统。
> 2. `<input type="file" webkitdirectory>` 可以选择整个文件夹，但需要用户授权。
> 3. 下载的文件保存在用户选择的位置，不会自动执行或打开。
> 4. Pixel Streaming 远端用户上传文件由前端处理，不等同于服务器本机文件选择。

## 结尾 9:00–10:00

口播：

> 文件操作就这些：一个 input 做上传，一个 download 做下载，三个事件做进度。下期是最硬核的一期——Linux 跨平台部署和中文输入——麒麟、统信、ARM64 全栈演示。

---

# EP09：Linux 跨平台部署与中文输入

## 视频目标

演示 Linux 下完整部署流程：环境准备、打包、运行、中文输入法配置。

## 开场 0:00–0:20

画面：Ubuntu 桌面 → 终端 → UE 项目启动 → 网页加载 → 中文输入框输入中文 → 剪贴板复制粘贴。

口播：

> WebNativeBrowser 在 Linux 下完整支持中文输入、剪贴板、文件操作。这一期从零部署一个 Linux UE 项目，演示完整流程。

## 环境 0:20–0:35

屏幕左下角：

```text
OS: Ubuntu 22.04 / Kylin V10 / UOS
UE 5.x | WebNativeBrowser v1.0.0 | Linux x86_64
GLIBC >= 2.17
```

## 系统要求 0:35–1:30

口播：

> 最低要求 GLIBC 2.17。这基本覆盖了所有主流 Linux 发行版：
> - Ubuntu 18.04+
> - CentOS 7+
> - Debian 10+
> - 麒麟 V10
> - 统信 UOS
>
> 支持 x86_64 和 ARM64 两种架构。ARM64 需要额外安装对应架构的 CEF 运行时。

## 环境准备 1:30–3:00

画面：终端操作

```bash
# 安装依赖
sudo apt-get update
sudo apt-get install -y \
    libgtk-3-0 libnss3 libasound2 libxss1 \
    libxtst6 libatk-bridge2.0-0 libdrm2 \
    libgbm1 libxkbcommon0

# 检查 GLIBC 版本
ldd --version | head -1
```

口播：

> 这些是 CEF/Chromium 运行需要的系统库。大多数桌面发行版都已经装了，如果是精简版服务器系统可能需要手动补。

## 部署插件 3:00–4:30

画面：

1. 把 `WebNativeBrowser` 插件目录复制到项目 `Plugins/`。
2. 启动编辑器或直接打包。
3. 打包时选 Linux 平台。
4. 打包完成后复制到 Linux 机器。

口播：

> 和 Windows 一样，插件目录复制进去就行。Linux 下首次运行会生成授权机器码文件。授权流程和 Windows 完全一致。

## 中文输入 4:30–7:30

### 问题说明

口播：

> Linux 下 UE 默认不支持中文输入法。这是因为 UE 的 SDL 窗口没有正确处理输入法事件。WebNativeBrowser 内置了输入法支持。

### 配置方法

口播：

> 确保系统安装了输入法框架：
> ```bash
> # fcitx
> sudo apt-get install fcitx fcitx-googlepinyin
>
> # 或 ibus
> sudo apt-get install ibus ibus-pinyin
> ```
>
> 然后在系统设置里把输入法切换为中文，在网页的 input 框里点击——应该就能直接输入中文了。

### 演示

画面：在 UE 运行的网页中，点击 input 框 → 切换到中文输入法 → 输入"设备状态正常" → 光标跟随正常 → 候选词窗口正常显示。

口播：

> 输入法的候选词窗口会自动跟随光标位置。输入法的切换（中/英）也正常工作。这在其他 UE 浏览器方案里是做不到的。

### 剪贴板

画面：Ctrl+C 复制网页文字 → Ctrl+V 粘贴到其他地方 → 正常。反向操作也一样。

## 打包验证 7:30–9:30

画面：

1. 在 Windows 上交叉编译 Linux 包。
2. 上传到 Linux 机器。
3. 运行 Shipping 包。
4. 测试网页加载、消息通信、文件选择、中文输入、视频播放。

口播：

> 重点验证：编辑器模式和 Shipping 打包模式行为一致。中文输入在两种模式下都能正常工作。文件选择对话框在 Runtime/Shipping 下是 Slate 窗口而非原生 GTK。

## 国产化适配 9:30–11:00

口播：

> 插件已完成砺算 GPU 和摩尔线程 GPU 的专项适配。墨卡系列在麒麟 V10 和统信 UOS 上都有验证。如果你有特定国产 CPU/GPU 适配需求，可以参考 Wiki 的兼容性矩阵。

画面：快速闪过麒麟和统信的桌面 → UE 运行画面。

## 常见问题 11:00–11:30

口播：

> 1. 中文输入法调不出来 → 检查 `fcitx-diagnose` 或 `ibus-daemon` 是否在跑。
> 2. 候选词不跟随光标 → 这是输入法框架的问题，换 fcitx5 试试。
> 3. ARM64 下 CEF 不加载 → 确认安装了 arm64 的 CEF 依赖库。

## 结尾 11:30–12:00

口播：

> Linux 下的体验和 Windows 基本一致——中文输入、文件操作、消息通道全都有。这也意味着你的产品可以覆盖国产化信创市场。下期是收官之作——视频、WebGL、WebSocket 实时数据大屏，一次展示插件的浏览器能力上限。

---

# EP10：视频 / WebGL / WebSocket 实时数据大屏

## 视频目标

展示插件对现代 Web 技术的完整支持：4K 视频、WebGL 3D 场景、WebSocket 实时数据推送。

## 开场 0:00–0:20

画面：三连切——UE 里播放 4K 视频 / Three.js 地球旋转 / WebSocket 实时推送的 ECharts 大屏。三个画面都在 UE 里，不是录屏。

口播：

> 最后一期，我们把插件的浏览器能力推到极限：4K 视频播放、Three.js 三维地球、WebSocket 实时数据推送。这些都是普通 UE Web 方案做不到的。

## 环境 0:20–0:35

屏幕左下角：`UE 5.x | WebNativeBrowser v1.0.0 | Windows`

## 视频播放 0:35–3:30

### 4K 视频

```html
<video src="demo-4k.mp4" controls autoplay loop
       style="width:100%; height:100%; object-fit:contain;">
</video>
```

画面：全屏播放 4K 演示视频，打开 `stat fps` 显示帧率。

口播：

> 4K 视频在 UE 里全屏播放，稳定 60fps。因为插件自动匹配视频帧率——如果视频是 30fps，渲染也只按 30fps 合成，不浪费 GPU。

### 多视频同时播放

画面：2×2 四格视频同时播放。

口播：

> 四个视频同时播，每个都是独立解码。实际并发数取决于你的 GPU 解码能力和显存。NVIDIA 消费卡通常能同时解码 3-5 路 4K。

### YouTube / B站 嵌入

```html
<iframe src="https://www.youtube.com/embed/..." />
```

口播：

> iframe 嵌入外部视频平台……前提是你有网络，并且页面能正常加载。生产环境建议视频文件本地化。

## WebGL 3D 场景 3:30–6:30

### Three.js 三维地球

画面：Three.js 地球在 UE 里旋转。

口播：

> Three.js 是 Web 端最流行的 3D 库。在 UE 里跑 Three.js 地球，相当于你有了两套 3D 引擎同时工作——UE 渲染场景，Three.js 渲染地球。它们在不同的渲染管线里，互不影响。

### 交互演示

画面：鼠标拖动地球旋转、缩放，响应丝滑。

口播：

> 鼠标交互完全正常——旋转、缩放、点击。因为插件把鼠标事件完整传递给了 WebGL 画布。

### 适用场景

口播：

> 什么场景需要 UE + Three.js？地理信息系统——Three.js 画地图、UE 做城市模型。数据可视化——Three.js 做 3D 图表、UE 做场景背景。AR/VR——Three.js 做 UI 面板、UE 做沉浸式环境。

## WebSocket 实时数据推送 6:30–9:30

### 架构说明

```text
后端服务 → WebSocket → WebNativeBrowser 内的网页 → ECharts 实时更新
同时：网页 → WebNative.send → UE → 场景状态更新
```

口播：

> WebSocket 是 Web 端做实时数据最常用的协议。插件内置的 Chromium 完整支持 WebSocket，不需要额外配置。

### 演示代码

```javascript
const ws = new WebSocket('ws://localhost:8080/realtime');

ws.onmessage = function(event) {
    const data = JSON.parse(event.data);
    // 更新图表
    chart.setOption({
        series: [{ data: data.values }]
    });
    // 同时通知 UE
    if (data.alarm) {
        WebNative.send('Scene.Alarm', data.alarm);
    }
};
```

口播：

> WebSocket 收到数据后：更新前端图表 + 判断是否需要通知 UE 改变场景状态。比如某个指标超标了，前端图表变红，同时通知 UE 把对应设备模型高亮。

### 数据大屏演示

画面：模拟后端推送数据 → ECharts 仪表盘实时跳动 → 警报触发 → UE 设备变红 → 镜头自动飞到告警设备。

口播：

> 完整闭环：后端推送 → WebSocket 接收 → 前端图表更新 + UE 场景联动。这就是企业级实时数据大屏的标准架构。

## 性能边界 9:30–10:30

口播：

> 几个性能边界供参考（取决于硬件）：
> - 单页面视频：4K 稳定，8K 需要高端 GPU
> - 多视频并发：3-5 路 4K（NVIDIA），取决于显存
> - WebGL 复杂度：中低面数场景流畅，高端和大规模会降帧
> - WebSocket 消息频率：建议控制在 10Hz 以下
> - 页面整体内存：Chromium 单进程约 100-300MB

## 结尾 10:30–12:00

回顾 10 期内容。

口播：

> 10 期视频，从安装入门到数字孪生实战，从消息通道到 Linux 中文输入，从 AI 生成页面到视频 WebGL 大屏。
>
> WebNativeBrowser 的核心理念就一句：用你最熟悉的 Web 技术，构建下一代 UE 产品界面。
>
> 仓库地址、文档 Wiki、Demo 下载都在简介里。如果有技术问题，提 Issue 或者邮件联系我们。
>
> 感谢观看，我们下一个系列见。

---

## B站简介模板

```text
WebNativeBrowser 是面向 Unreal Engine 5 的高性能企业级跨平台 Web UI 与 Chromium 浏览器解决方案。

支持平台：Windows / Linux x86_64 / Linux ARM64
UE 版本：5.1 - 5.8

本期内容：
00:00 最终效果

GitHub：https://github.com/starTechnology1994/uewebbrowser
文档 Wiki：https://github.com/starTechnology1994/uewebbrowser/wiki
预编译插件下载：https://github.com/starTechnology1994/uewebbrowser/releases
Fab 商城：待填写

说明：视频仅展示公开功能与 API，不涉及插件内部实现。具体兼容性以当前 Release 文档为准。
```

## 统一标签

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
WebGL
Three.js
WebSocket
```

## 视频发布检查清单

- [ ] 前 10 秒展示最终结果。
- [ ] 屏幕左下角显示真实 UE、插件、OS 版本。
- [ ] 不出现源码目录、内部终端、私有日志、授权文件。
- [ ] 不出现客户项目与数据。
- [ ] 代码只使用公开 API。
- [ ] 连续操作，不靠剪辑掩盖步骤或失败。
- [ ] 字幕校对 FunctionName、产品名与平台名。
- [ ] 简介链接为正式入口。
- [ ] 评论区置顶当前版本和已知边界。
- [ ] 封面大字不超过 10 个汉字，左侧 UE 画面右侧功能结果。
