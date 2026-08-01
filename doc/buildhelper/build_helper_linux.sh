#!/bin/bash
set -e

LLVM_BIN=/work/cefbuild/chromium/src/third_party/llvm-build/Release+Asserts/bin
OUTDIR_X64=/work/cefbuild/chromium/src/out/Release_GN_x64
OUTDIR_ARM64=/work/cefbuild/chromium/src/out/Release_GN_arm64
CEF_SDK=/work/cefbuild/fa_sdk

# x86_64 和 arm64 都使用 Chromium 自带的 Debian Bullseye sysroot
# (路径: chromium/src/build/linux/debian_bullseye_{amd64,arm64}-sysroot)
# 这样可以确保链接的是 GLIBC 2.31(及以下),避免从宿主系统拉入 GLIBC 2.35 的符号,
# 同时兼容麒麟 V10 (GLIBC 2.31) 和 UOS Server 20 (GLIBC 2.28)。
# 注意: 不要用 /usr/x86_64-linux-gnu 或 /usr/aarch64-linux-gnu,
# 它们的 libc.so 用绝对路径会和 --sysroot 叠加失败。
X64_SYSROOT=../chromium/src/build/linux/debian_bullseye_amd64-sysroot
ARM64_SYSROOT=../chromium/src/build/linux/debian_bullseye_arm64-sysroot

echo "=========================================="
echo "Building Linux x86_64 helper (clang/libc++)..."
echo "=========================================="
cd "$CEF_SDK"
$LLVM_BIN/clang++ --sysroot=$X64_SYSROOT --gcc-toolchain=$X64_SYSROOT/usr -std=c++17 -O2 -g0 \
  -fno-exceptions -fno-rtti \
  -nostdinc++ -nostdlib++ \
  -isystem ../chromium/src/third_party/libc++/src/include \
  -isystem ../chromium/src/third_party/libc++abi/src/include \
  -I../chromium/src -I$OUTDIR_X64/gen -I../chromium/src/buildtools/third_party/libc++ \
  -I../cef -I../cef/include -I$OUTDIR_X64/gen/cef \
  -DWRAPPING_CEF_SHARED \
  -D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_EXTENSIVE \
  -D_LIBCPP_DISABLE_VISIBILITY_ANNOTATIONS \
  -D_LIBCXXABI_DISABLE_VISIBILITY_ANNOTATIONS \
  -D_GNU_SOURCE -DNDEBUG \
  -o WebNativeBrowserHelper \
  WebNativeBrowserHelper.cpp \
  $OUTDIR_X64/obj/cef/libcef_dll_wrapper.a \
  -L$OUTDIR_X64 -l:libcef_wn.so \
  $OUTDIR_X64/obj/buildtools/third_party/libc++/libc++.a \
  $OUTDIR_X64/obj/buildtools/third_party/libc++abi/libc++abi.a \
  -lpthread -ldl \
  -Wl,-rpath,'$ORIGIN' \
  -fuse-ld=lld \
  -pthread -fPIC

echo "x86_64 SUCCESS: $CEF_SDK/WebNativeBrowserHelper"
file WebNativeBrowserHelper

echo ""
echo "=========================================="
echo "Building Linux arm64 helper (clang/libc++)..."
echo "=========================================="
# arm64 交叉编译: 需要 --target + --sysroot (Chromium 自带 sysroot)
# 注意: 不能用 -isystem 指向 $OUTDIR_ARM64/gen/third_party/libc++/src/include,
# 否则 #include_next <string.h> 会递归找到同一个 wrapper。
# 用 -I$OUTDIR_ARM64/gen 即可让 __config_site 被找到 (和 x64 一致)。
$LLVM_BIN/clang++ --target=aarch64-linux-gnu --sysroot=$ARM64_SYSROOT --gcc-toolchain=$ARM64_SYSROOT/usr -std=c++17 -O2 -g0 \
  -fno-exceptions -fno-rtti \
  -nostdinc++ -nostdlib++ \
  -isystem ../chromium/src/third_party/libc++/src/include \
  -isystem ../chromium/src/third_party/libc++abi/src/include \
  -I../chromium/src -I$OUTDIR_ARM64/gen -I../chromium/src/buildtools/third_party/libc++ \
  -I../cef -I../cef/include -I$OUTDIR_ARM64/gen/cef \
  -DWRAPPING_CEF_SHARED \
  -D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_EXTENSIVE \
  -D_LIBCPP_DISABLE_VISIBILITY_ANNOTATIONS \
  -D_LIBCXXABI_DISABLE_VISIBILITY_ANNOTATIONS \
  -D_GNU_SOURCE -DNDEBUG \
  -o WebNativeBrowserHelper_arm64 \
  WebNativeBrowserHelper.cpp \
  $OUTDIR_ARM64/obj/cef/libcef_dll_wrapper.a \
  -L$OUTDIR_ARM64 -l:libcef_wn.so \
  $OUTDIR_ARM64/obj/buildtools/third_party/libc++/libc++.a \
  $OUTDIR_ARM64/obj/buildtools/third_party/libc++abi/libc++abi.a \
  -lpthread -ldl \
  -Wl,-rpath,'$ORIGIN' \
  -fuse-ld=lld \
  -pthread -fPIC

echo "arm64 SUCCESS: $CEF_SDK/WebNativeBrowserHelper_arm64"
file WebNativeBrowserHelper_arm64

echo ""
echo "=========================================="
echo "DONE! Both helpers compiled."
echo "=========================================="
