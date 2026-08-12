# WebNativeBrowser 透明区域自动同步 UE 场景技术方案

> 文档性质：内部研发记录，不作为对外公开的实现文档。
> 代码基线：`UE51_WebNative/Plugins/WebNativeBrowser` 当前工作区。
> 当前状态：正式实现方案。采用「透明像素场景 Primitive 事件桥」（Transparent Scene Primitive Event Bridge）：单实例显式开启、默认关闭，只桥接场景 `Actor/UPrimitiveComponent` 的四类事件，不修改 Visibility、不进入消息通道、不改 RHI/CEF/Helper。

## 1. 需求目标

当 WebNativeBrowser 作为全屏 2D UMG/Slate 浏览器覆盖在 UE 场景上方时，希望根据当前鼠标所在网页像素的 Alpha 自动决定输入目标：

- 网页像素不透明：事件属于 Web/CEF，网页按钮、输入框、滚动和拖拽正常工作，完整输入序列不被事件桥接管。
- 网页像素透明：场景 Actor 能收到鼠标进入（`BeginCursorOver`）、离开（`EndCursorOver`）、点击（`OnClicked`）、释放（`OnReleased`）四类事件。
- Web 仍然正常绘制，透明穿透不能隐藏浏览器画面。
- 一次 Down/Move/Up 序列只能有一个所有者，不能在 Web 与 UE 场景之间中途切换。
- 默认关闭；关闭时与 UE 原生 UMG 行为完全一致（UMG 阻挡射线，事件不透传到场景）。
- 不影响消息通道、CEF 帧提交和其他 WebNativeBrowser 功能。

## 2. 为什么普通 Visibility 翻转或直接调用 Viewport 不够

### 2.1 事件桥 vs 历史 Visibility 翻转方案（已否决）

早期的实现尝试过「按光标处 Alpha 每帧动态切换 WebView 的 Visibility」：透明像素切 `EVisibility::SelfHitTestInvisible`、不透明像素切 `EVisibility::Visible`，让 Slate 命中叶节点在 WebView 与 SViewport 之间切换。

该方案被明确否决，原因：

1. **破坏 HTML Slider / 拖拽**：动态翻转 Visibility 会改变 Slate 命中路径，不透明 Web 控件无法可靠获得完整输入序列。
2. **乒乓**：关闭桥（`false`）时 WebView 恢复 `Visible`，但命中路径在 WebView 与父容器/SViewport 之间来回抖动，Cube 内部疯狂打印进入/离开。
3. **不透明区域不可靠**：Unknown Alpha 期间的状态翻转会引入确定性误投。

最终原则（用户确认）：

> 关闭时什么都不改，保持原始状态——原来 UE 的 UMG 就直接把事件吃掉，根本不需要透传到 UE 场景，UMG 阻挡射线。

因此事件桥**从不修改 Visibility**，WebView 始终保持在 Slate 命中路径中。桥只做两件事：把四类 Primitive 事件从引擎标准分发路径「补齐」到场景，并在桥激活期间独占 PlayerController 的原生 Primitive 派发，避免重复派发。

### 2.2 直接调用 SViewport 事件函数也不完整

`APlayerController` 的鼠标悬浮处理会检查游戏 Viewport 是否是光标下的直接 Widget，并维护当前可点击的 Primitive；启用 `bEnableMouseOverEvents` 时 Actor Click 还会使用这个已维护的 Primitive。

仅执行以下操作是不完整的：

- 直接调用 `SViewport::OnMouseMove`。
- 直接调用 `SViewport::OnMouseButtonDown`。
- 在 WebView 内部手动调用场景输入函数。

这些调用可以让部分 `InputKey` 到达 Viewport，但不会完整更新 SlateUser 的 `WidgetsUnderPointer`、Enter/Leave、Focus、Capture 和 `FReply` 状态，典型表现就是：点击时偶尔出现 Actor Enter/Leave、Actor Click 不触发、Hover 状态下一帧又被 WebView 覆盖。

### 2.3 事件桥为什么不依赖 Slate 命中路径

