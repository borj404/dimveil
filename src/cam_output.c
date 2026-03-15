// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 borj404

/**
 * @file cam_output.c
 */

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/videodev2.h>

#include "cam_output.h"

#if defined(__x86_64__) || defined(__i386__)
#if defined(__SSE2__) || defined(HAVE_SSE2)
#define USE_SSE2 1
#include <emmintrin.h>
#endif
#endif

#define UV_NEUTRAL       128
#define PERSON_THRESHOLD 128

static const CamOutputConfig DEFAULT_CONFIG = {
        .scale = 1,
        .inverted = 0,
        .hires = 1,
        .glyph_set = GLYPH_SET_ASCII,
        .fg_color = {222, 222, 222},
        .bg_color = {15, 15, 15},
        .scene_color = {153, 153, 153},
        .font_path = NULL,
};

static const char *const ERROR_MSGS[] = {
        [0] = "Success",
        [-CAM_OUTPUT_ERR_OPEN] = "Failed to open loopback device",
        [-CAM_OUTPUT_ERR_NOT_VCAM] = "Device is not a v4l2loopback device",
        [-CAM_OUTPUT_ERR_FORMAT] = "Failed to set output format",
        [-CAM_OUTPUT_ERR_MEMORY] = "Memory allocation failed",
        [-CAM_OUTPUT_ERR_WRITE] = "Failed to write frame",
};
#define NUM_ERRORS (sizeof(ERROR_MSGS) / sizeof(ERROR_MSGS[0]))

struct CamOutput {
    uint8_t *buffer;
    const uint8_t (*glyphs_8)[GLYPH_8];
    const uint16_t (*glyphs_16)[GLYPH_16];
    void *font_data;
    struct timespec fps_start;
    size_t frame_size;
    double fps;
    int fd;
    int width, height;
    int input_width, input_height;
    int cols, rows;
    int glyph_size;
    int scale;
    int in_block;
    int out_block;
    int pixel_scale;
    int block_shift;
    unsigned int fps_frames;
    uint8_t fg_y, bg_y, scene_y;
    uint8_t fg_u, fg_v, bg_u, bg_v;
    uint8_t scene_u, scene_v;
    uint8_t fg_r, fg_g, fg_b;
    uint8_t bg_r, bg_g, bg_b;
    uint8_t scene_r, scene_g, scene_b;
    uint8_t brightness_lut[256];
    uint8_t row_lut[GLYPH_COUNT][GLYPH_16][GLYPH_16];
    bool hires;
    bool inverted;
    bool brightness_lut_valid;
    bool yuv_valid;
    bool row_lut_valid;
    bool needs_color_uv;
};

// Retry on EINTR
static int ioctl_retry(const int fd, const unsigned long req, void *arg) {
    int r;
    do {
        r = ioctl(fd, req, arg);
    } while (r == -1 && errno == EINTR);
    return r;
}

// BT.601 RGB to YUV conversion
static uint8_t rgb_to_y(const uint8_t r, const uint8_t g, const uint8_t b) {
    return (uint8_t)((66 * r + 129 * g + 25 * b + 128) >> 8);
}

static uint8_t rgb_to_u(const uint8_t r, const uint8_t g, const uint8_t b) {
    const int u = 128 + ((-38 * r - 74 * g + 112 * b) >> 8);
    return (uint8_t)(u < 0 ? 0 : u > 255 ? 255 : u);
}

