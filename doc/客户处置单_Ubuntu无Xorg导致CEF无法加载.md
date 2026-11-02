# 客户处置单：Ubuntu 22.04 无 X server，导致 WebNativeBrowser 网页一直加载不出来

> 现场：Ubuntu 22.04.5 LTS，内核 5.15.0-198，海光 C86 7390，2× RTX 4090（驱动 580.95.05）
> 现象：云渲染（PixelStreaming）模式下 UE 画面正常，但网页区域一直转圈，永远加载不出来
> 日期：2026-10-23

---

## 0. 结论先看

**这台机器上没有任何 X server，而我们的浏览器内核（CEF/Chromium）在 Linux 上必须连一个 X server 才能启动。**

已从你们的日志中确认：

- `WebNativeBrowser.log` 最后一行停在 `calling CefInitialize(...)`，之后再无任何输出 —— 说明浏览器内核在初始化过程中就挂掉了，根本没起来
- 环境检测结果显示：无 Xorg 进程、`DISPLAY` 未设置、`/tmp/.X11-unix` 目录是空的、`XDG_SESSION_TYPE=tty`

UE 本身不需要 X（云渲染下 UE 走 Vulkan + 离屏渲染），**但浏览器内核需要**。所以现象是"UE 画面推得出来、网页加载不出来"，这并不矛盾。

**修复方式就是给这台机器提供一个 X server。下面给两个方案。**

---

## 方案 A：快速验证 / 临时可用（约 5 分钟）

> 目的：先确认问题定位正确，让网页能加载出来。
> 代价：网页内容是纯软件渲染，视频、WebGL、复杂动画性能会明显下降，**不建议长期使用**。

### A1. 启动一个虚拟显示

```bash
# 前台测试（当前终端）
Xvfb :99 -screen 0 3840x2160x24 +extension GLX +render -noreset &

# 确认起来了
ls -l /tmp/.X11-unix/          # 应能看到 X99
```

（`Xvfb` 你们机器上已经装了，路径 `/usr/bin/Xvfb`。）

### A2. 修改程序配置，让浏览器内核走软件渲染

编辑工程的 `Config/DefaultGame.ini`，追加：

```ini
[WebNative]
offgpu=1
```

> 为什么必须加：Xvfb 是纯软件光栅（llvmpipe），浏览器内核的 GPU 子进程在这种环境下会反复崩溃。
> `offgpu=1` 让浏览器内核改用软件渲染，避开这个问题。它只影响网页内部的渲染，**不影响 UE 自己的 Vulkan 渲染**。

若想只在本机生效（优先级更高，不动工程文件），可写入 `Saved/Config/Linux/Game.ini`。

### A3. 启动程序

```bash
export DISPLAY=:99
ulimit -n 65535                 # 你们当前是 1024，对浏览器内核偏低，建议抬高
./你的程序名 -RenderOffScreen [其他原有参数]
```

> 保持 `-RenderOffScreen` 不变：这样 UE 会把 SDL 设为 dummy 驱动，不会去开 X 窗口；`DISPLAY=:99` 只给浏览器内核使用。

### A4. 判断是否成功

`Saved/Logs/cef/WebNativeBrowser.log` 中应出现：

```
WebNativeBrowser: CEF initialized, Chromium ...
WebNativeBrowser: BrowserCreated ...
```

同时 `Saved/Logs/cef/cef.log` 中**不应再有** `Missing X server or $DISPLAY`。

如果这一步就成功了，说明定位无误，请继续做方案 B 做正式部署。

---

## 方案 B：正式部署（推荐，根治）

> 目的：用一个**真正由 NVIDIA 显卡驱动的无显示器 Xorg**，让浏览器内核能走显卡硬件加速。
> 这是像素流 / 云渲染服务器的标准部署方式。

### B0. 前置确认

```bash
nvidia-smi                                   # 应正常输出两张 4090
lspci -Dn | grep -E " 030[02]: 10de:"        # 应能看到 2 张 NVIDIA 显卡
```