事件桥绕过 Slate 命中问题：它不要求 WebView 退出命中网格，而是在 **已确认透明的像素处** 自己执行一次场景射线（`PlayerController::GetHitResultAtScreenPosition`），得到命中的 `UPrimitiveComponent`，再调用引擎标准的事件分发函数：

- `UPrimitiveComponent::DispatchMouseOverEvents(Previous, New)` → Begin/End Cursor Over。
- `UPrimitiveComponent::DispatchOnClicked(Button)` → OnClicked。
- `UPrimitiveComponent::DispatchOnReleased(Button)` → OnReleased。

这样 Actor/Blueprint 收到的就是与原生完全一致的事件类型与参数，且不依赖 Slate 的真实命中叶节点。

## 3. 总体架构

```mermaid
flowchart TD
    A[CEF 新帧或 Dirty Rect] --> B{渲染路径}
    B -->|CPU Paint| C[更新 CPU Alpha Mask]
    B -->|GPU Accelerated| D[失效对应 GPU Alpha Tile]
    C --> E[ReadAcceleratedHitTestAlpha 三态查询]
    D --> E
    E -->|确认透明| F[场景射线 TryTraceScenePrimitive]
    E -->|确认不透明| G[Transition nullptr 结束悬停]
    E -->|Unknown| H[粘滞保持上一状态]
    F --> I[TransitionTransparentScenePrimitiveHover]
    I --> J[Dispatch 四类事件到场景]
    G --> J
    K[TryActivateTransparentScenePrimitiveEventBridge] --> L[暂存并关闭 PC 原生标志]
    L --> M[桥独占 Primitive 派发]
    N[InputPreProcessor Tick] --> O[FlushDeferred 延迟恢复 PC 标志]
    O --> P[RestoreTransparentScenePrimitivePlayerFlags]
```

方案主要由四部分组成：

1. Alpha 数据源与 Tile/LRU 缓存（与既有鼠标透明穿透共用，事件桥只读）。
2. 事件桥激活 gate 链与 PlayerController 标志租约。
3. 悬停三态判定（透明/不透明/未知 → 粘滞）与点击期间悬停冻结。
4. Down/Up 的 Clicked/Released 配对与补发。

## 4. Alpha 数据来源

事件桥复用既有的鼠标透明穿透 Alpha 机制，只读不写。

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

CPU Alpha Mask 的内存量为 `ceil(Width/BlockSize) × ceil(Height/BlockSize)` 字节；1920×1080、BlockSize=1 时约 2 MiB，不包含浏览器原始帧缓冲。

### 4.3 GPU 加速路径

GPU 路径不能每次 MouseMove 读取整张纹理，采用稀疏 Tile 缓存：

- Tile 尺寸 16×16，每 Tile 保留 256 个独立 Alpha，仍支持精确单像素判断。
- 每个 WebView 最多缓存 32 个 Tile，LRU 依据 `LastUseSerial` 淘汰。
- 同一 WebView 同时只允许一个 Pending Alpha 请求，避免鼠标高速移动时无限排队。
- Windows 非阻塞 Readback 请求限制约 240 次/秒。
- Click/DoubleClick 等准确事件共享最长 0.5 秒截止时间。

缓存键为 `CacheEpoch + SourceSize + TileOrigin`；完成结果还校验 RequestId、SourceTexture、SourceSize、CacheEpoch、Tile Origin 与 ValidSize。Resize、纹理替换或 A→B→A 尺寸变化后，旧 Readback 结果不会混入新画面。

### 4.4 Dirty Rect 失效

`InvalidateAcceleratedHitTestAlpha()` 根据 Dirty Rect：删除完全无效的 Tile；对部分覆盖 Tile 清除对应像素的 ValidMask；对正在读取的 Pending Tile 写入 InvalidMask。Pending 请求完成时，Dirty 期间变化过的像素不会被标记为有效，避免新旧帧混合结果。

### 4.5 三态查询策略

`ReadAcceleratedHitTestAlpha()` 的结果是三态：

- 已知透明。
- 已知不透明。
- Unknown（GPU 磁贴 miss，异步预取尚未填充）。

处理规则（事件桥的悬停判定基于此）：