static uint8_t rgb_to_v(const uint8_t r, const uint8_t g, const uint8_t b) {
    const int v = 128 + ((112 * r - 94 * g - 18 * b) >> 8);
    return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

// Check if any color is non-grayscale (requires color UV planes)
static void update_color_flags(CamOutput *cam) {
    cam->needs_color_uv = cam->fg_r != cam->fg_g || cam->fg_g != cam->fg_b || cam->bg_r != cam->bg_g ||
                          cam->bg_g != cam->bg_b || cam->scene_r != cam->scene_g || cam->scene_g != cam->scene_b;
}

static void ensure_yuv(CamOutput *cam) {
    if (cam->yuv_valid)
        return;
    cam->fg_y = rgb_to_y(cam->fg_r, cam->fg_g, cam->fg_b);
    cam->fg_u = rgb_to_u(cam->fg_r, cam->fg_g, cam->fg_b);
    cam->fg_v = rgb_to_v(cam->fg_r, cam->fg_g, cam->fg_b);
    cam->bg_y = rgb_to_y(cam->bg_r, cam->bg_g, cam->bg_b);
    cam->bg_u = rgb_to_u(cam->bg_r, cam->bg_g, cam->bg_b);
    cam->bg_v = rgb_to_v(cam->bg_r, cam->bg_g, cam->bg_b);
    cam->scene_y = rgb_to_y(cam->scene_r, cam->scene_g, cam->scene_b);
    cam->scene_u = rgb_to_u(cam->scene_r, cam->scene_g, cam->scene_b);
    cam->scene_v = rgb_to_v(cam->scene_r, cam->scene_g, cam->scene_b);
    cam->yuv_valid = true;
    cam->row_lut_valid = false;
}

static bool is_loopback(const int fd) {
    struct v4l2_capability cap;
    if (ioctl_retry(fd, VIDIOC_QUERYCAP, &cap) < 0)
        return false;
    char driver[sizeof(cap.driver) + 1];
    memcpy(driver, cap.driver, sizeof(cap.driver));
    driver[sizeof(cap.driver)] = '\0';
    if (!strstr(driver, "v4l2 loopback") && !strstr(driver, "v4l2loopback"))
        return false;
    const uint32_t caps = cap.capabilities & V4L2_CAP_DEVICE_CAPS ? cap.device_caps : cap.capabilities;
    return (caps & V4L2_CAP_VIDEO_OUTPUT) != 0;
}

static void *load_font(const char *path, const bool hires) {
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return NULL;
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return NULL;
    }
    const long size = ftell(fp);
    const size_t expected = hires ? GLYPH_COUNT * GLYPH_16 * sizeof(uint16_t) : GLYPH_COUNT * GLYPH_8 * sizeof(uint8_t);
    if (size < 0 || (size_t)size != expected || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return NULL;
    }
    void *data = malloc(expected);
    if (!data) {
        fclose(fp);
        return NULL;
    }
    if (fread(data, 1, expected, fp) != expected) {
        free(data);
        fclose(fp);
        return NULL;
    }
    fclose(fp);
    return data;
}

// Map 8-bit brightness to 6-bit character index (64 levels)
static void build_brightness_lut(CamOutput *cam) {
    for (int i = 0; i < 256; i++)
        cam->brightness_lut[i] = (uint8_t)(cam->inverted ? 63 - (i >> 2) : i >> 2);
    cam->brightness_lut_valid = true;
}

// Prerender glyph rows with fg/bg luma (single color mode optimization)
static void build_row_lut(CamOutput *cam) {
    const uint8_t fg = cam->fg_y, bg = cam->bg_y;
    const int gs = cam->glyph_size;
    for (int ch = 0; ch < GLYPH_COUNT; ch++) {
        for (int r = 0; r < gs; r++) {
            uint8_t *const row = cam->row_lut[ch][r];
            if (cam->hires) {
                const uint16_t bits = cam->glyphs_16[ch][r];
                for (int c = 0; c < gs; c++)
                    row[c] = bits >> (15 - c) & 1 ? fg : bg;
            } else {
                const uint8_t bits = cam->glyphs_8[ch][r];
                for (int c = 0; c < gs; c++)
                    row[c] = bits >> (7 - c) & 1 ? fg : bg;
            }
        }
    }
    cam->row_lut_valid = true;
}

