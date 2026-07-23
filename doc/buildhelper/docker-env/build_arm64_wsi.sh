#!/bin/bash
set -euo pipefail
CLANG_BIN=/work/cefbuild/chromium/src/third_party/llvm-build/Release+Asserts/bin
export CC="${CLANG_BIN}/clang"
export CXX="${CLANG_BIN}/clang++"
OUT=/work/vulkan_loader/out/arm64
HEADERS_INSTALL=/work/vulkan_loader/headers_install
VK_LOADER=/work/vulkan_loader/src/Vulkan-Loader

rm -rf "${OUT}"

# Cross-compilation: tell pkg-config to use arm64 paths
export PKG_CONFIG_PATH=/usr/lib/aarch64-linux-gnu/pkgconfig
export PKG_CONFIG_SYSROOT_DIR=/

echo "[1/3] cmake configure..."
cmake -S "${VK_LOADER}" -B "${OUT}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="${HEADERS_INSTALL}" \
    -DUPDATE_DEPS=OFF \
    -DBUILD_TESTS=OFF \
    -DBUILD_WSI_XCB_SUPPORT=ON \
    -DBUILD_WSI_XLIB_SUPPORT=ON \
    -DBUILD_WSI_WAYLAND_SUPPORT=OFF \
    -DCMAKE_C_FLAGS='--target=aarch64-linux-gnu -static-libgcc' \
    -DCMAKE_CXX_FLAGS='--target=aarch64-linux-gnu -static-libgcc' \
    2>&1 | grep -iE 'X11|XCB|XLIB|WSI|error|warning|found|Library' | head -20

echo "[2/3] cmake build..."
cmake --build "${OUT}" --target vulkan -- -j$(nproc) 2>&1 | tail -10

echo "[3/3] Verify..."
ARM64_SO=$(find "${OUT}" -name 'libvulkan.so*' -type f 2>/dev/null | head -1)
if [ -n "${ARM64_SO}" ]; then
    echo "Found: ${ARM64_SO}"
    ls -la "${ARM64_SO}"
    echo "WSI symbols:"
    nm -D "${ARM64_SO}" | grep -i 'Xlib\|Xcb\|CreateSurface' | head -10
else
    echo "NO LIBRARY FOUND in ${OUT}"
    find "${OUT}" -maxdepth 3 -type f 2>/dev/null | head -20
fi
