# GitHub 与 Gitee 闭源发行仓库方案

> 目标：建立公开、可信、可搜索的品牌入口，同时不公开核心源码、构建流程和内部实现。  
> GitHub 与 Gitee 使用相同内容结构，Release 文件可按国内外网络环境分别托管。

## 仓库定位

公开仓库不是开发仓库，而是：

- 产品主页；
- 文档与教程入口；
- 版本发布与校验入口；
- 问题反馈入口；
- 演示工程或公开示例入口；
- 更新日志和兼容性公告入口。

推荐仓库名：

- `WebNativeBrowser`
- GitHub 描述：`High-performance enterprise Web UI and Chromium browser solution for Unreal Engine 5`
- Gitee 描述：`面向 Unreal Engine 5 的高性能企业级跨平台 Web UI 与 Chromium 浏览器解决方案`

## 推荐目录

```text
WebNativeBrowser/
├─ README.md
├─ README_EN.md
├─ CHANGELOG.md
├─ COMPATIBILITY.md
├─ SECURITY.md
├─ SUPPORT.md
├─ EULA.md
├─ THIRD_PARTY_NOTICES.md
├─ docs/
│  ├─ getting-started.md
│  ├─ messaging.md
│  ├─ vue-react.md
│  ├─ linux-ime.md
│  ├─ file-workflows.md
│  └─ faq.md
├─ examples/
│  └─ web-only-samples/
├─ media/
│  ├─ banner.webp
│  ├─ overview.webp
│  └─ demo.webp
└─ .github/
   ├─ ISSUE_TEMPLATE/
   │  ├─ bug_report.yml
   │  └─ feature_request.yml
   └─ workflows/
      └─ docs-link-check.yml
```

### 不进入公开仓库的内容

- 插件核心 `Source`。
- 私有 `Build.cs`、构建脚本、容器配置和补丁。
- Helper 源码及其内部协议说明。
- PDB、调试符号、未裁剪静态库和内部测试工具。
- 授权私钥、签名材料、客户授权文件。
- 远程机器配置、IP、账号、密码或 SSH 密钥。
- 内部性能分析、崩溃转储和带本机路径的日志。
- 可以还原渲染、通信、生命周期或兼容方案的架构文档。

## 公共 README 模板

以下内容可以直接作为公开仓库首页初稿。

> 发布前将 `【待填写】` 和方括号导航项替换为正式链接。

---

# WebNativeBrowser

**面向 Unreal Engine 5 的高性能企业级跨平台 Web UI 与 Chromium 浏览器解决方案。**

面向数字孪生、游戏、AI 应用界面、报表与数据大屏，将 Vue、React、现代网页和 AI 生成 UI 带入 UE5。让 Web 负责数据、资产和工具面板，让 UE 专注实时三维，通过蓝图/C++ 与 JavaScript 完成双向协作。

[产品演示] · [快速开始] · [完整文档] · [版本下载] · [问题反馈]

## 为什么选择 WebNativeBrowser

- **现代 Web 技术栈**：接入 Vue、React、HTML、CSS 与 JavaScript 项目。
- **数字孪生解决方案**：连接设备树、告警、报表、业务流程与 UE 实时三维场景。
- **AI 加速 UI**：把 AI 辅助生成的网页原型快速带入 UE 场景。
- **加速场景搭建**：从 Web 资产库拖拽或点击资源，直接进入 UE 场景放置流程。
- **高性能企业级交付**：面向复杂界面、高频业务消息、多控件和长时间运行场景。
- **UE ↔ JS 双向通信**：蓝图/C++ 与网页交换业务消息。
- **完整交互**：视频、透明界面、拖拽、iframe、中文输入、上传下载。
- **跨平台**：Windows、Linux x86_64、Linux ARM64。
- **多开能力**：支持单应用多浏览器控件和同一打包程序多实例运行。
- **像素流送**：可作为 UE 画面的一部分与 Pixel Streaming 项目组合使用。
- **Linux 专项适配**：中文输入、Runtime 文件流程、单/多进程、国产化环境与砺算 GPU 适配。
- **面向真实交付**：权限、调试、导航、配置与配套示例。

## 适用场景

数字孪生、智慧城市、工业控制台、设备监控、游戏与运行时工具、AI 应用界面、数据报表、大屏驾驶舱、展厅应用和已有 Web 系统复用。

## 支持范围

| 项目 | 支持范围 |
| --- | --- |
| Unreal Engine | 5.1–5.8，对应版本独立发布 |
| Windows | Win64，Windows 10+ |
| Linux | x86_64 / ARM64，建议 GLIBC 2.31+ |
| Web | Vue、React、HTML/CSS/JavaScript |
| UE 接入 | UMG、Blueprint、C++ |

## 5 分钟开始

1. 下载与 UE 版本、目标平台匹配的插件包。
2. 将 `WebNativeBrowser` 放入项目的 `Plugins` 目录。
3. 启动项目并启用插件。
4. 在 UMG 中添加 **WebNative Browser** 控件。
5. 设置 `InitialURL`，运行并加载页面。

详细步骤请阅读 [快速开始]。

## JS 与 UE 通信

网页向 UE 发送：

```javascript
WebNative.send("OnLogin", {
  username: "player01",
  remember: true
});
```

