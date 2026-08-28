/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _XOPEN_SOURCE 700
#include "image.h"

#include <errno.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static void set_error(char *buffer, size_t size, const char *format, ...) {
    va_list arguments;

    if (!buffer || size == 0)
        return;
    va_start(arguments, format);
    (void)vsnprintf(buffer, size, format, arguments);
    va_end(arguments);
    buffer[size - 1] = '\0';
}

static uint64_t divide_ceil(uint64_t numerator, uint64_t denominator) {
    return numerator / denominator + (numerator % denominator != 0U);
}

int sb_plan_crop(int source_width, int source_height, int output_width, int output_height,
                 sb_crop_plan *plan) {
    uint64_t scaled_width;
    uint64_t scaled_height;
    uint64_t horizontal_ratio;
    uint64_t vertical_ratio;

    if (!plan || source_width <= 0 || source_height <= 0 || output_width <= 0 ||
        output_height <= 0 || source_width > SB_MAX_DIMENSION || source_height > SB_MAX_DIMENSION ||
        output_width > SB_MAX_DIMENSION || output_height > SB_MAX_DIMENSION ||
        (uint64_t)output_width * (uint64_t)output_height > SB_MAX_SOURCE_PIXELS) {
        errno = EINVAL;
        return -1;
    }

    horizontal_ratio = (uint64_t)output_width * (uint64_t)source_height;
    vertical_ratio = (uint64_t)output_height * (uint64_t)source_width;
    if (horizontal_ratio >= vertical_ratio) {
        scaled_width = (uint64_t)output_width;
        scaled_height = divide_ceil((uint64_t)source_height * scaled_width, (uint64_t)source_width);
    } else {
        scaled_height = (uint64_t)output_height;
        scaled_width = divide_ceil((uint64_t)source_width * scaled_height, (uint64_t)source_height);
    }

    if (scaled_width > SB_MAX_DIMENSION || scaled_height > SB_MAX_DIMENSION ||
        scaled_width < (uint64_t)output_width || scaled_height < (uint64_t)output_height) {
        errno = EOVERFLOW;
        return -1;
    }

    *plan = (sb_crop_plan){
        .source_width = source_width,
        .source_height = source_height,
        .scaled_width = (int)scaled_width,
        .scaled_height = (int)scaled_height,
        .crop_x = ((int)scaled_width - output_width) / 2,
        .crop_y = ((int)scaled_height - output_height) / 2,
        .output_width = output_width,
        .output_height = output_height,
    };
    return 0;
}

int sb_parse_color(const char *value, uint32_t *xrgb) {
    unsigned int parsed;
    char trailing;

    if (!value || !xrgb || strlen(value) != 7U || value[0] != '#' ||
        sscanf(value + 1, "%6x%c", &parsed, &trailing) != 1) {
        errno = EINVAL;
        return -1;
    }
    *xrgb = UINT32_C(0xff000000) | (uint32_t)parsed;
    return 0;
}

int sb_canonicalize_image(const char *path, char *canonical, size_t canonical_size, char *error,
                          size_t error_size) {
    struct stat status;

    if (!path || !*path || !canonical || canonical_size < (size_t)PATH_MAX) {
        errno = EINVAL;
        set_error(error, error_size, "invalid image arguments");
        return -1;
    }
    if (strlen(path) >= (size_t)PATH_MAX || !realpath(path, canonical)) {
        set_error(error, error_size, "cannot resolve image: %s", strerror(errno));
        return -1;
    }
    if (stat(canonical, &status) != 0) {
        set_error(error, error_size, "cannot inspect image: %s", strerror(errno));
        return -1;
    }
    if (!S_ISREG(status.st_mode)) {
        errno = EINVAL;
        set_error(error, error_size, "image is not a regular file");
        return -1;
    }
    if (status.st_size < 0 || (uint64_t)status.st_size > SB_MAX_IMAGE_BYTES) {
        errno = EFBIG;
        set_error(error, error_size, "image file exceeds the 64 MiB limit");
        return -1;
    }
    return 0;
}

