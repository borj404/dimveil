// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 borj404

/**
 * @file pixel_convert.c
 */

#include <stdlib.h>
#include <string.h>
#include <linux/videodev2.h>

#include "pixel_convert.h"

#if (defined(__x86_64__) || defined(__i386__)) && (defined(__SSE2__) || defined(HAVE_SSE2))
#define USE_SSE2 1
#include <emmintrin.h>
#endif
#if (defined(__x86_64__) || defined(__i386__)) && (defined(__SSSE3__) || defined(HAVE_SSSE3))
#define USE_SSSE3 1
#include <tmmintrin.h>
#endif

// BT.601 coefficients scaled x256 >> 8
#define LUMA_R     77
#define LUMA_G     150
#define LUMA_B     29
#define YUV_V_TO_R 359
#define YUV_U_TO_G 88
#define YUV_V_TO_G 183
#define YUV_U_TO_B 454

static uint8_t clamp_u8(const int v) {
    return v < 0 ? 0 : v > 255 ? 255 : (uint8_t)v;
}

static uint8_t rgb_to_luma(const uint8_t r, const uint8_t g, const uint8_t b) {
    return (uint8_t)((LUMA_R * r + LUMA_G * g + LUMA_B * b) >> 8);
}

static void yuv_to_rgb(const int y, const int u, const int v, uint8_t *rgb) {
    rgb[0] = clamp_u8(y + (v * YUV_V_TO_R >> 8));
    rgb[1] = clamp_u8(y - (u * YUV_U_TO_G >> 8) - (v * YUV_V_TO_G >> 8));
    rgb[2] = clamp_u8(y + (u * YUV_U_TO_B >> 8));
}

static int calc_stride(const uint32_t format, const int w) {
    switch (format) {
        case V4L2_PIX_FMT_GREY:
        case V4L2_PIX_FMT_NV12:
        case V4L2_PIX_FMT_NV21:
        case V4L2_PIX_FMT_YUV420:
        case V4L2_PIX_FMT_YVU420: return w;
        case V4L2_PIX_FMT_Y16:
        case V4L2_PIX_FMT_YUYV:
        case V4L2_PIX_FMT_UYVY: return w * 2;
        case V4L2_PIX_FMT_RGB24:
        case V4L2_PIX_FMT_BGR24: return w * 3;
        default: return -1;
    }
}

static size_t calc_min_size(const uint32_t format, const int h, const int stride) {
    switch (format) {
        case V4L2_PIX_FMT_NV12:
        case V4L2_PIX_FMT_NV21:
        case V4L2_PIX_FMT_YUV420:
        case V4L2_PIX_FMT_YVU420: return (size_t)stride * (size_t)h * 3 / 2;
        default: return calc_stride(format, 1) > 0 ? (size_t)stride * (size_t)h : 0;
    }
}

static void conv_copy_y(const GrayFrame *restrict dst, const uint8_t *restrict src, const int w, const int h,
                        const int src_stride) {
    for (int y = 0; y < h; y++)
        memcpy(dst->data + y * dst->stride, src + y * src_stride, (size_t)w);
}

static void conv_y16(const GrayFrame *restrict dst, const uint8_t *restrict src, const int w, const int h,
                     const int src_stride) {
    for (int y = 0; y < h; y++) {
        const uint8_t *row = src + y * src_stride;
        uint8_t *out = dst->data + y * dst->stride;
        int x = 0;
        for (; x <= w - 4; x += 4) {
            const uint8_t *p = row + x * 2;
            out[x] = p[1];
            out[x + 1] = p[3];
            out[x + 2] = p[5];
            out[x + 3] = p[7];
        }
        for (; x < w; x++)
            out[x] = row[x * 2 + 1];
    }
}

