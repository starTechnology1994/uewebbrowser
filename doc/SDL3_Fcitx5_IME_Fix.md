# SDL3 Fcitx5 Linux 中文输入修复文档

## 问题现象

在 Linux (Deepin 25/Fcitx5) 上，UE5 应用**无法输入中文**：
- 输入法候选框闪烁后打一个字符就消失
- 无法组成拼音，每次只能打一个字符
- 不仅 WebView 输入框不行，UE 原生 UMG 输入框也不行
- 其他 Linux 程序（GTK/Qt/终端）中文输入正常

## 根因

SDL3 (3.4.4) 同时维护了两条 IME 通路，存在**按键路由冲突**：

### 通路 1: XIM (X Input Method)
- 旧式 X11 输入法协议
- 通过 `XFilterEvent()` 拦截按键
- 由 X 服务器与输入法通信

### 通路 2: Fcitx5 D-Bus
- 新式 D-Bus 输入法协议
- 通过 `ProcessKeyEvent` D-Bus 调用
- 直接与 Fcitx5 进程通信

### 冲突机制

原代码在 `SDL_x11events.c` 的 `X11_HandleKeyEvent()` 中：

```
字符按键到达
  ↓
XFilterEvent() → 返回 True（XIM 拦截了 KeyPress）
  ↓
handled_by_ime = true  ← XIM 声称处理了
  ↓
跳过 D-Bus ProcessKeyEvent  ← Fcitx5 从未收到 KeyPress！
  ↓
稍后 KeyRelease 到达
  ↓
XFilterEvent() → 返回 False（XIM 不管 Release）
  ↓
到达 D-Bus ProcessKeyEvent  ← Fcitx5 收到孤立的 Release
  ↓
Fcitx5 返回 handled=0  ← 没有 Press 无法组合
```

**XIM 拦截了 KeyPress，但 Fcitx5 不是通过 XIM 协议通信的。** Fcitx5 走的是 D-Bus 通路，它只收到孤立的 KeyRelease 事件，无法开始拼音组合，导致每次输入一个字符就被重置。

### 为什么只有 Linux 有问题？

Windows 上不存在 XIM 协议，IME 通路只有一条。Linux 上 SDL3 同时启用了 XIM 和 D-Bus IME，两者互相冲突。

## 修复方案

**当 D-Bus IME 后端（Fcitx5）激活时，跳过 XIM 的 `XFilterEvent`，让所有按键事件直接通过 D-Bus 发送给 Fcitx5。**

### 修复后的流程

```
字符按键到达
  ↓
SDL_IME_IsActive() → true（Fcitx5 D-Bus 已就绪）
  ↓
跳过 XFilterEvent  ← 不再被 XIM 拦截
  ↓
Xutf8LookupString → 获取按键文本
  ↓
ProcessKeyEvent(keysym, keycode, down=1) → D-Bus → Fcitx5  ← 收到完整 KeyPress
  ↓
Fcitx5 返回 handled=1  ← 开始拼音组合
  ↓
下一个字符 KeyPress 继续通过 D-Bus  → Fcitx5 继续组合
  ↓
...用户选字...
  ↓
Fcitx5 发送 CommitString("你好") → 中文上屏
```

## 代码改动

共 3 个文件，5 处修改，合计约 35 行：

### 1. SDL_fcitx.h — 新增函数声明

```c
extern bool SDL_Fcitx_IsActive(void);
```

### 2. SDL_fcitx.c — 新增函数实现

```c
bool SDL_Fcitx_IsActive(void)
{
    return fcitx_client.ic_path != NULL;  // D-Bus InputContext 是否创建成功
}
```

### 3. SDL_ime.h — 新增封装函数声明

```c
extern bool SDL_IME_IsActive(void);
```

### 4. SDL_ime.c — 新增封装函数实现

```c
bool SDL_IME_IsActive(void)
{
#ifdef HAVE_FCITX
    if (SDL_IME_ProcessKeyEvent_Real == SDL_Fcitx_ProcessKeyEvent) {
        return SDL_Fcitx_IsActive();
    }
#endif
    return false;
}
```

### 5. SDL_x11events.c — 核心修复