#ifdef USE_SSE2
// SIMD horizontal sum using SAD instruction
__attribute__((target("sse2"))) static int block_sum_sse2(const uint8_t *data, const int stride, const int x,
                                                          const int y, const int size) {
    __m128i sum = _mm_setzero_si128();
    const __m128i zero = _mm_setzero_si128();
    for (int by = 0; by < size; by++) {
        const uint8_t *row = data + (y + by) * stride + x;
        for (int bx = 0; bx < size; bx += 16) {
            const __m128i pixels = _mm_loadu_si128((const __m128i *)(row + bx));
            sum = _mm_add_epi64(sum, _mm_sad_epu8(pixels, zero));
        }
    }
    const __m128i high = _mm_unpackhi_epi64(sum, sum);
    sum = _mm_add_epi64(sum, high);
    return (int)_mm_cvtsi128_si64(sum);
}
#endif

static int block_sum_scalar(const uint8_t *data, const int stride, const int x, const int y, const int size) {
    int sum = 0;
    for (int by = 0; by < size; by++) {
        const uint8_t *row = data + (y + by) * stride + x;
        for (int bx = 0; bx < size; bx++)
            sum += row[bx];
    }
    return sum;
}

// Average brightness of NxN block (SIMD for multiples of 16)
static int block_average(const uint8_t *data, const int stride, const int x, const int y, const int size) {
    const int pixels = size * size;
#ifdef USE_SSE2
    const int sum = size >= 16 && (size & 15) == 0 ? block_sum_sse2(data, stride, x, y, size)
                                                   : block_sum_scalar(data, stride, x, y, size);
#else
    const int sum = block_sum_scalar(data, stride, x, y, size);
#endif
    return sum / pixels;
}

// Fast path: scale=1 single color mode with pre-rendered rows
static void render_char_lut(const CamOutput *cam, uint8_t *restrict buf, const int width, const int col, const int row,
                            const int ch) {
    const int gs = cam->glyph_size;
    uint8_t *dst = buf + row * gs * width + col * gs;
    for (int y = 0; y < gs; y++, dst += width)
        memcpy(dst, cam->row_lut[ch][y], (size_t)gs);
}

// Scale=1 dual color mode (segmentation)
static void render_char_direct(const CamOutput *cam, uint8_t *restrict buf, const int width, const int col,
                               const int row, const int ch, const uint8_t fg, const uint8_t bg) {
    const int gs = cam->glyph_size;
    uint8_t *dst = buf + row * gs * width + col * gs;
    if (cam->hires) {
        for (int gy = 0; gy < gs; gy++, dst += width) {
            const uint16_t bits = cam->glyphs_16[ch][gy];
            for (int gx = 0; gx < gs; gx++)
                dst[gx] = bits >> (15 - gx) & 1 ? fg : bg;
        }
    } else {
        for (int gy = 0; gy < gs; gy++, dst += width) {
            const uint8_t bits = cam->glyphs_8[ch][gy];
            for (int gx = 0; gx < gs; gx++)
                dst[gx] = bits >> (7 - gx) & 1 ? fg : bg;
        }
    }
}

// Scale>1 mode with pixel replication
static void render_char_scaled(const CamOutput *cam, uint8_t *restrict buf, const int width, const int col,
                               const int row, const int ch, const uint8_t fg, const uint8_t bg) {
    const int gs = cam->glyph_size;
    const int out_block = cam->out_block;
    const int pixel_scale = cam->pixel_scale;
    const int px = col * out_block;
    const int py = row * out_block;
    if (cam->hires) {
        for (int gy = 0; gy < gs; gy++) {
            const uint16_t bits = cam->glyphs_16[ch][gy];
            const int base_y = py + gy * pixel_scale;
            for (int sy = 0; sy < pixel_scale; sy++) {
                uint8_t *dst = buf + (base_y + sy) * width + px;
                for (int gx = 0; gx < gs; gx++) {
                    const uint8_t luma = bits >> (15 - gx) & 1 ? fg : bg;
                    memset(dst + gx * pixel_scale, luma, (size_t)pixel_scale);
                }
            }
        }
    } else {
        for (int gy = 0; gy < gs; gy++) {
            const uint8_t bits = cam->glyphs_8[ch][gy];
            const int base_y = py + gy * pixel_scale;
            for (int sy = 0; sy < pixel_scale; sy++) {
                uint8_t *dst = buf + (base_y + sy) * width + px;
                for (int gx = 0; gx < gs; gx++) {
                    const uint8_t luma = bits >> (7 - gx) & 1 ? fg : bg;
                    memset(dst + gx * pixel_scale, luma, (size_t)pixel_scale);
                }
            }
        }
    }
}

