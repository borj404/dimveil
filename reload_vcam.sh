#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 borj404

set -euo pipefail

DEVICE="${1:-/dev/video10}"
VIDEO_NR="${DEVICE##*video}"

[[ "$VIDEO_NR" =~ ^[0-9]+$ ]] || { echo "Invalid device: $DEVICE" >&2; exit 1; }
modinfo v4l2loopback &>/dev/null || { echo "v4l2loopback not installed. Run: sudo apt install v4l2loopback-dkms" >&2; exit 1; }

sudo modprobe -r v4l2loopback 2>/dev/null || true
sudo modprobe v4l2loopback devices=1 video_nr="$VIDEO_NR" card_label="Virtual Cam" exclusive_caps=1
sleep 0.5

[[ -e "$DEVICE" ]] || { echo "Failed to create $DEVICE" >&2; exit 1; }
