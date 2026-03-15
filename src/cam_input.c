// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 borj404

/**
 * @file cam_input.c
 */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/videodev2.h>

#include "cam_input.h"

#define MAX_DEVICES 16

static const uint32_t PREFERRED_FORMATS[] = {
        V4L2_PIX_FMT_GREY, V4L2_PIX_FMT_Y16,    V4L2_PIX_FMT_YUYV,   V4L2_PIX_FMT_UYVY,  V4L2_PIX_FMT_NV12,
        V4L2_PIX_FMT_NV21, V4L2_PIX_FMT_YUV420, V4L2_PIX_FMT_YVU420, V4L2_PIX_FMT_RGB24, V4L2_PIX_FMT_BGR24,
};
#define NUM_PREFERRED_FORMATS (sizeof(PREFERRED_FORMATS) / sizeof(PREFERRED_FORMATS[0]))

static const char *const ERROR_MESSAGES[] = {
        [0] = "Success",
        [-CAM_INPUT_ERR_OPEN] = "Failed to open video device",
        [-CAM_INPUT_ERR_UNSUPPORTED] = "Device lacks required capabilities",
        [-CAM_INPUT_ERR_FORMAT] = "No compatible pixel format found",
        [-CAM_INPUT_ERR_BUFFERS] = "Buffer allocation or mapping failed",
        [-CAM_INPUT_ERR_STREAM] = "Failed to start/stop streaming",
        [-CAM_INPUT_ERR_CAPTURE] = "Frame capture failed",
        [-CAM_INPUT_ERR_TIMEOUT] = "Frame capture timed out",
        [-CAM_INPUT_ERR_NO_DEVICE] = "No camera device found",
        [-CAM_INPUT_ERR_INVALID] = "Invalid parameter or state",
};
#define NUM_ERROR_MESSAGES (sizeof(ERROR_MESSAGES) / sizeof(ERROR_MESSAGES[0]))

typedef struct {
    int number;
    char path[CAM_INPUT_MAX_PATH];
} DeviceEntry;

// Retry ioctl on EINTR
static int ioctl_retry(const int fd, const unsigned long request, void *arg) {
    int result;
    do {
        result = ioctl(fd, request, arg);
    } while (result == -1 && errno == EINTR);
    return result;
}

static int supports_capture(const int fd, struct v4l2_capability *cap) {
    if (ioctl_retry(fd, VIDIOC_QUERYCAP, cap) < 0)
        return -1;
    const uint32_t caps = cap->capabilities & V4L2_CAP_DEVICE_CAPS ? cap->device_caps : cap->capabilities;
    return caps & V4L2_CAP_VIDEO_CAPTURE && caps & V4L2_CAP_STREAMING ? 0 : -1;
}

// Lower number = more preferred. MJPEG/JPEG not supported
static int get_format_priority(const uint32_t format) {
    for (size_t i = 0; i < NUM_PREFERRED_FORMATS; i++) {
        if (PREFERRED_FORMATS[i] == format)
            return (int)i;
    }
    return format == V4L2_PIX_FMT_MJPEG || format == V4L2_PIX_FMT_JPEG ? INT_MAX : INT_MAX - 1;
}

static uint32_t find_best_format(const int fd) {
    struct v4l2_fmtdesc desc = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE};
    uint32_t best_format = 0;
    int best_priority = INT_MAX;
    while (ioctl_retry(fd, VIDIOC_ENUM_FMT, &desc) == 0) {
        const int priority = get_format_priority(desc.pixelformat);
        if (priority < best_priority) {
            best_priority = priority;
            best_format = desc.pixelformat;
            if (priority == 0)
                break;
        }
        desc.index++;
    }
    return best_format;
}

static int parse_video_device_number(const char *name) {
    if (strncmp(name, "video", 5) != 0)
        return -1;
    char *end;
    const long num = strtol(name + 5, &end, 10);
    return *end == '\0' && num >= 0 && num <= INT_MAX ? (int)num : -1;
}

static int compare_device_entries(const void *a, const void *b) {
    return ((const DeviceEntry *)a)->number - ((const DeviceEntry *)b)->number;
}

static void unmap_buffers(CamInput *cam) {
    for (unsigned i = 0; i < cam->buffer_count; i++) {
        if (cam->buffers[i] != NULL && cam->buffers[i] != MAP_FAILED)
            munmap(cam->buffers[i], cam->buffer_sizes[i]);
        cam->buffers[i] = NULL;
        cam->buffer_sizes[i] = 0;
    }
    cam->buffer_count = 0;
}

