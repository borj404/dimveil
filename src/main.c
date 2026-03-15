// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 borj404

/**
 * @file main.c
 */

#include <errno.h>
#include <getopt.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <sys/wait.h>

#include "cam_input.h"
#include "cam_output.h"
#include "glyphs.h"
#include "pixel_convert.h"
#include "preview.h"

#ifdef HAS_SEGMENTATION
#include "segmentation.h"
#endif

#define RELOAD_SCRIPT        "dimveil-reload-vcam"
#define MAX_CAPTURE_FAILURES 30

static const char *const DEFAULT_FONT_PATHS[GLYPH_SET_COUNT] = {
        [GLYPH_SET_ASCII] = "/fonts/Free_Sans.ttf",
        [GLYPH_SET_RUSSIAN] = "/fonts/Georgia.ttf",
        [GLYPH_SET_KATAKANA] = "/fonts/Mplus1Code-Bold.otf",
        [GLYPH_SET_THAI] = "/fonts/Umpush.ttf",
};

typedef enum {
    THEME_DEFAULT = 0,
    THEME_LIGHT,
    THEME_MATRIX,
    THEME_CYBERPUNK,
    THEME_HACKER,
    THEME_COUNT
} ColorTheme;

static const struct {
    uint8_t fg[3];
    uint8_t bg[3];
    uint8_t scene[3];
    const char *name;
} THEMES[THEME_COUNT] = {
        [THEME_DEFAULT] = {{222, 222, 222}, {15, 15, 15}, {153, 153, 153}, "default"},
        [THEME_LIGHT] = {{0, 0, 0}, {222, 222, 222}, {153, 153, 153}, "light"},
        [THEME_MATRIX] = {{222, 222, 222}, {0, 99, 0}, {0, 222, 0}, "matrix"},
        [THEME_CYBERPUNK] = {{0, 222, 255}, {15, 15, 15}, {222, 0, 222}, "cyberpunk"},
        [THEME_HACKER] = {{222, 0, 0}, {15, 15, 15}, {0, 187, 0}, "hacker"},
};

static volatile sig_atomic_t g_running = 1;

static void on_signal(const int sig) {
    (void)sig;
    g_running = 0;
}

static void print_usage(const char *prog) {
    fprintf(stderr,
            "\nRealtime glyphs video converter from webcam to virtual camera.\n"
            "Usage: %s [options] [input-device]\n"
            "\nInput:\n"
            "  -e, --enumerate        Enumerate available cameras\n"
            "  [device]               Input device (default: autodetect)\n"
            "\nOutput:\n"
            "  -o, --output DEVICE    Virtual camera (default: /dev/video10)\n"
            "  -s, --scale N          Block scale 1-4: 8x8, 16x16, 32x32, 64x64 (default: 1)\n"
            "  -l, --less-resolution  Use 8x8 glyphs (default: 16x16)\n"
            "  -g, --glyph-table N    Glyph table: 0|ascii, 1|russian, 2|katakana, 3|thai (default: ascii)\n"
            "  -F, --font FILE        Custom font file (default: per glyph table)\n"
            "  -i, --invert           Invert brightness mapping (recommended for low light environments)\n"
            "  -t, --theme N          Color theme: 0|default, 1|light, 2|matrix, 3|cyberpunk, 4|hacker\n"
            "  -c, --color RRGGBB     Foreground color (default: DEDEDE)\n"
            "  -b, --bg-color RRGGBB  Background color (default: 0F0F0F)\n"
#ifdef HAS_SEGMENTATION
            "\nSegmentation:\n"
            "  -S, --segment          Enable person segmentation (MediaPipe Selfie)\n"
            "  --scene RRGGBB         Scene color (default: 999999)\n"
            "  --interval N           Frames between inference (default: 1)\n"
#endif
            "\nDisplay:\n"
            "  -p, --preview          Show SDL2 preview window\n"
            "  -f, --fps              Print FPS counter\n"
            "  -q, --quiet            Suppress verbose output\n"
            "  -h, --help             Show this help\n",
            prog);
    fprintf(stderr,
            "\nExamples:\n"
            "  %s -p\n"
            "  %s -p -f -c FF0000\n"
            "  %s -p -g katakana -t 1\n"
            "  %s -p -S --scene 0000FF\n"
            "  %s -p -S -t cyberpunk -c 00FF00\n"
            "  %s -p -S --interval 3\n",
            prog, prog, prog, prog, prog, prog);
}

