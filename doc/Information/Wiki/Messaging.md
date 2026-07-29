# JS ↔ UE 消息通信

WebNativeBrowser 使用 `FunctionName + MessageBody` 形式在网页与 UE 之间交换业务消息。

## JS → UE

网页调用：

```javascript
WebNative.send("FunctionName", messageBody);
```

`messageBody` 可以是：

```javascript
WebNative.send("OnText", "hello");
WebNative.send("OnNumber", 42);
WebNative.send("OnBoolean", true);
WebNative.send("OnObject", { id: 1001, name: "设备 A" });
WebNative.send("OnEmpty", null);
```

UE 端统一收到字符串：

| JS 输入 | UE 收到的 MessageBody |
| --- | --- |
| 对象 | JSON 字符串 |
| 字符串 | 原始字符串 |
| 数字 | 数字对应的字符串 |
| 布尔值 | `true` 或 `false` 字符串 |
| `null` / `undefined` | 空字符串 |

对象由插件在网页端转换为 JSON 字符串。业务层不需要提前 `JSON.stringify()`，但传入已经序列化的字符串也兼容。

## UE → JS

UE 调用 `SendMessageToJS`，传入 `FunctionName` 和字符串类型的 `MessageBody`。

网页订阅：

```javascript
function onPlayerState(messageBody) {
  const state = JSON.parse(messageBody);
  console.log(state.hp);
}

WebNative.on("PlayerState", onPlayerState);

// 不再需要时解除订阅
WebNative.off("PlayerState", onPlayerState);
```

JS 回调始终收到原始字符串。插件不会自动调用 `JSON.parse()`，因为纯文本、数字文本和 JSON 都是合法业务消息。

## 推荐消息规范

### 命名

使用稳定、可读的业务名称：

```text
Auth.Login.Request
Auth.Login.Result
Scene.Device.Select
Scene.Device.State
UI.Notification.Show
```

产品保留事件建议使用 `webNative` 前缀。用户业务不要使用此前缀，以避免未来版本冲突。

### 消息体

推荐使用有版本号的对象：

```javascript
WebNative.send("Scene.Device.Select", {
  version: 1,
  requestId: crypto.randomUUID(),
  deviceId: "pump-001"
});
```

UE 回复：

```json
{
  "version": 1,
  "requestId": "与请求一致",
  "ok": true,
  "data": {
    "status": "running"
  }
}
```

### 请求与响应

- 使用 `requestId` 关联异步结果。
- 不要只依赖到达时间判断某条回复属于哪个请求。
- 需要幂等的操作加入业务操作 ID。
- 高频状态优先发送变化量，避免重复发送完整大对象。

## 顺序与线程

- 同一路径中按调用顺序投递消息。
- UE 的 UObject 和场景操作应在 UE 游戏线程中完成。
- 收到消息后不要在回调中执行长时间阻塞任务；可拆分业务处理，再将最终结果发送给网页。
- 业务层不要同时从多个异步源修改同一状态而不做版本控制。

## 单条消息大小

| 方向 | 公开支持上限 |
| --- | ---: |
| JS → UE | 4 MiB |
| UE → JS | 2 MiB |

按最终 UTF-8 字节数计算，不是字符数。中文和 emoji 通常占多个字节。

超出支持范围的文件、图片或大型数据集建议使用：

- 文件；
- HTTP/本地服务；
- 业务层分片，并包含 `sequence`、`total`、`requestId` 和校验值。

插件不会把一条过大的业务消息静默截断为“看似成功”的短消息。应用仍应在发送前检查大小，并为失败提供用户提示。

## 错误处理建议

```javascript
function sendChecked(functionName, value) {
  const body = typeof value === "object" && value !== null
    ? JSON.stringify(value)
    : String(value ?? "");

  const bytes = new TextEncoder().encode(body).byteLength;
  if (bytes > 4 * 1024 * 1024) {
    throw new Error("JS → UE 消息超过 4 MiB 支持范围");
  }

  WebNative.send(functionName, value);
}
```

## 调试清单

- 确认 `window.WebNative` 已经可用。
- 确认 FunctionName 大小写完全一致。
- 确认事件没有被重复注册。
- 确认 JSON 只在业务明确为 JSON 时解析。
- 查看 UTF-8 实际字节数，而不是 JS 字符串长度。
- 对请求加入 `requestId`，在两端日志中关联。
- 高频调试时避免每条消息都更新 DOM 或打印完整大对象。

