// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 borj404

/**
 * @file cam_output.h
 * Virtual camera output via v4l2loopback
 *
 * Renders grayscale frames as colored ASCII art to a virtual V4L2 device
 * Input sampling: 8x8 (scale 1), 16x16 (scale 2), 32x32 (scale 3), 64x64 (scale 4)
 * Output glyphs: 8x8 (hires=0, 1:1) or 16x16 (hires=1, 2x resolution)
 * Note: hires=1 (default) doubles output dimensions (e.g. 640x480 input -> 1280x960 output)
 */

#ifndef CAM_OUTPUT_H
#define CAM_OUTPUT_H

#include <stdint.h>

#include "glyphs.h"
#include "pixel_convert.h"

#ifdef __cplusplus
extern "C" {
#endif

// Output configuration
typedef struct {
    int scale;              // 1-4: 8x8, 16x16, 32x32, 64x64 pixels (default: 1)
    int inverted;           // Invert brightness mapping
    int hires;              // 0: 8x8 glyphs (1x), 1: 16x16 glyphs (2x width and height, default)
    GlyphSet glyph_set;     // Character set: ASCII, Russian, Katakana, Thai (default: ASCII)
    uint8_t fg_color[3];    // Foreground RGB (also used for person in segmentation)
    uint8_t bg_color[3];    // Background RGB
    uint8_t scene_color[3]; // Scene color in segmentation
    const char *font_path;  // Path to custom font file (NULL = use built-in for glyph_set)
} CamOutputConfig;

typedef struct CamOutput CamOutput;

typedef enum {
    CAM_OUTPUT_OK = 0,
    CAM_OUTPUT_ERR_OPEN = -1,
    CAM_OUTPUT_ERR_NOT_VCAM = -2,
    CAM_OUTPUT_ERR_FORMAT = -3,
    CAM_OUTPUT_ERR_MEMORY = -4,
    CAM_OUTPUT_ERR_WRITE = -5,
} CamOutputError;

// Initialize virtual camera. width and height are input frame dimensions.
// Returns NULL on failure. Pass NULL for cfg to use defaults
CamOutput *cam_output_init(const char *device, int width, int height, const CamOutputConfig *cfg);

// Close and free resources. Safe to call with NULL
void cam_output_close(CamOutput *cam);

// Render and write frame in single color mode. Returns CAM_OUTPUT_OK or error
CamOutputError cam_output_write(CamOutput *cam, const GrayFrame *frame);

// Render and write frame with segmentation. mask must be cols * rows bytes. Returns CAM_OUTPUT_OK or error
CamOutputError cam_output_write_masked(CamOutput *cam, const GrayFrame *frame, const uint8_t *mask);

// Set foreground color. Safe to call with NULL
void cam_output_set_fg(CamOutput *cam, uint8_t r, uint8_t g, uint8_t b);

// Set background color. Safe to call with NULL
void cam_output_set_bg(CamOutput *cam, uint8_t r, uint8_t g, uint8_t b);

// Set scene color for segmentation mode. Safe to call with NULL
void cam_output_set_scene_color(CamOutput *cam, uint8_t r, uint8_t g, uint8_t b);

// Set inverted brightness mapping. Safe to call with NULL
void cam_output_set_inverted(CamOutput *cam, int inverted);

// Get output frame dimensions. Either w or h can be NULL to skip
void cam_output_get_size(const CamOutput *cam, int *w, int *h);

// Get character grid dimensions. Either cols or rows can be NULL to skip
void cam_output_get_grid(const CamOutput *cam, int *cols, int *rows);

// Get current FPS estimate. Returns 0.0 if cam is NULL
double cam_output_get_fps(const CamOutput *cam);

// Get raw YUV420 buffer. Returns NULL if cam is NULL. Buffer is width * height * 1.5 bytes
const uint8_t *cam_output_get_buffer(const CamOutput *cam);

// Get error message
const char *cam_output_strerror(CamOutputError err);

#ifdef __cplusplus
}
#endif
#endif /* CAM_OUTPUT_H */