static void enumerate_cameras(void) {
    char paths[16][CAM_INPUT_MAX_PATH];
    const int count = cam_input_list(paths, 16);
    if (count == 0) {
        puts("No video capture devices found.");
        return;
    }
    puts("Available cameras:");
    for (int i = 0; i < count; i++)
        printf("  %s\n", paths[i]);
}

static int parse_color(const char *hex, uint8_t *r, uint8_t *g, uint8_t *b) {
    if (!hex || strlen(hex) != 6)
        return -1;
    char *end;
    const unsigned long v = strtoul(hex, &end, 16);
    if (*end || v > 0xFFFFFF)
        return -1;
    *r = (uint8_t)(v >> 16);
    *g = (uint8_t)(v >> 8);
    *b = (uint8_t)v;
    return 0;
}

static int parse_int(const char *str, const int min, const int max) {
    char *end;
    const long v = strtol(str, &end, 10);
    if (*end || v < min || v > max)
        return -1;
    return (int)v;
}

static int parse_glyph_set(const char *arg) {
    static const struct {
        const char *name;
        int value;
    } GLYPH_MAP[] = {
            {"0", GLYPH_SET_ASCII},         {"ascii", GLYPH_SET_ASCII}, {"1", GLYPH_SET_RUSSIAN},
            {"russian", GLYPH_SET_RUSSIAN}, {"2", GLYPH_SET_KATAKANA},  {"katakana", GLYPH_SET_KATAKANA},
            {"3", GLYPH_SET_THAI},          {"thai", GLYPH_SET_THAI},
    };

    if (!arg)
        return -1;
    for (size_t i = 0; i < sizeof(GLYPH_MAP) / sizeof(GLYPH_MAP[0]); i++) {
        if (strcasecmp(arg, GLYPH_MAP[i].name) == 0)
            return GLYPH_MAP[i].value;
    }
    return -1;
}

static int parse_theme(const char *arg) {
    if (!arg)
        return -1;
    char *end;
    const long val = strtol(arg, &end, 10);
    if (*end == '\0' && val >= 0 && val < THEME_COUNT)
        return (int)val;
    for (int i = 0; i < THEME_COUNT; i++) {
        if (strcasecmp(arg, THEMES[i].name) == 0)
            return i;
    }
    return -1;
}

static int reload_vcam(const char *device) {
    const pid_t pid = fork();
    if (pid < 0)
        return -1;
    if (pid == 0) {
        execlp(RELOAD_SCRIPT, RELOAD_SCRIPT, device, (char *)NULL);
        _exit(127);
    }
    int status;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR)
            return -1;
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

