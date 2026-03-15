// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 borj404

/**
 * @file segmentation.h
 * Real-time human segmentation using ONNX Runtime
 *
 * Uses MediaPipe Selfie Segmenter (ONNX format) for person/scene separation
 * Model: float32 [1,256,256,3] NHWC input, [1,256,256,1] probability output
 *
 * Alternative models must accept 256x256x3 float32 NHWC input (normalized 0-1)
 * and produce a single-channel float32 probability map
 * Output dimensions are handled dynamically
 */

#ifndef SEGMENTATION_H
#define SEGMENTATION_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SEG_OK = 0,
    SEG_ERR_INPUT = -1,
    SEG_ERR_OUTPUT = -2,
    SEG_ERR_INFERENCE = -3,
    SEG_ERR_DISABLED = -4,
    SEG_ERR_SKIPPED = -5,
    SEG_ERR_INVALID = -6,
} SegError;

typedef struct Segmenter Segmenter;

// Initialize segmenter with model path and frame/mask dimensions. Returns NULL on failure
Segmenter *segmenter_init(const char *model_path, int frame_w, int frame_h, int mask_cols, int mask_rows);

// Free all resources. Safe to call with NULL
void segmenter_close(Segmenter *seg);

// Process RGB24 frame. Returns SEG_OK or error. May return SEG_ERR_SKIPPED if interval not reached
SegError segmenter_process(Segmenter *seg, const uint8_t *rgb);

// Get mask buffer. Returns NULL if no mask available. Buffer is mask_cols * mask_rows, values 0-255
const uint8_t *segmenter_get_mask(const Segmenter *seg);

// Get mask dimensions. Either cols or rows can be NULL to skip
void segmenter_get_mask_size(const Segmenter *seg, int *cols, int *rows);

// Set inference interval in frames (1-30). Default is 1. Higher values reduce CPU usage
void segmenter_set_interval(Segmenter *seg, int interval);

// Get current inference interval. Returns 0 if seg is NULL
int segmenter_get_interval(const Segmenter *seg);

// Check if valid mask is available. Returns 1 if available, 0 otherwise
int segmenter_has_mask(const Segmenter *seg);

// Check if segmentation is enabled. Returns 0 if disabled due to failures, 1 if enabled
int segmenter_is_enabled(const Segmenter *seg);

// Get error message
const char *segmenter_strerror(SegError err);

#ifdef __cplusplus
}
#endif
#endif /* SEGMENTATION_H */