int sb_inspect_image(const char *path, int *width, int *height, char *canonical,
                     size_t canonical_size, char *error, size_t error_size) {
    int image_width = 0;
    int image_height = 0;

    if (!width || !height ||
        sb_canonicalize_image(path, canonical, canonical_size, error, error_size) != 0)
        return -1;
    if (!gdk_pixbuf_get_file_info(canonical, &image_width, &image_height)) {
        errno = EINVAL;
        set_error(error, error_size, "unsupported or invalid image");
        return -1;
    }
    if (image_width <= 0 || image_height <= 0 || image_width > SB_MAX_DIMENSION ||
        image_height > SB_MAX_DIMENSION ||
        (uint64_t)image_width * (uint64_t)image_height > SB_MAX_SOURCE_PIXELS) {
        errno = EFBIG;
        set_error(error, error_size, "image dimensions exceed the bounded budget");
        return -1;
    }

    *width = image_width;
    *height = image_height;
    return 0;
}

int sb_render_image(const char *canonical_path, const sb_crop_plan *plan, uint32_t background_xrgb,
                    uint32_t *pixels, size_t stride_bytes, char *error, size_t error_size) {
    GError *gerror = NULL;
    GdkPixbuf *pixbuf;
    const guchar *source;
    int source_stride;
    int channels;
    int alpha;
    size_t required_stride;

    if (!canonical_path || !plan || !pixels || plan->output_width <= 0 ||
        plan->output_height <= 0) {
        errno = EINVAL;
        set_error(error, error_size, "invalid render arguments");
        return -1;
    }
    required_stride = (size_t)plan->output_width * sizeof(uint32_t);
    if (stride_bytes < required_stride ||
        stride_bytes / sizeof(uint32_t) > (size_t)SB_MAX_DIMENSION) {
        errno = EINVAL;
        set_error(error, error_size, "invalid output stride");
        return -1;
    }

    pixbuf = gdk_pixbuf_new_from_file_at_scale(canonical_path, plan->scaled_width,
                                               plan->scaled_height, FALSE, &gerror);
    if (!pixbuf) {
        errno = EINVAL;
        set_error(error, error_size, "image decode failed: %s",
                  gerror ? gerror->message : "unknown error");
        g_clear_error(&gerror);
        return -1;
    }
    if (gdk_pixbuf_get_width(pixbuf) != plan->scaled_width ||
        gdk_pixbuf_get_height(pixbuf) != plan->scaled_height ||
        gdk_pixbuf_get_bits_per_sample(pixbuf) != 8) {
        g_object_unref(pixbuf);
        errno = EINVAL;
        set_error(error, error_size, "decoder returned unexpected geometry");
        return -1;
    }

    channels = gdk_pixbuf_get_n_channels(pixbuf);
    alpha = gdk_pixbuf_get_has_alpha(pixbuf);
    if ((channels != 3 && channels != 4) || (alpha && channels != 4)) {
        g_object_unref(pixbuf);
        errno = EINVAL;
        set_error(error, error_size, "decoder returned unsupported pixel format");
        return -1;
    }
    source = gdk_pixbuf_read_pixels(pixbuf);
    source_stride = gdk_pixbuf_get_rowstride(pixbuf);

    for (int y = 0; y < plan->output_height; ++y) {
        const guchar *input = source + (size_t)(y + plan->crop_y) * (size_t)source_stride +
                              (size_t)plan->crop_x * (size_t)channels;
        uint32_t *output = (uint32_t *)((unsigned char *)pixels + (size_t)y * stride_bytes);
        for (int x = 0; x < plan->output_width; ++x) {
            uint32_t red = input[0];
            uint32_t green = input[1];
            uint32_t blue = input[2];
            if (alpha) {
                uint32_t opacity = input[3];
                uint32_t inverse = 255U - opacity;
                red = (red * opacity + ((background_xrgb >> 16U) & 0xffU) * inverse + 127U) / 255U;
                green =
                    (green * opacity + ((background_xrgb >> 8U) & 0xffU) * inverse + 127U) / 255U;
                blue = (blue * opacity + (background_xrgb & 0xffU) * inverse + 127U) / 255U;
            }
            output[x] = UINT32_C(0xff000000) | (red << 16U) | (green << 8U) | blue;
            input += channels;
        }
    }

    g_object_unref(pixbuf);
    return 0;
}