int cam_input_list(char paths[][CAM_INPUT_MAX_PATH], const int max_count) {
    DIR *dir = opendir("/dev");
    if (!dir)
        return 0;
    DeviceEntry devices[MAX_DEVICES];
    int count = 0;
    while (count < MAX_DEVICES) {
        struct dirent *entry = readdir(dir);
        if (!entry)
            break;
        const int num = parse_video_device_number(entry->d_name);
        if (num < 0)
            continue;
        devices[count].number = num;
        const int len = snprintf(devices[count].path, CAM_INPUT_MAX_PATH, "/dev/%s", entry->d_name);
        if (len < 0 || len >= CAM_INPUT_MAX_PATH)
            continue;
        count++;
    }
    closedir(dir);
    if (count == 0)
        return 0;
    qsort(devices, (size_t)count, sizeof(DeviceEntry), compare_device_entries);
    int valid_count = 0;
    for (int i = 0; i < count && valid_count < max_count; i++) {
        const int fd = open(devices[i].path, O_RDWR | O_NONBLOCK);
        if (fd < 0)
            continue;
        struct v4l2_capability cap;
        if (supports_capture(fd, &cap) == 0) {
            memcpy(paths[valid_count], devices[i].path, CAM_INPUT_MAX_PATH);
            valid_count++;
        }
        close(fd);
    }
    return valid_count;
}

CamInputError cam_input_detect(char *path, const size_t path_len) {
    if (!path || path_len < CAM_INPUT_MAX_PATH)
        return CAM_INPUT_ERR_INVALID;
    char paths[1][CAM_INPUT_MAX_PATH];
    if (cam_input_list(paths, 1) < 1)
        return CAM_INPUT_ERR_NO_DEVICE;
    memcpy(path, paths[0], CAM_INPUT_MAX_PATH);
    return CAM_INPUT_OK;
}

CamInputError cam_input_init(CamInput *cam, const char *device) {
    if (!cam)
        return CAM_INPUT_ERR_INVALID;
    memset(cam, 0, sizeof(*cam));
    cam->fd = -1;
    CamInputError err;
    char detected_path[CAM_INPUT_MAX_PATH];
    if (!device) {
        err = cam_input_detect(detected_path, sizeof(detected_path));
        if (err != CAM_INPUT_OK)
            return err;
        device = detected_path;
    }
    snprintf(cam->device, sizeof(cam->device), "%s", device);
    cam->fd = open(device, O_RDWR | O_NONBLOCK);
    if (cam->fd < 0)
        return CAM_INPUT_ERR_OPEN;
    struct v4l2_capability cap;
    if (supports_capture(cam->fd, &cap) < 0) {
        err = CAM_INPUT_ERR_UNSUPPORTED;
        goto cleanup;
    }
    snprintf(cam->card, sizeof(cam->card), "%s", (const char *)cap.card);
    snprintf(cam->driver, sizeof(cam->driver), "%s", (const char *)cap.driver);
    uint32_t pixel_format = find_best_format(cam->fd);
    if (pixel_format == 0) {
        err = CAM_INPUT_ERR_FORMAT;
        goto cleanup;
    }
    struct v4l2_format fmt = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE};
    if (ioctl_retry(cam->fd, VIDIOC_G_FMT, &fmt) < 0) {
        err = CAM_INPUT_ERR_FORMAT;
        goto cleanup;
    }
    fmt.fmt.pix.pixelformat = pixel_format;
    fmt.fmt.pix.field = V4L2_FIELD_NONE;
    if (ioctl_retry(cam->fd, VIDIOC_S_FMT, &fmt) < 0) {
        err = CAM_INPUT_ERR_FORMAT;
        goto cleanup;
    }
    if (get_format_priority(fmt.fmt.pix.pixelformat) >= INT_MAX - 1) {
        err = CAM_INPUT_ERR_FORMAT;
        goto cleanup;
    }
    cam->pixel_format = fmt.fmt.pix.pixelformat;
    cam->width = (int)fmt.fmt.pix.width;
    cam->height = (int)fmt.fmt.pix.height;
    cam->stride = (int)fmt.fmt.pix.bytesperline;
    cam->frame_size = fmt.fmt.pix.sizeimage;
    struct v4l2_requestbuffers req = {
            .count = CAM_INPUT_BUFFERS,
            .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
            .memory = V4L2_MEMORY_MMAP,
    };
    if (ioctl_retry(cam->fd, VIDIOC_REQBUFS, &req) < 0 || req.count < 2) {
        err = CAM_INPUT_ERR_BUFFERS;
        goto cleanup;
    }
    cam->buffer_count = req.count;
    for (unsigned i = 0; i < cam->buffer_count; i++) {
        struct v4l2_buffer buf = {
                .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
                .memory = V4L2_MEMORY_MMAP,
                .index = i,
        };
        if (ioctl_retry(cam->fd, VIDIOC_QUERYBUF, &buf) < 0) {
            err = CAM_INPUT_ERR_BUFFERS;
            goto cleanup;
        }
        cam->buffer_sizes[i] = buf.length;
        cam->buffers[i] = mmap(NULL, buf.length, PROT_READ | PROT_WRITE, MAP_SHARED, cam->fd, buf.m.offset);
        if (cam->buffers[i] == MAP_FAILED) {
            err = CAM_INPUT_ERR_BUFFERS;
            goto cleanup;
        }
    }
    // Queue all buffers for initial streaming
    for (unsigned i = 0; i < cam->buffer_count; i++) {
        struct v4l2_buffer buf = {
                .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
                .memory = V4L2_MEMORY_MMAP,
                .index = i,
        };
        if (ioctl_retry(cam->fd, VIDIOC_QBUF, &buf) < 0) {
            err = CAM_INPUT_ERR_BUFFERS;
            goto cleanup;
        }
    }
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl_retry(cam->fd, VIDIOC_STREAMON, &type) < 0) {
        err = CAM_INPUT_ERR_STREAM;
        goto cleanup;
    }
    cam->streaming = 1;
    return CAM_INPUT_OK;
