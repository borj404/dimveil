#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 borj404

# DimVeil installer for Debian-based distributions

set -euo pipefail

readonly ORT_VERSION="1.24.3"
readonly MODEL_URL="https://s3.ap-northeast-2.wasabisys.com/pinto-model-zoo/109_Selfie_Segmentation/resources.tar.gz"
readonly MODEL_DIR="/usr/local/share/dimveil"
readonly MODEL_FILE="${MODEL_DIR}/selfie_segmenter.onnx"

if [[ -t 1 ]]; then
    readonly C_G=$'\033[0;32m' C_Y=$'\033[1;33m' C_R=$'\033[0;31m' C_N=$'\033[0m'
else
    readonly C_G="" C_Y="" C_R="" C_N=""
fi

info()  { printf '%s[+]%s %s\n' "$C_G" "$C_N" "$1"; }
warn()  { printf '%s[!]%s %s\n' "$C_Y" "$C_N" "$1" >&2; }
error() { printf '%s[✗]%s %s\n' "$C_R" "$C_N" "$1" >&2; exit 1; }

TMP_DIR=""
cleanup() { [[ -d "${TMP_DIR:-}" ]] && rm -rf "$TMP_DIR"; }
trap cleanup EXIT

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
readonly SCRIPT_DIR
ONNX_OK=0 FORCE=0

[[ "${1:-}" == "--force" ]] && FORCE=1

command -v apt-get &>/dev/null || error "Requires Debian-based distribution"
[[ $EUID -eq 0 ]] && error "Don't run as root"
[[ -f "${SCRIPT_DIR}/CMakeLists.txt" ]] || error "Run from source directory"

install_ort() {
    local pkg="onnxruntime-linux-${1}-${ORT_VERSION}"
    local url="https://github.com/microsoft/onnxruntime/releases/download/v${ORT_VERSION}/${pkg}.tgz"
    TMP_DIR=$(mktemp -d)
    wget -q --show-progress -O "$TMP_DIR/ort.tgz" "$url" || return 1
    tar -xzf "$TMP_DIR/ort.tgz" -C "$TMP_DIR"
    sudo cp -P "$TMP_DIR/$pkg/lib/libonnxruntime.so"* /usr/local/lib/
    sudo mkdir -p /usr/local/include/onnxruntime
    sudo cp "$TMP_DIR/$pkg/include/"*.h /usr/local/include/onnxruntime/
    sudo ldconfig
}

printf '\nDimVeil Installer\n-----------------\n\n'

info "Installing dependencies..."
sudo apt-get update -qq
sudo apt-get install -y -qq build-essential cmake pkg-config wget ca-certificates \
    libsdl2-dev v4l2loopback-dkms v4l2loopback-utils

if ldconfig -p | grep -q libonnxruntime; then
    info "ONNX Runtime: Found"; ONNX_OK=1
elif apt-cache show libonnxruntime-dev &>/dev/null && \
     sudo apt-get install -y -qq libonnxruntime-dev 2>/dev/null; then
    info "ONNX Runtime: Installed"; ONNX_OK=1
else
    case "$(uname -m)" in
        x86_64)  info "Installing ONNX Runtime..."; install_ort x64     && ONNX_OK=1 ;;
        aarch64) info "Installing ONNX Runtime..."; install_ort aarch64 && ONNX_OK=1 ;;
        *)       warn "Unsupported arch... segmentation disabled" ;;
    esac
fi
[[ -d "${TMP_DIR:-}" ]] && rm -rf "$TMP_DIR"; TMP_DIR=""

info "Building..."
cd "$SCRIPT_DIR"
rm -rf build && mkdir build && cd build
cmake_opts=(-DCMAKE_BUILD_TYPE=Release)
((ONNX_OK)) && cmake_opts+=(-DENABLE_SEGMENTATION=ON)
cmake "${cmake_opts[@]}" .. >/dev/null
make -j"$(nproc)"

info "Installing..."
sudo make install >/dev/null

if ((ONNX_OK)); then
    if [[ -f "$MODEL_FILE" ]] && ((! FORCE)); then
        info "Model already installed, skipping"
    else
        info "Downloading model..."
        sudo mkdir -p "$MODEL_DIR"
        TMP_DIR=$(mktemp -d)
        if wget -q --show-progress -O "$TMP_DIR/res.tar.gz" "$MODEL_URL" && \
           tar -xzf "$TMP_DIR/res.tar.gz" -C "$TMP_DIR"; then
            onnx=$(find "$TMP_DIR" -type f -name "*Nx3x256x256*.onnx" 2>/dev/null | head -n1)
            [[ -z "$onnx" ]] && onnx=$(find "$TMP_DIR" -type f -name "*.onnx" 2>/dev/null | head -n1)
            [[ -n "$onnx" ]] && sudo cp "$onnx" "$MODEL_FILE" && info "Model: $(basename "$onnx")"
        fi
    fi
fi

info "Configuring virtual camera..."
sudo tee /etc/modprobe.d/dimveil.conf >/dev/null <<'EOF'
# DimVeil virtual camera (default: /dev/video10)
# To change device number, edit video_nr below, then reload:
#   sudo modprobe -r v4l2loopback && sudo modprobe v4l2loopback
options v4l2loopback devices=1 video_nr=10 card_label="Virtual Cam" exclusive_caps=1
EOF
echo v4l2loopback | sudo tee /etc/modules-load.d/dimveil.conf >/dev/null
sudo modprobe -r v4l2loopback 2>/dev/null || true
sudo modprobe v4l2loopback devices=1 video_nr=10 card_label="Virtual Cam" exclusive_caps=1 2>/dev/null || \
    warn "Failed to load v4l2loopback kernel module (virtual camera unavailable)"

[[ -f "${SCRIPT_DIR}/build.sh" ]] && chmod +x "${SCRIPT_DIR}/build.sh"

printf '\n%sDone!%s\n\nVirtual camera: /dev/video10\nTo change device: edit /etc/modprobe.d/dimveil.conf\n\nRun "dimveil -h" to see all options.\n\n' "$C_G" "$C_N"
