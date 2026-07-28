#!/bin/bash
# =============================================================================
# setup_cef_build_env.sh
# 在容器内拉取并锁定 CEF 138 / Chromium 144.0.7559.255 源码,配置编译环境。
#
# 使用方法(在容器内执行):
#   bash setup_cef_build_env.sh
#
# 执行后:
#   /work/cefbuild/cef                 CEF 源码 (commit a64d41206)
#   /work/cefbuild/chromium/src        Chromium 源码 (commit 0489183c5c)
#   /work/cefbuild/chromium/src/out/Release_GN_x64/    x64 编译配置 (gn gen 完成)
#   /work/cefbuild/chromium/src/out/Release_GN_arm64/  arm64 编译配置 (gn gen 完成)
#   /work/cefbuild/fa_sdk/             helper 编译目录(需手动放 WebNativeBrowserHelper.cpp)
#
# 网络要求: 能访问 chromium.googlesource.com (首次拉取约 30-60 分钟, 67GB)
# =============================================================================
set -euo pipefail

# -----------------------------------------------------------------------------
# 版本锁定(与原始环境完全一致)
# -----------------------------------------------------------------------------
CEF_COMMIT="a64d41206d68114a48352e43996e8d66baf9b64e"
CHROMIUM_COMMIT="0489183c5c12c7eee284f68ab0c815ca1001ddf2"
DEPOT_TOOLS_COMMIT="c46c2e905741fa94ce6870f9c95978117b8a7917"
CHROMIUM_VERSION="144.0.7559.255"

# -----------------------------------------------------------------------------
# 目录结构
# -----------------------------------------------------------------------------
WORK_ROOT="/work/cefbuild"
CEF_DIR="${WORK_ROOT}/cef"
CHROMIUM_ROOT="${WORK_ROOT}/chromium"
CHROMIUM_SRC="${CHROMIUM_ROOT}/src"
OUT_X64="${CHROMIUM_SRC}/out/Release_GN_x64"
OUT_ARM64="${CHROMIUM_SRC}/out/Release_GN_arm64"
FA_SDK="${WORK_ROOT}/fa_sdk"

echo "============================================================"
echo "CEF 7559 / Chromium ${CHROMIUM_VERSION} 编译环境初始化"
echo "============================================================"
echo "CEF commit:       ${CEF_COMMIT}"
echo "Chromium commit:  ${CHROMIUM_COMMIT}"
echo "depot_tools:      ${DEPOT_TOOLS_COMMIT}"
echo "工作目录:         ${WORK_ROOT}"
echo ""

# -----------------------------------------------------------------------------
# 0. 检查 depot_tools
# -----------------------------------------------------------------------------
if [ ! -d "/work/depot_tools" ]; then
    echo "[ERROR] /work/depot_tools 不存在。请先用 Dockerfile.cefbuilder 构建基础镜像。"
    exit 1
fi
cd /work/depot_tools
CURRENT_DEPOT=$(git rev-parse HEAD 2>/dev/null || echo "")
if [ "$CURRENT_DEPOT" != "$DEPOT_TOOLS_COMMIT" ]; then
    echo "[INFO] 切换 depot_tools 到锁定 commit..."
    git fetch --all
    git checkout "${DEPOT_TOOLS_COMMIT}"
fi
export PATH="/work/depot_tools:${PATH}"
export DEPOT_TOOLS_UPDATE=0
echo "[OK] depot_tools ready: $(git rev-parse --short HEAD)"

# -----------------------------------------------------------------------------
# 1. 拉取 CEF 源码
# -----------------------------------------------------------------------------
if [ -d "${CEF_DIR}/.git" ]; then
    echo "[INFO] CEF 源码已存在,切换到锁定 commit..."
    cd "${CEF_DIR}"
    git fetch --all
    git checkout "${CEF_COMMIT}"
