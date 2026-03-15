// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 borj404

/**
 * @file preview.h
 * SDL2 preview window for virtual camera output
 */

#ifndef PREVIEW_H
#define PREVIEW_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Preview configuration
typedef struct {
    int width;         // Window width (default: 640)
    int height;        // Window height (default: 480)
    const char *title; // Window title (default: "Virtual Cam Preview")
    int resizable;     // Allow resize (default: 1)
} PreviewConfig;

typedef struct Preview Preview;

typedef enum {
    PREVIEW_OK = 0,
    PREVIEW_ERR_INIT = -1,
    PREVIEW_ERR_WINDOW = -2,
    PREVIEW_ERR_RENDERER = -3,
    PREVIEW_ERR_TEXTURE = -4,
    PREVIEW_ERR_MEMORY = -5,
    PREVIEW_ERR_INVALID = -6,
    PREVIEW_ERR_CLOSED = -7,
} PreviewError;

// Create preview window. Returns NULL on failure. Pass NULL for cfg to use defaults
Preview *preview_init(const PreviewConfig *cfg);

// Close window and free resources. Safe to call with NULL
void preview_close(Preview *p);

// Display YUV420 frame. Y plane followed by U plane, then V plane. Returns PREVIEW_OK or error
PreviewError preview_display_yuv(Preview *p, const uint8_t *data, int w, int h);

// Display RGB24 frame. Returns PREVIEW_OK or error. Pass pitch=0 for default (w*3)
PreviewError preview_display_rgb(Preview *p, const uint8_t *data, int w, int h, int pitch);

// Process window events. Returns 1 if open, 0 if closed. Closes on ESC, Q, or window close
int preview_poll(Preview *p);

// Check if window is open. Returns 1 if open, 0 otherwise. Does not process events
int preview_is_open(const Preview *p);

// Change window title. Safe to call with NULL
void preview_set_title(const Preview *p, const char *title);

// Get error message
const char *preview_strerror(PreviewError err);

#ifdef __cplusplus
}
#endif
#endif /* PREVIEW_H */
