# WebNativeBrowser Fab 封闭包流程（V2 闭源静态库模式）

## 推荐入口

在项目根目录双击：

`BuildFabV2.bat`

版本和平台都直接回车时，工具会：

- 在 `C:\Program Files\Epic Games`、`D:\Program Files\Epic Games`、`E:\Program Files\Epic Games` 中查找引擎；
- 跳过未安装的版本；
- 对所有已安装版本构建可直接交付的 Win64、Linux x86_64、Linux ARM64 三平台包；
- 输出包含 `WebNativeBrowser` 根目录的 ZIP、SHA256 和构建清单。

也可以从命令行只构建一个版本或平台：

```bat
BuildFabV2.bat 5.1 Win64
BuildFabV2.bat 5.8 All
BuildFabV2.bat All Linux
```

不传平台参数时默认使用 `All`。

## 闭源方式

核心实现（SWebNativeBrowser / WebNativeBrowserCoreModule / WebNativeBrowserRHIHelper / LicenseManager）
编译进预编译静态库，交付包只保留公开头文件与链接壳，源码不随包分发。

- Win64：`Source/ThirdParty/WebNativeEngine/Win64/WebNativeCoreUe.lib`（Editor）/ `WebNativeCoreUeGame.lib`（Game）/ `WebNativeCoreUeShipping.lib`（Shipping）
- Linux：`Source/ThirdParty/WebNativeEngine/Linux/{x86_64,arm64}/libWebNativeCoreUe*.a`

构建脚本会排除 `ue_backup`、`Source/WebNativeBrowserHelper` 等不应进入交付包的目录。

## 统一输出目录

`E:\WebNativeBrowser\FabV2Release`

完整源码位于：

`E:\WebNativeBrowser\UE51_WebNative\Plugins\WebNativeBrowser`

修改完整源码后重新运行 `BuildFabV2.bat` 即可。发布副本中的源码剥离不会修改完整源码。