### B1. 一键部署脚本

> **注意：你们机器上除两张 NVIDIA 外，还有一张板载 ASPEED 显卡（`ast` 驱动，`card0`，且其输出口是 connected 状态）。**
> 下面的脚本会自动检测 NVIDIA 的 PCI 地址并写入 `BusID`，**把它明确绑定到 NVIDIA**，避免 Xorg 挂到板载显卡上变成软件光栅。请务必使用脚本，不要手写 `xorg.conf`。

把下面内容保存为 `fix_headless_xorg.sh`，然后执行 `sudo bash fix_headless_xorg.sh`：

```bash
#!/usr/bin/env bash
set -u
echo "== [1/6] 环境自动检测 =="
if command -v dnf >/dev/null 2>&1; then PKG=dnf
elif command -v yum >/dev/null 2>&1; then PKG=yum
elif command -v apt-get >/dev/null 2>&1; then PKG=apt-get; fi
[ -z "${PKG:-}" ] && { echo "[FAIL] 未找到 dnf/yum/apt-get"; exit 1; }
echo "  包管理器  : $PKG"

PCI_LINE=$(lspci -Dn 2>/dev/null | grep -E " 030[02]: 10de:" | head -n 1)
[ -z "$PCI_LINE" ] && { echo "[FAIL] 未检测到 NVIDIA GPU"; exit 1; }
PCI_ADDR=$(echo "$PCI_LINE" | cut -d" " -f1 | sed "s/^[0-9a-f]*://")
HEXBUS=${PCI_ADDR%%:*}; REST=${PCI_ADDR#*:}; HEXSLOT=${REST%%.*}; HEXFUNC=${REST#*.}
BUSID="PCI:$((16#$HEXBUS)):$((16#$HEXSLOT)):$((16#$HEXFUNC))"
echo "  GPU       : $PCI_ADDR -> $BUSID"

RUN_USER=${SUDO_USER:-$(logname 2>/dev/null)}
[ -z "$RUN_USER" ] && RUN_USER=$(grep -E "x:1[0-9]{3}:" /etc/passwd | head -n 1 | cut -d: -f1)
echo "  部署用户  : ${RUN_USER:-未识别}"

RES_W=3840; RES_H=2160
echo "  分辨率上限: ${RES_W}x${RES_H}"

echo "== [2/6] 确认 nvidia-drm modeset（DMA-BUF 硬前提）=="
MODESET=$(cat /sys/module/nvidia_drm/parameters/modeset 2>/dev/null)
NEED_REBOOT=0
if [ "$MODESET" = "Y" ]; then
  echo "  modeset=Y，OK"
else
  echo "options nvidia-drm modeset=1" > /etc/modprobe.d/nvidia-drm-modeset.conf
  command -v dracut >/dev/null 2>&1 && dracut -f >/dev/null 2>&1
  NEED_REBOOT=1
  echo "  [INFO] 原值=${MODESET:-未知}，已写入 modeset=1，重启后生效"
fi

echo "== [3/6] 安装 X 相关软件包 =="
case "$PKG" in
  yum|dnf) PKGLIST="xorg-x11-server-Xorg xorg-x11-utils xorg-x11-server-utils xorg-x11-xauth glx-utils pciutils" ;;
  apt-get) PKGLIST="xserver-xorg-core x11-utils x11-xserver-utils mesa-utils pciutils" ;;
esac
for p in $PKGLIST; do $PKG install -y "$p" >/dev/null 2>&1 && echo "  OK   $p" || echo "  SKIP $p (不存在或已安装)"; done
command -v Xorg >/dev/null 2>&1 || { echo "[FAIL] 未找到 /usr/bin/Xorg，后续无法继续"; exit 1; }

echo "== [4/6] 检查 NVIDIA 的 Xorg 驱动模块 =="
NVIDIA_DRV=$(find /usr/lib64/xorg /usr/lib/xorg /usr/lib/x86_64-linux-gnu/nvidia -name nvidia_drv.so 2>/dev/null | head -n 1)
if [ -n "$NVIDIA_DRV" ]; then echo "  找到: $NVIDIA_DRV"
else echo "  [WARN] 未找到 nvidia_drv.so，需重装 NVIDIA 驱动包"; fi

echo "== [5/6] 写配置并启动 Xorg 服务 =="
cat > /etc/X11/xorg.conf <<EOF
Section "ServerLayout"
    Identifier  "Layout0"
    Screen  0   "Screen0"
EndSection

Section "Device"
    Identifier  "Device0"
    Driver      "nvidia"
    BusID       "$BUSID"
    Option      "AllowEmptyInitialConfiguration" "True"
    Option      "UseDisplayDevice" "None"
EndSection

Section "Monitor"
    Identifier  "Monitor0"
    HorizSync   30.0 - 80.0
    VertRefresh 56.0 - 75.0
EndSection

Section "Screen"
    Identifier  "Screen0"
    Device      "Device0"
    Monitor     "Monitor0"
    DefaultDepth 24
    SubSection "Display"
        Depth   24
        Virtual $RES_W $RES_H
    EndSubSection
EndSection
EOF

rm -f /tmp/.X11-unix/X0 /tmp/.X0-lock

cat > /etc/systemd/system/xserver-nvidia.service <<EOF
[Unit]
Description=Xorg (NVIDIA headless) for browser rendering
After=network.target

[Service]
Type=simple
ExecStart=/usr/bin/Xorg :0 -config /etc/X11/xorg.conf -noreset -nolisten tcp -ac -logfile /var/log/Xorg-nvidia.log
Restart=always
RestartSec=3

[Install]
WantedBy=multi-user.target
EOF

systemctl daemon-reload
systemctl enable --now xserver-nvidia

echo "== [6/6] 等待 socket 并验证 =="
for i in $(seq 1 15); do [ -S /tmp/.X11-unix/X0 ] && break; sleep 1; done
echo "--- modeset ---";  cat /sys/module/nvidia_drm/parameters/modeset 2>/dev/null
echo "--- socket ---";   ls -l /tmp/.X11-unix/ 2>/dev/null
echo "--- xdpyinfo ---"; DISPLAY=:0 xdpyinfo 2>&1 | head -n 5
echo "--- root GLX ---"; DISPLAY=:0 glxinfo -B 2>&1 | grep -E "OpenGL renderer|OpenGL version|direct rendering"
if [ -n "${RUN_USER:-}" ] && id "$RUN_USER" >/dev/null 2>&1; then
  echo "--- $RUN_USER GLX（关键）---"
  sudo -u "$RUN_USER" env DISPLAY=:0 glxinfo -B 2>&1 | grep -E "OpenGL renderer|OpenGL version"
else
  echo "--- [WARN] 未识别部署用户，跳过用户级验证（-ac 已放行本地全部用户）---"
fi
echo "--- 服务状态 ---"; systemctl --no-pager -l status xserver-nvidia 2>&1 | head -n 8
echo "--- Xorg 日志 ---"; tail -n 20 /var/log/Xorg-nvidia.log 2>/dev/null
if [ "$NEED_REBOOT" = "1" ]; then
  echo "== [重要] modeset 已改为 1，请执行 sudo reboot，重启后 X 服务会自动拉起 =="
fi
echo "== 完成，请把上面全部输出发回 =="
```