- 确认不透明：结束场景悬停（派发 EndCursorOver）。
- 确认透明：继续场景射线。
- **Unknown：粘滞保持上一状态，不派发任何事件**。这是修复「Cube 内部快速移动乒乓」的关键——GPU 磁贴 miss 时保守地不结束悬停，避免 End/Begin 乒乓。

## 5. 事件桥激活与 PlayerController 标志租约

### 5.1 开启入口

UMG 属性 `Enable Transparent Scene Primitive Events`（默认关闭），运行时必须调用：

```cpp
WebBrowserWidget->SetTransparentScenePrimitiveEventsEnabled(true); // Blueprint 同名节点
```

建议在控件初始化时启用并保持到控件销毁，不要每帧反复切换。

### 5.2 激活 gate 链（TryActivateTransparentScenePrimitiveEventBridge）

同时满足以下条件才会真正接管：

```text
bEnableTransparentScenePrimitiveEvents
&& bEnableMouseTransparency
&& bAcceptsInput
&& !bUse3DWidgetComponentMode
&& !bSlateWidgetDestructing
&& !bBrowserClosing
&& !ShouldDropPaintCallbacks
&& !IsEngineExitRequested
&& IsValid(PlayerController) && PlayerController->IsLocalController()
&& World && !World->bIsTearingDown
```

此外还需要：

- 距启用至少经过 1 帧（`GFrameCounter > TransparentScenePrimitiveActivationFrame`），给 PlayerController 一个机会退休旧的 `CurrentClickablePrimitive`。
- 当前没有物理鼠标按键按下（`GetPressedMouseButtons().Num() == 0`）。
- 当前没有输入序列（`!IsInputSequenceActive()`）——绝不中途接管已开始的 Down/Move/Up。
- 进程内没有其他 WebView 持有桥（全局单实例 `GTransparentScenePrimitiveBridgeOwner`）；误开第二个实例时等待并输出警告。

### 5.3 标志租约

桥激活期间：

- 保存 `PlayerController->bEnableMouseOverEvents / bEnableClickEvents` 原值（`bSavedEnableMouseOverEvents / bSavedEnableClickEvents`）。
- 将这两个标志置为 `false`，使引擎原生 `TickPlayerInput` 不再派发重复的 Primitive/HUD 事件（`PlayerController.cpp` 中这两标志同时门控悬停与点击派发）。
- 每帧在已持有租约时重申置 false，防止业务代码误改。
- 全局 `GTransparentScenePrimitiveBridgeOwner` 记录唯一 owner；`bOwnsTransparentScenePrimitivePlayerFlags` 表示本实例持有租约。

**注意**：普通 `PlayerInput` / `Enhanced Input` 不会被关闭——它们仍通过 SViewport 正常运行，只关闭 PlayerController 的原生 Primitive/HUD 重复派发。桥启用期间业务代码不要直接修改这两个 PlayerController 标志。

### 5.4 延迟恢复（RestoreTransparentScenePrimitivePlayerFlags）

以下情况会**延迟恢复**标志（设 `GTransparentScenePrimitiveBridgeDrainOwner`，由每帧的 InputPreProcessor `FlushDeferredTransparentScenePrimitivePlayerFlags` 排空）：

```text
bSlateWidgetDestructing
|| IsEngineExitRequested()
|| TransparentScenePrimitiveViewportRouteDepth > 0
|| bPhysicalButtonStillDown（物理按键仍按住）
|| TransparentSceneViewportRoutes.Num() > 0
```

否则立即恢复 `bSavedEnableMouseOverEvents / bSavedEnableClickEvents`，并清空租约与全局 owner。

原因：当 disable/close 是从 Clicked 回调发起时，Slate 已注册物理 Down 但 SViewport 尚未处理，必须等到匹配 ButtonUp 后再恢复，防止原生补发一个重复 Clicked/Released 对。

## 6. 悬停同步（三态粘滞）

### 6.1 每帧/移动评估

`UpdateTransparentScenePrimitiveHover(MyGeometry, ScreenPosition, bTransparencyAlreadyConfirmed)`：

