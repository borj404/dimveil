// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 borj404

/**
 * @file segmentation.c
 */

#include <onnxruntime_c_api.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "segmentation.h"

#define MODEL_INPUT_SIZE 256
#define MAX_FAILURES     10
#define DEFAULT_INTERVAL 1
#define MAX_INTERVAL     30
#define INTRA_OP_THREADS 2

static const char *const ERR_MSG[] = {"Success",  "Input failed", "Output failed", "Inference failed",
                                      "Disabled", "Skipped",      "Invalid"};
#define ERR_MSG_COUNT (sizeof(ERR_MSG) / sizeof(ERR_MSG[0]))

typedef struct {
    int *idx0;
    int *idx1;
    float *frac;
} ResizeTable;

struct Segmenter {
    const OrtApi *api;
    OrtEnv *env;
    OrtSession *session;
    OrtSessionOptions *opts;
    OrtMemoryInfo *mem_info;
    int frame_w, frame_h;
    int mask_cols, mask_rows;
    ResizeTable rx, ry;
    ResizeTable mx, my;
    float *input;
    uint8_t *mask;
    char *in_name;
    char *out_name;
    int interval;
    int frame_count;
    int has_mask;
    int failure_count;
    int disabled;
};

// Precompute bilinear resize lookup table
static int resize_table_init(ResizeTable *t, const int src, const int dst) {
    t->idx0 = malloc((size_t)dst * sizeof(int));
    t->idx1 = malloc((size_t)dst * sizeof(int));
    t->frac = malloc((size_t)dst * sizeof(float));
    if (!t->idx0 || !t->idx1 || !t->frac) {
        free(t->idx0);
        free(t->idx1);
        free(t->frac);
        t->idx0 = t->idx1 = NULL;
        t->frac = NULL;
        return -1;
    }
    const float scale = src > 1 && dst > 1 ? (float)(src - 1) / (float)(dst - 1) : 0.0f;
    for (int i = 0; i < dst; i++) {
        const float pos = (float)i * scale;
        const int i0 = (int)pos;
        t->idx0[i] = i0;
        t->idx1[i] = i0 + 1 < src ? i0 + 1 : i0;
        t->frac[i] = pos - (float)i0;
    }
    return 0;
}

static void resize_table_free(ResizeTable *t) {
    free(t->idx0);
    free(t->idx1);
    free(t->frac);
    t->idx0 = t->idx1 = NULL;
    t->frac = NULL;
}

// Bilinear resize RGB to float NHWC for model input
static void resize_rgb_nhwc(const uint8_t *const restrict src, const int src_w, const ResizeTable *const restrict rx,
                            const ResizeTable *const restrict ry, float *const restrict dst) {
    const float inv255 = 1.0f / 255.0f;
    const int stride = src_w * 3;
    for (int y = 0; y < MODEL_INPUT_SIZE; y++) {
        const int y0 = ry->idx0[y];
        const int y1 = ry->idx1[y];
        const float fy = ry->frac[y];
        const float fy1 = 1.0f - fy;
        const uint8_t *r0 = src + y0 * stride;
        const uint8_t *r1 = src + y1 * stride;
        float *out = dst + y * MODEL_INPUT_SIZE * 3;
        for (int x = 0; x < MODEL_INPUT_SIZE; x++) {
            const int x0 = rx->idx0[x];
            const int x1 = rx->idx1[x];
            const float fx = rx->frac[x];
            const float fx1 = 1.0f - fx;
            // Bilinear interpolation weights
            const float w00 = fx1 * fy1;
            const float w01 = fx * fy1;
            const float w10 = fx1 * fy;
            const float w11 = fx * fy;
            const uint8_t *p00 = r0 + x0 * 3;
            const uint8_t *p01 = r0 + x1 * 3;
            const uint8_t *p10 = r1 + x0 * 3;
            const uint8_t *p11 = r1 + x1 * 3;
            out[0] = (p00[0] * w00 + p01[0] * w01 + p10[0] * w10 + p11[0] * w11) * inv255;
            out[1] = (p00[1] * w00 + p01[1] * w01 + p10[1] * w10 + p11[1] * w11) * inv255;
            out[2] = (p00[2] * w00 + p01[2] * w01 + p10[2] * w10 + p11[2] * w11) * inv255;
            out += 3;
        }
    }
}

