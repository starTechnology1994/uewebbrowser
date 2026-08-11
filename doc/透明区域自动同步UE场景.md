# WebNativeBrowser 透明区域自动同步 UE 场景技术方案

> 文档性质：内部研发记录，不作为对外公开的实现文档。  
> 代码基线：`UE51_WebNative/Plugins/WebNativeBrowser` 当前工作区。  
> 当前状态：本方案已整体撤回，不属于当前发布代码。实机验证发现 Actor Hover 仍不稳定，并导致不透明 Web 控件（例如 HTML Slider）无法可靠获得完整输入序列。  
> 特别说明：本文仅作为失败实验与后续研究资料保留。当前代码已恢复到提交 `9419cfe` 的输入实现，并仅新增 `OnMouseTransparencyChanged` 蓝图状态通知；该通知不会自动修改 HitTest、Visibility、Capture、焦点或输入路由。

## 1. 需求目标

当 WebNativeBrowser 作为全屏 2D UMG/Slate 浏览器覆盖在 UE 场景上方时，希望根据当前鼠标所在网页像素的 Alpha 自动决定输入目标：

- 网页像素不透明：事件属于 Web/CEF，网页按钮、输入框、滚动和拖拽正常工作。
- 网页像素透明：事件属于 UE `SViewport`，场景 Actor 能收到鼠标进入、离开、点击和释放事件。
- Web 仍然正常绘制，透明穿透不能隐藏浏览器画面。
- 一次 Down/Move/Up 序列只能有一个所有者，不能在 Web 与 UE 场景之间中途切换。
- 支持 CPU 渲染、Windows D3D11/D3D12 和 Linux Vulkan Alpha 查询。
- 不影响消息通道、CEF 帧提交和其他 WebNativeBrowser 功能。

默认目标是 1×1 像素精度。`MouseTransparencyMaskBlockSize` 大于 1 时，按块内最大 Alpha 判断，换取更低的读取频率。

## 2. 为什么普通 UMG Visibility 或直接调用 Viewport 不够

### 2.1 UE Actor Hover/Click 依赖真实 Slate 命中路径

全屏 WebView 为 `Visible` 时，Slate 命中路径的叶节点是 WebView，而不是游戏 `SViewport`。

`APlayerController` 的鼠标悬浮处理会检查游戏 Viewport 是否是光标下的直接 Widget，并维护当前可点击的 Primitive。启用 `bEnableMouseOverEvents` 时，Actor Click 还会使用这个已经维护好的 Primitive。

因此，仅执行以下操作是不完整的：

- 直接调用 `SViewport::OnMouseMove`。
- 直接调用 `SViewport::OnMouseButtonDown`。
- 在 WebView 内部手动调用场景输入函数。

这些调用可以让部分 `InputKey` 到达 Viewport，但不会完整更新 SlateUser 的 `WidgetsUnderPointer`、Enter/Leave、Focus、Capture 和 `FReply` 状态，典型表现就是：

- 点击时偶尔出现 Actor Enter/Leave。
- Actor Click 不触发。
- Hover 状态下一帧又被 WebView 覆盖。

### 2.2 只在某个 MouseMove 中临时转发也不稳定

Slate 会产生 Synthetic Mouse Move。Synthetic Move 不经过普通 InputPreProcessor；如果 WebView 在命中网格中仍为 `Visible`，Synthetic Move 会再次把真实命中叶节点改回 WebView。

所以最终方案必须同时做到：

1. 透明状态稳定发布到 Slate 命中网格。
2. 边界事件通过真实 `FWidgetPath` 路由。

## 3. 总体架构