1. 前置 gate：不可派发、无 PlayerController、光标不在 Widget 内、或有覆盖 UMG Widget 在光标处 → `TransitionTransparentScenePrimitiveHover(nullptr)`。
2. 非穿透路径（bTransparencyAlreadyConfirmed=false，Tick/普通 Move）走三态：
   - `ReadAcceleratedHitTestAlpha` 成功且 Alpha > 阈值 → 确认不透明 → 结束悬停并 return。
   - 读取 miss（Unknown）：`bHitTestAlphaUsesGpu` 或 CPU mask 为空 → **粘滞 return**（保持上一状态）；CPU mask 有值且不透明 → 结束悬停；CPU mask 透明 → 继续 trace。
3. `TryTraceScenePrimitive(ScreenPosition, NewComponent)` 场景射线。
4. `TransitionTransparentScenePrimitiveHover(NewComponent)`。

穿透路径（`ShouldMouseEventPassThrough` 为 true 的 OnMouseMove）已确认透明，跳过 alpha 检查直接 trace。

### 6.2 场景射线

`TryTraceScenePrimitive`：

1. 校验 PlayerController / LocalPlayer / Viewport 有效。
2. 将屏幕坐标转换为视口物理像素（非均匀缩放，兼容 PIE 缩放与非 1:1 渲染分辨率）。
3. `PlayerController->GetHitResultAtScreenPosition(ViewportPosition, CurrentClickTraceChannel, true, HitResult)`。
4. 返回 `HitResult.Component`。

场景模型的碰撞必须阻挡 PlayerController 当前使用的 Click Trace Channel（通常为 Visibility）。

### 6.3 状态切换与派发

`TransitionTransparentScenePrimitiveHover(NewComponent)`：

- 与当前 `HoveredTransparentScenePrimitive` 相同 → 直接 return（无事件）。
- 先更新内部状态再派发，保证蓝图回调中即使关闭控件也不重入错序。
- `DispatchTransparentScenePrimitiveHover(Previous, New)` 调用 `UPrimitiveComponent::DispatchMouseOverEvents`（Begin/End Cursor Over），并在派发期间设置 `TransparentScenePrimitiveDispatchDepth` 防重入。

### 6.4 点击期间悬停冻结（关键修复）

**症状**（历史缺陷）：桥激活时点击场景 Cube，日志为「模型点击 → 模型离开 → 模型进来」。

**根因**：点击透明像素时，Down 被转发给 `SViewport::OnMouseButtonDown`，引擎 `AcquireFocusAndCapture()` 把鼠标捕获从 WebView 移走，**同一帧** Slate 给 WebView 合成一个 `OnMouseLeave`。旧代码只看 `CapturedMouseButtonMask == 0`（点击走转发分支，WebView 从未捕获，恒为 0），于是误派发 EndCursorOver（离开）；Up 后恢复评估又派发 BeginCursorOver（进来）。

**修复**：`OnMouseLeave` 增加 `!IsInputSequenceActive()` 保护——只要还存在按下中的透明 Primitive / 物理 viewport route，就把该 Leave 视为合成假离开，保持悬停粘滞：

```cpp
if (bEnableTransparentScenePrimitiveEvents
    && CapturedMouseButtonMask == 0
    && !IsInputSequenceActive())
{
    TransitionTransparentScenePrimitiveHover(nullptr);
}
```

**结果**：点击 Cube 只触发 Clicked + Released，不再伴随离开/进来；真实的鼠标移出仍会正常派发（此时输入序列已结束）。

## 7. 点击/释放配对与补发

### 7.1 路由注册（物理 SViewport 路由）

透明像素 Down 时，`AddTransparentSceneViewportRoute` 以 `FScenePrimitivePointerKey{UserIndex, PointerIndex, Button}` 注册该按钮的物理 SViewport 路由，并 `Begin/EndTransparentScenePrimitiveViewportRoute` 维护路由深度。这样即使蓝图回调中关闭/移除 WebView，匹配的物理 Up 仍能到达同一 SViewport。

### 7.2 Down（HandleTransparentScenePrimitiveButtonDown）

