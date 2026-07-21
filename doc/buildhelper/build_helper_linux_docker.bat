@echo off
REM ============================================================
REM Build WebNativeBrowserHelper for Linux (x86_64 and arm64)
REM Must be run INSIDE the fa-cef-build-v3 Docker container.
REM
REM From host (Windows):
REM   docker cp Plugins/WebNativeBrowser/Source/WebNativeBrowserHelper/Private/WebNativeBrowserHelper.cpp fa-cef-build-v3:/work/cefbuild/fa_sdk/
REM   docker exec fa-cef-build-v3 bash /work/cefbuild/fa_sdk/build_helper.sh
REM
REM Output (copy back to host after build):
REM   x86_64: Binaries/ThirdParty/CEF/Linux/x86_64/WebNativeBrowserHelper
REM   arm64:  Binaries/ThirdParty/CEF/Linux/arm64/WebNativeBrowserHelper
REM ============================================================

set LLVM_BIN=/work/cefbuild/chromium/src/third_party/llvm-build/Release+Asserts/bin
set OUTDIR_X64=/work/cefbuild/chromium/src/out/Release_GN_x64
set OUTDIR_ARM64=/work/cefbuild/chromium/src/out/Release_GN_arm64
set CEF_SDK=/work/cefbuild/fa_sdk
set X64_SYSROOT=../chromium/src/build/linux/debian_bullseye_amd64-sysroot
set ARM64_SYSROOT=../chromium/src/build/linux/debian_bullseye_arm64-sysroot

echo ==========================================
echo Building Linux x86_64 helper (clang/libc++)...
echo ==========================================
cd %CEF_SDK%
%LLVM_BIN%/clang++ --sysroot=%X64_SYSROOT% --gcc-toolchain=%X64_SYSROOT%/usr -std=c++17 -O2 -g0 ^
  -fno-exceptions -fno-rtti ^
  -nostdinc++ -nostdlib++ ^
  -isystem ../chromium/src/third_party/libc++/src/include ^
  -isystem ../chromium/src/third_party/libc++abi/src/include ^
  -I../chromium/src -I%OUTDIR_X64%/gen -I../chromium/src/buildtools/third_party/libc++ ^
  -I../cef -I../cef/include -I%OUTDIR_X64%/gen/cef ^
  -DWRAPPING_CEF_SHARED ^
  -D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_EXTENSIVE ^
  -D_LIBCPP_DISABLE_VISIBILITY_ANNOTATIONS ^
  -D_LIBCXXABI_DISABLE_VISIBILITY_ANNOTATIONS ^
  -D_GNU_SOURCE -DNDEBUG ^
  -o WebNativeBrowserHelper ^
  WebNativeBrowserHelper.cpp ^
  %OUTDIR_X64%/obj/cef/libcef_dll_wrapper.a ^
  -L%OUTDIR_X64% -lcef ^
  %OUTDIR_X64%/obj/buildtools/third_party/libc++/libc++.a ^
  %OUTDIR_X64%/obj/buildtools/third_party/libc++abi/libc++abi.a ^
  -lpthread -ldl ^
  -Wl,-rpath,'$ORIGIN' ^
  -fuse-ld=lld ^
  -pthread -fPIC

if %ERRORLEVEL% NEQ 0 (
    echo ERROR: x86_64 build failed!
    exit /b 1
)
echo x86_64 SUCCESS: %CEF_SDK%/WebNativeBrowserHelper
file WebNativeBrowserHelper

echo.
echo ==========================================
echo Building Linux arm64 helper (clang/libc++)...
echo ==========================================
REM arm64 交叉编译: 需要 --target + --sysroot (Chromium 自带 sysroot)
REM 注意: 不能用 -isystem 指向 %OUTDIR_ARM64%/gen/third_party/libc++/src/include,
REM 否则 #include_next ^<string.h^> 会递归找到同一个 wrapper。
REM 用 -I%OUTDIR_ARM64%/gen 即可让 __config_site 被找到 (和 x64 一致)。
%LLVM_BIN%/clang++ --target=aarch64-linux-gnu --sysroot=%ARM64_SYSROOT% -std=c++17 -O2 -g0 ^
  -fno-exceptions -fno-rtti ^
  -nostdinc++ -nostdlib++ ^
  -isystem ../chromium/src/third_party/libc++/src/include ^
  -isystem ../chromium/src/third_party/libc++abi/src/include ^
  -I../chromium/src -I%OUTDIR_ARM64%/gen -I../chromium/src/buildtools/third_party/libc++ ^
  -I../cef -I../cef/include -I%OUTDIR_ARM64%/gen/cef ^
  -DWRAPPING_CEF_SHARED ^
  -D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_EXTENSIVE ^
  -D_LIBCPP_DISABLE_VISIBILITY_ANNOTATIONS ^
  -D_LIBCXXABI_DISABLE_VISIBILITY_ANNOTATIONS ^
  -D_GNU_SOURCE -DNDEBUG ^
  -o WebNativeBrowserHelper_arm64 ^
  WebNativeBrowserHelper.cpp ^
  %OUTDIR_ARM64%/obj/cef/libcef_dll_wrapper.a ^
  -L%OUTDIR_ARM64% -lcef ^
  %OUTDIR_ARM64%/obj/buildtools/third_party/libc++/libc++.a ^
  %OUTDIR_ARM64%/obj/buildtools/third_party/libc++abi/libc++abi.a ^
  -lpthread -ldl ^
  -Wl,-rpath,'$ORIGIN' ^
  -fuse-ld=lld ^
  -pthread -fPIC

if %ERRORLEVEL% NEQ 0 (
    echo ERROR: arm64 build failed!
    exit /b 1
)
echo arm64 SUCCESS: %CEF_SDK%/WebNativeBrowserHelper_arm64
file WebNativeBrowserHelper_arm64

echo.
echo ==========================================
echo DONE! Both helpers compiled.
echo ==========================================
echo Copy them to the plugin directories:
echo   x86_64: Binaries/ThirdParty/CEF/Linux/x86_64/WebNativeBrowserHelper
echo   arm64:  Binaries/ThirdParty/CEF/Linux/arm64/WebNativeBrowserHelper
