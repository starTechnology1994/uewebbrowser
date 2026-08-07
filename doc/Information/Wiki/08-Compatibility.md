# 08 平台兼容性

> 本章为支持范围与发布前检查清单，帮助你在目标硬件、系统和发布包上完成正式验证。

---

## 1. 支持范围

| 项目          | 目标范围                                                     |
| ------------- | ------------------------------------------------------------ |
| Unreal Engine | 5.1–5.8，对应版本独立包                                     |
| Windows       | Win64，Windows 10+                                           |
| Linux         | x86_64 / ARM64，最低 GLIBC 2.17（面向公开客户建议 2.31+）    |
| 前端          | 标准 HTML/CSS/JavaScript、Vue、React 等                      |
| 国产 GPU      | 已完成砺算、摩尔线程 GPU 环境适配；以发布版型号/驱动矩阵为准 |
| 渲染后端      | D3D11 / D3D12（Windows）、Vulkan（Linux）                    |

> 以具体 Release 的兼容性表为准。没有列入该 Release 的组合不应默认视为已验证。

## 2. Linux 部署要点

- 使用与 CPU 架构匹配的插件包（x86_64 / ARM64 不通用）。
- 核对 GLIBC 版本与系统库。
- 核对 Vulkan、GPU 与驱动。
- 国产环境注意单/多进程模式（[10-Linux 中文支持](https://github.com/starTechnology1994/uewebbrowser/wiki/10-Linux)）。
- 完整复制插件运行时文件并检查文件权限。

---

## 下一步

- Linux 与中文输入：[10-Linux 中文支持](https://github.com/starTechnology1994/uewebbrowser/wiki/10-Linux)
- 多开与云渲染：[09-云渲染支持](https://github.com/starTechnology1994/uewebbrowser/wiki/09-Cloud-Rendering)
- 常见问题排查：[11-疑难解答](https://github.com/starTechnology1994/uewebbrowser/wiki/11-FAQ)