1. 校验：非触摸、可派发、PlayerController 有效、`ClickEventKeys` 包含该按钮（或 `EKeys::AnyKey`）。
2. `RemoveAndCopyValue` 处理陈旧按下（Viewport 捕获可能吞掉物理 Up）：先补发上一次的 Released，再继续。
3. `UpdateTransparentScenePrimitiveHover(..., true)` 同步刷新悬停。
4. 将命中的 `ClickedComponent` 存入 `PressedTransparentScenePrimitives`（TMap，键为指针键，值为组件弱引用）。
5. `DispatchTransparentScenePrimitiveClicked` → `DispatchOnClicked`。
6. 随后转发 `SceneViewport->OnMouseButtonDown`（UE 原生点击 gate 因桥租约置 false 被抑制）。

路由表上限 64 条，防止缺少 Up 的合成输入造成无界增长。

### 7.3 Up（HandleTransparentScenePrimitiveButtonUp）

1. 从 `PressedTransparentScenePrimitives` `RemoveAndCopyValue` 取回按下时的组件。
2. 先移除 owner 再广播，使重入 disable/close 幂等。
3. `DispatchTransparentScenePrimitiveReleased` → `DispatchOnReleased`。

### 7.4 Tick 补发（ReleaseCompletedTransparentScenePrimitiveButtons）

若 Slate 已注册的物理 Up 被 SViewport 捕获消耗、WebView 未收到 OnMouseButtonUp，则由每帧 `FlushDeferredTransparentScenePrimitivePlayerFlags`（InputPreProcessor 驱动）调用 `ReleaseCompletedTransparentScenePrimitiveButtons`：对比 `FSlateApplication::GetPressedMouseButtons()`，对已无按下但仍在 `PressedTransparentScenePrimitives` 中的按钮补发 Released。全部状态先更新再进入回调，保证循环内移除 owner 安全。

### 7.5 输入序列完整性

`IsInputSequenceActive()`：

```text
CapturedMouseButtonMask != 0
|| PressedTransparentScenePrimitives.Num() != 0
|| TransparentSceneViewportRoutes.Num() != 0
|| HasMouseCapture()
|| CEF 拖拽中（Impl->IsDragging）
```

透明 Alpha 只能决定一个新输入序列的所有者，不能改变已开始的序列。

## 8. 2D 与 3D WidgetComponent 隔离

事件桥只面向 2D 全屏/屏幕空间 WebView：

- 显式启用 `bUse3DWidgetComponentMode` 时桥无法激活（见 gate 链）。
- 2D/3D 模式切换若遇到活动 Down、Capture 或 CEF Drag，会延迟到输入序列结束（`ApplyPending3DWidgetComponentMode`）。
- 当前不支持 3D WidgetComponent 的透明像素继续穿透到后方 Actor；这是另一套世界空间射线命中问题。

## 9. 平台支持

事件桥本身没有 Windows/Linux 平台分支，场景射线与事件分发全部走 UE 公共 API（PlayerController、UPrimitiveComponent）。

Alpha 查询后端（既有鼠标透明穿透，与平台相关）：

| 渲染路径 | Alpha 来源 | 设计 |
|---|---|---|
| CPU Paint | CPU BGRA 帧第 4 字节 | 完整/Dirty Rect Alpha Mask |
| Windows D3D11 | Staging/Map RowPitch | 16×16 Tile |
| Windows D3D12 | Readback Submission | 16×16 Tile + Pending/Poll |
| Linux Vulkan | Host Visible/DMA-BUF 对应纹理数据 | 16×16 Tile，按实际 RowPitch |

当前代码已在 UE5.1 Win64 Development 完整编译通过；UE5.1–5.8 使用的 Slate/PlayerController API 已做过源码签名核对，其他版本与 Linux 仍需分别打包运行验证。

## 10. 性能与内存