```mermaid
flowchart TD
    A[CEF 新帧或 Dirty Rect] --> B{渲染路径}
    B -->|CPU Paint| C[更新 CPU Alpha Mask]
    B -->|GPU Accelerated| D[失效对应 GPU Alpha Tile]
    C --> E[TryGetMouseTransparency]
    D --> E
    E -->|透明| F[发布 SelfHitTestInvisible]
    E -->|不透明| G[恢复原 Visibility Attribute]
    E -->|Alpha Unknown| H[保持上一次稳定状态]
    F --> I[Slate 命中叶节点变为 SViewport]
    G --> J[Slate 命中叶节点保持 WebView]
    I --> K[Actor Enter Leave Click]
    J --> L[CEF Mouse Move Down Up Wheel]
    M[InputPreProcessor] --> E
    M --> N[真实 WidgetPath 路由与 Down/Up 所有权锁定]
    N --> I
    N --> J
```

方案主要由四部分组成：

1. Alpha 数据源与 Tile/LRU 缓存。
2. 透明状态向 Slate Visibility 的稳定发布。
3. InputPreProcessor 中的真实 Slate 路径选择。
4. Web/Viewport 的 Down、Move、Up 所有权状态机。

## 4. Alpha 数据来源

### 4.1 坐标转换

`SWebNativeBrowser::GetBrowserPoint()` 将屏幕坐标转换为浏览器像素坐标：

1. `AbsoluteToLocal()` 得到 Widget 局部坐标。
2. 按 `ViewSize / Geometry.LocalSize` 进行缩放。
3. Clamp 到浏览器纹理范围。

这保证 Widget 缩放、DPI 和浏览器 ViewSize 不完全一致时，仍查询正确的网页像素。

### 4.2 CPU 渲染路径

CPU Paint 已经持有 BGRA 帧数据，因此不需要 GPU Readback：

- `StoreHitTestAlpha()` 从第 4 字节读取 Alpha。
- 默认 BlockSize=1，保存逐像素 Alpha。
- BlockSize>1 时，保存该块内最大 Alpha；只要块内存在不透明像素，就不会错误穿透。
- Dirty Rect 到达时只更新受影响区域。
- 尺寸或 BlockSize 改变时重新建立 Alpha Mask。

CPU Alpha Mask 的内存量约为：

```text
ceil(Width / BlockSize) × ceil(Height / BlockSize) 字节
```

例如 1920×1080、BlockSize=1 时约为 2 MiB，不包含浏览器原始帧缓冲。

### 4.3 GPU 加速路径

GPU 路径不能每次 MouseMove 读取整张纹理，否则会产生严重 GPU/CPU 同步停顿。因此采用稀疏 Tile 缓存：

- Tile 尺寸：16×16。
- 每个 Tile 保留 256 个独立 Alpha，仍支持精确单像素判断。
- 每个 WebView 最多缓存 32 个 Tile。
- LRU 依据 `LastUseSerial` 淘汰。
- 同一 WebView 同时只允许一个 Pending Alpha 请求，避免鼠标高速移动时无限排队。
- Windows 非阻塞 Readback 请求限制约 240 次/秒。
- Click/DoubleClick 等准确事件共享最长 0.5 秒截止时间。

缓存键包含：

```text
CacheEpoch + SourceSize + TileOrigin
```

完成结果还会校验：

- RequestId。
- SourceTexture。
- SourceSize。
- CacheEpoch。
- Tile Origin 与 ValidSize。

因此 Resize、纹理替换或 A→B→A 尺寸变化后，旧 Readback 结果不会混入新画面。

### 4.4 Dirty Rect 失效

GPU 新帧到达后，`InvalidateAcceleratedHitTestAlpha()` 根据 Dirty Rect：

- 删除已经完全无效的 Tile。
- 对部分覆盖 Tile 清除对应像素的 ValidMask。
- 对正在读取的 Pending Tile 写入 InvalidMask。

Pending 请求完成时，Dirty 期间变化过的像素不会被标记为有效，从而避免使用新旧帧混合结果。

### 4.5 Alpha 查询策略

`TryGetMouseTransparency()` 的结果是三态：

- 已知透明。
- 已知不透明。
- Unknown。

处理规则：

- Hover/Move：优先命中缓存；Cache Miss 时非阻塞发起 Tile 预取。
- Down/DoubleClick/Wheel：允许准确读取，必要时等待同一个 Tile 请求。
- Unknown：保持上一次已经发布的透明/不透明状态，不来回切换。