### B2. 重启（仅当脚本提示需要时）

如果脚本输出里出现 `modeset 已改为 1`，请执行：

```bash
sudo reboot
```

重启后 `xserver-nvidia` 服务会自动拉起。

### B3. 修改程序配置

**把方案 A 里的 `offgpu=1` 去掉**，恢复让浏览器内核使用显卡加速（这台机器有 4090，应该用硬件加速）。

同时建议保留更高的文件句柄上限（当前 1024 偏低），在启动脚本里加：

```bash
ulimit -n 65535
export DISPLAY=:0
./你的程序名 -RenderOffScreen [其他原有参数]
```

> 说明：我们的插件在 `DISPLAY` 为空时会自动设为 `:0`，所以理论上不 export 也能工作；
> 但显式设置更稳妥，避免启动方式（systemd 服务、supervisor 等）不同带来的差异。

---

## 1. 部署完成的验收标准

请逐条确认，把输出发回：

| # | 检查命令 | 期望结果 |
|---|---|---|
| 1 | `cat /sys/module/nvidia_drm/parameters/modeset` | `Y` |
| 2 | `systemctl status xserver-nvidia` | `active (running)` |
| 3 | `ls -l /tmp/.X11-unix/` | 出现 `X0` |
| 4 | `DISPLAY=:0 xdpyinfo \| head -5` | 正常打印屏幕信息 |
| 5 | `DISPLAY=:0 glxinfo -B \| grep -E 'OpenGL renderer\|direct rendering'` | renderer 必须是 **`NVIDIA ...`**，且 `direct rendering: Yes`。**出现 `llvmpipe` 即失败**（说明挂到了板载显卡或软件光栅） |
| 6 | 程序启动后 `nvidia-smi pmon -c 5` | 能看到 `WebNativeBrowserHelper` 进程 |
| 7 | `Saved/Logs/cef/WebNativeBrowser.log` | 出现 `CEF initialized, Chromium ...` 和 `BrowserCreated ...` |
| 8 | `Saved/Logs/cef/cef.log` | 不再出现 `Missing X server or $DISPLAY` / `GPU process exited unexpectedly` |