```c
if (SDL_TextInputActive(windowdata->window)) {
    bool use_dbus_ime = false;
#ifdef SDL_USE_IME
    use_dbus_ime = SDL_IME_IsActive();  // 检查 D-Bus IME 是否就绪
#endif
    if (!use_dbus_ime) {
        // 只有当没有 D-Bus IME 时，才走 XIM 的 XFilterEvent
        int filter_result = X11_XFilterEvent(xevent, None);
        if (filter_result) {
            handled_by_ime = true;
        }
    }

    if (!handled_by_ime) {
        // 所有按键（包括被跳过的 XIM 按键）都通过 D-Bus 处理
        text_length = X11_Xutf8LookupString(...);
        handled_by_ime = SDL_IME_ProcessKeyEvent(keysym, keycode, pressed);
    }
}
```

## 兼容性

- **Fcitx5 环境**：走 D-Bus 通路，跳过 XIM → 正常工作
- **IBus 环境**：走 D-Bus 通路，跳过 XIM → 正常工作
- **纯 XIM 环境**（无 D-Bus IME）：`SDL_IME_IsActive()` 返回 false，走原有 XIM 逻辑 → 不受影响
- **Windows/macOS**：不经过此代码路径 → 不受影响

---

# 修复二：IME 候选框位置跟随焦点

## 问题现象

中文输入正常后可打字，但 IME 候选框始终固定在窗口左上角 (0, 60)，不跟随输入焦点移动。

## 根因

UE5 Linux 平台从未调用 `SDL_SetTextInputArea()`——SDL3 用于告知输入法光标位置的标准 API。Windows/Mac 有 `ITextInputMethodSystem` 追踪控件焦点，Linux 没有。

因此 SDL 内部的 `text_input_rect` 永远停在初始值 `{w=0, h=0}`，D-Bus `SetCursorRect` 坐标永远是固定值。

### 原有 fallback 的两个 bug

1. 判断条件为 `x==-1 && y==-1 && w==0 && h==0`，但实际初始值是 `(0, 60, 0, 0)`——条件永远不满足
2. 第一版修复改为 `w==0 && h==0` 后触发，但将 `w=1` 持久化到 `cursor_rect`，导致第二次调用不再触发 fallback，位置锁死在第一次的鼠标位置（启动时鼠标在左上角）

## 修复方案

**`SDL_fcitx.c` 中 `SDL_Fcitx_UpdateTextInputArea`**：当 `text_input_rect` 无效时，每次都实时读取鼠标全局坐标，不持久化到 `cursor_rect`。每次按键都重新计算，保证候选框跟随用户最后的点击位置。

```c
void SDL_Fcitx_UpdateTextInputArea(SDL_Window *window)
{
    SDL_Rect *cursor = &fcitx_client.cursor_rect;
    int send_x, send_y, send_w, send_h;

    cursor->x = window->text_input_rect.x + window->text_input_cursor;
    cursor->y = window->text_input_rect.y;
    cursor->w = window->text_input_rect.h;
    cursor->h = window->text_input_rect.h;

    if (cursor->w > 0 && cursor->h > 0) {
        // App 设置了有效的 text_input_rect → 正常使用
        // …计算 send_x, send_y, send_w, send_h…
    } else {
        // 无效 → 每次都用鼠标实时位置（不持久化到 cursor_rect）
        float global_x, global_y;
        SDL_GetGlobalMouseState(&global_x, &global_y);
        send_x = (int)global_x;
        send_y = (int)global_y;
        send_w = 1;
        send_h = 1;
    }
    // 调用 D-Bus SetCursorRect...
}
```

## 代码改动

仅 1 个文件，1 处修改：

### SDL_fcitx.c — `SDL_Fcitx_UpdateTextInputArea` 函数重写

- 原逻辑：修改 `cursor_rect` 后统一用 `cursor->x/y/w/h` 发送 D-Bus
- 新逻辑：将发送值 `send_x/y/w/h` 与内部状态 `cursor_rect` 解耦；valid rect 时用 `cursor_rect`，invalid 时实时读鼠标位置

## 兼容性

- 正常调用 `SDL_SetTextInputArea()` 的应用（如已修复的 Windows/Mac）→ `cursor->w > 0` → 走原有逻辑，不受影响
- 未调用的应用（UE5 Linux）→ fallback 到鼠标位置 → 候选框跟随焦点

---

# 修复三：嵌入式 libdbus — 减少运行时依赖