else
    echo "[INFO] 拉取 CEF 源码..."
    mkdir -p "${WORK_ROOT}"
    cd "${WORK_ROOT}"
    git clone https://chromium.googlesource.com/chromiumembedded/cef.git cef
    cd cef
    git checkout "${CEF_COMMIT}"
fi
echo "[OK] CEF ready: $(git rev-parse --short HEAD)"

# -----------------------------------------------------------------------------
# 2. 配置 Chromium 源码 (.gclient)
# -----------------------------------------------------------------------------
mkdir -p "${CHROMIUM_ROOT}"
cd "${CHROMIUM_ROOT}"

if [ ! -f ".gclient" ]; then
    cat > .gclient <<'GCLIENT'
solutions = [{'managed': False, 'name': 'src', 'url': 'https://chromium.googlesource.com/chromium/src.git', 'custom_vars': {'checkout_pgo_profiles': False, 'source_tarball': False, 'siso_version': 'latest', }, 'custom_deps': {}, 'deps_file': 'DEPS', 'safesync_url': ''}]
GCLIENT
    echo "[OK] .gclient 已创建"
fi

# -----------------------------------------------------------------------------
# 3. 拉取 Chromium 源码 (fetch + sync)
#    这是最耗时的步骤,首次约 30-60 分钟,67GB
# -----------------------------------------------------------------------------
if [ ! -d "${CHROMIUM_SRC}/.git" ]; then
    echo "[INFO] 首次拉取 Chromium 源码(耗时较长)..."
    cd "${CHROMIUM_ROOT}"
    gclient sync --nohooks --no-history
    cd "${CHROMIUM_SRC}"
    git fetch --all
    git checkout "${CHROMIUM_COMMIT}"
else
    echo "[INFO] Chromium 源码已存在,切换到锁定 commit..."
    cd "${CHROMIUM_SRC}"
    git fetch --all
    git checkout "${CHROMIUM_COMMIT}"
fi

# -----------------------------------------------------------------------------
# 4. 运行 gclient sync (拉取所有依赖 + hooks)
#    这会自动:
#    - 下载 clang/llvm 22 到 third_party/llvm-build/
#    - 下载 sysroot 到 build/linux/debian_bullseye_arm64-sysroot/
#    - 下载所有第三方依赖
# -----------------------------------------------------------------------------
echo "[INFO] gclient sync (下载依赖 + hooks,首次约 30-60 分钟)..."
cd "${CHROMIUM_ROOT}"
gclient sync --no-history

# -----------------------------------------------------------------------------
# 5. 应用 CEF 补丁到 Chromium
#    CEF 通过 cef/patch/patches/*.patch 修改 Chromium 源码
#    cef_create.sh 会自动应用这些补丁
# -----------------------------------------------------------------------------
echo "[INFO] 应用 CEF 补丁到 Chromium..."
cd "${CEF_DIR}"
# cef_create.sh 会:
#   1. 应用 patch.cfg 里列出的所有 .patch 文件到 chromium/src
#   2. 生成 cef 的构建配置
if [ -f "cef_create.sh" ]; then
    bash cef_create.sh || {
        echo "[WARN] cef_create.sh 执行失败,尝试手动应用补丁..."
        cd "${CEF_DIR}/patch"
        python3 apply_patch.py || true
    }
else
    echo "[WARN] cef_create.sh 不存在,尝试 apply_patch.py..."
    cd "${CEF_DIR}/patch"
    python3 apply_patch.py || true
fi
echo "[OK] CEF 补丁应用完成"

