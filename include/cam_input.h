// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 borj404

/**
 * @file cam_input.h
 * V4L2 webcam capture
 *
 * Supported formats (priority order): GREY, Y16, YUYV, UYVY, NV12, NV21, YUV420,
 *                                     YVU420, RGB24, BGR24 (MJPEG not supported)
 * All supported formats are convertible by pixel_convert.h
 */

#ifndef CAM_INPUT_H
#define CAM_INPUT_H

#include <stddef.h>
#include <stdint.h>
#include <sys/time.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CAM_INPUT_BUFFERS  4
#define CAM_INPUT_MAX_PATH 64

typedef enum {
    CAM_INPUT_OK = 0,
    CAM_INPUT_ERR_OPEN = -1,
    CAM_INPUT_ERR_UNSUPPORTED = -2,
    CAM_INPUT_ERR_FORMAT = -3,
    CAM_INPUT_ERR_BUFFERS = -4,
    CAM_INPUT_ERR_STREAM = -5,
    CAM_INPUT_ERR_CAPTURE = -6,
    CAM_INPUT_ERR_TIMEOUT = -7,
    CAM_INPUT_ERR_NO_DEVICE = -8,
    CAM_INPUT_ERR_INVALID = -9,
} CamInputError;

// Captured frame. Data valid until cam_input_release() is called
typedef struct {
    uint8_t *data;
    size_t size;
    struct timeval timestamp;
    uint32_t sequence;
    unsigned int buffer_index;
} CamInputFrame;

// Camera context. Initialize with cam_input_init(), cleanup with cam_input_close()
typedef struct {
    int fd;
    int streaming;
    int width;
    int height;
    int stride;
    size_t frame_size;
    uint32_t pixel_format;
    void *buffers[CAM_INPUT_BUFFERS];
    size_t buffer_sizes[CAM_INPUT_BUFFERS];
    unsigned int buffer_count;
    int has_frame;
    unsigned int frame_index;
    char card[32];
    char driver[16];
    char device[CAM_INPUT_MAX_PATH];
} CamInput;

// Find first available capture device. Returns CAM_INPUT_OK and fills path. Buffer must be >= CAM_INPUT_MAX_PATH bytes
CamInputError cam_input_detect(char *path, size_t path_len);

// List all capture devices into paths array. Returns number of devices found (0 to max_count)
int cam_input_list(char paths[][CAM_INPUT_MAX_PATH], int max_count);

// Initialize camera and start streaming. Returns CAM_INPUT_OK on success. Pass NULL for device to autodetect
CamInputError cam_input_init(CamInput *cam, const char *device);

// Stop streaming and release all resources. Safe to call with NULL or after failed init
void cam_input_close(CamInput *cam);

// Capture next frame. Blocks until ready or timeout. Must call cam_input_release() before next capture
CamInputError cam_input_capture(CamInput *cam, CamInputFrame *frame, int timeout_ms);

// Release held frame buffer back to kernel queue. Call after processing each captured frame
CamInputError cam_input_release(CamInput *cam);

// Check if currently streaming. Returns 1 if streaming, 0 otherwise
int cam_input_is_streaming(const CamInput *cam);

// Get frame dimensions. Either width or height can be NULL to skip
void cam_input_get_size(const CamInput *cam, int *width, int *height);

// Get error message
const char *cam_input_strerror(CamInputError error);

// Convert V4L2 fourcc to 4-char string. Buffer must be >= 5 bytes. Returns buf for convenience
const char *cam_input_format_str(uint32_t format, char *buf, size_t buf_size);

#ifdef __cplusplus
}
#endif
#endif /* CAM_INPUT_H */