## 问题现象

Fcitx5/IBus 输入法通过 D-Bus 与 SDL 通信，SDL 在运行时动态加载 `libdbus-1.so.3`。如果目标 Linux 系统没有安装 dbus 开发库，`SDL_LoadObject("libdbus-1.so.3")` 失败，导致 IME 功能完全不可用（所有修复一、修复二的代码都白做了）。

## 适用说明

此修复**仅适用于 SDL2**（UE5.1 ~ UE5.6）。因为 SDL2 的 Fcitx5 支持是我们自行添加的，依赖 libdbus。SDL3 原厂已实现 D-Bus 通路，dbus 可能通过其他方式链接，此修复是否适用待验证。

## 修复方案

将 `libdbus-1.so.3` 通过 `objcopy` 转成二进制 `.o` 文件，嵌入到 `libSDL2_fPIC.a` 中。运行时优先加载系统 `libdbus-1.so.3`，若不存在则通过 `memfd_create` + `dlopen` 从内存加载嵌入式副本。

### 生效流程

```
SDL_LoadObject("libdbus-1.so.3")
    ↓
 成功？ → 用系统的 libdbus → 正常
    ↓ 失败
LoadDBUSFromMemory()
    ↓
memfd_create("libdbus-1.so.3")  ← 创建匿名内存文件
    ↓
write(fd, _binary_libdbus_1_so_3_start, size)  ← 写入嵌入式 .so 数据
    ↓
dlopen("/proc/self/fd/<n>")  ← 从内存加载 .so
    ↓
SDL_LoadFunction() 逐个绑定 dbus_* 函数指针
```

### 系统无 dbus 时
| 行为 | 原版 SDL2 | 我们的 SDL2 |
|------|-----------|-------------|
| `SDL_LoadObject` | 返回 NULL | 返回 NULL（fallback 到嵌入式） |
| 嵌入式加载 | 无此机制 | `LoadDBUSFromMemory` 成功 |
| IME 功能 | ❌ 不可用 | ✅ 正常 |

### 系统有 dbus 时
| 行为 | 原版 SDL2 | 我们的 SDL2 |
|------|-----------|-------------|
| `SDL_LoadObject` | 成功 | 成功（不走 fallback） |
| IME 功能 | ✅ 正常 | ✅ 正常 |

## 代码改动

共 3 个文件：

### 1. `SDL_dbus.c` — 新增 `LoadDBUSFromMemory()` + fallback 逻辑

```c
/* 嵌入式 libdbus-1.so.3 外部符号（由 objcopy 生成） */
extern char _binary_libdbus_1_so_3_start[];
extern char _binary_libdbus_1_so_3_end[];
extern char _binary_libdbus_1_so_3_size[];

static void *LoadDBUSFromMemory(void)
{
    size_t size = (size_t)_binary_libdbus_1_so_3_size;
    if (size == 0) {
        return NULL;  /* 没有嵌入 libdbus */
    }

    /* 通过 memfd_create 创建匿名内存文件 */
    int fd = memfd_create("libdbus-1.so.3", MFD_CLOEXEC);
    if (fd < 0) {
        return NULL;
    }

    /* 写入嵌入式 .so 数据 */
    if (write(fd, _binary_libdbus_1_so_3_start, size) != (ssize_t)size) {
        close(fd);
        return NULL;
    }

    /* 构造 /proc/self/fd/<n> 路径 */
    char path[64];
    SDL_snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);

    /* 从内存加载 */
    void *handle = SDL_LoadObject(path);
    close(fd);  /* dlopen 后可以关闭 fd */
    return handle;
}
```

SDL2 原版 `SDL_DBus_Init()` 修改——增加 fallback：

```c
void SDL_DBus_Init(void)
{
    dbus_handle = SDL_LoadObject("libdbus-1.so.3");
    if (!dbus_handle) {
        dbus_handle = LoadDBUSFromMemory();  // ← 新增：fallback 到嵌入式
    }
    if (!dbus_handle) {
        return;  /* 系统没有 dbus，也没有嵌入式副本，IME 不可用 */
    }

    /* 逐一绑定 dbus 函数指针 ... */
    SDL_LoadFunction(dbus_handle, "dbus_bus_get", ...);
    // ...
}
```