网页接收 UE 消息：

```javascript
WebNative.on("LoginResult", (messageBody) => {
  const result = JSON.parse(messageBody);
  console.log(result);
});
```

UE 端可在蓝图中绑定 `OnMessageReceived`，并使用 `SendMessageToJS` 回传业务结果。

## 文档

- [安装与快速开始]
- [消息通信]
- [Vue/React 工作流]
- [数字孪生、游戏、AI 与报表解决方案]
- [从 Web 拖拽/点击放置到 UE 场景]
- [Linux 中文输入]
- [文件上传与下载]
- [多开与 Pixel Streaming]
- [兼容性与常见问题]

## 获取与授权

WebNativeBrowser 是商业闭源插件。请通过官方商店或授权渠道获取。公开仓库不包含核心源码，任何 Release 均以正式授权条款为准。

自有渠道建议价格：

| 授权 | 1 年 | 10 年 |
| --- | ---: | ---: |
| 个人版 | ¥1,200 | ¥10,000 |
| 商业版 | ¥2,000 | ¥15,000 |

商业版的“不限人数”仅适用于同一法律主体内部；Fab 等第三方商店按照其自身许可层级与最终页面价格执行。

## 支持

提交问题时请提供：

- WebNativeBrowser 版本；
- UE 版本；
- 操作系统、CPU、GPU 与驱动；
- Development 或 Shipping；
- 最小复现步骤；
- 脱敏后的日志片段。

安全问题请勿创建公开 Issue，请发送至：`【待填写：安全邮箱】`

---

## GitHub/Gitee 发布策略

### 仓库内容

- GitHub：英文优先，兼顾中文；面向全球搜索、Issue 和 Release。
- Gitee：中文优先；提供国内镜像下载、中文 Wiki 与公告。
- 两边的版本号、校验值、变更日志必须一致。
- 不要手工分别维护两份正文。建议私有源仓库生成两端内容，再人工审核发布。

### Release 命名

标签：

```text
v1.0.0
```

附件：

```text
WebNativeBrowser-v1.0.0-UE5.1-Win64.zip
WebNativeBrowser-v1.0.0-UE5.1-Linux-x86_64.zip
WebNativeBrowser-v1.0.0-UE5.1-Linux-ARM64.zip
...
WebNativeBrowser-v1.0.0-checksums.txt
```

如果二进制只能由付费客户下载，公开 Release 只发布：

- Release Notes；
- 兼容性表；
- 文档快照；
- Demo 视频；
- 购买/客户下载入口。

不要把付费二进制上传到公开附件后再依赖“隐藏链接”保护。

### Release Notes 模板

```markdown
# WebNativeBrowser v1.0.0

## Highlights

- Added ...
- Improved ...
- Fixed ...

## Compatibility

- Unreal Engine: 5.x
- Platform: Win64 / Linux x86_64 / Linux ARM64
- Linux recommendation: GLIBC 2.31+

## Upgrade Notes

- Back up the previous plugin directory.
- Remove the old plugin directory completely.
- Copy the new package and regenerate project files if required.
- Perform a clean package test before release.

## Known Limitations

- ...

## Documentation

- ...

## Integrity

SHA-256 checksums are provided in `checksums.txt`.
```

## Issue 模板字段

### Bug Report

- 产品版本：
- Unreal Engine 版本：
- 平台与架构：
- 操作系统版本：
- CPU / GPU / 驱动：
- Development / Shipping：
- 单进程 / 多进程（Linux）：
- 问题描述：
- 最小复现步骤：
- 预期结果：
- 实际结果：
- 是否可以稳定复现：
- 脱敏日志：

Issue 表单必须提醒用户：

> 请勿上传授权文件、密钥、客户数据、完整项目、未脱敏日志或任何受保密协议保护的内容。

### Feature Request

- 使用场景：
- 当前工作流：
- 希望的结果：
- 目标平台：
- 是否影响现有项目：

## Wiki 与仓库分工

- README：回答“是什么、为什么、如何开始”。
- Wiki：回答“每个功能怎么使用”。
- Release：回答“当前版本变化了什么”。
- Compatibility：回答“我的环境是否支持”。
- Issue：收集可复现问题。
- CSDN/知乎/B站：帮助用户理解场景和完整工作流。

## SEO 标题与关键词

GitHub Topics：

```text
unreal-engine
unreal-engine-5
web-browser
web-ui
chromium
cef
umg
blueprint
vue
react
linux
arm64
digital-twin
```

Gitee 关键词：

```text
UE5浏览器 UE网页插件 UE与JS通信 Vue React 数字孪生 Linux中文输入 国产化 ARM64
```

## 仓库上线检查

- [ ] 所有链接有效。
- [ ] 联系邮箱和购买入口为正式地址。
- [ ] 仓库未包含源码、私钥、授权文件或内部构建信息。
- [ ] README 中的平台和版本与 Release 一致。
- [ ] Linux 最低要求没有与商店页冲突。
- [ ] 消息大小、文件选择和像素流送边界已说明。
- [ ] 二进制附件包含 SHA-256。
- [ ] EULA 和第三方许可证已经法务审核。
- [ ] 安全问题有非公开联系方式。
