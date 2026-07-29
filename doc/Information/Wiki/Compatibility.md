# 兼容性与发布检查

## 支持范围

| 项目 | 目标范围 |
| --- | --- |
| Unreal Engine | 5.1–5.8，对应版本独立包 |
| Windows | Win64，Windows 10+ |
| Linux | x86_64 / ARM64，建议 GLIBC 2.31+ |
| 浏览器环境 | Chromium 144 系列 |
| 前端 | 标准 HTML/CSS/JavaScript、Vue、React 等 |
| 国产 GPU | 已完成砺算 GPU 环境适配；以发布版型号/驱动矩阵为准 |

以具体 Release 的兼容性表为准。没有列入该 Release 的组合不应默认视为已验证。

## 项目发布前测试矩阵

每个交付组合至少完成：

- 编辑器打开工程；
- 创建并销毁一个浏览器控件；
- 同一关卡创建多个浏览器控件；
- 同一打包应用同时启动多个实例；
- 多次打开与关闭 UMG；
- 加载本地页面；
- 加载 HTTPS 页面；
- JS → UE 与 UE → JS；
- 中文、emoji、引号、反斜线和 `{}`；
- 视频和 iframe；
- 上传和下载；
- 透明与输入；
- Development 打包运行；
- Shipping 打包运行；
- 正常退出与重复启动；
- 同一应用多实例；
- Pixel Streaming 画面输出、远端键鼠、触摸与焦点；
- Pixel Streaming 断线重连；
- 长时间运行。

## 消息边界

- JS → UE：4 MiB/条。
- UE → JS：2 MiB/条。
- 均按 UTF-8 字节数。
- 文件与二进制不应直接塞进消息体。

## 第三方网页

插件提供浏览器运行能力，但第三方网站仍可能因为以下原因不可用或表现不同：

- 登录与设备验证；
- 跨域；
- HTTPS 证书；
- iframe 限制；
- Content Security Policy；
- DRM；
- 浏览器扩展依赖；
- 网站主动限制嵌入式环境。

客户项目应在目标网站、目标网络和目标发布包中实测。

## 版本升级回归

升级 UE、插件、Chromium 组件、GPU 驱动或 Linux 发行版后，至少重测：

- 首屏加载；
- 输入与焦点；
- JS ↔ UE；
- 视频；
- iframe；
- 上传下载；
- 正常关闭；
- Shipping。
