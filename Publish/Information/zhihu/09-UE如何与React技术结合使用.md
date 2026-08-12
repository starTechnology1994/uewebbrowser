# UE如何与React技术结合使用？

先说结论：**React Hooks + Zustand + Ant Design，加上 UE 的 WebNativeBrowser 插件，是用最少的代码把现代 Web 界面嵌入 UE 并实现双向联动的方案。** React 的声明式组件模型和庞大的 npm 生态，让数字孪生、数据大屏、工业控制台等场景的 UI 开发成本降到 UMG 的零头。前端同学在浏览器里独立开发调试，UE 同学在引擎里做场景，消息通道把两边连起来，改页面不需要重新编译引擎。

**WebNativeBrowser** 是面向 UE 5.1–5.8 的高性能企业级跨平台 Web UI 插件，基于 Chromium 内核，支持 Windows / Linux x86_64 / Linux ARM64 全平台。

## 为什么 React 在 UE 嵌入场景特别顺手

**1. Hooks 天然管理副作用**

UE 推过来的实时数据、消息监听、定时器、WebSocket——这些都是副作用。React Hooks（`useEffect`）就是为管理副作用设计的，和 UE 通信场景天然匹配：

```javascript
// 组件挂载时注册监听，卸载时自动清理
useEffect(() => {
  const handler = (messageBody) => {
    const { deviceId } = JSON.parse(messageBody);
    setSelectedDevice(deviceId);
  };

  WebNative.on("Scene.Device.Select", handler);

  return () => WebNative.off("Scene.Device.Select", handler);
}, []); // 空依赖 = 只注册一次
```

**2. 组件化思维和 UE Actor 可以一一对应**

UE 场景里有一个设备，React 页面里就有一个设备卡片组件。数据流向很清晰：UE Actor → 消息通道 → Zustand store → React 组件渲染。

**3. Ant Design 的工业级组件**

Ant Design 在 B 端场景没有对手——Table 支持虚拟滚动、ProTable 自带搜索筛选重置、Descriptions 适合展示设备详情。这些组件在 UMG 里每一个都要从零手写，而 React 这边一行 `npm install` 就能用。

## 第一步：搭建 React 项目

```bash
npm create vite@latest ue-dashboard-react -- --template react
cd ue-dashboard-react
npm install antd @ant-design/icons zustand react-router-dom
```

目录结构：

```
ue-dashboard-react/
├── src/
│   ├── components/
│   │   ├── DeviceTable.tsx      # 设备表格
│   │   ├── DeviceDetail.tsx     # 设备详情面板
│   │   ├── AlertBadge.tsx       # 告警徽标
│   │   ├── RealTimeChart.tsx    # 实时图表
│   │   └── SearchBar.tsx        # 搜索筛选栏
│   ├── stores/
│   │   ├── useDeviceStore.ts    # 设备状态 (Zustand)
│   │   └── useSceneStore.ts     # 场景交互状态
│   ├── hooks/
│   │   └── useWebNative.ts      # WebNative 通信 Hook
│   ├── App.tsx
│   └── main.tsx
└── package.json
```

## 第二步：封装 useWebNative Hook

React 的 Hook 必须返回清理函数，确保组件卸载时不遗留监听：

```typescript
// src/hooks/useWebNative.ts
import { useCallback, useRef, useEffect } from 'react';

interface ListenerEntry {
  functionName: string;
  callback: (messageBody: string) => void;
}

export function useWebNative() {
  const listenersRef = useRef<ListenerEntry[]>([]);

  const send = useCallback((functionName: string, messageBody: Record<string, unknown> = {}) => {
    WebNative.send(functionName, messageBody);
  }, []);

  const on = useCallback((functionName: string, callback: (messageBody: string) => void) => {
    WebNative.on(functionName, callback);
    listenersRef.current.push({ functionName, callback });
  }, []);

  const off = useCallback((functionName: string, callback: (messageBody: string) => void) => {
    WebNative.off(functionName, callback);
    listenersRef.current = listenersRef.current.filter(
      e => !(e.functionName === functionName && e.callback === callback)
    );
  }, []);

  // 组件卸载时自动清理所有监听
  useEffect(() => {
    const listeners = listenersRef.current;
    return () => {
      listeners.forEach(({ functionName, callback }) => {
        WebNative.off(functionName, callback);
      });
      listeners.length = 0;
    };
  }, []);

  return { send, on, off };
}
```

## 第三步：定义消息契约