#ifdef USE_SSSE3
__attribute__((target("ssse3"))) static void conv_yuyv(const GrayFrame *restrict dst, const uint8_t *restrict src,
                                                       const int w, const int h, const int src_stride) {
    const __m128i shuf = _mm_set_epi8(-1, -1, -1, -1, -1, -1, -1, -1, 14, 12, 10, 8, 6, 4, 2, 0);
    for (int y = 0; y < h; y++) {
        const uint8_t *row = src + y * src_stride;
        uint8_t *out = dst->data + y * dst->stride;
        int x = 0;
        for (; x <= w - 16; x += 16) {
            const __m128i v0 = _mm_loadu_si128((const __m128i *)(row + x * 2));
            const __m128i v1 = _mm_loadu_si128((const __m128i *)(row + x * 2 + 16));
            const __m128i y0 = _mm_shuffle_epi8(v0, shuf);
            const __m128i y1 = _mm_shuffle_epi8(v1, shuf);
            _mm_storeu_si128((__m128i *)(out + x), _mm_unpacklo_epi64(y0, y1));
        }
        for (; x < w; x++)
            out[x] = row[x * 2];
    }
}

__attribute__((target("ssse3"))) static void conv_uyvy(const GrayFrame *restrict dst, const uint8_t *restrict src,
                                                       const int w, const int h, const int src_stride) {
    const __m128i shuf = _mm_set_epi8(-1, -1, -1, -1, -1, -1, -1, -1, 15, 13, 11, 9, 7, 5, 3, 1);
    for (int y = 0; y < h; y++) {
        const uint8_t *row = src + y * src_stride;
        uint8_t *out = dst->data + y * dst->stride;
        int x = 0;
        for (; x <= w - 16; x += 16) {
            const __m128i v0 = _mm_loadu_si128((const __m128i *)(row + x * 2));
            const __m128i v1 = _mm_loadu_si128((const __m128i *)(row + x * 2 + 16));
            const __m128i y0 = _mm_shuffle_epi8(v0, shuf);
            const __m128i y1 = _mm_shuffle_epi8(v1, shuf);
            _mm_storeu_si128((__m128i *)(out + x), _mm_unpacklo_epi64(y0, y1));
        }
        for (; x < w; x++)
            out[x] = row[x * 2 + 1];
    }
}

#elif defined(USE_SSE2)
__attribute__((target("sse2"))) static void conv_yuyv(const GrayFrame *restrict dst, const uint8_t *restrict src,
                                                      const int w, const int h, const int src_stride) {
    const __m128i mask = _mm_set1_epi16(0x00FF);
    for (int y = 0; y < h; y++) {
        const uint8_t *row = src + y * src_stride;
        uint8_t *out = dst->data + y * dst->stride;
        int x = 0;
        for (; x <= w - 16; x += 16) {
            __m128i v0 = _mm_loadu_si128((const __m128i *)(row + x * 2));
            __m128i v1 = _mm_loadu_si128((const __m128i *)(row + x * 2 + 16));
            __m128i y0 = _mm_and_si128(v0, mask);
            __m128i y1 = _mm_and_si128(v1, mask);
            _mm_storeu_si128((__m128i *)(out + x), _mm_packus_epi16(y0, y1));
        }
        for (; x < w; x++)
            out[x] = row[x * 2];
    }
}

__attribute__((target("sse2"))) static void conv_uyvy(const GrayFrame *restrict dst, const uint8_t *restrict src,
                                                      const int w, const int h, const int src_stride) {
    for (int y = 0; y < h; y++) {
        const uint8_t *row = src + y * src_stride;
        uint8_t *out = dst->data + y * dst->stride;
        int x = 0;
        for (; x <= w - 16; x += 16) {
            __m128i v0 = _mm_loadu_si128((const __m128i *)(row + x * 2));
            __m128i v1 = _mm_loadu_si128((const __m128i *)(row + x * 2 + 16));
            __m128i y0 = _mm_srli_epi16(v0, 8);
            __m128i y1 = _mm_srli_epi16(v1, 8);
            _mm_storeu_si128((__m128i *)(out + x), _mm_packus_epi16(y0, y1));
        }
        for (; x < w; x++)
            out[x] = row[x * 2 + 1];
    }
}