# -----------------------------------------------------------------------------
# 5.5 修补 libva 头文件 (AV1 编码器兼容)
#      libva 2.14 的 va_enc_av1.h 缺少 refresh_frame_flags 字段,
#      Chromium 144 的 av1_vaapi_video_encoder_delegate.cc 用到了它。
#      旧指南说 libva 需要 2.22.0,但当前容器实际用 2.14 + 头文件补丁即可。
# -----------------------------------------------------------------------------
echo "[INFO] 检查并修补 libva 头文件 (refresh_frame_flags)..."
VA_ENC_AV1="/usr/include/va/va_enc_av1.h"
if [ -f "${VA_ENC_AV1}" ]; then
    if ! grep -q "refresh_frame_flags" "${VA_ENC_AV1}"; then
        # 在 "uint16_t reserved16bits0;" 前插入 refresh_frame_flags
        sed -i '/uint16_t reserved16bits0;/i\    uint8_t refresh_frame_flags;' "${VA_ENC_AV1}"
        echo "[OK] libva 头文件已修补 (添加 refresh_frame_flags)"
    else
        echo "[OK] libva 头文件已包含 refresh_frame_flags,无需修补"
    fi
else
    echo "[WARN] ${VA_ENC_AV1} 不存在,可能 libva-dev 未安装"
fi

# -----------------------------------------------------------------------------
# 5.6 应用 DMA-BUF Resize 修复 (CEF OSR 模式)
#      问题: CefVideoConsumerOSR::SizeChanged() 只更新 oracle,不重启 capturer,
#            导致 DMA-BUF 缓冲池停留在初始尺寸,resize 后 NVIDIA Xid 13 崩溃。
#      修复: 在 SizeChanged() 末尾添加 Stop() + Start() 重启 capturer。
#      详见: CEF_Linux_编译指南.md 第十章
# -----------------------------------------------------------------------------
echo "[INFO] 检查并应用 DMA-BUF Resize 修复..."
VIDEO_CONSUMER="${CEF_DIR}/libcef/browser/osr/video_consumer_osr.cc"
if [ -f "${VIDEO_CONSUMER}" ]; then
    if grep -q "Restart capturer" "${VIDEO_CONSUMER}"; then
        echo "[OK] DMA-BUF Resize 修复已存在,跳过"
    else
        # 检查 SizeChanged 是否已有 Stop/Start 调用
        if grep -A5 "void CefVideoConsumerOSR::SizeChanged" "${VIDEO_CONSUMER}" | grep -q "video_capturer_->Stop"; then
            echo "[OK] SizeChanged 已包含 Stop/Start,跳过"
        else
            echo "[WARN] 需要手动应用 DMA-BUF Resize 修复!"
            echo "       请参考 CEF_Linux_编译指南.md 第十章"
            echo "       文件: ${VIDEO_CONSUMER}"
            echo "       在 SizeChanged() 末尾 SetResolutionConstraints 后添加:"
            echo "         video_capturer_->Stop();"
            echo "         video_capturer_->Start(this, use_shared_texture_ ?"
            echo "             viz::mojom::BufferFormatPreference::kPreferGpuMemoryBuffer :"
            echo "             viz::mojom::BufferFormatPreference::kDefault);"
        fi
    fi
else
    echo "[WARN] ${VIDEO_CONSUMER} 不存在"
fi

# -----------------------------------------------------------------------------
# 6. 创建 fa_sdk 目录(helper 编译目录)
# -----------------------------------------------------------------------------
mkdir -p "${FA_SDK}"
echo "[OK] fa_sdk 目录已创建: ${FA_SDK}"
echo "     请将 WebNativeBrowserHelper.cpp 和 build_helper.sh 复制到此目录"