```text
// React → UE
Device.Table.Row.Click { deviceId }
Search.Filter.Apply { filter: { type, status, keyword } }
Dashboard.Panel.Resize { panels: [...] }

// UE → React
Scene.Device.Select { deviceId, position, rotation }
Scene.Device.Status { deviceId, temperature, pressure, running }
Scene.Camera.Viewport { visibleDeviceIds: [...] }
Scene.Filter.Result { matchedDevices: [...], total: number }
```

## 第四步：设备监控面板完整示例

```tsx
// DeviceTable.tsx
import { useEffect, useState, useCallback } from 'react';
import { Table, Tag, Space, Input } from 'antd';
import type { ColumnsType } from 'antd/es/table';
import { useWebNative } from '../hooks/useWebNative';
import { useDeviceStore } from '../stores/useDeviceStore';

interface Device {
  id: string;
  name: string;
  type: string;
  status: 'running' | 'stopped' | 'alarm';
  temperature: number;
}

export default function DeviceTable() {
  const { send, on } = useWebNative();
  const { devices, setDevices, selectedId } = useDeviceStore();

  const columns: ColumnsType<Device> = [
    { title: '设备名称', dataIndex: 'name', key: 'name' },
    { title: '类型', dataIndex: 'type', key: 'type' },
    {
      title: '状态',
      dataIndex: 'status',
      key: 'status',
      render: (status) => {
        const colors = { running: 'green', stopped: 'default', alarm: 'red' };
        const labels = { running: '运行中', stopped: '已停机', alarm: '告警' };
        return <Tag color={colors[status]}>{labels[status]}</Tag>;
      },
    },
    { title: '温度', dataIndex: 'temperature', key: 'temperature', render: v => `${v}°C` },
  ];

  // 点击表格行 → 通知 UE 场景聚焦
  const onRow = useCallback((record: Device) => ({
    onClick: () => {
      send("Device.Table.Row.Click", {
        deviceId: record.id,
        deviceName: record.name
      });
    },
    className: record.id === selectedId ? 'selected-row' : '',
  }), [send, selectedId]);

  useEffect(() => {
    // 加载设备列表
    fetch('/api/devices').then(r => r.json()).then(setDevices);

    // 监听 UE 状态推送
    on("Scene.Device.Status", (messageBody) => {
      const { deviceId, temperature, status } = JSON.parse(messageBody);
      useDeviceStore.getState().updateDevice(deviceId, { temperature, status });
    });

    on("Scene.Device.Select", (messageBody) => {
      const { deviceId } = JSON.parse(messageBody);
      useDeviceStore.getState().setSelected(deviceId);
    });
  }, []);

  return (
    <div className="device-table">
      <Input.Search
        placeholder="搜索设备名称或编号"
        onSearch={keyword => send("Search.Filter.Apply", { filter: { keyword } })}
        style={{ marginBottom: 16, width: 320 }}
      />
      <Table
        columns={columns}
        dataSource={devices}
        rowKey="id"
        onRow={onRow}
        size="small"
        pagination={{ pageSize: 50, showSizeChanger: false }}
      />
    </div>
  );
}
```

## 第五步：UE 端接收和处理消息

```cpp
void ADeviceManager::OnMessageReceived(const FString& FunctionName, const FString& MessageBody)
{
    TSharedPtr<FJsonObject> Json;
    FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(MessageBody), Json);

    if (FunctionName == "Device.Table.Row.Click")
    {
        FString DeviceId = Json->GetStringField("deviceId");
        
        // 验证设备 ID 合法性
        if (!IsValidDeviceId(DeviceId)) return;
        
        // 镜头飞向设备 + 高亮
        FocusCameraToDevice(DeviceId);
        HighlightDevice(DeviceId);
        
        // 回复 React 端：当前设备详细状态
        FDeviceStatus Status = GetDeviceStatus(DeviceId);
        FString Result = FString::Printf(
            TEXT("{\"deviceId\":\"%s\",\"temperature\":%.1f,\"pressure\":%.2f,\"running\":%s}"),
            *DeviceId, Status.Temperature, Status.Pressure,
            Status.bIsRunning ? TEXT("true") : TEXT("false")
        );
        SendMessageToJS("Scene.Device.Status", Result);
    }
}
```

## React 特有最佳实践

**1. Zustand 管理 UE 实时数据流**

Zustand 比 Redux 轻量得多，非常适合 UE 推过来的高频状态变更：

