#!/bin/bash
# =============================================================================
# build_vulkan_loader.sh
# 在 CEF Docker 容器内编译 GLIBC 2.17 兼容的 libvulkan.so.1
#
# 使用方法(在 Docker 容器内执行):
#   bash build_vulkan_loader.sh
#
# 产物:
#   /work/vulkan_loader/out/x86_64/libvulkan.so.1
#   /work/vulkan_loader/out/arm64/libvulkan.so.1
#
# 编译时间: 约 2-5 分钟
# =============================================================================
set -euo pipefail

VK_ROOT="/work/vulkan_loader"
OUT_X64="${VK_ROOT}/out/x86_64"
OUT_ARM64="${VK_ROOT}/out/arm64"

echo "============================================================"
echo "Vulkan-Loader GLIBC 2.17 兼容编译"
echo "============================================================"

# -----------------------------------------------------------------------------
# 1. 准备源码
# -----------------------------------------------------------------------------
mkdir -p "${VK_ROOT}/src"
cd "${VK_ROOT}/src"

# Vulkan-Headers (只需要头文件, 约 5 MB)
if [ ! -d "Vulkan-Headers/.git" ]; then
    echo "[1/5] 拉取 Vulkan-Headers..."
    git clone --depth 1 --branch v1.3.280 https://github.com/KhronosGroup/Vulkan-Headers.git
else
    echo "[1/5] Vulkan-Headers 已存在, 跳过"
fi

# Vulkan-Loader
if [ ! -d "Vulkan-Loader/.git" ]; then
    echo "[2/5] 拉取 Vulkan-Loader..."
    git clone --depth 1 --branch v1.3.280 https://github.com/KhronosGroup/Vulkan-Loader.git
else
    echo "[2/5] Vulkan-Loader 已存在, 跳过"
fi

VK_HEADERS="${VK_ROOT}/src/Vulkan-Headers"
VK_LOADER="${VK_ROOT}/src/Vulkan-Loader"

# -----------------------------------------------------------------------------
# 2. 安装 Vulkan-Headers (cmake 配置包)
# -----------------------------------------------------------------------------
echo "[3/5] 安装 Vulkan-Headers..."
HEADERS_INSTALL="${VK_ROOT}/headers_install"
rm -rf "${HEADERS_INSTALL}"
cmake -S "${VK_HEADERS}" -B "${VK_ROOT}/build_headers" \
    -DCMAKE_INSTALL_PREFIX="${HEADERS_INSTALL}"
cmake --install "${VK_ROOT}/build_headers"
echo "[OK] Vulkan-Headers 已安装到 ${HEADERS_INSTALL}"

# -----------------------------------------------------------------------------
# 3. 编译 x86_64
# -----------------------------------------------------------------------------
echo "[4/5] 编译 x86_64..."
rm -rf "${OUT_X64}"
cmake -S "${VK_LOADER}" -B "${OUT_X64}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="${HEADERS_INSTALL}" \
    -DUPDATE_DEPS=OFF \
    -DBUILD_TESTS=OFF \
    -DBUILD_WSI_XCB_SUPPORT=ON \
    -DBUILD_WSI_XLIB_SUPPORT=ON \
    -DBUILD_WSI_WAYLAND_SUPPORT=OFF \
    -DCMAKE_C_FLAGS="-static-libgcc" \
    -DCMAKE_CXX_FLAGS="-static-libgcc"
cmake --build "${OUT_X64}" --target vulkan -- -j$(nproc)

# 产物位置：CMake 输出在 loader/ 子目录下（libvulkan.so.1.3.280）。
# 注意：cmake --build 后 find 可能先找到 OUT_X64 根目录下的旧副本，
# 所以这里直接定位到 loader/ 下的实际编译产物。
X64_SO="${OUT_X64}/loader/libvulkan.so.1.3.280"
if [ ! -f "${X64_SO}" ]; then
    # 部分版本输出 libvulkan.so 没有 .1.3.280 后缀
    X64_SO=$(find "${OUT_X64}/loader" -name "libvulkan.so*" -type f 2>/dev/null | head -1)
fi
if [ -z "${X64_SO}" ] || [ ! -f "${X64_SO}" ]; then
    echo "[ERROR] 找不到 x86_64 libvulkan.so"
    exit 1
fi
rm -f "${OUT_X64}/libvulkan.so.1"
cp "${X64_SO}" "${OUT_X64}/libvulkan.so.1"
echo "[OK] x86_64: ${OUT_X64}/libvulkan.so.1"
ls -lh "${OUT_X64}/libvulkan.so.1"
file "${OUT_X64}/libvulkan.so.1"