Unknown 保持旧状态的目的是避免动态视频、Dirty Rect 或首次 Tile Miss 时，Actor Hover 在 Web 与场景之间高频抖动。

## 5. 将透明状态发布到 Slate 命中网格

核心函数是 `Publish2DMousePassThrough()`。

### 5.1 透明像素

当当前像素透明时：

1. 仅当 WebView 当前为 `EVisibility::Visible` 时接管。
2. 保存原始 `TAttribute<EVisibility>`，包括 UMG Binding。
3. 将 WebView 设置为 `EVisibility::SelfHitTestInvisible`。

`SelfHitTestInvisible` 的效果：

- WebView 继续正常 Paint。
- WebView 自身不再成为鼠标命中叶节点。
- 布局和渲染不被隐藏。
- Slate 可以继续向下命中游戏 `SViewport`。

### 5.2 不透明像素

恢复时只在当前 Visibility 仍是插件设置的 `SelfHitTestInvisible` 时，恢复之前保存的 Attribute。

如果外部业务已经把 Widget 改为：

- Hidden。
- Collapsed。
- HitTestInvisible。
- 其他绑定值。

插件不会覆盖用户的新状态，只丢弃自己的临时所有权。

### 5.3 Tick 中的稳定发布

每个 Tick 根据当前光标位置采样 Alpha，并更新已发布状态。以下情况强制或延迟恢复：

- 3D WidgetComponent 模式。
- 浏览器关闭或暂停 Paint。
- 未启用鼠标透明。
- Slate 未初始化。
- Web 已拥有鼠标捕获或 CEF Drag。
- 当前有任意物理鼠标按钮按下。
- Resize/LoadURL/纹理重建触发 Alpha Reset。
- 光标已经离开 Widget Geometry。

关键原则：

> Visibility 只在没有活动输入序列时改变。Down 发生后，当前所有者保持到最后一个 Up。

## 6. InputPreProcessor 路径选择

全局注册 `FWebNativeBrowserInputPreProcessor`，统一处理本地鼠标的：

- Move。
- Down。
- Up。
- DoubleClick。
- Wheel/Gesture。

Touch 当前主动跳过该预处理器。

### 6.1 WebView 弱引用注册表

所有存活 WebView 通过 `GAllWebViews` 注册：

- 保存 `TWeakPtr`，不延长 Widget 生命周期。
- 析构时按实例删除。
- 每次 Snapshot 时清理失效弱引用。
- 锁内只生成强引用快照，实际 Alpha 查询和路由在锁外完成。

### 6.2 多 WebView 与层级

每个 WebView 在 `OnPaint()` 记录：

- `InputPaintLayerId`。
- 稳定的 `InputPaintSerial`。

预处理器按 LayerId 和 PaintSerial 判断多个 WebView 的前后关系，优先处理当前点位最上层的浏览器。

### 6.3 路由目标

内部路由结果分为：

```text
None
WebView
GameViewportOverride
GameViewportNatural
```

- `None`：不干预，交给 Slate 原生逻辑。
- `WebView`：透明状态刚恢复为不透明，需要把当前边界事件路由回 Web。
- `GameViewportOverride`：当前 Hit Grid 仍含 Web，但 Alpha 已确认透明，需要显式路由到 Viewport。
- `GameViewportNatural`：Slate 当前自然命中已经是 Viewport，不重复消费事件。

### 6.4 构造真实 FWidgetPath

透明事件不能直接调用 `SViewport::OnMouse*`，必须使用：

- `LocateWindowUnderMouse()` 获取当前路径。
- 截取到游戏 `SViewport`。
- 使用 `FWidgetAndPointer` 逐项保留 `VirtualPointerPositions`。
- 再调用 `RoutePointerMoveEvent/DownEvent/UpEvent/DoubleClickEvent/WheelOrGestureEvent`。

恢复到 Web 的路径通过 `FWeakWidgetPath::ToWidgetPath(..., &Event, EVisibility::Visible)` 重建。

