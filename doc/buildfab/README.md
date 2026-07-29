# WebNativeBrowser Fab 封闭包流程

## 推荐入口

在项目根目录双击：

`BuildFabPackages.bat`

版本和平台都直接回车时，工具会：

- 在 `C:\Program Files\Epic Games\UE_5.1` 到 `UE_5.8` 中查找引擎；
- 跳过未安装的版本；
- 对所有已安装版本构建可直接交付的 Win64、Linux x86_64、Linux ARM64 三平台包；
- 从 UE5.1 工程中的完整插件源码主线生成各版本预编译封闭包；
- 输出包含 `WebNativeBrowser` 根目录的 ZIP、SHA256 和构建清单。

也可以从命令行只构建一个版本或平台：

```bat
BuildFabPackages.bat 5.1 Win64
BuildFabPackages.bat 5.8 All
BuildFabPackages.bat All Linux
```

不传平台参数时默认使用 `All`，生成 Windows 编辑器可加载并能交叉打包
Win64、Linux x86_64、Linux ARM64 的完整交付包。

发布包会在 `Resources/WebNativePrecompiled` 中保存 Core 预编译产物保护镜像。
当插件放在项目 `Plugins` 目录并执行 Rebuild 时，UBT Clean 删除的 Core DLL、
导入库、对象文件和预编译清单会在模块规则解析阶段自动恢复。放在
`Engine/Plugins/Marketplace` 时仍使用 UE 原生只读预编译机制。该恢复逻辑只在
构建阶段运行，不进入插件运行时代码，也不影响浏览器、消息通道或渲染性能。

Windows 上选择 Linux 或 LinuxArm64 会生成对应 Game Development/Shipping
交叉编译对象，适合从 Windows 打包 Linux 应用；它不会生成 Linux 本机 Unreal Editor
所需的 `.so`。Fab 的完整 Linux 编辑器包仍需在 Linux 机器上使用对应版本引擎原生构建。

统一输出目录：

`E:\webnativebrowser\FabRelease`

完整源码仍位于：

`E:\webnativebrowser\UE51_WebNative\Plugins\WebNativeBrowser`

修改完整源码后重新运行工具即可。发布副本中的源码剥离不会修改完整源码。

## UE5.1 Win64 单独脚本

此目录中的脚本只处理 UE5.1 Win64。它先从完整源码插件运行 Unreal Automation Tool
的 `BuildPlugin`，确认 Editor、Development、Shipping 预编译产物齐全，然后生成不包含
`WebNativeBrowserCore/Private` 实现和 Helper 实现源码的客户分发目录。

```powershell
Set-Location E:\webnativebrowser
.\doc\buildfab\Build-FabClosed-UE51.ps1
```

重复生成同一输出目录时显式使用 `-Force`：

```powershell
.\doc\buildfab\Build-FabClosed-UE51.ps1 -Force
```

默认输出目录：

`UE51_WebNative\Release\Fab\UE5.1\WebNativeBrowser-UE5.1-Win64-Closed`

## 重要边界

- 完整源码目录始终是唯一构建输入，脚本不会修改或删除其中的私有实现。
- 客户包保留公开的 UObject/Blueprint 接口、模块规则、预编译 DLL、导入库和
  Development/Shipping 对象清单。
- 客户包删除开发许可证、PDB、Core 私有实现和 Helper 私有实现。
- 封闭包用于安装到同一引擎小版本和同一平台的客户项目中验证与交付，不能再作为
  `BuildPlugin` 的源码输入；每个 UE5.x 小版本和目标平台都要分别从完整源码构建。
- 上传 Fab 前仍需确认 Fab 对二进制闭源 Code Plugin 的当前审核政策，并使用全新的
  空白客户项目完成 Editor、Development、Shipping 三个目标的安装测试。
