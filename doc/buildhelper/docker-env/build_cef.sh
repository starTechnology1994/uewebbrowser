#!/bin/bash
# =============================================================================
# build_cef.sh
# 编译 CEF (libcef.so) 的 x64 和 arm64 版本
#
# 使用方法(在容器内执行):
#   bash build_cef.sh x64      # 只编译 x64
#   bash build_cef.sh arm64    # 只编译 arm64
#   bash build_cef.sh all      # 编译两者(默认)
#
# 前置条件: setup_cef_build_env.sh 已执行完成
# 编译时间: 首次约 2-4 小时/架构,增量约 5-30 分钟
# =============================================================================
set -euo pipefail

# -----------------------------------------------------------------------------
# 配置
# -----------------------------------------------------------------------------
CHROMIUM_SRC="/work/cefbuild/chromium/src"
OUT_X64="${CHROMIUM_SRC}/out/Release_GN_x64"
OUT_ARM64="${CHROMIUM_SRC}/out/Release_GN_arm64"
TARGET="${1:-all}"

# ninja 并发数: 默认用所有 CPU 核心
NINJA_JOBS=$(nproc 2>/dev/null || echo 8)

echo "============================================================"
echo "CEF 编译脚本"
echo "  目标: ${TARGET}"
echo "  并发: ${NINJA_JOBS} jobs"
echo "============================================================"

# -----------------------------------------------------------------------------
# 编译函数
# -----------------------------------------------------------------------------
build_x64() {
    echo ""
    echo "=========================================="
    echo "[1/2] 编译 x86_64 libcef.so..."
    echo "=========================================="
    if [ ! -f "${OUT_X64}/args.gn" ]; then
        echo "[ERROR] ${OUT_X64}/args.gn 不存在,请先运行 setup_cef_build_env.sh"
        exit 1
    fi
    cd "${CHROMIUM_SRC}"
    ninja -j"${NINJA_JOBS}" -C "${OUT_X64}" libcef
    echo "[OK] x64 编译完成: ${OUT_X64}/libcef.so"
    ls -lh "${OUT_X64}/libcef.so"
    file "${OUT_X64}/libcef.so"
}

build_arm64() {
    echo ""
    echo "=========================================="
    echo "[2/2] 编译 arm64 libcef.so..."
    echo "=========================================="
    if [ ! -f "${OUT_ARM64}/args.gn" ]; then
        echo "[ERROR] ${OUT_ARM64}/args.gn 不存在,请先运行 setup_cef_build_env.sh"
        exit 1
    fi
    cd "${CHROMIUM_SRC}"
    ninja -j"${NINJA_JOBS}" -C "${OUT_ARM64}" libcef
    echo "[OK] arm64 编译完成: ${OUT_ARM64}/libcef.so"
    ls -lh "${OUT_ARM64}/libcef.so"
    file "${OUT_ARM64}/libcef.so"
}

# -----------------------------------------------------------------------------
# 执行
# -----------------------------------------------------------------------------
case "${TARGET}" in
    x64)
        build_x64
        ;;
    arm64)
        build_arm64
        ;;
    all)
        build_x64
        build_arm64
        ;;
    *)
        echo "用法: bash build_cef.sh [x64|arm64|all]"
        echo "  x64    只编译 x86_64"
        echo "  arm64  只编译 arm64"
        echo "  all    编译两者(默认)"
        exit 1
        ;;
esac

echo ""
echo "============================================================"
echo "CEF 编译全部完成!"
echo "============================================================"
echo ""
echo "产物位置:"
echo "  x64:   ${OUT_X64}/libcef.so"
echo "  arm64: ${OUT_ARM64}/libcef.so"
echo ""
echo "下一步: 编译 helper 子进程"
echo "  cd /work/cefbuild/fa_sdk && bash build_helper.sh"
