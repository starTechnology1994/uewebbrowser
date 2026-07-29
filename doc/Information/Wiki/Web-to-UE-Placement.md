# 从 Web 拖拽/点击放置到 UE 场景

WebNativeBrowser 可以把 Web 页面变成资产库、道具栏、建筑目录、设备列表或运行时编辑工具，并把用户的选择自然衔接到 UE 游戏视口。适合游戏道具放置、关卡搭建、家具布置、数字孪生设备部署和交互展陈。

## 能实现什么

- 从 Web 资源卡片拖拽，进入 UE 场景预览并完成放置。
- 点击 Web 资源条目，将焦点切换到 UE 游戏视口，再点击场景位置完成放置。
- 使用当前平台光标位置生成世界空间射线。
- 在项目侧实现碰撞检测、预览体、网格吸附、旋转、取消和撤销。

WebNativeBrowser 提供跨 Web/UE 的消息、焦点和光标空间基础能力。最终创建哪个 Actor、是否允许放置、放置到哪里以及如何联网同步，由项目蓝图/C++决定。

## 公开接口

| 接口 | 用途 |
| --- | --- |
| `WebNative.send(functionName, messageBody)` | Web 向 UE 发送选中资源和业务命令 |
| `SetFocusToGameViewport()` | 将输入焦点从页面切换到 UE 游戏视口 |
| `GetRawPlatformCursorPos(OutScreenPos)` | 获取平台光标的屏幕坐标 |
| `DeprojectCursorToWorld(ScreenPos, OutWorldPos, OutWorldDir)` | 将屏幕坐标转换为世界空间射线 |

这些接口均可用于蓝图工作流；C++项目也可以调用对应公开函数。

## 点击放置流程

1. 用户点击 Web 资源条目。
2. 页面发送资源 ID 和“开始放置”命令。
3. UE 校验资源 ID，并进入放置状态。
4. 调用 `SetFocusToGameViewport()`，让后续鼠标输入进入 UE 场景。
5. 获取光标坐标并反投影到世界空间。
6. 项目进行射线检测并显示预览体。
7. 用户点击确认，项目在 UE 游戏线程创建 Actor。

```javascript
WebNative.send("Placement.Begin", {
  assetId: "Building.Wall.002",
  mode: "click"
});
```

`Placement.Begin` 只是示例业务名称，可以按项目消息规范修改。

## 拖拽放置流程

1. Web 的 `dragstart` 记录当前资源，并通知 UE 准备放置。
2. 在跨入场景前切换到 UE 游戏视口焦点。
3. UE 使用平台光标和世界空间反投影持续更新预览位置。
4. 用户释放鼠标后，项目确认放置；取消时销毁预览体并恢复普通交互状态。

拖拽期间只更新一个预览对象，不要随着鼠标移动重复创建 Actor。高频移动状态也不需要逐条修改 Web DOM。

## 推荐消息数据

```json
{
  "assetId": "Prop.Chair.001",
  "mode": "drag",
  "requestId": "place-20260729-001"
}
```

- 使用稳定的业务 `assetId`，不要让网页传入任意本地文件路径或任意 UE 对象路径。
- `mode` 用于区分拖拽与点击工作流。
- `requestId` 可用于关联开始、确认、取消和最终结果。

## 项目侧必须处理

- 将允许的 `assetId` 映射到受控的 UClass、Static Mesh 或业务对象。
- 在 UE 游戏线程执行 UObject/Actor 创建和销毁。
- 处理射线检测、可放置表面、碰撞、吸附、旋转与范围限制。
- 在多人游戏中由服务器校验权限并执行权威生成。
- 在控件销毁、关卡切换和应用退出时取消未完成的放置状态。
- 放置完成或失败后，通过 UE → JS 消息更新 Web UI。

## 验收清单

- [ ] 拖拽开始、进入场景、预览、释放与取消均可重复执行。
- [ ] 点击条目后，下一次场景点击不会仍被 Web 控件占用。
- [ ] 窗口模式、全屏和 PIE 下的光标射线位置正确。
- [ ] Windows、Linux x86_64、Linux ARM64 分别验证。
- [ ] 快速连续选择多个资源时，最后一次有效选择和消息顺序正确。
- [ ] 非法资源 ID、无权限资源和不可放置表面不会创建 Actor。
- [ ] 控件销毁、关卡切换和退出时没有残留预览体或待处理状态。
