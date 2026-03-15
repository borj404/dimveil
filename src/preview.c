// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 borj404

/**
 * @file preview.c
 */

#include <SDL2/SDL.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include "preview.h"

#define DEFAULT_WIDTH  640
#define DEFAULT_HEIGHT 480
#define DEFAULT_TITLE  "Virtual Cam Preview"

struct Preview {
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *texture;
    int width, height;
    int tex_w, tex_h;
    Uint32 tex_fmt;
    bool is_open;
    bool sdl_owned;
};

// Reference counter for SDL_Init/SDL_Quit
static int sdl_refcount = 0;

static const char *const ERROR_MSGS[] = {
        [0] = "Success",
        [-PREVIEW_ERR_INIT] = "SDL initialization failed",
        [-PREVIEW_ERR_WINDOW] = "Window creation failed",
        [-PREVIEW_ERR_RENDERER] = "Renderer creation failed",
        [-PREVIEW_ERR_TEXTURE] = "Texture creation failed",
        [-PREVIEW_ERR_MEMORY] = "Memory allocation failed",
        [-PREVIEW_ERR_INVALID] = "Invalid parameter",
        [-PREVIEW_ERR_CLOSED] = "Window was closed",
};
#define NUM_ERRORS (sizeof(ERROR_MSGS) / sizeof(ERROR_MSGS[0]))

const char *preview_strerror(const PreviewError err) {
    const int idx = -err;
    if (idx >= 0 && (size_t)idx < NUM_ERRORS && ERROR_MSGS[idx])
        return ERROR_MSGS[idx];
    return "Unknown error";
}

Preview *preview_init(const PreviewConfig *cfg) {
    Preview *p = calloc(1, sizeof(Preview));
    if (!p)
        return NULL;

    p->width = cfg && cfg->width > 0 ? cfg->width : DEFAULT_WIDTH;
    p->height = cfg && cfg->height > 0 ? cfg->height : DEFAULT_HEIGHT;
    const char *title = cfg && cfg->title ? cfg->title : DEFAULT_TITLE;
    bool const resizable = cfg ? cfg->resizable : true;

    if (sdl_refcount == 0) {
        if (SDL_Init(SDL_INIT_VIDEO) < 0) {
            fprintf(stderr, "preview: SDL_Init: %s\n", SDL_GetError());
            free(p);
            return NULL;
        }
    }
    sdl_refcount++;
    p->sdl_owned = true;

    Uint32 flags = SDL_WINDOW_SHOWN;
    if (resizable)
        flags |= SDL_WINDOW_RESIZABLE;

    p->window = SDL_CreateWindow(title, SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, p->width, p->height, flags);
    if (!p->window) {
        fprintf(stderr, "preview: SDL_CreateWindow: %s\n", SDL_GetError());
        goto fail;
    }

    p->renderer = SDL_CreateRenderer(p->window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!p->renderer)
        p->renderer = SDL_CreateRenderer(p->window, -1, 0);

    if (!p->renderer) {
        fprintf(stderr, "preview: SDL_CreateRenderer: %s\n", SDL_GetError());
        goto fail;
    }

    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
    p->is_open = true;

    return p;

fail:
    preview_close(p);
    return NULL;
}

void preview_close(Preview *p) {
    if (!p)
        return;

    if (p->texture)
        SDL_DestroyTexture(p->texture);
    if (p->renderer)
        SDL_DestroyRenderer(p->renderer);
    if (p->window)
        SDL_DestroyWindow(p->window);

    if (p->sdl_owned && --sdl_refcount == 0)
        SDL_Quit();

    free(p);
}

// Recreate texture if dimensions or format changed
static int ensure_texture(Preview *p, const int w, const int h, const Uint32 fmt) {
    if (p->texture && p->tex_w == w && p->tex_h == h && p->tex_fmt == fmt)
        return 0;
    if (p->texture)
        SDL_DestroyTexture(p->texture);
    p->texture = SDL_CreateTexture(p->renderer, fmt, SDL_TEXTUREACCESS_STREAMING, w, h);
    if (!p->texture) {
        fprintf(stderr, "preview: SDL_CreateTexture: %s\n", SDL_GetError());
        p->tex_w = 0;
        p->tex_h = 0;
        p->tex_fmt = 0;
        return -1;
    }

    p->tex_w = w;
    p->tex_h = h;
    p->tex_fmt = fmt;
    return 0;
}

PreviewError preview_display_yuv(Preview *p, const uint8_t *restrict data, const int w, const int h) {
    if (!p || !data || w <= 0 || h <= 0)
        return PREVIEW_ERR_INVALID;
    if (!p->is_open)
        return PREVIEW_ERR_CLOSED;
    if (ensure_texture(p, w, h, SDL_PIXELFORMAT_IYUV) < 0)
        return PREVIEW_ERR_TEXTURE;
    const int y_size = w * h;
    const int uv_stride = w >> 1;
    const int uv_size = uv_stride * (h >> 1);
    if (SDL_UpdateYUVTexture(p->texture, NULL, data, w, data + y_size, uv_stride, data + y_size + uv_size, uv_stride) <
        0) {
        fprintf(stderr, "preview: SDL_UpdateYUVTexture: %s\n", SDL_GetError());
        return PREVIEW_ERR_TEXTURE;
    }
    SDL_RenderClear(p->renderer);
    SDL_RenderCopy(p->renderer, p->texture, NULL, NULL);
    SDL_RenderPresent(p->renderer);
    return PREVIEW_OK;
}

PreviewError preview_display_rgb(Preview *p, const uint8_t *restrict data, const int w, const int h, int pitch) {
    if (!p || !data || w <= 0 || h <= 0)
        return PREVIEW_ERR_INVALID;
    if (!p->is_open)
        return PREVIEW_ERR_CLOSED;
    if (pitch <= 0)
        pitch = w * 3;
    if (ensure_texture(p, w, h, SDL_PIXELFORMAT_RGB24) < 0)
        return PREVIEW_ERR_TEXTURE;
    if (SDL_UpdateTexture(p->texture, NULL, data, pitch) < 0) {
        fprintf(stderr, "preview: SDL_UpdateTexture: %s\n", SDL_GetError());
        return PREVIEW_ERR_TEXTURE;
    }
    SDL_RenderClear(p->renderer);
    SDL_RenderCopy(p->renderer, p->texture, NULL, NULL);
    SDL_RenderPresent(p->renderer);
    return PREVIEW_OK;
}

int preview_poll(Preview *p) {
    if (!p || !p->is_open)
        return 0;
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        switch (ev.type) {
            case SDL_QUIT: p->is_open = false; return 0;
            case SDL_KEYDOWN:
                if (ev.key.keysym.sym == SDLK_ESCAPE || ev.key.keysym.sym == SDLK_q) {
                    p->is_open = false;
                    return 0;
                }
                break;
            case SDL_WINDOWEVENT:
                if (ev.window.event == SDL_WINDOWEVENT_CLOSE) {
                    p->is_open = false;
                    return 0;
                }
                break;
            default: break;
        }
    }
    return 1;
}

int preview_is_open(const Preview *p) {
    return p ? p->is_open : 0;
}

void preview_set_title(const Preview *p, const char *title) {
    if (p && p->window && title)
        SDL_SetWindowTitle(p->window, title);
}