不能直接把 `GeneratePathToWidgetUnchecked()` 的结果交给 Route，因为某些 UE 版本产生的路径没有完整 `VirtualPointerPositions`，Route 时可能越界或使用错误坐标。

### 6.5 为什么 Actor Enter/Leave/Click 能恢复

当透明状态发布为 `SelfHitTestInvisible` 后：

1. 物理 Move 的真实路径叶节点变为 `SViewport`。
2. Synthetic Move 也会从 Hit Grid 得到同一个 `SViewport` 结果。
3. `RoutePointerMoveEvent()` 更新 SlateUser 的 Pointer Path。
4. `PlayerController` 下一次 Tick 正常执行场景 Trace。
5. Actor 收到 Enter/Leave。
6. 后续 Down 经标准 `SViewport/FSceneViewport/InputKey` 链路进入 UE。
7. Actor Click 使用已更新的 `CurrentClickablePrimitive`，能够正常触发。

## 7. Down/Move/Up 所有权状态机

透明 Alpha 只能决定一个新输入序列的所有者，不能改变已经开始的序列。

### 7.1 场景序列

`ViewportPointerRoutes` 使用以下键保存所有权：

```text
UserIndex + PointerIndex + Button
```

值为原游戏 Viewport 的 `FWeakWidgetPath`。

流程：

1. 透明像素 Down 判定属于 Viewport。
2. 保存该按钮的 Viewport Route。
3. 后续 Move、其他按钮 Down、Wheel 和匹配 Up 优先使用原路径。
4. 即使鼠标移动到不透明网页像素，也不能把这一序列切到 CEF。

保护措施：

- 表最多 64 条记录。
- 优先清理失效弱路径。
- 达到上限时有界淘汰，防止缺少 Up 的合成输入造成无界增长。
- Tick 清理失效路径和主鼠标遗留路径。

### 7.2 Web 序列

WebView 使用两个位掩码：

- `CapturedMouseButtonMask`。
- `CapturedMouseDoubleClickMask`。

规则：

- 只接受 CEF 支持的左、中、右键。
- Down 发送给 CEF 后，通过 `FReply::CaptureMouse()` 捕获指针。
- 多按钮分别记录，不会因为释放一个按钮就提前释放全部 Capture。
- 最后一个按钮 Up 后才释放 Capture。
- 没有匹配 Down 的 Up 不发送给 CEF，避免重复或孤立 Up。
- CaptureLost/FocusLost 会取消 Drag，并为已按下按钮合成匹配 Up。

### 7.3 Foreign Capture

如果当前 Slate Capture 属于其他 UMG Widget、WebView 或 Drag 控件：

- 不调用 `ReleaseAllPointerCapture()`。
- 不拆除对方的 Drag、Mouse Lock 或高精度输入。
- 普通事件交回 Slate。
- 如果 UE 场景仍拥有某个按钮的 Down，只补齐场景对应的 Up，再让物理 Up 继续进入当前 Captor。

### 7.4 Native Capture 清理

如果插件消费了最终 Up，Slate 外层无法执行标准窗口捕获清理，则仅在：

- 当前为主鼠标用户；并且
- Slate 已没有任何按下按钮

时调用 `PlatformApplication->SetCapture(nullptr)`。

## 8. Resize、LoadURL 与生命周期

### 8.1 Resize

`SetViewSize()` 在尺寸真正变化时：

1. 在安全时机恢复 Web 命中状态。
2. Reset CPU/GPU Alpha 缓存。
3. 增加 CacheEpoch。
4. 更新 ViewSize、Brush 和纹理。
5. 通知 CEF Resize。

GPU 旧请求完成后会因 Epoch、SourceSize 或 SourceTexture 不匹配而被丢弃。

如果 Resize 发生时存在物理按钮，Visibility 恢复通过 `bHitTestAlphaResetPending` 延迟到序列结束，避免 Down 与 Up 分属不同对象。

### 8.2 LoadURL 与纹理重建

LoadURL、渲染路径切换、纹理重建都会清理 Alpha 状态，并先回到保守的 Web 可命中状态。新帧和新 Alpha 数据到达后再重新判断。

