# WebNativeBrowser — Fab 上架资料（中文版）

> 状态：待审核

---

## 商品上架信息

### 标题

```
WebNativeBrowser — UE5 企业级 Web UI 与 Chromium 浏览器插件
```

### 短描述（≤ 200 字符）

```
面向 UE5.1–5.8 的企业级 Chromium 浏览器插件。JS↔UE 双向消息 <1ms，Web 拖拽/点击放置到 3D 场景，Vue/React 无缝接入，Windows/Linux/ARM64 全平台，17 个开箱即用演示页面，内置 JSON 蓝图函数库。完整 Wiki 文档 + 13 章中文教程。
```

### 详细描述（HTML格式，适用于Fab）

<p><strong>把任意网页变成 Unreal Engine 的原生界面。</strong></p>

<p>别再为复杂的表单、图表、数据大屏用 UMG 和 Slate 硬写了。直接在 UE 里跑 Vue、React、ECharts 或原生 HTML，与 3D 场景实时交互。Web 负责数据与业务 UI，UE 专注实时三维渲染。</p>

<hr>

<h4>国产化全面适配</h4>

<p>我们为信创环境做了大量专项适配，是国内 UE 项目中<strong>唯一经过全面国产化验证的 Web UI 插件</strong>：</p>

<ul>
<li><strong>国产 CPU</strong>：飞腾、鲲鹏、龙芯等 ARM64 架构全面支持</li>
<li><strong>国产 GPU</strong>：砺算、摩尔线程等国产显卡已完成专项适配</li>
<li><strong>国产操作系统</strong>：麒麟 V10、统信 UOS Server 20 等实测兼容</li>
<li><strong>中文输入</strong>：Linux 环境下完整的拼音输入、候选词、中英切换支持</li>
</ul>

<hr>

<h4>为什么选择 WebNativeBrowser</h4>

<p>大多数 UE 团队都会遇到同样的困境：内置的 Web Browser 控件在 Demo 阶段能打开网页，但到了生产环境就各种问题——性能不足、跨平台支持差、输入处理异常、无法交付到 Linux 或 ARM64。WebNativeBrowser 就是为解决这些问题而生的。</p>

<hr>

<h4>核心功能</h4>

<p><strong>1. JS ↔ UE 双向消息通信</strong></p>

<p>连接 Web UI 与 Unreal Engine 的最快方式。</p>

<ul>
<li>10 万条消息仅需 <strong>~220ms</strong>，自动 JSON 序列化，蓝图 &amp; C++ 双端 API，JavaScript 端只需 3 个方法即可收发所有消息，使用极其简单，迁移成本低</li>
</ul>

<p><strong>2. 从 Web 拖拽/点击放置到 3D 场景</strong></p>

<p>从 Web UI 的设备列表、道具面板、家具目录中拖拽物品，直接放置到 UE 3D 世界中。</p>

<ul>
<li>提供焦点切换接口，可直接将焦点拉回 UE 场景</li>
<li>提供平台级的坐标转换和鼠标位置获取</li>
</ul>

<p><strong>3. GPU 加速渲染引擎</strong></p>

<p>通过 GPU 共享内存实现 CEF 渲染进程与 UE5 渲染管线的直通，零 CPU 拷贝，每帧零额外显存分配。</p>

<ul>
<li>D3D11 / D3D12 / Vulkan 多后端自适应</li>
<li>智能帧率：静态画面零 GPU 开销，视频/动画按需唤醒</li>
<li>最高 <strong>120 FPS</strong>，支持 4K 视频和 8K 应用</li>
<li>持久纹理复用——每帧零额外分配</li>
<li>透明背景 + 可配置 alpha 阈值鼠标穿透</li>
</ul>

<p><strong>4. 17 个开箱即用演示页面</strong></p>

<p>覆盖消息通道、数字孪生、拖拽/点击放置到场景、视频播放、WebGL、GIS 地球仪、WebRTC、WebSocket、iframe 桥接、透明叠加层、性能压测、输入测试、文件上传、下载管理、数据大屏、弹窗注入等全部场景。</p>

<p><strong>5. 内置 JSON 蓝图函数库</strong></p>

<p>无需第三方插件，开箱即用的完整 JSON 操作（创建/解析/序列化/字段读写/数组遍历）。单字段读取仅需 <strong>~0.06 µs</strong>。</p>

<hr>

<h4>完整功能规格</h4>

<p><strong>渲染与性能</strong></p>

<ul>
<li>D3D11 / D3D12（Windows）/ Vulkan（Linux）多后端自适应</li>
<li>智能帧率：静态画面 → 零 GPU 开销；视频 → 自适应帧率</li>
<li>最高 120 FPS，4K 视频，最高 8K 应用分辨率</li>
<li>透明背景 + 可配置 alpha 阈值鼠标穿透</li>
<li>内置性能监视器叠加层（实时 FPS / 内存 / 渲染模式）</li>
</ul>

<p><strong>输入与交互</strong></p>

<ul>
<li>完整键盘、鼠标、触摸输入支持</li>
<li>Linux 中文输入（拼音、候选词、中英切换、受控组件）</li>
<li>键盘事件双向转发（<code>bForwardUEKeyEvents</code>）</li>
<li>全局 alert / confirm / prompt 注入（Material 风格对话框）</li>
</ul>

<p><strong>文件与下载</strong></p>

<ul>
<li><code>&lt;input type="file"&gt;</code>：Windows 原生系统对话框 / Linux Runtime Slate 对话框（可进 Shipping 包）</li>
<li>下载保存对话框 + 内置进度条 / Toast 通知</li>
<li>下载进度 / 完成 / 失败 JS 事件广播</li>
</ul>

<p><strong>调试与日志</strong></p>