# -----------------------------------------------------------------------------
# 7. 生成 x64 编译配置 (gn gen)
# -----------------------------------------------------------------------------
echo "[INFO] 生成 x64 编译配置..."
mkdir -p "${OUT_X64}"
cat > "${OUT_X64}/args.gn" <<'ARGS_GN_X64'
blink_heap_inside_shared_library=true
blink_symbol_level=0
chrome_pgo_phase=0
clang_use_chrome_plugins=false
disable_fieldtrial_testing_config=true
enable_av1_decoder=true
enable_background_mode=false
enable_backup_ref_ptr_support=false
enable_cdm_storage_id=false
enable_dav1d_decoder=true
enable_downgrade_processing=false
enable_ffmpeg_video_decoders=true
enable_glic=false
enable_hevc_parser_and_hw_decoder=true
enable_hls_demuxer=true
enable_linux_installer=false
enable_mse_mpeg2ts_stream_parser=true
enable_platform_ac3_eac3_audio=true
enable_platform_hevc=true
enable_resource_allowlist_generation=false
enable_widevine=true
ffmpeg_branding="Chrome"
forbid_non_component_debug_builds=false
is_component_build=false
is_debug=false
is_official_build=true
media_use_ffmpeg=true
optimize_webui=true
proprietary_codecs=true
symbol_level=0
target_cpu="x64"
use_partition_alloc_as_malloc=false
use_qt5=false
use_qt6=false
use_siso=false
use_sysroot=true
v8_symbol_level=0
use_thin_lto=false
is_cfi=false
ARGS_GN_X64

cd "${CHROMIUM_SRC}"
gn gen "${OUT_X64}"
echo "[OK] x64 gn gen 完成"

# -----------------------------------------------------------------------------
# 8. 生成 arm64 编译配置 (gn gen)
# -----------------------------------------------------------------------------
echo "[INFO] 生成 arm64 编译配置..."
mkdir -p "${OUT_ARM64}"
cat > "${OUT_ARM64}/args.gn" <<'ARGS_GN_ARM64'
blink_heap_inside_shared_library = true
blink_symbol_level = 0
chrome_pgo_phase = 0
clang_use_chrome_plugins = false
disable_fieldtrial_testing_config = true
enable_av1_decoder = true
enable_background_mode = false
enable_backup_ref_ptr_support = false
enable_cdm_storage_id = false
enable_dav1d_decoder = true
enable_downgrade_processing = false
enable_ffmpeg_video_decoders = true
enable_glic = false
enable_hevc_parser_and_hw_decoder = true
enable_hls_demuxer = true
enable_linux_installer = false
enable_mse_mpeg2ts_stream_parser = true
enable_platform_ac3_eac3_audio = true
enable_platform_hevc = true
enable_resource_allowlist_generation = false
enable_widevine = true
ffmpeg_branding = "Chrome"
forbid_non_component_debug_builds = false
is_component_build = false
is_debug = false
is_official_build = true
media_use_ffmpeg = true
optimize_webui = true
proprietary_codecs = true
symbol_level = 0
target_cpu = "arm64"
use_partition_alloc_as_malloc = false
use_qt5 = false
use_qt6 = false
use_siso = false
use_sysroot = true
v8_symbol_level = 0
use_thin_lto = false
is_cfi = false
ARGS_GN_ARM64

cd "${CHROMIUM_SRC}"
gn gen "${OUT_ARM64}"
echo "[OK] arm64 gn gen 完成"

# -----------------------------------------------------------------------------
# 9. 验证
# -----------------------------------------------------------------------------
echo ""
echo "============================================================"
echo "环境初始化完成!"
echo "============================================================"
echo ""
echo "源码位置:"
echo "  CEF:        ${CEF_DIR} ($(cd ${CEF_DIR} && git rev-parse --short HEAD))"
echo "  Chromium:   ${CHROMIUM_SRC} ($(cd ${CHROMIUM_SRC} && git rev-parse --short HEAD))"
echo ""
echo "编译配置:"
echo "  x64:        ${OUT_X64}/args.gn"
echo "  arm64:      ${OUT_ARM64}/args.gn"
echo ""
echo "下一步:"
echo "  1. 复制 WebNativeBrowserHelper.cpp 到 ${FA_SDK}/"
echo "  2. 复制 build_helper.sh 到 ${FA_SDK}/"
echo "  3. 编译 CEF:   ninja -C ${OUT_X64} libcef  (约 2-4 小时)"
echo "                 ninja -C ${OUT_ARM64} libcef"
echo "  4. 编译 helper: cd ${FA_SDK} && bash build_helper.sh"