int main(int argc, char *argv[]) {
    const char *input_dev = NULL;
    const char *output_dev = "/dev/video10";
    const char *font_path = NULL;
    int scale = 1;
    int hires = 1;
    int invert = 0;
    GlyphSet glyph_set = GLYPH_SET_ASCII;
    int theme = -1;
    uint8_t fg_r = 222, fg_g = 222, fg_b = 222;
    uint8_t bg_r = 15, bg_g = 15, bg_b = 15;
    int fg_set = 0, bg_set = 0;
    int show_preview = 0, show_fps = 0, verbose = 1;
#ifdef HAS_SEGMENTATION
    int enable_seg = 0;
    uint8_t scene_r = 153, scene_g = 153, scene_b = 153;
    int scene_set = 0;
    int seg_interval = 1;
#endif
    enum {
        OPT_SCENE = 256,
        OPT_INTERVAL
    };
    static const struct option LONG_OPTS[] = {{"help", no_argument, 0, 'h'},
                                              {"enumerate", no_argument, 0, 'e'},
                                              {"output", required_argument, 0, 'o'},
                                              {"scale", required_argument, 0, 's'},
                                              {"less-resolution", no_argument, 0, 'l'},
                                              {"glyph-table", required_argument, 0, 'g'},
                                              {"font", required_argument, 0, 'F'},
                                              {"invert", no_argument, 0, 'i'},
                                              {"theme", required_argument, 0, 't'},
                                              {"color", required_argument, 0, 'c'},
                                              {"bg-color", required_argument, 0, 'b'},
                                              {"preview", no_argument, 0, 'p'},
                                              {"fps", no_argument, 0, 'f'},
                                              {"quiet", no_argument, 0, 'q'},
#ifdef HAS_SEGMENTATION
                                              {"segment", no_argument, 0, 'S'},
                                              {"scene", required_argument, 0, OPT_SCENE},
                                              {"interval", required_argument, 0, OPT_INTERVAL},
#endif
                                              {0, 0, 0, 0}};
#ifdef HAS_SEGMENTATION
    static const char OPTSTRING[] = "heo:s:lg:F:it:c:b:pfqS";
#else
    static const char OPTSTRING[] = "heo:s:lg:F:it:c:b:pfq";
#endif
    int opt;
    while ((opt = getopt_long(argc, argv, OPTSTRING, LONG_OPTS, NULL)) != -1) {
        switch (opt) {
            case 'h': print_usage(argv[0]); return 0;
            case 'e': enumerate_cameras(); return 0;
            case 'o': output_dev = optarg; break;
            case 's':
                scale = parse_int(optarg, 1, 4);
                if (scale < 0) {
                    fprintf(stderr, "Invalid scale (1-4): %s\n", optarg);
                    return 1;
                }
                break;
            case 'l': hires = 0; break;
            case 'g': {
                const int gs = parse_glyph_set(optarg);
                if (gs < 0) {
                    fprintf(stderr, "Invalid glyph table: %s\n", optarg);
                    return 1;
                }
                glyph_set = (GlyphSet)gs;
                break;
            }
            case 'F': font_path = optarg; break;
            case 'i': invert = 1; break;
            case 't':
                theme = parse_theme(optarg);
                if (theme < 0) {
                    fprintf(stderr, "Invalid theme: %s\n", optarg);
                    return 1;
                }
                break;
            case 'c':
                if (parse_color(optarg, &fg_r, &fg_g, &fg_b) < 0) {
                    fprintf(stderr, "Invalid color: %s\n", optarg);
                    return 1;
                }
                fg_set = 1;
                break;
            case 'b':
                if (parse_color(optarg, &bg_r, &bg_g, &bg_b) < 0) {
                    fprintf(stderr, "Invalid bg-color: %s\n", optarg);
                    return 1;
                }
                bg_set = 1;
                break;
            case 'p': show_preview = 1; break;
            case 'f': show_fps = 1; break;
            case 'q': verbose = 0; break;
#ifdef HAS_SEGMENTATION
            case 'S': enable_seg = 1; break;
            case OPT_SCENE:
                if (parse_color(optarg, &scene_r, &scene_g, &scene_b) < 0) {
                    fprintf(stderr, "Invalid scene color: %s\n", optarg);
                    return 1;
                }
                scene_set = 1;
                break;
            case OPT_INTERVAL:
                seg_interval = parse_int(optarg, 1, 30);
                if (seg_interval < 0) {
                    fprintf(stderr, "Invalid interval (1-30): %s\n", optarg);
                    return 1;
                }
                break;
#endif
            default: print_usage(argv[0]); return 1;
        }
    }
    if (optind < argc)
        input_dev = argv[optind];
    if (theme >= 0) {
        if (!fg_set) {
            fg_r = THEMES[theme].fg[0];
            fg_g = THEMES[theme].fg[1];
            fg_b = THEMES[theme].fg[2];
        }
        if (!bg_set) {
            bg_r = THEMES[theme].bg[0];
            bg_g = THEMES[theme].bg[1];
            bg_b = THEMES[theme].bg[2];
        }
#ifdef HAS_SEGMENTATION
        if (!scene_set) {
            scene_r = THEMES[theme].scene[0];
            scene_g = THEMES[theme].scene[1];
            scene_b = THEMES[theme].scene[2];
        }
#endif
    }
    const char *effective_font = font_path ? font_path : DEFAULT_FONT_PATHS[glyph_set];
    struct sigaction sa = {.sa_handler = on_signal};
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    int ret = 1;
    CamInput cam = {0};
    GrayFrame *gray = NULL;
    CamOutput *cam_out = NULL;
    Preview *preview = NULL;
#ifdef HAS_SEGMENTATION
    Segmenter *seg = NULL;
    uint8_t *rgb_buffer = NULL;
#endif
    CamInputError cam_err = cam_input_init(&cam, input_dev);
    if (cam_err != CAM_INPUT_OK) {
        fprintf(stderr, "Camera init failed: %s\n", cam_input_strerror(cam_err));
        goto done;
    }
    if (verbose && !is_format_supported(cam.pixel_format))
        fprintf(stderr, "Warning: format %s may not be fully supported\n", format_name(cam.pixel_format));
    gray = gray_frame_alloc(cam.width, cam.height);
    if (!gray) {
        fputs("Failed to allocate frame buffer\n", stderr);
        goto done;
    }
    CamOutputConfig out_cfg = {
            .scale = scale,
            .inverted = invert,
            .hires = hires,
            .glyph_set = glyph_set,
            .fg_color = {fg_r, fg_g, fg_b},
            .bg_color = {bg_r, bg_g, bg_b},
#ifdef HAS_SEGMENTATION
            .scene_color = {scene_r, scene_g, scene_b},
#else
            .scene_color = {153, 153, 153},
#endif
            .font_path = effective_font,
    };
    cam_out = cam_output_init(output_dev, cam.width, cam.height, &out_cfg);
    if (!cam_out && reload_vcam(output_dev) == 0)
        cam_out = cam_output_init(output_dev, cam.width, cam.height, &out_cfg);
    if (!cam_out) {
        fputs("Virtual camera setup failed\n", stderr);
        goto done;
    }
    int cols, rows, out_width, out_height;
    cam_output_get_grid(cam_out, &cols, &rows);
    cam_output_get_size(cam_out, &out_width, &out_height);
#ifdef HAS_SEGMENTATION
    if (enable_seg) {
        if (access(DEFAULT_MODEL_PATH, R_OK) != 0) {
            fprintf(stderr, "Warning: Model not found: %s\n", DEFAULT_MODEL_PATH);
            fprintf(stderr, "  Segmentation disabled. Run install.sh to download the model.\n");
            enable_seg = 0;
        } else {
            seg = segmenter_init(DEFAULT_MODEL_PATH, cam.width, cam.height, cols, rows);
            if (!seg) {
                fputs("Warning: Segmenter initialization failed. Segmentation disabled.\n", stderr);
                enable_seg = 0;
            } else {
                segmenter_set_interval(seg, seg_interval);
                size_t rgb_size = (size_t)cam.width * (size_t)cam.height * 3;
                rgb_buffer = aligned_alloc(64, (rgb_size + 63) & ~(size_t)63);
                if (!rgb_buffer) {
                    fputs("RGB buffer allocation failed\n", stderr);
                    goto done;
                }
            }
        }
    }
#endif
    if (show_preview) {
        PreviewConfig pcfg = {.width = out_width, .height = out_height, .resizable = 1};
        preview = preview_init(&pcfg);
        if (!preview) {
            fputs("Preview init failed (SDL2 not available)\n", stderr);
            goto done;
        }
    }
    if (verbose) {
        fputs("\n- Input Cam -\n", stderr);
        if (!input_dev)
            fprintf(stderr, "Autodetected: %s\n", cam.device);
        fprintf(stderr, "Camera: %s (%s)\n", cam.card, cam.driver);
        fprintf(stderr, "Input:  %dx%d %s\n", cam.width, cam.height, format_name(cam.pixel_format));
        fputs("\n- Virtual Cam -\n", stderr);
        fprintf(stderr, "Device: %s\n", output_dev);
        fprintf(stderr, "Output: %dx%d (%dx%d grid, scale %d, %s)\n", out_width, out_height, cols, rows, scale,
                hires ? "16x16" : "8x8");
        fprintf(stderr, "Glyphs: %s (%s%s)\n", glyphs_get_name(glyph_set), effective_font, font_path ? ", custom" : "");
        if (theme >= 0)
            fprintf(stderr, "Theme:  %s\n", THEMES[theme].name);
        fprintf(stderr, "Color:  #%02X%02X%02X on #%02X%02X%02X%s\n", fg_r, fg_g, fg_b, bg_r, bg_g, bg_b,
                invert ? " (invert)" : "");
#ifdef HAS_SEGMENTATION
        if (enable_seg)
            fprintf(stderr, "Segmentation: #%02X%02X%02X (interval %d)\n", scene_r, scene_g, scene_b, seg_interval);
#endif
        fprintf(stderr, "\nPress %s to exit.\n\n", preview ? "ESC/Q or Ctrl+C" : "Ctrl+C");
    }
    ret = 0;
    unsigned long frames = 0;
    int capture_failures = 0;
    struct timespec t_start, t_fps = {0, 0};
    clock_gettime(CLOCK_MONOTONIC, &t_start);
    while (g_running) {
        if (preview && !preview_poll(preview))
            break;
        CamInputFrame frame;
        cam_err = cam_input_capture(&cam, &frame, 100);
        if (cam_err == CAM_INPUT_ERR_TIMEOUT)
            continue;
        if (cam_err != CAM_INPUT_OK) {
            if (++capture_failures >= MAX_CAPTURE_FAILURES) {
                fprintf(stderr, "Capture failed: %s (%d attempts)\n", cam_input_strerror(cam_err), capture_failures);
                ret = 1;
                break;
            }
            continue;
        }
        capture_failures = 0;
#ifdef HAS_SEGMENTATION
        if (enable_seg) {
            if (convert_to_rgb_and_gray(frame.data, frame.size, cam.width, cam.height, cam.stride, cam.pixel_format,
                                        rgb_buffer, gray) != 0) {
                cam_input_release(&cam);
                continue;
            }
            cam_input_release(&cam);
            if (segmenter_process(seg, rgb_buffer) == SEG_ERR_DISABLED) {
                enable_seg = 0;
                fputs("Warning: Segmentation disabled due to repeated failures.\n", stderr);
            }
            cam_output_write_masked(cam_out, gray, segmenter_get_mask(seg));
        } else
#endif
        {
            if (convert_to_grayscale(gray, frame.data, frame.size, cam.width, cam.height, cam.stride,
                                     cam.pixel_format) != 0) {
                cam_input_release(&cam);
                continue;
            }
            cam_input_release(&cam);
            cam_output_write(cam_out, gray);
        }
        if (preview) {
            const uint8_t *buf = cam_output_get_buffer(cam_out);
            if (buf)
                preview_display_yuv(preview, buf, out_width, out_height);
        }
        frames++;
        if (show_fps && (frames & 31) == 0) {
            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            if (t_fps.tv_sec || t_fps.tv_nsec) {
                double dt = (double)(now.tv_sec - t_fps.tv_sec) + (double)(now.tv_nsec - t_fps.tv_nsec) * 1e-9;
                fprintf(stderr, "\rFPS: %.1f  ", 32.0 / dt);
                fflush(stderr);
            }
            t_fps = now;
        }
    }
    if (show_fps)
        fputc('\n', stderr);
    if (verbose) {
        struct timespec t_end;
        clock_gettime(CLOCK_MONOTONIC, &t_end);
        double elapsed = (double)(t_end.tv_sec - t_start.tv_sec) + (double)(t_end.tv_nsec - t_start.tv_nsec) * 1e-9;
        fprintf(stderr, "Processed: %lu frames, %.1f FPS avg\n", frames, elapsed > 0 ? (double)frames / elapsed : 0);
    }
done:
    preview_close(preview);
#ifdef HAS_SEGMENTATION
    free(rgb_buffer);
    segmenter_close(seg);
#endif
    cam_output_close(cam_out);
    gray_frame_free(gray);
    cam_input_close(&cam);
    return ret;
}