### 8.3 Close 与析构

Close 时：

- 先撤销 `SelfHitTestInvisible` 临时状态。
- 禁止新 Paint/Alpha 请求。
- Detach CEF Owner 并等待在途回调退出。
- 清空 CPU Alpha Mask、GPU Tile、Pending 请求和 Epoch 状态。
- 析构时从全局 WebView 弱引用注册表删除当前实例。

## 9. 2D 与 3D WidgetComponent 隔离

透明同步方案只面向 2D 全屏/屏幕空间 WebView。

显式启用 `bUse3DWidgetComponentMode` 时：

- 不执行 2D Alpha 路由。
- 不切换为 `SelfHitTestInvisible`。
- 不做最长 0.5 秒的准确 GPU Alpha 等待。
- 鼠标坐标和路径继续由 UE `FWidget3DHitTester` 处理。
- 2D/3D 模式切换如果遇到活动 Down、Capture 或 CEF Drag，会延迟到输入序列结束。

当前不支持 3D WidgetComponent 的透明像素继续穿透到后方 Actor；这是另一套世界空间射线命中问题。

## 10. 平台支持

输入路由层没有 Windows/Linux 平台分支，依赖 Slate 公共 API。

Alpha 查询后端：

| 渲染路径 | Alpha 来源 | 当前设计 |
|---|---|---|
| CPU Paint | CPU BGRA 帧第 4 字节 | 完整/Dirty Rect Alpha Mask |
| Windows D3D11 | Staging/Map RowPitch | 16×16 Tile |
| Windows D3D12 | Readback Submission | 16×16 Tile + Pending/Poll |
| Linux Vulkan | Host Visible/DMA-BUF 对应纹理数据 | 16×16 Tile，按实际 RowPitch |

UE5.1–5.8 使用到的 Slate Route、WidgetPath 和 Capture API 已做过源码签名核对。当前撤回后的代码已在 UE5.1 Win64 Development 完整编译通过；其他版本与 Linux 仍需分别打包运行验证。

## 11. 性能与内存

### 11.1 高频 Hover

缓存命中时主要开销为：

- WebView 弱引用快照与路径检查。
- 一个 16×16 Tile LRU 查询。
- 一个 Alpha 字节比较。
- 必要时一次标准 Slate Route。

缓存命中不会锁整张纹理，也不会执行整帧 GPU Readback。

### 11.2 GPU 缓存上限

每个 WebView：

- 32 个 Tile。
- 每 Tile 256 字节 Alpha。
- ValidMask、Key 和少量元数据。
- 最多一个 Pending Tile。

Alpha Tile 本体约 8 KiB/实例，整体为固定上限，不会随 MouseMove 数量增长。

### 11.3 CPU Mask

CPU Mask 与网页像素数量相关。BlockSize=1 时为约 1 字节/像素；尺寸缩小后 TArray 可能保留历史 Capacity，属于缓存容量保留，不是持续泄漏。Close 时会 `Empty()` 释放。

### 11.4 Visibility 更新

只有透明状态真正发生变化时才调用 SetVisibility；Unknown 保持旧状态，避免每帧反复重建 Hit Grid。

### 11.5 与消息通道的关系

该功能只修改输入命中、Alpha Cache 和 Slate Route，不进入 JS→UE 或 UE→JS 消息通道，不改变消息顺序、批处理或主线程派发预算。

## 12. 当前已知限制与验证状态

### 12.1 当前不透明 Web 交互仍需继续验证

当前实机结果：

- 透明区域已能让 Cube 正常收到 Enter、Leave 和 Click。
- 用户曾反馈不透明区域 Web 交互受影响。
- 针对永久 SViewport Capture 的第二次自动交接实验已经按要求全部撤回。

因此当前方案不能标记为正式完成，下一步需要通过日志同时确认：

```text
当前 Captor Leaf
当前 Visibility 是否为 SelfHitTestInvisible
Alpha 是否 Known
Alpha 数值
RouteTarget
PressedButtons
是否处于 High Precision/Raw Input
```