#else
static void conv_yuyv(const GrayFrame *restrict dst, const uint8_t *restrict src, const int w, const int h,
                      const int src_stride) {
    for (int y = 0; y < h; y++) {
        const uint8_t *row = src + y * src_stride;
        uint8_t *out = dst->data + y * dst->stride;
        int x = 0;
        for (; x <= w - 8; x += 8) {
            const uint8_t *p = row + x * 2;
            out[x] = p[0];
            out[x + 1] = p[2];
            out[x + 2] = p[4];
            out[x + 3] = p[6];
            out[x + 4] = p[8];
            out[x + 5] = p[10];
            out[x + 6] = p[12];
            out[x + 7] = p[14];
        }
        for (; x < w; x++)
            out[x] = row[x * 2];
    }
}

static void conv_uyvy(const GrayFrame *restrict dst, const uint8_t *restrict src, const int w, const int h,
                      const int src_stride) {
    for (int y = 0; y < h; y++) {
        const uint8_t *row = src + y * src_stride;
        uint8_t *out = dst->data + y * dst->stride;
        int x = 0;
        for (; x <= w - 8; x += 8) {
            const uint8_t *p = row + x * 2;
            out[x] = p[1];
            out[x + 1] = p[3];
            out[x + 2] = p[5];
            out[x + 3] = p[7];
            out[x + 4] = p[9];
            out[x + 5] = p[11];
            out[x + 6] = p[13];
            out[x + 7] = p[15];
        }
        for (; x < w; x++)
            out[x] = row[x * 2 + 1];
    }
}
#endif

static void conv_rgb24(const GrayFrame *restrict dst, const uint8_t *restrict src, const int w, const int h,
                       const int src_stride) {
    for (int y = 0; y < h; y++) {
        const uint8_t *row = src + y * src_stride;
        uint8_t *out = dst->data + y * dst->stride;
        int x = 0;
        for (; x <= w - 4; x += 4) {
            const uint8_t *p = row + x * 3;
            out[x] = rgb_to_luma(p[0], p[1], p[2]);
            out[x + 1] = rgb_to_luma(p[3], p[4], p[5]);
            out[x + 2] = rgb_to_luma(p[6], p[7], p[8]);
            out[x + 3] = rgb_to_luma(p[9], p[10], p[11]);
        }
        for (; x < w; x++) {
            const uint8_t *p = row + x * 3;
            out[x] = rgb_to_luma(p[0], p[1], p[2]);
        }
    }
}

static void conv_bgr24(const GrayFrame *restrict dst, const uint8_t *restrict src, const int w, const int h,
                       const int src_stride) {
    for (int y = 0; y < h; y++) {
        const uint8_t *row = src + y * src_stride;
        uint8_t *out = dst->data + y * dst->stride;
        int x = 0;
        for (; x <= w - 4; x += 4) {
            const uint8_t *p = row + x * 3;
            out[x] = rgb_to_luma(p[2], p[1], p[0]);
            out[x + 1] = rgb_to_luma(p[5], p[4], p[3]);
            out[x + 2] = rgb_to_luma(p[8], p[7], p[6]);
            out[x + 3] = rgb_to_luma(p[11], p[10], p[9]);
        }
        for (; x < w; x++) {
            const uint8_t *p = row + x * 3;
            out[x] = rgb_to_luma(p[2], p[1], p[0]);
        }
    }
}

// Single pass RGB and grayscale conversion
static void fused_grey(const uint8_t *restrict src, const int w, const int h, const int stride, uint8_t *restrict rgb,
                       const GrayFrame *restrict gray) {
    for (int y = 0; y < h; y++) {
        const uint8_t *row = src + y * stride;
        uint8_t *rgb_row = rgb + y * w * 3;
        uint8_t *gray_row = gray->data + y * gray->stride;
        for (int x = 0; x < w; x++) {
            const uint8_t v = row[x];
            rgb_row[x * 3] = v;
            rgb_row[x * 3 + 1] = v;
            rgb_row[x * 3 + 2] = v;
            gray_row[x] = v;
        }
    }
}