```typescript
// stores/useDeviceStore.ts
import { create } from 'zustand';

interface Device {
  id: string;
  name: string;
  status: 'running' | 'stopped' | 'alarm';
  temperature: number;
  pressure: number;
}

interface DeviceStore {
  devices: Device[];
  selectedId: string | null;
  setDevices: (devices: Device[]) => void;
  updateDevice: (id: string, partial: Partial<Device>) => void;
  setSelected: (id: string | null) => void;
}

export const useDeviceStore = create<DeviceStore>((set) => ({
  devices: [],
  selectedId: null,
  setDevices: (devices) => set({ devices }),
  updateDevice: (id, partial) =>
    set((state) => ({
      devices: state.devices.map((d) => (d.id === id ? { ...d, ...partial } : d)),
    })),
  setSelected: (id) => set({ selectedId: id }),
}));
```

**2. 用 `useMemo` 缓存高频计算结果**

UE 推送的数据量大时，用 `useMemo` 避免不必要的重计算：

```tsx
function DataDashboard() {
  const devices = useDeviceStore(s => s.devices);

  // 只在 devices 变化时重新统计
  const alarmCount = useMemo(
    () => devices.filter(d => d.status === 'alarm').length,
    [devices]
  );

  const avgTemperature = useMemo(
    () => devices.reduce((sum, d) => sum + d.temperature, 0) / devices.length,
    [devices]
  );

  return (
    <Space>
      <Statistic title="告警设备" value={alarmCount} />
      <Statistic title="平均温度" value={avgTemperature.toFixed(1)} suffix="°C" />
    </Space>
  );
}
```

**3. `useRef` 处理高频消息防抖**

UE 镜头移动时推消息频率很高，用 `useRef` 做帧级合并：

```typescript
function useThrottledUEListener() {
  const bufferRef = useRef<Record<string, unknown>[]>([]);
  const rafRef = useRef<number>(0);

  useEffect(() => {
    const handler = (messageBody: string) => {
      const data = JSON.parse(messageBody);
      bufferRef.current.push(data);

      if (!rafRef.current) {
        rafRef.current = requestAnimationFrame(() => {
          // 一帧内合并所有收到的消息
          useDeviceStore.getState().batchUpdate(bufferRef.current);
          bufferRef.current = [];
          rafRef.current = 0;
        });
      }
    };

    WebNative.on("Scene.Camera.Viewport", handler);
    return () => {
      WebNative.off("Scene.Camera.Viewport", handler);
      if (rafRef.current) cancelAnimationFrame(rafRef.current);
    };
  }, []);
}
```

## React vs Vue 在 UE 嵌入场景的差异

| 对比维度 | React | Vue |
|----------|-------|-----|
| 副作用管理 | `useEffect` + return 清理函数 | `onMounted` / `onUnmounted` |
| 状态管理推荐 | Zustand / Jotai | Pinia |
| 组件库推荐 | Ant Design (ProTable 极强) | Element Plus (生态完整) |
| 高频更新优化 | `useMemo` + `useRef` | `computed` + `watchEffect` |
| TypeScript 体验 | 天然强类型，Zustand 推断好 | 支持好，但部分复杂泛型不如 React |
| 学习曲线 | Hooks 心智模型需适应 | SFC 更接近传统 HTML/JS，上手快 |

**选型建议**：团队有 TypeScript 重度用户，选 React + Zustand + Ant Design；团队有 HTML/CSS 背景多的开发者，选 Vue + Pinia + Element Plus。两者在 WebNativeBrowser 中的表现没有优劣之分，消息通道性能完全一致。

## WebNativeBrowser 为 React 项目提供了什么

- **GPU 直通渲染**：React 页面 + Ant Design 组件 + ECharts 图表，全部 GPU 加速，最高 120 FPS
- **双向通信**：Zustand store 和 UE 蓝图通过消息通道实时同步，单条延迟 < 1ms，10 万条约 220ms
- **透明穿透交互**：React 面板间隙可以让鼠标点击穿透到 UE 场景，面板和 3D 场景共存
- **跨平台统一**：同一个 React 构建产物，在 Windows / Linux x86_64 / Linux ARM64 上完全一致
- **中文输入**：React 受控组件在 Linux 下完整支持拼音输入、候选词、IME 切换
- **DevTools 调试**：远程 DevTools 支持，React DevTools 可直接连接到 UE 内的 React 页面

---

> 如果这篇对你有帮助，欢迎点赞收藏。WebNativeBrowser 支持 UE 5.1–5.8，覆盖 Windows / Linux x86_64 / Linux ARM64，已完成国产 GPU 专项适配。
>
> GitHub：[https://github.com/starTechnology1994/uewebbrowser](https://github.com/starTechnology1994/uewebbrowser)
>
> 商务合作 / 授权咨询：startechnology1994@163.com