### 12.2 可命中的父容器

透明 WebView 的祖先链如果存在 `Visible` 且可命中的 Border、ScrollBox、RetainerBox 或自定义容器，WebView 退出 Hit Grid 后，Slate 叶节点可能停在父容器，而不是 `SViewport`。

用于纯布局的祖先应设置为 `SelfHitTestInvisible`。标准 UserWidget、CanvasPanel、Overlay 的常规布局通常满足，但必须实机检查最终 Slate 路径。

### 12.3 Alpha Unknown

如果 GPU Readback 持续超时或失败，Unknown 会保持上一次状态：

- 上一次为透明时，新出现的不透明内容可能暂时继续穿透。
- 上一次为不透明时，新出现的透明内容可能暂时继续由 Web 接收。

不能简单改成 Unknown=透明或 Unknown=不透明，否则会在另一侧产生确定性误投。

### 12.4 FPS 与 High Precision

隐藏光标、Raw Input、Mouse Lock 和永久 Viewport Capture 是一个完整的 FPS 输入状态。插件当前不会主动拆除该状态。

如果业务需要从 FPS 模式进入 Web 交互，应先由业务显式切换到可见光标的 `GameAndUI/UIOnly`，完成 Web 操作后再恢复 GameOnly/Raw Input。

### 12.5 Touch 与 Pixel Streaming

当前 InputPreProcessor 主动跳过 Touch。单个 Widget 的 Visibility 又是全局状态，无法同时表达多个触点位于不同 Alpha 像素。

- Pixel Streaming 使用 Mouse* 且单控制者时，可走本地鼠标路径。
- Pixel Streaming Touch*、移动端多触点、多控制者透明穿透目前不在保证范围。

### 12.6 重叠 WebView

不同 LayerId 可明确排序；同 LayerId 使用稳定 PaintSerial 作为回退。Retainer、独立 Invalidation Root 或运行时同层 ZOrder 重排仍需专门测试。

### 12.7 透明刚变不透明的同帧首击

准确 Down 可以恢复 Web 路径，但如果此前没有发生一次 Move，CEF 可能先收到 Down、后收到下一次 MouseEnter/Hover。Click 所有权可以正确，但 Hover 视觉状态可能晚一帧。

## 13. 已撤回的第二次捕获交接方案

第二次实验尝试在游戏 `SViewport` 保留永久 Capture 时，自动把空闲 Capture 交接给不透明 Web：

1. 忽略 Capture 查找自然命中的 Web 路径。
2. 判断 Captor 必须是游戏 `SViewport`。
3. 确认无其他按钮和 Drag。
4. 调用 `ReleaseMouseCapture + ReleaseMouseLock`。
5. 将 Move/Down/Wheel 路由给 Web。

该实验已从当前代码完全撤回，原因包括：

- `FSceneViewport` 还维护私有的隐藏光标状态，外部只释放 Slate Capture 会形成半释放状态。
- FPS HUD 的不透明像素可能在无点击时抢走镜头输入。
- UE5.8 与 UE5.1–5.7 的 Down/DoubleClick `PressedButtons` 内容不同。
- 非主 Cursor Pointer 使用 `ProcessExternalReply` 存在 PointerIndex 语义边界。
- Slate Capture、Native Capture、Raw Input、Mouse Lock 和 SceneViewport 内部状态必须整体转移，局部处理风险较高。

当前恢复为保守规则：

> 已存在 Capture 时不自动改变所有者，由当前 Captor 完成当前输入序列。

## 14. 推荐的后续完善方向

优先建议显式输入模式，而不是插件静默抢 Capture：

1. 增加 Blueprint/C++ 的“进入 Web 交互模式”。
2. 业务切换为可见光标和 `GameAndUI/UIOnly`。
3. 确认退出 High Precision、Raw Input 和 Mouse Lock。
4. 不透明 Web 正常接收 Hover/Click/Drag。
5. 用户退出 Web 交互时恢复原 GameOnly 和 Viewport Capture 配置。

如果仍需要自动交接，建议增加独立配置项，并只允许：