static void fused_y16(const uint8_t *restrict src, const int w, const int h, const int stride, uint8_t *restrict rgb,
                      const GrayFrame *restrict gray) {
    for (int y = 0; y < h; y++) {
        const uint8_t *row = src + y * stride;
        uint8_t *rgb_row = rgb + y * w * 3;
        uint8_t *gray_row = gray->data + y * gray->stride;
        for (int x = 0; x < w; x++) {
            const uint8_t v = row[x * 2 + 1];
            rgb_row[x * 3] = v;
            rgb_row[x * 3 + 1] = v;
            rgb_row[x * 3 + 2] = v;
            gray_row[x] = v;
        }
    }
}

static void fused_yuyv(const uint8_t *restrict src, const int w, const int h, const int stride, uint8_t *restrict rgb,
                       const GrayFrame *restrict gray) {
    const int w_pairs = w & ~1;
    for (int y = 0; y < h; y++) {
        const uint8_t *row = src + y * stride;
        uint8_t *rgb_row = rgb + y * w * 3;
        uint8_t *gray_row = gray->data + y * gray->stride;
        for (int x = 0; x < w_pairs; x += 2) {
            const int y0 = row[x * 2];
            const int u = row[x * 2 + 1] - 128;
            const int y1 = row[x * 2 + 2];
            const int v = row[x * 2 + 3] - 128;
            yuv_to_rgb(y0, u, v, rgb_row + x * 3);
            yuv_to_rgb(y1, u, v, rgb_row + x * 3 + 3);
            gray_row[x] = (uint8_t)y0;
            gray_row[x + 1] = (uint8_t)y1;
        }
        // Handle odd width (last pixel uses U only, no V)
        if (w & 1) {
            const int x = w_pairs;
            const int y0 = row[x * 2];
            const int u = row[x * 2 + 1] - 128;
            const int v = 0;
            yuv_to_rgb(y0, u, v, rgb_row + x * 3);
            gray_row[x] = (uint8_t)y0;
        }
    }
}

static void fused_uyvy(const uint8_t *restrict src, const int w, const int h, const int stride, uint8_t *restrict rgb,
                       const GrayFrame *restrict gray) {
    const int w_pairs = w & ~1;
    for (int y = 0; y < h; y++) {
        const uint8_t *row = src + y * stride;
        uint8_t *rgb_row = rgb + y * w * 3;
        uint8_t *gray_row = gray->data + y * gray->stride;
        for (int x = 0; x < w_pairs; x += 2) {
            const int u = row[x * 2] - 128;
            const int y0 = row[x * 2 + 1];
            const int v = row[x * 2 + 2] - 128;
            const int y1 = row[x * 2 + 3];
            yuv_to_rgb(y0, u, v, rgb_row + x * 3);
            yuv_to_rgb(y1, u, v, rgb_row + x * 3 + 3);
            gray_row[x] = (uint8_t)y0;
            gray_row[x + 1] = (uint8_t)y1;
        }
        // Handle odd width (last pixel uses U only, no V)
        if (w & 1) {
            const int x = w_pairs;
            const int u = row[x * 2] - 128;
            const int y0 = row[x * 2 + 1];
            const int v = 0;
            yuv_to_rgb(y0, u, v, rgb_row + x * 3);
            gray_row[x] = (uint8_t)y0;
        }
    }
}

static void fused_nv12(const uint8_t *restrict src, const int w, const int h, const int stride, uint8_t *restrict rgb,
                       const GrayFrame *restrict gray) {
    const uint8_t *y_plane = src;
    const uint8_t *uv_plane = src + stride * h;
    for (int y = 0; y < h; y++) {
        const uint8_t *y_row = y_plane + y * stride;
        const uint8_t *uv_row = uv_plane + (y >> 1) * stride;
        uint8_t *rgb_row = rgb + y * w * 3;
        uint8_t *gray_row = gray->data + y * gray->stride;
        for (int x = 0; x < w; x++) {
            const int luma = y_row[x];
            const int uv_idx = (x >> 1) << 1;
            const int u = uv_row[uv_idx] - 128;
            const int v = uv_row[uv_idx + 1] - 128;
            yuv_to_rgb(luma, u, v, rgb_row + x * 3);
            gray_row[x] = (uint8_t)luma;
        }
    }
}