<ul>
<li>远程 DevTools 调试（Ctrl+F12 / 端口 9223–9262）</li>
<li>插件日志 + CEF 日志独立输出到 <code>&lt;Project&gt;/Saved/Logs/cef/</code></li>
<li>控制台命令运行时切换日志级别</li>
</ul>

<p><strong>权限与安全</strong></p>

<ul>
<li>18 项可配置权限策略（麦克风、摄像头、桌面捕获、剪贴板、通知、地理位置、WebXR、MIDI 等）</li>
<li>全局策略：<code>media_permission_policy</code> / <code>permission_prompt_policy</code>（allow / deny / prompt）</li>
<li>CEF 命令行参数注入</li>
</ul>

<p><strong>多开与云渲染</strong></p>

<ul>
<li>单应用多浏览器控件 + 同一打包程序多实例</li>
<li>多开模式：每实例独立缓存/日志目录（无 SQLite 锁冲突）</li>
<li>兼容 UE Pixel Streaming</li>
<li>开发 / 生产 / 云渲染三套 ini 配置预设</li>
</ul>

<p><strong>Linux 专项适配</strong></p>

<ul>
<li>x86_64 / ARM64 双架构，GLIBC ≥ 2.17</li>
<li>单进程/多进程可配置（国产 CPU/GPU 优先推荐单进程）</li>
<li>已完成砺算、摩尔线程 GPU 专项适配</li>
<li>麒麟 V10、统信 UOS Server 20 等国产系统实测兼容</li>
<li>长时间运行内存增长解决方案（<code>-vmapoolevict</code> 参数，RSS 增长率降低 78%）</li>
</ul>

<hr>

<h4>适用场景</h4>

<ul>
<li><strong>数字孪生</strong> — Web 承载设备树、告警、报表；UE 承载 3D 园区 / 产线 / 建筑</li>
<li><strong>游戏与运行时工具</strong> — 道具库、商城、关卡编辑器、任务面板</li>
<li><strong>AI 应用界面</strong> — 承载 AI 生成的 Vue/React 页面或智能问答前端</li>
<li><strong>数据大屏</strong> — ECharts、地图、实时监控仪表盘</li>
<li><strong>云渲染交付</strong> — 与 UE Pixel Streaming 组合使用</li>
<li><strong>国产化部署</strong> — 麒麟、统信、ARM64 信创环境</li>
</ul>

<hr>

<h4>文档与支持</h4>

<ul>
<li><strong>完整 Wiki（13 章中文教程）：</strong> <a href="https://github.com/starTechnology1994/uewebbrowser/wiki">https://github.com/starTechnology1994/uewebbrowser/wiki</a></li>
<li><strong>仓库与 Issue：</strong> <a href="https://github.com/starTechnology1994/uewebbrowser">https://github.com/starTechnology1994/uewebbrowser</a></li>
<li><strong>授权咨询 / 商务合作：</strong> <a href="mailto:startechnology1994@163.com">startechnology1994@163.com</a></li>
</ul>

<hr>

<h3>包含资源</h3>

<table>
<thead>
<tr>
<th>类别</th>
<th>数量</th>
<th>说明</th>
</tr>
</thead>
<tbody>
<tr>
<td>蓝图（Blueprints）</td>
<td>2</td>
<td>BP_DemoScene（演示关卡逻辑）、BP_WebNative（UMG Widget 控件）</td>
</tr>
<tr>
<td>关卡（Maps）</td>
<td>1</td>
<td>DemoMap（含 17 个演示页面的完整示例关卡）</td>
</tr>
<tr>
<td>纹理（Textures）</td>
<td>3</td>
<td>earth-night.jpg、earth-topology.png、night-sky.png（地球仪演示用）</td>
</tr>
<tr>
<td>HTML 演示页面</td>
<td>17</td>
<td>覆盖消息通道、数字孪生、视频、WebGL、WebRTC、GIS 等全部场景</td>
</tr>
</tbody>
</table>

<hr>

<h3>技术信息</h3>

<table>
<thead>
<tr>
<th>字段</th>
<th>值</th>
</tr>
</thead>
<tbody>
<tr>
<td>支持的引擎版本</td>
<td>5.1, 5.2, 5.3, 5.4, 5.5, 5.6, 5.7, 5.8</td>
</tr>
<tr>
<td>支持的开发平台</td>
<td>Windows 10+；Linux x86_64/ARM64（GLIBC ≥ 2.17）</td>
</tr>
<tr>
<td>支持的目标发布平台</td>
<td>Win64, Linux, LinuxArm64</td>
</tr>
<tr>
<td>代码模块</td>
<td>WebNativeBrowser (Runtime)、WebNativeBrowserCore (Runtime)、WebNativeBrowserEditor (Editor)、WebNativeBrowserVulkanBootstrap (Runtime)、WebNativeBrowserFileDialog (Runtime)</td>
</tr>
<tr>
<td>C++ 类</td>
<td>是</td>
</tr>
<tr>
<td>蓝图支持</td>
<td>是</td>
</tr>
<tr>
<td>网络复制</td>
<td>否</td>
</tr>
<tr>
<td>文档</td>
<td><a href="https://github.com/starTechnology1994/uewebbrowser/wiki">https://github.com/starTechnology1994/uewebbrowser/wiki</a></td>
</tr>
<tr>
<td>示例项目</td>
<td>含 DemoMap 关卡 + 17 个开箱即用演示页面</td>
</tr>
</tbody>
</table>

<hr>

<h3>搜索标签</h3>

<p>Unreal Engine, WebUI, Chromium, CEF, UMG, Blueprint, Vue, React, Digital Twin, Web UI, Linux, ARM64, 中文输入, 数字孪生, 数据大屏, 国产化, Pixel Streaming</p>