---

## 2. 常见问题

| 现象 | 原因与处理 |
|---|---|
| `glxinfo: command not found` | 未装 `mesa-utils`。Ubuntu：`sudo apt install -y mesa-utils`（你们当前机器就缺这个，导致无法验证 GL 路径，建议先装上） |
| 第 5 项出现 `llvmpipe` | Xorg 挂到了板载 ASPEED 上。检查 `/etc/X11/xorg.conf` 的 `BusID` 是否为 NVIDIA 的地址，改完 `sudo systemctl restart xserver-nvidia` |
| `xdpyinfo` 报 `No protocol specified` | X 访问控制未放行。本方案已用 `-ac` 规避；若需更严格，改为 `xhost +SI:localuser:<运行用户>` |
| Xorg 日志报 `Failed to load module "nvidia"` | `nvidia_drv.so` 缺失，需要重装 NVIDIA 驱动包（`--no-x-check` 静默安装即可） |
| Xorg 日志报 `Server is already active for display 0` | 残留 socket。`rm -f /tmp/.X11-unix/X0 /tmp/.X0-lock` 后重启服务 |
| 以后机器上装了桌面环境 | 显示管理器会抢占 `:0`。把本方案的 `:0` 改成 `:1`，或禁用显示管理器 |
| 程序仍起不来 | 采集 `Saved/Logs/cef/cef.log` 与 UE 主日志，加配置 `[WebNative] cef_args=--enable-logging=stderr --v=1` 后重启一次，把完整日志发回 |

---

## 3. 备注

- **Xvfb 不能用于方案 B**：它是纯软件光栅，浏览器内核的 GPU 子进程仍然会崩。方案 A 只是为了快速验证，长期部署必须用真 Xorg。
- **不要升级/更换 NVIDIA 驱动**：你们当前的 580.95.05 版本很新，日志显示 UE 的 Vulkan 与 DMA-BUF 加速初始化全部成功，显卡侧没有问题，本次故障与驱动无关。
- 环境检测报告中有一项 `FAIL: no Vulkan ICD JSON registered` 是**检测脚本的误报**，你们的 Vulkan 注册是正常的（`/etc/vulkan/icd.d/nvidia_icd.json` 存在且 `vulkaninfo` 能枚举出两张 4090），不必处理。