static void fused_nv21(const uint8_t *restrict src, const int w, const int h, const int stride, uint8_t *restrict rgb,
                       const GrayFrame *restrict gray) {
    const uint8_t *y_plane = src;
    const uint8_t *vu_plane = src + stride * h;
    for (int y = 0; y < h; y++) {
        const uint8_t *y_row = y_plane + y * stride;
        const uint8_t *vu_row = vu_plane + (y >> 1) * stride;
        uint8_t *rgb_row = rgb + y * w * 3;
        uint8_t *gray_row = gray->data + y * gray->stride;
        for (int x = 0; x < w; x++) {
            const int luma = y_row[x];
            const int vu_idx = (x >> 1) << 1;
            const int v = vu_row[vu_idx] - 128;
            const int u = vu_row[vu_idx + 1] - 128;
            yuv_to_rgb(luma, u, v, rgb_row + x * 3);
            gray_row[x] = (uint8_t)luma;
        }
    }
}

static void fused_yuv420(const uint8_t *restrict src, const int w, const int h, const int stride, uint8_t *restrict rgb,
                         const GrayFrame *restrict gray) {
    const uint8_t *y_plane = src;
    const int uv_stride = stride >> 1;
    const uint8_t *u_plane = src + stride * h;
    const uint8_t *v_plane = u_plane + uv_stride * (h >> 1);
    for (int y = 0; y < h; y++) {
        const uint8_t *y_row = y_plane + y * stride;
        const uint8_t *u_row = u_plane + (y >> 1) * uv_stride;
        const uint8_t *v_row = v_plane + (y >> 1) * uv_stride;
        uint8_t *rgb_row = rgb + y * w * 3;
        uint8_t *gray_row = gray->data + y * gray->stride;
        for (int x = 0; x < w; x++) {
            const int luma = y_row[x];
            const int uv_x = x >> 1;
            const int u = u_row[uv_x] - 128;
            const int v = v_row[uv_x] - 128;
            yuv_to_rgb(luma, u, v, rgb_row + x * 3);
            gray_row[x] = (uint8_t)luma;
        }
    }
}

static void fused_yvu420(const uint8_t *restrict src, const int w, const int h, const int stride, uint8_t *restrict rgb,
                         const GrayFrame *restrict gray) {
    const uint8_t *y_plane = src;
    const int uv_stride = stride >> 1;
    const uint8_t *v_plane = src + stride * h;
    const uint8_t *u_plane = v_plane + uv_stride * (h >> 1);
    for (int y = 0; y < h; y++) {
        const uint8_t *y_row = y_plane + y * stride;
        const uint8_t *u_row = u_plane + (y >> 1) * uv_stride;
        const uint8_t *v_row = v_plane + (y >> 1) * uv_stride;
        uint8_t *rgb_row = rgb + y * w * 3;
        uint8_t *gray_row = gray->data + y * gray->stride;
        for (int x = 0; x < w; x++) {
            const int luma = y_row[x];
            const int uv_x = x >> 1;
            const int u = u_row[uv_x] - 128;
            const int v = v_row[uv_x] - 128;
            yuv_to_rgb(luma, u, v, rgb_row + x * 3);
            gray_row[x] = (uint8_t)luma;
        }
    }
}