- 悬停评估：一次三态 Alpha 查询（Tile LRU 命中为 16×16 磁贴比较）+ 命中透明时一次场景射线；缓存命中不锁整张纹理，不执行整帧 GPU Readback。
- GPU Tile 缓存固定上限：每 WebView 32 Tile × 256 字节 ≈ 8 KiB，不随 MouseMove 数量增长。
- CPU Mask：BlockSize=1 时约 1 字节/像素；Close 时 `Empty()` 释放。
- 事件桥关闭时无场景射线与事件桥开销（gate 链首项短路）。
- 该功能只涉及输入命中、Alpha 查询与场景事件分发，不进入 JS→UE 或 UE→JS 消息通道，不改变消息顺序、批处理或主线程派发预算。

## 11. 使用契约与已知限制

### 11.1 使用要求

- Widget 必须设置有效的本地 `Owning Player`，并保持 `Enable Mouse Transparency` 开启。
- `Click Event Keys` 必须包含所需鼠标键（默认包含左键）。
- 场景模型碰撞必须阻挡 PlayerController 当前的 Click Trace Channel（通常为 Visibility）。
- 一个进程同时只允许一个 WebView 持有事件桥；误开第二个实例会等待并输出警告。
- 将 WebUI 或父级设为 `Hidden`/`Collapsed`、或切出 WidgetSwitcher 前，建议先调用 `SetTransparentScenePrimitiveEventsEnabled(false)`；重新显示后再启用。

### 11.2 边界

- 只桥接场景 `Actor/UPrimitiveComponent` 的 Begin/End Cursor Over、Clicked、Released，不负责 Web 下方 UMG 的命中。
- 不扩展到 3D WidgetComponent、触摸、多控制者或 Pixel Streaming 触摸输入。
- 桥启用期间 PlayerController 原生 HUD HitBox 鼠标事件不会派发（两标志被置 false）；普通 PlayerInput/Enhanced Input 不受影响。
- Alpha Unknown 时悬停粘滞：上一次透明时新出现的不透明内容可能暂时继续穿透，反之亦然；不能简单改成 Unknown=透明或不透明，否则会在另一侧产生确定性误投。
- 透明 WebView 的祖先链若存在 `Visible` 且可命中的 Border/ScrollBox/RetainerBox，不影响事件桥（桥不依赖 Slate 命中叶节点），但会继续影响既有鼠标透明穿透的命中判断，纯布局祖先建议设 `SelfHitTestInvisible`。
- 隐藏光标、Raw Input、Mouse Lock 和永久 Viewport Capture 是完整的 FPS 输入状态；插件不会主动拆除，从 FPS 模式进入 Web 交互应由业务显式切换输入模式。

## 12. 回归测试矩阵

### 12.1 基础事件

- 不透明区：Hover、Left/Right/Middle Down/Up、DoubleClick、Wheel（HTML Slider 拖拽完整序列）。
- 透明区：Actor Enter、Leave、Click、Release。
- 页面动态 Alpha：透明↔不透明。
- 鼠标静止时页面 Alpha 改变。

### 12.2 事件桥专项

- 关闭（默认）：场景不收到任何事件，UMG 阻挡射线，与原生行为一致。
- 开启：透明区 Cube Enter/Leave/Click/Release 全部正常。
- Cube 内部快速移动：不触发 End/Begin 乒乓（三态粘滞）。
- 点击 Cube：只触发 Clicked+Released，不触发离开/进来（点击期间悬停冻结）。
- 点击后拖动移出 Cube：鼠标真实离开时正常派发 EndCursorOver。
- Clicked 回调中同步关闭桥/移除 Widget：不重入错序，Released 不丢、不重复。
- 多按钮（L/R/M）交错按下与释放。
- 第二个 WebView 误开事件桥：等待并输出警告。
- 停用/销毁：PC 标志恢复原值；物理按键仍按住时延迟到抬键后恢复。

### 12.3 生命周期

- Down 后 Resize，再 Move/Up。
- LoadURL、刷新、纹理重建。
- Widget 创建/销毁 1000 次。
- 多 WebView 重叠与动态 ZOrder（仅单实例持有事件桥）。
- CloseBrowser 时存在 Pending Alpha Tile。
- Hide/WidgetSwitcher 切换前先关闭事件桥。

### 12.4 平台