- 主鼠标用户。
- CursorPointerIndex。
- 无其他按键。
- 无 Drag。
- Captor 明确为游戏 SViewport。
- 非 High Precision。
- Alpha 准确判定为不透明。

## 15. 回归测试矩阵

### 15.1 基础事件

- 不透明区：Hover、Left/Right/Middle Down/Up、DoubleClick、Wheel。
- 透明区：Actor Enter、Leave、Click、Release。
- 页面动态 Alpha：透明↔不透明。
- 鼠标静止时页面 Alpha 改变。

### 15.2 所有权与拖拽

- Web Down → 拖到透明区 → Up，全部只发给 CEF。
- 透明区 Down → 拖到不透明区 → Up，全部只发给 Viewport。
- L/R/M 多按钮交错按下与释放。
- CaptureLost、FocusLost、Alt+Tab。
- CEF Drag 开始、移出和取消。

### 15.3 生命周期

- Resize 中无按键。
- Down 后 Resize，再 Move/Up。
- LoadURL、刷新、纹理重建。
- Widget 创建/销毁 1000 次。
- 多 WebView 重叠与动态 ZOrder。
- CloseBrowser 时存在 Pending Alpha Tile。

### 15.4 平台

- CPU Rendering。
- Windows D3D11。
- Windows D3D12。
- Linux Vulkan x86_64。
- Linux Vulkan ARM64。
- UE5.1–5.8 分版本编译与运行。
- Pixel Streaming Mouse* 与 Touch* 分开记录结果。

## 16. 主要代码位置

> 本节记录的是已撤回实验的历史代码结构，不代表当前工作区仍存在这些函数。行号基于撤回前快照。

| 内容 | 文件/位置 |
|---|---|
| WebView 注册表与 PaintSerial | `SWebNativeBrowser.cpp`，全局状态及 `OnPaint()` |
| InputPreProcessor | `SWebNativeBrowser.cpp`，`FWebNativeBrowserInputPreProcessor` |
| 路由判定 | `TryGetPointerOverridePath()` |
| Viewport 序列所有权 | `ViewportPointerRoutes` |
| 透明状态发布 | `Publish2DMousePassThrough()` |
| Tick 稳定同步 | `SWebNativeBrowser::Tick()` |
| CPU Alpha | `StoreHitTestAlpha()` |
| GPU Alpha 缓存 | `ReadAcceleratedHitTestAlpha()`、`ConsumeCompletedGpuAlphaTile()` |
| Resize/Cache Epoch | `SetViewSize()`、`ResetHitTestAlphaCache()` |
| RHI Tile Readback | `WebNativeBrowserRHIHelper.h/.cpp` |
| Web 鼠标捕获 | `OnMouseButtonDown/Up/DoubleClick/Move()` |
| 3D 模式隔离 | `SetUse3DWidgetComponentMode()`、`TryGetMouseTransparency()` |

## 17. 当前结论

这次实验已经证明：要让全屏透明 Web 的透明区域真正同步到 UE 场景，核心不是“把事件函数再调用一次”，而是让 Slate 的真实命中路径、Visibility、Synthetic Move、Capture 和 Down/Up 所有权保持一致。

当前自动同步方案已撤回，不能作为正式功能对外承诺。保留的 `OnMouseTransparencyChanged(bool bIsTransparent)` 是纯观察型蓝图事件：

- `true`：2D 模式下，光标位于 WebView 内，并且当前 Alpha 查询确认该像素透明。
- `false`：光标在外、3D 模式、透明检测关闭、渲染暂停，或当前像素已确认不透明。
- Alpha 暂不可读时不广播，保留上一次已确认状态。
- 只在布尔状态变化时广播；鼠标按下或拖拽期间冻结，抬起后的第一个空闲 Tick 再收敛。
- 回调只提供业务判断依据，不会自动改变 Slate/CEF 的任何输入状态。

如后续重新研究自动透传，应在独立功能分支中完成，并首先明确 UI 输入模式、Viewport Capture 策略、UMG 父级命中规则以及 Alpha Unknown 策略。
