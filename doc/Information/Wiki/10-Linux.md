# 10 Linux 中文支持

> WebNativeBrowser 支持 Linux x86_64 和 Linux ARM64，并将中文输入作为重点产品能力。
>
> **详细的中文输入配置、输入法调优、IME 兼容性矩阵与发行版适配指南，请查阅专项仓库：**
>
> [https://github.com/starTechnology1994/uesdl](https://github.com/starTechnology1994/uesdl)

---

## 1. 系统建议

- 使用与 CPU 架构匹配的插件包（x86_64 / ARM64 不通用）。
- 最低要求 **GLIBC 2.17**；面向公开客户时建议 **GLIBC 2.31 及以上**（CentOS 8 / RHEL 8 等已 EOL 系统需另行确认）。
- 使用支持 **Vulkan** 的 GPU 与稳定驱动。
- 保留目标发行版、桌面环境、输入法、CPU、GPU 和驱动的验证记录。

---

## 2. 中文输入

<div align="center">
  <img src="images/linux-01-chinese-input.png" alt="Linux 中文输入验证" width="80%">
  <br>
  <em>图 10-1 Linux 中文输入验证</em>
</div>

产品已经完成砺算、摩尔线程 GPU 环境专项适配。由于国产化项目中的显卡型号、驱动、CPU、发行版和桌面环境组合很多，公开兼容结论应以每个发布版本附带的实测矩阵为准。

测试建议覆盖：

- 中文拼音连续输入
- 候选词选择
- 中英文切换
- 删除、方向键和光标移动
- 复制、粘贴、全选
- 普通输入框、密码框、textarea 和可编辑区域
- Vue/React 受控输入组件
- 窗口焦点切换与多个浏览器控件

> 不要只验证"可以输入一个汉字"，应完成真实句子、连续编辑和焦点切换测试。
>
> 输入法兼容性、SDK 集成细节与国产发行版专项调优，请前往 **[uesdl 仓库](https://github.com/starTechnology1994/uesdl)** 查看。

---

## 下一步

- 平台兼容性与国产化环境：[08-平台兼容性](https://github.com/starTechnology1994/uewebbrowser/wiki/08-Compatibility)
- 常见问题：[11-疑难解答](https://github.com/starTechnology1994/uewebbrowser/wiki/11-FAQ)