// Bilinear resize float mask to uint8 output
static void resize_mask_u8(const float *const restrict src, const int src_w, const ResizeTable *const restrict rx,
                           const ResizeTable *const restrict ry, uint8_t *const restrict dst, const int dst_w,
                           const int dst_h) {
    for (int y = 0; y < dst_h; y++) {
        const int y0 = ry->idx0[y];
        const int y1 = ry->idx1[y];
        const float fy = ry->frac[y];
        const float fy1 = 1.0f - fy;
        const float *r0 = src + y0 * src_w;
        const float *r1 = src + y1 * src_w;
        uint8_t *out = dst + y * dst_w;
        for (int x = 0; x < dst_w; x++) {
            const int x0 = rx->idx0[x];
            const int x1 = rx->idx1[x];
            const float fx = rx->frac[x];
            const float fx1 = 1.0f - fx;
            const float w00 = fx1 * fy1;
            const float w01 = fx * fy1;
            const float w10 = fx1 * fy;
            const float w11 = fx * fy;
            const float v = r0[x0] * w00 + r0[x1] * w01 + r1[x0] * w10 + r1[x1] * w11;
            const int iv = (int)(v * 255.0f + 0.5f);
            out[x] = (uint8_t)(iv < 0 ? 0 : iv > 255 ? 255 : iv);
        }
    }
}

static void ort_release(const OrtApi *api, OrtStatus *s) {
    if (s)
        api->ReleaseStatus(s);
}

static int ort_check(const OrtApi *api, OrtStatus *s, const char *msg) {
    if (!s)
        return 0;
    fprintf(stderr, "segmenter: %s: %s\n", msg, api->GetErrorMessage(s));
    api->ReleaseStatus(s);
    return -1;
}

Segmenter *segmenter_init(const char *model_path, const int frame_w, const int frame_h, const int mask_cols,
                          const int mask_rows) {
    if (!model_path || frame_w <= 0 || frame_h <= 0 || mask_cols <= 0 || mask_rows <= 0)
        return NULL;
    Segmenter *seg = calloc(1, sizeof(Segmenter));
    if (!seg)
        return NULL;
    seg->frame_w = frame_w;
    seg->frame_h = frame_h;
    seg->mask_cols = mask_cols;
    seg->mask_rows = mask_rows;
    seg->interval = DEFAULT_INTERVAL;
    // Initialize to run on first frame
    seg->frame_count = DEFAULT_INTERVAL - 1;
    if (resize_table_init(&seg->rx, frame_w, MODEL_INPUT_SIZE) ||
        resize_table_init(&seg->ry, frame_h, MODEL_INPUT_SIZE) ||
        resize_table_init(&seg->mx, MODEL_INPUT_SIZE, mask_cols) ||
        resize_table_init(&seg->my, MODEL_INPUT_SIZE, mask_rows)) {
        fprintf(stderr, "segmenter: resize table alloc failed\n");
        goto fail;
    }
    const OrtApiBase *base = OrtGetApiBase();
    if (!base) {
        fprintf(stderr, "segmenter: ONNX Runtime API unavailable\n");
        goto fail;
    }
    seg->api = base->GetApi(ORT_API_VERSION);
    if (!seg->api) {
        fprintf(stderr, "segmenter: ONNX Runtime API unavailable\n");
        goto fail;
    }
    OrtStatus *st = seg->api->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "seg", &seg->env);
    if (ort_check(seg->api, st, "CreateEnv"))
        goto fail;
    st = seg->api->CreateSessionOptions(&seg->opts);
    if (ort_check(seg->api, st, "CreateSessionOptions"))
        goto fail;
    st = seg->api->SetIntraOpNumThreads(seg->opts, INTRA_OP_THREADS);
    ort_release(seg->api, st);
    st = seg->api->SetSessionGraphOptimizationLevel(seg->opts, ORT_ENABLE_ALL);
    ort_release(seg->api, st);
    st = seg->api->CreateSession(seg->env, model_path, seg->opts, &seg->session);
    if (ort_check(seg->api, st, "CreateSession"))
        goto fail;
    st = seg->api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &seg->mem_info);
    if (ort_check(seg->api, st, "CreateCpuMemoryInfo"))
        goto fail;
    OrtAllocator *alloc;
    st = seg->api->GetAllocatorWithDefaultOptions(&alloc);
    if (ort_check(seg->api, st, "GetAllocator"))
        goto fail;
    char *name;
    st = seg->api->SessionGetInputName(seg->session, 0, alloc, &name);
    if (st || !name) {
        ort_check(seg->api, st, "GetInputName");
        goto fail;
    }
    seg->in_name = strdup(name);
    st = seg->api->AllocatorFree(alloc, name);
    ort_release(seg->api, st);
    if (!seg->in_name)
        goto fail;
    st = seg->api->SessionGetOutputName(seg->session, 0, alloc, &name);
    if (st || !name) {
        ort_check(seg->api, st, "GetOutputName");
        goto fail;
    }
    seg->out_name = strdup(name);
    st = seg->api->AllocatorFree(alloc, name);
    ort_release(seg->api, st);
    if (!seg->out_name)
        goto fail;
    seg->input = malloc(MODEL_INPUT_SIZE * MODEL_INPUT_SIZE * 3 * sizeof(float));
    seg->mask = calloc((size_t)mask_cols * (size_t)mask_rows, 1);
    if (!seg->input || !seg->mask) {
        fprintf(stderr, "segmenter: buffer alloc failed\n");
        goto fail;
    }
    return seg;