// Fill areas outside the rendered character grid
static void fill_y_overflow(const CamOutput *cam) {
    const int rendered_h = cam->rows * cam->out_block;
    const int rendered_w = cam->cols * cam->out_block;
    const int height = cam->height;
    const int width = cam->width;
    if (rendered_h >= height && rendered_w >= width)
        return;
    const uint8_t bg_y = cam->bg_y;
    if (rendered_h < height)
        memset(cam->buffer + (size_t)rendered_h * width, bg_y, (size_t)(height - rendered_h) * width);
    if (rendered_w < width) {
        const int fill_w = width - rendered_w;
        const int fill_h = rendered_h < height ? rendered_h : height;
        for (int y = 0; y < fill_h; y++)
            memset(cam->buffer + (size_t)y * width + rendered_w, bg_y, fill_w);
    }
}

// Populate UV planes based on Y plane majority and segmentation mask
static void fill_uv_planes(const CamOutput *cam, const uint8_t *mask) {
    const int width = cam->width;
    const int height = cam->height;
    const int uv_w = width >> 1;
    const int uv_h = height >> 1;
    const size_t y_size = (size_t)width * (size_t)height;
    const size_t uv_size = (size_t)uv_w * (size_t)uv_h;
    uint8_t *const restrict u_plane = cam->buffer + y_size;
    uint8_t *const restrict v_plane = u_plane + uv_size;
    if (!cam->needs_color_uv) {
        memset(u_plane, UV_NEUTRAL, uv_size);
        memset(v_plane, UV_NEUTRAL, uv_size);
        return;
    }
    const uint8_t bg_y = cam->bg_y;
    const uint8_t fg_u = cam->fg_u, fg_v = cam->fg_v;
    const uint8_t bg_u = cam->bg_u, bg_v = cam->bg_v;
    const uint8_t scene_u = cam->scene_u, scene_v = cam->scene_v;
    const int cols = cam->cols;
    const int rows = cam->rows;
    const int block_shift = cam->block_shift;
    for (int uv_y = 0; uv_y < uv_h; uv_y++) {
        const int y0 = uv_y << 1;
        const int uv_row_offset = uv_y * uv_w;
        const uint8_t *const restrict row0 = cam->buffer + y0 * width;
        const uint8_t *const restrict row1 = row0 + width;
        const uint8_t *mask_row = NULL;
        if (mask) {
            int cy = y0 >> block_shift;
            if (cy >= rows)
                cy = rows - 1;
            mask_row = mask + cy * cols;
        }
        for (int uv_x = 0; uv_x < uv_w; uv_x++) {
            const int x0 = uv_x << 1;
            // Count foreground pixels in 2x2 Y block
            const int fg_count =
                    (row0[x0] != bg_y) + (row0[x0 + 1] != bg_y) + (row1[x0] != bg_y) + (row1[x0 + 1] != bg_y);
            const int idx = uv_row_offset + uv_x;
            if (fg_count >= 2) {
                if (mask_row) {
                    int cx = x0 >> block_shift;
                    if (cx >= cols)
                        cx = cols - 1;
                    const bool is_person = mask_row[cx] > PERSON_THRESHOLD;
                    u_plane[idx] = is_person ? fg_u : scene_u;
                    v_plane[idx] = is_person ? fg_v : scene_v;
                } else {
                    u_plane[idx] = fg_u;
                    v_plane[idx] = fg_v;
                }
            } else {
                u_plane[idx] = bg_u;
                v_plane[idx] = bg_v;
            }
        }
    }
}

