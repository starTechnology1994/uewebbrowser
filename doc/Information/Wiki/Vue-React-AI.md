# Vue、React 与 AI UI 工作流

WebNativeBrowser 可以承载标准 Web 项目的构建结果。推荐把 Web 前端视为独立产品模块：前端负责界面和交互，UE 负责实时三维、场景对象与引擎业务。

## 推荐架构

```text
Vue / React UI
      ↕
window.WebNative
      ↕
Blueprint / C++
      ↕
UE 场景、对象、数据与系统能力
```

## 开发流程

### 1. 独立完成网页原型

使用 Vue、React 或普通 HTML 项目开发页面。先在桌面 Chromium 中验证：

- 布局；
- 表单；
- 路由；
- 图表；
- 视频；
- iframe；
- 响应式尺寸。

### 2. 设计消息契约

在接入 UE 前列出：

- JS 会发出哪些业务事件；
- UE 会返回哪些结果；
- 每条消息的数据结构；
- 错误格式；
- 版本号和 requestId。

不要让 UI 直接依赖任意蓝图内部名称。

### 3. 开发阶段加载前端服务器

开发期可加载 Vite 等工具提供的本地地址，以便快速迭代。正式发布时切换为：

- 随项目打包的静态页面；
- 企业内网地址；
- 正式 HTTPS 服务。

### 4. 接入 UE

网页通过：

```javascript
WebNative.send("Scene.Camera.Focus", {
  targetId: "device-008"
});
```

UE 完成场景操作后回复：

```text
FunctionName: Scene.Camera.Focus.Result
MessageBody: {"ok":true,"targetId":"device-008"}
```

### 5. 分别打包验证

前端构建成功不代表 UE 发布包一定正确。每个目标平台都要验证：

- 静态资源是否被包含；
- URL 和路径是否适用于发布环境；
- 字体、视频和大文件是否可访问；
- 跨域和证书策略；
- Development 与 Shipping 行为。

## 使用 AI 生成 UI 的正确方式

AI 很适合：

- 生成页面骨架和组件；
- 根据截图快速搭建原型；
- 生成 CSS 主题和响应式布局；
- 创建模拟数据、表格和图表；
- 补充 TypeScript 类型；
- 生成消息契约初稿。

AI 生成后必须人工检查：

- 第三方依赖许可证；
- 是否引用外网 CDN；
- XSS、HTML 注入和不安全 URL；
- Token、密钥或后台地址是否写入前端；
- 事件是否重复注册；
- 大量 DOM 更新和无效动画；
- 不同分辨率和 DPI；
- Linux 字体与中文输入；
- 离线部署能力。

## 推荐前端封装

```javascript
export const ueBridge = {
  send(name, body = "") {
    if (!window.WebNative) {
      console.warn("WebNative is not ready", name);
      return false;
    }
    window.WebNative.send(name, body);
    return true;
  },

  on(name, handler) {
    window.WebNative?.on(name, handler);
  },

  off(name, handler) {
    window.WebNative?.off(name, handler);
  }
};
```

组件卸载时解除监听：

```javascript
// Vue: onMounted 注册，onUnmounted 解除
// React: useEffect 注册，cleanup 解除
```

## 性能建议

- 不要每收到一条高频消息都直接更新 DOM。
- 合并状态后按动画帧或业务周期刷新界面。
- 大列表使用虚拟滚动。
- 图表只更新变化的数据系列。
- 图片和视频走资源 URL，不通过消息体传二进制。
- 页面隐藏时暂停非必要定时器和动画。
- 生产构建关闭无用开发日志和 Source Map 公开下载。

## 安全建议

- 只加载可信页面。
- 在线内容使用 HTTPS。
- 不在网页代码中保存长期密钥。
- UE 端把 JS 消息当作外部输入，校验 FunctionName、字段、范围和权限。
- 高风险命令加入业务确认和权限检查。
- 不因为页面运行在应用内部就绕过输入验证。