static void fused_rgb24(const uint8_t *restrict src, const int w, const int h, const int stride, uint8_t *restrict rgb,
                        const GrayFrame *restrict gray) {
    for (int y = 0; y < h; y++) {
        const uint8_t *row = src + y * stride;
        uint8_t *rgb_row = rgb + y * w * 3;
        uint8_t *gray_row = gray->data + y * gray->stride;
        int x = 0;
        for (; x <= w - 4; x += 4) {
            const uint8_t *p = row + x * 3;
            uint8_t *o = rgb_row + x * 3;
            o[0] = p[0];
            o[1] = p[1];
            o[2] = p[2];
            o[3] = p[3];
            o[4] = p[4];
            o[5] = p[5];
            o[6] = p[6];
            o[7] = p[7];
            o[8] = p[8];
            o[9] = p[9];
            o[10] = p[10];
            o[11] = p[11];
            gray_row[x] = rgb_to_luma(p[0], p[1], p[2]);
            gray_row[x + 1] = rgb_to_luma(p[3], p[4], p[5]);
            gray_row[x + 2] = rgb_to_luma(p[6], p[7], p[8]);
            gray_row[x + 3] = rgb_to_luma(p[9], p[10], p[11]);
        }
        for (; x < w; x++) {
            const uint8_t *p = row + x * 3;
            rgb_row[x * 3] = p[0];
            rgb_row[x * 3 + 1] = p[1];
            rgb_row[x * 3 + 2] = p[2];
            gray_row[x] = rgb_to_luma(p[0], p[1], p[2]);
        }
    }
}

static void fused_bgr24(const uint8_t *restrict src, const int w, const int h, const int stride, uint8_t *restrict rgb,
                        const GrayFrame *restrict gray) {
    for (int y = 0; y < h; y++) {
        const uint8_t *row = src + y * stride;
        uint8_t *rgb_row = rgb + y * w * 3;
        uint8_t *gray_row = gray->data + y * gray->stride;
        int x = 0;
        for (; x <= w - 4; x += 4) {
            const uint8_t *p = row + x * 3;
            uint8_t *o = rgb_row + x * 3;
            o[0] = p[2];
            o[1] = p[1];
            o[2] = p[0];
            gray_row[x] = rgb_to_luma(p[2], p[1], p[0]);
            o[3] = p[5];
            o[4] = p[4];
            o[5] = p[3];
            gray_row[x + 1] = rgb_to_luma(p[5], p[4], p[3]);
            o[6] = p[8];
            o[7] = p[7];
            o[8] = p[6];
            gray_row[x + 2] = rgb_to_luma(p[8], p[7], p[6]);
            o[9] = p[11];
            o[10] = p[10];
            o[11] = p[9];
            gray_row[x + 3] = rgb_to_luma(p[11], p[10], p[9]);
        }
        for (; x < w; x++) {
            const uint8_t *p = row + x * 3;
            rgb_row[x * 3] = p[2];
            rgb_row[x * 3 + 1] = p[1];
            rgb_row[x * 3 + 2] = p[0];
            gray_row[x] = rgb_to_luma(p[2], p[1], p[0]);
        }
    }
}

GrayFrame *gray_frame_alloc(const int width, const int height) {
    if (width <= 0 || height <= 0)
        return NULL;
    // Round up to 16-byte alignment
    const int stride = (width + 15) & ~15;
    if ((size_t)height > SIZE_MAX / (size_t)stride)
        return NULL;
    GrayFrame *frame = malloc(sizeof(GrayFrame));
    if (!frame)
        return NULL;
    frame->width = width;
    frame->height = height;
    frame->stride = stride;
    frame->size = (size_t)stride * (size_t)height;
    // Round up to 64-byte alignment
    const size_t alloc_size = (frame->size + 63) & ~(size_t)63;
    frame->data = aligned_alloc(64, alloc_size);
    if (!frame->data) {
        free(frame);
        return NULL;
    }
    memset(frame->data, 0, alloc_size);
    return frame;
}

void gray_frame_free(GrayFrame *frame) {
    if (frame) {
        free(frame->data);
        free(frame);
    }
}