static void update_fps(CamOutput *cam) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    const double elapsed =
            (double)(now.tv_sec - cam->fps_start.tv_sec) + (double)(now.tv_nsec - cam->fps_start.tv_nsec) * 1e-9;
    cam->fps_frames++;
    if (elapsed >= 1.0) {
        cam->fps = (double)cam->fps_frames / elapsed;
        cam->fps_start = now;
        cam->fps_frames = 0;
    }
}

CamOutput *cam_output_init(const char *device, const int width, const int height, const CamOutputConfig *cfg) {
    if (!device || width <= 0 || height <= 0)
        return NULL;
    if (!cfg)
        cfg = &DEFAULT_CONFIG;
    CamOutput *cam = calloc(1, sizeof(CamOutput));
    if (!cam)
        return NULL;
    cam->fd = -1;
    cam->hires = cfg->hires;
    cam->inverted = cfg->inverted;
    cam->glyph_size = cam->hires ? GLYPH_16 : GLYPH_8;
    cam->scale = cfg->scale;
    if (cam->scale < 1 || cam->scale > 4)
        cam->scale = 1;
    cam->input_width = width;
    cam->input_height = height;
    // Hires doubles output resolution
    cam->width = cam->hires ? width * 2 : width;
    cam->height = cam->hires ? height * 2 : height;
    cam->cols = width / (GLYPH_8 << (cam->scale - 1));
    cam->rows = height / (GLYPH_8 << (cam->scale - 1));
    if (cam->cols < 1)
        cam->cols = 1;
    if (cam->rows < 1)
        cam->rows = 1;
    cam->pixel_scale = 1 << (cam->scale - 1);
    cam->in_block = GLYPH_8 << (cam->scale - 1);
    cam->out_block = cam->glyph_size * cam->pixel_scale;
    cam->block_shift = (cam->hires ? 4 : 3) + (cam->scale - 1);
    cam->fg_r = cfg->fg_color[0];
    cam->fg_g = cfg->fg_color[1];
    cam->fg_b = cfg->fg_color[2];
    cam->bg_r = cfg->bg_color[0];
    cam->bg_g = cfg->bg_color[1];
    cam->bg_b = cfg->bg_color[2];
    cam->scene_r = cfg->scene_color[0];
    cam->scene_g = cfg->scene_color[1];
    cam->scene_b = cfg->scene_color[2];
    update_color_flags(cam);
    if (cfg->font_path)
        cam->font_data = load_font(cfg->font_path, cam->hires);
    if (cam->hires) {
        cam->glyphs_16 =
                cam->font_data ? (const uint16_t (*)[GLYPH_16])cam->font_data : glyphs_get_16x16(cfg->glyph_set);
    } else {
        cam->glyphs_8 = cam->font_data ? (const uint8_t (*)[GLYPH_8])cam->font_data : glyphs_get_8x8(cfg->glyph_set);
    }
    cam->fd = open(device, O_RDWR);
    if (cam->fd < 0) {
        fprintf(stderr, "cam_output: open %s: %s\n", device, strerror(errno));
        goto fail;
    }
    if (!is_loopback(cam->fd))
        goto fail;
    struct v4l2_format fmt = {.type = V4L2_BUF_TYPE_VIDEO_OUTPUT,
                              .fmt.pix = {
                                      .width = (uint32_t)cam->width,
                                      .height = (uint32_t)cam->height,
                                      .pixelformat = V4L2_PIX_FMT_YUV420,
                                      .field = V4L2_FIELD_NONE,
                                      .colorspace = V4L2_COLORSPACE_SRGB,
                              }};
    if (ioctl_retry(cam->fd, VIDIOC_S_FMT, &fmt) < 0) {
        fprintf(stderr, "cam_output: set format: %s\n", strerror(errno));
        goto fail;
    }
    cam->frame_size = (size_t)cam->width * (size_t)cam->height * 3 / 2;
    const size_t alloc_size = (cam->frame_size + 63) & ~(size_t)63;
    cam->buffer = aligned_alloc(64, alloc_size);
    if (!cam->buffer) {
        fputs("cam_output: allocation failed\n", stderr);
        goto fail;
    }
    const size_t y_size = (size_t)cam->width * (size_t)cam->height;
    const size_t uv_size = ((size_t)cam->width >> 1) * ((size_t)cam->height >> 1);
    memset(cam->buffer, 0, y_size);
    memset(cam->buffer + y_size, UV_NEUTRAL, uv_size * 2);
    clock_gettime(CLOCK_MONOTONIC, &cam->fps_start);
    return cam;
fail:
    cam_output_close(cam);
    return NULL;
}