# -----------------------------------------------------------------------------
# 4. 编译 arm64
# -----------------------------------------------------------------------------
echo "[5/5] 编译 arm64..."

# arm64 交叉编译使用系统 multiarch 库 (libc/libstdc++ 来自 g++-aarch64-linux-gnu,
# X11/XCB 来自 ports.ubuntu.com 的 arm64 包), 不再使用 Chromium sysroot
# (sysroot 缺少 X11 头文件, 导致 WSI 符号缺失)
CLANG_BIN="/work/cefbuild/chromium/src/third_party/llvm-build/Release+Asserts/bin"
if [ ! -f "${CLANG_BIN}/clang" ]; then
    echo "[WARN] Chromium clang 不存在, 跳过 arm64 编译"
    echo "       请先运行 setup_cef_build_env.sh 初始化环境"
else
    # 多架构 arm64 X11/XCB 库 (确保已安装)
    if [ ! -f /usr/lib/aarch64-linux-gnu/libX11.so ]; then
        echo "[INFO] 安装 arm64 X11/XCB 开发包..."
        dpkg --add-architecture arm64 2>/dev/null || true
        apt-get update -qq 2>/dev/null || true
        apt-get install -y --no-install-recommends \
            libx11-dev:arm64 libxcb1-dev:arm64 \
            libxau-dev:arm64 libxdmcp-dev:arm64 2>/dev/null || true
    fi

    export CC="${CLANG_BIN}/clang"
    export CXX="${CLANG_BIN}/clang++"
    # 告诉 pkg-config 使用 arm64 库路径
    export PKG_CONFIG_PATH=/usr/lib/aarch64-linux-gnu/pkgconfig
    export PKG_CONFIG_SYSROOT_DIR=/

    rm -rf "${OUT_ARM64}"
    cmake -S "${VK_LOADER}" -B "${OUT_ARM64}" \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_PREFIX_PATH="${HEADERS_INSTALL}" \
        -DUPDATE_DEPS=OFF \
        -DBUILD_TESTS=OFF \
        -DBUILD_WSI_XCB_SUPPORT=ON \
        -DBUILD_WSI_XLIB_SUPPORT=ON \
        -DBUILD_WSI_WAYLAND_SUPPORT=OFF \
        -DCMAKE_C_FLAGS="--target=aarch64-linux-gnu -static-libgcc" \
        -DCMAKE_CXX_FLAGS="--target=aarch64-linux-gnu -static-libgcc"
    cmake --build "${OUT_ARM64}" --target vulkan -- -j$(nproc)

    # 编译产物在 loader/ 子目录下
    ARM64_SO="${OUT_ARM64}/loader/libvulkan.so.1.3.280"
    if [ ! -f "${ARM64_SO}" ]; then
        ARM64_SO=$(find "${OUT_ARM64}/loader" -name "libvulkan.so*" -type f 2>/dev/null | head -1)
    fi
    if [ -n "${ARM64_SO}" ] && [ -f "${ARM64_SO}" ]; then
        rm -f "${OUT_ARM64}/libvulkan.so.1"
        cp "${ARM64_SO}" "${OUT_ARM64}/libvulkan.so.1"
        echo "[OK] arm64: ${OUT_ARM64}/libvulkan.so.1"
        ls -lh "${OUT_ARM64}/libvulkan.so.1"
        file "${OUT_ARM64}/libvulkan.so.1"
    else
        echo "[ERROR] 找不到 arm64 libvulkan.so"
    fi
fi

# -----------------------------------------------------------------------------
# 4. 验证 GLIBC 版本
# -----------------------------------------------------------------------------
echo ""
echo "[6/6] 验证 GLIBC 兼容性..."
echo ""
echo "x86_64 需要的 GLIBC 版本:"
strings "${OUT_X64}/libvulkan.so.1" | grep -E "GLIBC_[0-9]" | sort -Vu
echo ""
if [ -f "${OUT_ARM64}/libvulkan.so.1" ]; then
    echo "arm64 需要的 GLIBC 版本:"
    strings "${OUT_ARM64}/libvulkan.so.1" | grep -E "GLIBC_[0-9]" | sort -Vu
fi

echo ""
echo "============================================================"
echo "编译完成!"
echo "============================================================"
echo ""
echo "产物位置:"
echo "  x86_64: ${OUT_X64}/libvulkan.so.1"
echo "  arm64:  ${OUT_ARM64}/libvulkan.so.1"
echo ""
echo "下一步: 复制替换到插件目录"
echo "  UE51: Plugins/WebNativeBrowser/Source/ThirdParty/CEF/Linux/"
echo "  UE53: Plugins/WebNativeBrowser/Source/ThirdParty/CEF/Linux/"
echo ""