int convert_to_grayscale(GrayFrame *dst, const uint8_t *src, const size_t src_size, const int w, const int h,
                         int stride, const uint32_t format) {
    if (!dst || !src || !dst->data)
        return -1;
    if (w <= 0 || h <= 0)
        return -1;
    if (dst->width < w || dst->height < h)
        return -1;
    if (stride <= 0) {
        stride = calc_stride(format, w);
        if (stride < 0)
            return -1;
    }
    const size_t min_size = calc_min_size(format, h, stride);
    if (min_size == 0 || src_size < min_size)
        return -1;
    switch (format) {
        case V4L2_PIX_FMT_GREY:
        case V4L2_PIX_FMT_NV12:
        case V4L2_PIX_FMT_NV21:
        case V4L2_PIX_FMT_YUV420:
        case V4L2_PIX_FMT_YVU420: conv_copy_y(dst, src, w, h, stride); break;
        case V4L2_PIX_FMT_Y16: conv_y16(dst, src, w, h, stride); break;
        case V4L2_PIX_FMT_YUYV: conv_yuyv(dst, src, w, h, stride); break;
        case V4L2_PIX_FMT_UYVY: conv_uyvy(dst, src, w, h, stride); break;
        case V4L2_PIX_FMT_RGB24: conv_rgb24(dst, src, w, h, stride); break;
        case V4L2_PIX_FMT_BGR24: conv_bgr24(dst, src, w, h, stride); break;
        default: return -1;
    }
    return 0;
}

int convert_to_rgb_and_gray(const uint8_t *src, const size_t src_size, const int w, const int h, int stride,
                            const uint32_t format, uint8_t *rgb_out, GrayFrame *gray_out) {
    if (!src || !rgb_out || !gray_out || !gray_out->data)
        return -1;
    if (w <= 0 || h <= 0)
        return -1;
    if (gray_out->width < w || gray_out->height < h)
        return -1;
    if (stride <= 0) {
        stride = calc_stride(format, w);
        if (stride < 0)
            return -1;
    }
    const size_t min_size = calc_min_size(format, h, stride);
    if (min_size == 0 || src_size < min_size)
        return -1;
    switch (format) {
        case V4L2_PIX_FMT_GREY: fused_grey(src, w, h, stride, rgb_out, gray_out); break;
        case V4L2_PIX_FMT_Y16: fused_y16(src, w, h, stride, rgb_out, gray_out); break;
        case V4L2_PIX_FMT_YUYV: fused_yuyv(src, w, h, stride, rgb_out, gray_out); break;
        case V4L2_PIX_FMT_UYVY: fused_uyvy(src, w, h, stride, rgb_out, gray_out); break;
        case V4L2_PIX_FMT_NV12: fused_nv12(src, w, h, stride, rgb_out, gray_out); break;
        case V4L2_PIX_FMT_NV21: fused_nv21(src, w, h, stride, rgb_out, gray_out); break;
        case V4L2_PIX_FMT_YUV420: fused_yuv420(src, w, h, stride, rgb_out, gray_out); break;
        case V4L2_PIX_FMT_YVU420: fused_yvu420(src, w, h, stride, rgb_out, gray_out); break;
        case V4L2_PIX_FMT_RGB24: fused_rgb24(src, w, h, stride, rgb_out, gray_out); break;
        case V4L2_PIX_FMT_BGR24: fused_bgr24(src, w, h, stride, rgb_out, gray_out); break;
        default: return -1;
    }
    return 0;
}

int is_format_supported(const uint32_t format) {
    return calc_stride(format, 1) > 0;
}

const char *format_name(const uint32_t format) {
    switch (format) {
        case V4L2_PIX_FMT_GREY: return "GREY";
        case V4L2_PIX_FMT_Y16: return "Y16";
        case V4L2_PIX_FMT_YUYV: return "YUYV";
        case V4L2_PIX_FMT_UYVY: return "UYVY";
        case V4L2_PIX_FMT_NV12: return "NV12";
        case V4L2_PIX_FMT_NV21: return "NV21";
        case V4L2_PIX_FMT_YUV420: return "YUV420";
        case V4L2_PIX_FMT_YVU420: return "YVU420";
        case V4L2_PIX_FMT_RGB24: return "RGB24";
        case V4L2_PIX_FMT_BGR24: return "BGR24";
        case V4L2_PIX_FMT_MJPEG: return "MJPEG (unsupported)";
        default: return "Unknown";
    }
}