void cam_output_close(CamOutput *cam) {
    if (!cam)
        return;
    if (cam->fd >= 0)
        close(cam->fd);
    free(cam->buffer);
    free(cam->font_data);
    free(cam);
}

CamOutputError cam_output_write(CamOutput *cam, const GrayFrame *frame) {
    if (!cam || !frame || !frame->data)
        return CAM_OUTPUT_ERR_WRITE;
    if (frame->width != cam->input_width || frame->height != cam->input_height)
        return CAM_OUTPUT_ERR_WRITE;
    if (!cam->brightness_lut_valid)
        build_brightness_lut(cam);
    ensure_yuv(cam);
    const int rows = cam->rows;
    const int cols = cam->cols;
    const int width = cam->width;
    const int in_block = cam->in_block;
    const uint8_t *const lut = cam->brightness_lut;
    if (cam->scale == 1) {
        if (!cam->row_lut_valid)
            build_row_lut(cam);
        for (int cy = 0; cy < rows; cy++) {
            const int base_y = cy * in_block;
            for (int cx = 0; cx < cols; cx++) {
                const int base_x = cx * in_block;
                const int avg = block_average(frame->data, frame->stride, base_x, base_y, in_block);
                render_char_lut(cam, cam->buffer, width, cx, cy, lut[avg]);
            }
        }
    } else {
        const uint8_t fg = cam->fg_y, bg = cam->bg_y;
        for (int cy = 0; cy < rows; cy++) {
            const int base_y = cy * in_block;
            for (int cx = 0; cx < cols; cx++) {
                const int base_x = cx * in_block;
                const int avg = block_average(frame->data, frame->stride, base_x, base_y, in_block);
                render_char_scaled(cam, cam->buffer, width, cx, cy, lut[avg], fg, bg);
            }
        }
    }
    fill_y_overflow(cam);
    fill_uv_planes(cam, NULL);
    ssize_t written;
    do {
        written = write(cam->fd, cam->buffer, cam->frame_size);
    } while (written < 0 && errno == EINTR);
    if (written < 0 || (size_t)written != cam->frame_size) {
        fprintf(stderr, "cam_output: write: %s\n", strerror(errno));
        return CAM_OUTPUT_ERR_WRITE;
    }
    update_fps(cam);
    return CAM_OUTPUT_OK;
}