fail:
    segmenter_close(seg);
    return NULL;
}

void segmenter_close(Segmenter *seg) {
    if (!seg)
        return;
    free(seg->mask);
    free(seg->input);
    free(seg->in_name);
    free(seg->out_name);
    resize_table_free(&seg->rx);
    resize_table_free(&seg->ry);
    resize_table_free(&seg->mx);
    resize_table_free(&seg->my);
    if (seg->api) {
        if (seg->mem_info)
            seg->api->ReleaseMemoryInfo(seg->mem_info);
        if (seg->session)
            seg->api->ReleaseSession(seg->session);
        if (seg->opts)
            seg->api->ReleaseSessionOptions(seg->opts);
        if (seg->env)
            seg->api->ReleaseEnv(seg->env);
    }
    free(seg);
}

SegError segmenter_process(Segmenter *seg, const uint8_t *rgb) {
    if (!seg || !rgb)
        return SEG_ERR_INVALID;
    if (seg->disabled)
        return SEG_ERR_DISABLED;
    // Skip frames based on interval setting
    if (++seg->frame_count < seg->interval)
        return SEG_ERR_SKIPPED;
    seg->frame_count = 0;
    resize_rgb_nhwc(rgb, seg->frame_w, &seg->rx, &seg->ry, seg->input);
    const int64_t shape[] = {1, MODEL_INPUT_SIZE, MODEL_INPUT_SIZE, 3};
    const size_t size = MODEL_INPUT_SIZE * MODEL_INPUT_SIZE * 3 * sizeof(float);
    OrtValue *in_tensor = NULL;
    OrtStatus *st = seg->api->CreateTensorWithDataAsOrtValue(seg->mem_info, seg->input, size, shape, 4,
                                                             ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in_tensor);
    if (ort_check(seg->api, st, "CreateTensor")) {
        // Disable after MAX_FAILURES consecutive errors
        if (++seg->failure_count >= MAX_FAILURES)
            seg->disabled = 1;
        return SEG_ERR_INPUT;
    }
    const char *in_names[] = {seg->in_name};
    const char *out_names[] = {seg->out_name};
    OrtValue *out_tensor = NULL;
    st = seg->api->Run(seg->session, NULL, in_names, (const OrtValue *const *)&in_tensor, 1, out_names, 1, &out_tensor);
    seg->api->ReleaseValue(in_tensor);
    if (ort_check(seg->api, st, "Run")) {
        if (++seg->failure_count >= MAX_FAILURES)
            seg->disabled = 1;
        return SEG_ERR_INFERENCE;
    }
    float *data;
    st = seg->api->GetTensorMutableData(out_tensor, (void **)&data);
    if (st || !data) {
        ort_check(seg->api, st, "GetTensorData");
        seg->api->ReleaseValue(out_tensor);
        if (++seg->failure_count >= MAX_FAILURES)
            seg->disabled = 1;
        return SEG_ERR_OUTPUT;
    }
    int out_w = MODEL_INPUT_SIZE, out_h = MODEL_INPUT_SIZE;
    // Handle dynamic output dimensions (NHWC or NCHW)
    OrtTensorTypeAndShapeInfo *info = NULL;
    OrtStatus *st2 = seg->api->GetTensorTypeAndShape(out_tensor, &info);
    if (!st2 && info) {
        size_t ndim = 0;
        st2 = seg->api->GetDimensionsCount(info, &ndim);
        if (!st2 && ndim == 4) {
            int64_t dims[4];
            OrtStatus *st3 = seg->api->GetDimensions(info, dims, 4);
            if (!st3) {
                if (dims[3] == 1) {
                    out_h = (int)dims[1];
                    out_w = (int)dims[2];
                } else if (dims[1] == 1) {
                    out_h = (int)dims[2];
                    out_w = (int)dims[3];
                }
            }
            ort_release(seg->api, st3);
        }
        ort_release(seg->api, st2);
        seg->api->ReleaseTensorTypeAndShapeInfo(info);
    } else {
        ort_release(seg->api, st2);
    }
    if (out_w == MODEL_INPUT_SIZE && out_h == MODEL_INPUT_SIZE) {
        resize_mask_u8(data, out_w, &seg->mx, &seg->my, seg->mask, seg->mask_cols, seg->mask_rows);
    } else {
        static int warned = 0;
        if (!warned) {
            fprintf(stderr, "segmenter: unexpected output size %dx%d\n", out_w, out_h);
            warned = 1;
        }
        ResizeTable tx = {0}, ty = {0};
        const int ok = resize_table_init(&tx, out_w, seg->mask_cols) == 0 &&
                       resize_table_init(&ty, out_h, seg->mask_rows) == 0;
        if (ok)
            resize_mask_u8(data, out_w, &tx, &ty, seg->mask, seg->mask_cols, seg->mask_rows);
        resize_table_free(&tx);
        resize_table_free(&ty);
        if (!ok) {
            seg->api->ReleaseValue(out_tensor);
            if (++seg->failure_count >= MAX_FAILURES)
                seg->disabled = 1;
            return SEG_ERR_OUTPUT;
        }
    }
    seg->api->ReleaseValue(out_tensor);
    seg->has_mask = 1;
    seg->failure_count = 0;
    return SEG_OK;
}

const uint8_t *segmenter_get_mask(const Segmenter *seg) {
    return seg && seg->has_mask ? seg->mask : NULL;
}

void segmenter_get_mask_size(const Segmenter *seg, int *cols, int *rows) {
    if (cols)
        *cols = seg ? seg->mask_cols : 0;
    if (rows)
        *rows = seg ? seg->mask_rows : 0;
}

void segmenter_set_interval(Segmenter *seg, const int interval) {
    if (seg && interval >= 1 && interval <= MAX_INTERVAL) {
        seg->interval = interval;
        seg->frame_count = interval - 1;
    }
}

int segmenter_get_interval(const Segmenter *seg) {
    return seg ? seg->interval : 0;
}

int segmenter_has_mask(const Segmenter *seg) {
    return seg ? seg->has_mask : 0;
}

int segmenter_is_enabled(const Segmenter *seg) {
    return seg ? !seg->disabled : 0;
}

const char *segmenter_strerror(const SegError err) {
    const int idx = -err;
    if (idx >= 0 && (size_t)idx < ERR_MSG_COUNT)
        return ERR_MSG[idx];
    return "Unknown error";
}