- CPU Rendering。
- Windows D3D11 / D3D12。
- Linux Vulkan x86_64 / ARM64。
- UE5.1–5.8 分版本编译与运行。
- Pixel Streaming Mouse* 与 Touch* 分开记录结果（事件桥不扩展 Touch*）。

## 13. 主要代码位置

| 内容 | 文件/位置 |
|---|---|
| 事件桥开启 API | `WebNativeBrowserWidget.cpp` `SetTransparentScenePrimitiveEventsEnabled()` |
| 激活 gate 链与租约获取 | `SWebNativeBrowser.cpp` `TryActivateTransparentScenePrimitiveEventBridge()` |
| 可派发前置校验 | `SWebNativeBrowser.cpp` `CanDispatchTransparentScenePrimitiveEvents()` |
| 标志恢复/延迟恢复 | `SWebNativeBrowser.cpp` `RestoreTransparentScenePrimitivePlayerFlags()`、`FlushDeferredTransparentScenePrimitivePlayerFlags()` |
| 悬停三态评估 | `SWebNativeBrowser.cpp` `UpdateTransparentScenePrimitiveHover()` |
| 场景射线 | `SWebNativeBrowser.cpp` `TryTraceScenePrimitive()` |
| 状态切换与事件派发 | `SWebNativeBrowser.cpp` `TransitionTransparentScenePrimitiveHover()`、`DispatchTransparentScenePrimitiveHover/Clicked/Released()` |
| 点击/释放配对 | `SWebNativeBrowser.cpp` `HandleTransparentScenePrimitiveButtonDown/Up()` |
| Tick 补发 | `SWebNativeBrowser.cpp` `ReleaseCompletedTransparentScenePrimitiveButtons()`、`ReleaseCompletedTransparentSceneViewportRoutes()` |
| 物理路由配对 | `SWebNativeBrowser.cpp` `AddTransparentSceneViewportRoute()`、`Begin/EndTransparentScenePrimitiveViewportRoute()` |
| 输入序列状态 | `SWebNativeBrowser.cpp` `IsInputSequenceActive()` |
| Slate 事件入口 | `SWebNativeBrowser.cpp` `OnMouseMove/OnMouseButtonDown/OnMouseButtonUp/OnMouseLeave/OnMouseButtonDoubleClick()` |
| 点击冻结 | `SWebNativeBrowser.cpp` `OnMouseLeave()`（`IsInputSequenceActive` 保护） |
| CPU Alpha | `SWebNativeBrowser.cpp` `StoreHitTestAlpha()` |
| GPU Alpha 缓存 | `SWebNativeBrowser.cpp` `ReadAcceleratedHitTestAlpha()`、`InvalidateAcceleratedHitTestAlpha()` |
| 坐标转换 | `SWebNativeBrowser.cpp` `GetBrowserPoint()` |
| 状态成员 | `SWebNativeBrowser.h`：`HoveredTransparentScenePrimitive`、`PressedTransparentScenePrimitives`、`TransparentSceneViewportRoutes`、`bOwnsTransparentScenePrimitivePlayerFlags`、`bSavedEnableMouseOverEvents/bSavedEnableClickEvents` 等 |

## 14. 当前结论

本次实现证明：让全屏透明 Web 的透明区域同步到 UE 场景，不需要破坏 Slate 命中路径或 Visibility。通过「事件桥 + PlayerController 标志租约 + 三态 Alpha 粘滞」的组合：

- 透明区四类 Primitive 事件由桥通过引擎标准分发补齐到场景；
- 桥激活期间独占原生派发（PC 两标志暂存/恢复），不产生重复事件；
- 关闭时与原生 UMG 行为逐字节一致；
- 快速移动不乒乓（Unknown 粘滞）、点击不误触发进出（输入序列期间悬停冻结）。

当前已知的体验边界：Alpha Unknown 期间悬停粘滞存在短暂延迟；桥启用期间原生 HUD HitBox 事件不派发；Touch/多控制者/3D WidgetComponent 不在支持范围。后续如需扩展，应在独立功能分支中完成，并首先明确 UI 输入模式、Viewport Capture 策略与 Alpha Unknown 策略。