CamOutputError cam_output_write_masked(CamOutput *cam, const GrayFrame *frame, const uint8_t *mask) {
    if (!cam || !frame || !frame->data)
        return CAM_OUTPUT_ERR_WRITE;
    if (!mask)
        return cam_output_write(cam, frame);
    if (frame->width != cam->input_width || frame->height != cam->input_height)
        return CAM_OUTPUT_ERR_WRITE;
    if (!cam->brightness_lut_valid)
        build_brightness_lut(cam);
    ensure_yuv(cam);
    const int rows = cam->rows;
    const int cols = cam->cols;
    const int width = cam->width;
    const int in_block = cam->in_block;
    const uint8_t *const lut = cam->brightness_lut;
    const uint8_t bg = cam->bg_y;
    const uint8_t person_y = cam->fg_y;
    const uint8_t scene_y = cam->scene_y;
    if (cam->scale == 1) {
        for (int cy = 0; cy < rows; cy++) {
            const int base_y = cy * in_block;
            const uint8_t *const mask_row = mask + cy * cols;
            for (int cx = 0; cx < cols; cx++) {
                const int base_x = cx * in_block;
                const int avg = block_average(frame->data, frame->stride, base_x, base_y, in_block);
                const uint8_t fg = mask_row[cx] > PERSON_THRESHOLD ? person_y : scene_y;
                render_char_direct(cam, cam->buffer, width, cx, cy, lut[avg], fg, bg);
            }
        }
    } else {
        for (int cy = 0; cy < rows; cy++) {
            const int base_y = cy * in_block;
            const uint8_t *const mask_row = mask + cy * cols;
            for (int cx = 0; cx < cols; cx++) {
                const int base_x = cx * in_block;
                const int avg = block_average(frame->data, frame->stride, base_x, base_y, in_block);
                const uint8_t fg = mask_row[cx] > PERSON_THRESHOLD ? person_y : scene_y;
                render_char_scaled(cam, cam->buffer, width, cx, cy, lut[avg], fg, bg);
            }
        }
    }
    fill_y_overflow(cam);
    fill_uv_planes(cam, mask);
    ssize_t written;
    do {
        written = write(cam->fd, cam->buffer, cam->frame_size);
    } while (written < 0 && errno == EINTR);
    if (written < 0 || (size_t)written != cam->frame_size) {
        fprintf(stderr, "cam_output: write: %s\n", strerror(errno));
        return CAM_OUTPUT_ERR_WRITE;
    }
    update_fps(cam);
    return CAM_OUTPUT_OK;
}

void cam_output_set_fg(CamOutput *cam, const uint8_t r, const uint8_t g, const uint8_t b) {
    if (!cam)
        return;
    cam->fg_r = r;
    cam->fg_g = g;
    cam->fg_b = b;
    cam->yuv_valid = false;
    update_color_flags(cam);
}

void cam_output_set_bg(CamOutput *cam, const uint8_t r, const uint8_t g, const uint8_t b) {
    if (!cam)
        return;
    cam->bg_r = r;
    cam->bg_g = g;
    cam->bg_b = b;
    cam->yuv_valid = false;
    update_color_flags(cam);
}

void cam_output_set_scene_color(CamOutput *cam, const uint8_t r, const uint8_t g, const uint8_t b) {
    if (!cam)
        return;
    cam->scene_r = r;
    cam->scene_g = g;
    cam->scene_b = b;
    cam->yuv_valid = false;
    update_color_flags(cam);
}

void cam_output_set_inverted(CamOutput *cam, const int inverted) {
    if (!cam)
        return;
    cam->inverted = inverted;
    cam->brightness_lut_valid = false;
}

void cam_output_get_size(const CamOutput *cam, int *w, int *h) {
    if (!cam) {
        if (w)
            *w = 0;
        if (h)
            *h = 0;
        return;
    }
    if (w)
        *w = cam->width;
    if (h)
        *h = cam->height;
}

void cam_output_get_grid(const CamOutput *cam, int *cols, int *rows) {
    if (!cam) {
        if (cols)
            *cols = 0;
        if (rows)
            *rows = 0;
        return;
    }
    if (cols)
        *cols = cam->cols;
    if (rows)
        *rows = cam->rows;
}

double cam_output_get_fps(const CamOutput *cam) {
    return cam ? cam->fps : 0.0;
}

const uint8_t *cam_output_get_buffer(const CamOutput *cam) {
    return cam ? cam->buffer : NULL;
}

const char *cam_output_strerror(const CamOutputError err) {
    const int idx = -err;
    if (idx >= 0 && (size_t)idx < NUM_ERRORS && ERROR_MSGS[idx])
        return ERROR_MSGS[idx];
    return "Unknown error";
}
