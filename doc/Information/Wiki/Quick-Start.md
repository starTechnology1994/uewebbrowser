# 5 分钟快速开始

本页完成三件事：加载网页、从网页向 UE 发消息、从 UE 向网页回消息。

## 第一步：创建网页

新建 `hello.html`：

```html
<!doctype html>
<html lang="zh-CN">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width,initial-scale=1">
  <title>WebNativeBrowser Quick Start</title>
</head>
<body>
  <h1 id="title">Hello Unreal Engine</h1>
  <button id="send">发送到 UE</button>

  <script>
    document.getElementById("send").addEventListener("click", () => {
      WebNative.send("OnHello", {
        text: "来自网页的消息",
        time: new Date().toISOString()
      });
    });

    WebNative.on("HelloResult", (messageBody) => {
      const result = JSON.parse(messageBody);
      document.getElementById("title").textContent = result.text;
    });
  </script>
</body>
</html>
```

## 第二步：加载网页

1. 在 UMG 中加入CanvasPanel 并且拖拽 **WebNative Browser** 控件放置在下面,然后调整Slot撑满CanvelPanel容器。
2. 将页面放到项目可部署的网页资源位置,比如开发项目下随便一个位置,然后打开属性复制路径`hello.html`的路径。
3. 将 `InitialURL` 指向复制的`hello.html`页面路径。
4. 在关卡中创建运行 Widget，确认页面可以显示。

开发阶段也可以先加载本地开发服务器，例如 Vue/Vite 或 React 的开发地址；发布时建议使用构建后的静态资源或正式服务地址。

## 第三步：接收 JS 消息

在 WebNative Browser 控件的 Details 面板中绑定 `OnMessageReceived`。

收到两个参数：

- `FunctionName`：本例为 `OnHello`；
- `MessageBody`：本例为对象序列化后的 JSON 字符串。

蓝图中先判断 `FunctionName`，再按业务需要解析 `MessageBody`。

## 第四步：从 UE 回复

调用 `SendMessageToJS`：

```text
FunctionName: HelloResult
MessageBody: {"text":"UE 已经收到消息"}
```

网页的 `WebNative.on("HelloResult", ...)` 回调会收到原始字符串，并在明确是 JSON 时自行调用 `JSON.parse()`。

## 下一步

- 需要设计稳定的消息名称和数据结构：阅读 [消息通信](Messaging.md)。
- 使用 Vue/React：阅读 [Vue、React 与 AI UI 工作流](Vue-React-AI.md)。
- 计划打包：阅读 [兼容性与发布检查](Compatibility.md)。