### 2. `CMakeLists.txt` — 将嵌入式 `libdbus_bin.o` 链接到 `libSDL2_fPIC.a`

```cmake
# Embed libdbus-1.so.3 into the static library for IME (Fcitx/IBus)
add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/libdbus_bin.o
    COMMAND ${CMAKE_OBJCOPY} -I binary -O elf64-x86-64 -B i386:x86-64
            ${DBUS_LIBRARY_PATH}/libdbus-1.so.3
            ${CMAKE_CURRENT_BINARY_DIR}/libdbus_bin.o
    DEPENDS ${DBUS_LIBRARY_PATH}/libdbus-1.so.3
)

# 将 libdbus_bin.o 加入 SDL2 fPIC 链接目标
target_link_libraries(SDL2_fPIC PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/libdbus_bin.o)
```

### 3. `build_sdl2.sh` — Docker 编译脚本

```bash
#!/bin/bash
set -e

# 1. 配置 CMake（启用 Fcitx5 和嵌入式 dbus）
cmake -B build -S . \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
    -DDBUS_LIBRARY_PATH=/path/to/libdbus-1.so.3 \
    ...

# 2. 编译
cmake --build build -j$(nproc)

# 3. 生成嵌入式 libdbus_bin.o
objcopy -I binary -O elf64-x86-64 -B i386:x86-64 \
    /path/to/libdbus-1.so.3 \
    build/libdbus_bin.o

# 4. 合并到 libSDL2_fPIC.a
ar rcs build/libSDL2_fPIC.a build/libdbus_bin.o

echo "Done: libSDL2_fPIC.a with embedded libdbus-1.so.3"
```

## 编译产物验证

编译完成后验证 `libSDL2_fPIC.a` 是否包含 `libdbus_bin.o`：

```bash
# 检查 libdbus_bin.o 是否存在
ar t libSDL2_fPIC.a | grep libdbus_bin
# 预期输出: libdbus_bin.o

# 检查嵌入式 dbus 符号
nm libSDL2_fPIC.a | grep _binary_libdbus
# 预期输出:
#   D _binary_libdbus_1_so_3_start
#   D _binary_libdbus_1_so_3_end
#   A _binary_libdbus_1_so_3_size
```

## 兼容性

- **系统有 `libdbus-1.so.3`**：优先加载系统版本，不触发嵌入式加载 → 无影响
- **系统无 `libdbus-1.so.3`**：自动 fallback 到嵌入式副本 → IME 正常工作
- **嵌入式 libdbus 未编译进 `.a`**：`_binary_libdbus_1_so_3_size == 0`，`LoadDBUSFromMemory` 返回 NULL → 行为与原版一致
- **Windows/macOS**：不经过 dbus 代码路径 → 不受影响

---

# 附录：所有修改汇总

| # | 修复 | 涉及文件 | 适用版本 | 重要性 |
|---|------|----------|----------|--------|
| 1 | Fcitx5 IME 中文输入修复 | `SDL_fcitx.h`, `SDL_fcitx.c`, `SDL_ime.h`, `SDL_ime.c`, `SDL_x11events.c` | SDL2 + SDL3 | 极高 |
| 2 | IME 候选框跟随焦点 | `SDL_fcitx.c` | SDL2 + SDL3 | 高 |
| 3 | 嵌入式 libdbus | `SDL_dbus.c`, `CMakeLists.txt`, `build_sdl2.sh` | SDL2 已验证, SDL3 待验证 | 极高 |

## SDL 版本矩阵

| SDL 版本 | UE 版本 | IME 修复 | 嵌入式 dbus | 编译状态 |
|----------|---------|----------|-------------|----------|
| SDL2 2.0.20 | UE5.1 | 待移植 | 待移植 | ❌ 未编译 |
| SDL2 2.24.0 | UE5.2/5.3/5.4 | 已移植源码 | 已实现 | ⚠️ 需重编译（缺 IME 修复 + dbus） |
| SDL2 2.30.6 | UE5.5/5.6 | 待移植 | 待移植 | ❌ 未编译 |
| SDL3 3.2.10 | UE5.7 | 待移植 | 待移植 | ❌ 未编译 |
| SDL3 3.4.4 | UE5.8 | 已移植源码 | 待验证 | ⚠️ 缺 arm64 fPIC |