cleanup:
    unmap_buffers(cam);
    if (cam->fd >= 0) {
        close(cam->fd);
        cam->fd = -1;
    }
    return err;
}

void cam_input_close(CamInput *cam) {
    if (!cam)
        return;
    if (cam->has_frame && cam->fd >= 0) {
        struct v4l2_buffer buf = {
                .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
                .memory = V4L2_MEMORY_MMAP,
                .index = cam->frame_index,
        };
        ioctl_retry(cam->fd, VIDIOC_QBUF, &buf);
        cam->has_frame = 0;
    }
    if (cam->streaming && cam->fd >= 0) {
        enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        ioctl_retry(cam->fd, VIDIOC_STREAMOFF, &type);
        cam->streaming = 0;
    }
    unmap_buffers(cam);
    if (cam->fd >= 0) {
        close(cam->fd);
        cam->fd = -1;
    }
}

CamInputError cam_input_capture(CamInput *cam, CamInputFrame *frame, const int timeout_ms) {
    if (!cam || !frame || !cam->streaming || cam->has_frame)
        return CAM_INPUT_ERR_INVALID;
    struct pollfd pfd = {.fd = cam->fd, .events = POLLIN};
    int ret;
    do {
        ret = poll(&pfd, 1, timeout_ms);
    } while (ret < 0 && errno == EINTR);
    if (ret < 0)
        return CAM_INPUT_ERR_CAPTURE;
    if (ret == 0)
        return CAM_INPUT_ERR_TIMEOUT;
    if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))
        return CAM_INPUT_ERR_CAPTURE;
    struct v4l2_buffer buf = {
            .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
            .memory = V4L2_MEMORY_MMAP,
    };
    if (ioctl_retry(cam->fd, VIDIOC_DQBUF, &buf) < 0)
        return errno == EAGAIN ? CAM_INPUT_ERR_TIMEOUT : CAM_INPUT_ERR_CAPTURE;
    if (buf.index >= cam->buffer_count || buf.flags & V4L2_BUF_FLAG_ERROR) {
        ioctl_retry(cam->fd, VIDIOC_QBUF, &buf);
        return CAM_INPUT_ERR_CAPTURE;
    }
    cam->has_frame = 1;
    cam->frame_index = buf.index;
    frame->data = cam->buffers[buf.index];
    frame->size = buf.bytesused ? buf.bytesused : cam->frame_size;
    frame->timestamp = buf.timestamp;
    frame->sequence = buf.sequence;
    frame->buffer_index = buf.index;
    return CAM_INPUT_OK;
}

CamInputError cam_input_release(CamInput *cam) {
    if (!cam || !cam->has_frame)
        return CAM_INPUT_ERR_INVALID;
    struct v4l2_buffer buf = {
            .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
            .memory = V4L2_MEMORY_MMAP,
            .index = cam->frame_index,
    };
    if (ioctl_retry(cam->fd, VIDIOC_QBUF, &buf) < 0)
        return CAM_INPUT_ERR_CAPTURE;
    cam->has_frame = 0;
    return CAM_INPUT_OK;
}

int cam_input_is_streaming(const CamInput *cam) {
    return cam ? cam->streaming : 0;
}

void cam_input_get_size(const CamInput *cam, int *width, int *height) {
    const int w = cam ? cam->width : 0;
    const int h = cam ? cam->height : 0;
    if (width)
        *width = w;
    if (height)
        *height = h;
}

const char *cam_input_strerror(const CamInputError error) {
    const int idx = -error;
    if (idx >= 0 && (size_t)idx < NUM_ERROR_MESSAGES && ERROR_MESSAGES[idx])
        return ERROR_MESSAGES[idx];
    return "Unknown error";
}

const char *cam_input_format_str(const uint32_t format, char *buf, const size_t buf_size) {
    if (!buf || buf_size < 5)
        return "(null)";
    buf[0] = (char)(format & 0xFF);
    buf[1] = (char)(format >> 8 & 0xFF);
    buf[2] = (char)(format >> 16 & 0xFF);
    buf[3] = (char)(format >> 24 & 0xFF);
    buf[4] = '\0';
    for (int i = 0; i < 4; i++) {
        if (buf[i] < 32 || buf[i] > 126)
            buf[i] = '?';
    }
    return buf;
}
