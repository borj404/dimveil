// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 borj404

/**
 * @file pixel_convert.h
 * V4L2 pixel format to grayscale conversion
 *
 * Supported formats: GREY, Y16, YUYV, UYVY, NV12, NV21, YUV420, YVU420, RGB24, BGR24
 * SIMD accelerated (SSE2/SSSE3) on x86. GrayFrame uses 16-byte aligned stride, 64-byte aligned buffer
 */

#ifndef PIXEL_CONVERT_H
#define PIXEL_CONVERT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// 8-bit grayscale frame buffer with aligned memory layout
typedef struct {
    uint8_t *data; // Pixel data (64-byte aligned)
    int width;
    int height;
    int stride;  // Bytes per row (16-byte aligned, >= width)
    size_t size; // Total buffer size
} GrayFrame;

// Allocate zeroed and aligned frame. Returns NULL on failure
GrayFrame *gray_frame_alloc(int width, int height);

// Free frame. Safe to call with NULL
void gray_frame_free(GrayFrame *frame);

// Convert V4L2 pixel format to grayscale. Destination must be >= source dimensions.
// Returns 0 on success, -1 on error. Pass stride=0 for auto
int convert_to_grayscale(GrayFrame *dst, const uint8_t *src, size_t src_size, int w, int h, int stride,
                         uint32_t format);

// Convert to RGB24 and grayscale in single pass. rgb_out must be w * h * 3 bytes.
// Returns 0 on success, -1 on error. Pass stride=0 for auto
int convert_to_rgb_and_gray(const uint8_t *src, size_t src_size, int w, int h, int stride, uint32_t format,
                            uint8_t *rgb_out, GrayFrame *gray_out);

// Check if V4L2 pixel format is supported. Returns 1 if supported, 0 otherwise
int is_format_supported(uint32_t format);

// Get format name
const char *format_name(uint32_t format);

#ifdef __cplusplus
}
#endif
#endif /* PIXEL_CONVERT_H */
