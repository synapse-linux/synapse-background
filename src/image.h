/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SYNAPSE_BACKGROUND_IMAGE_H
#define SYNAPSE_BACKGROUND_IMAGE_H

#include <stddef.h>
#include <stdint.h>

#define SB_MAX_DIMENSION 16384
#define SB_MAX_SOURCE_PIXELS 33554432ULL
#define SB_MAX_IMAGE_BYTES (64ULL * 1024ULL * 1024ULL)

typedef struct {
    int source_width;
    int source_height;
    int scaled_width;
    int scaled_height;
    int crop_x;
    int crop_y;
    int output_width;
    int output_height;
} sb_crop_plan;

int sb_plan_crop(int source_width, int source_height, int output_width, int output_height,
                 sb_crop_plan *plan);
int sb_parse_color(const char *value, uint32_t *xrgb);
int sb_canonicalize_image(const char *path, char *canonical, size_t canonical_size, char *error,
                          size_t error_size);
int sb_inspect_image(const char *path, int *width, int *height, char *canonical,
                     size_t canonical_size, char *error, size_t error_size);
int sb_render_image(const char *canonical_path, const sb_crop_plan *plan, uint32_t background_xrgb,
                    uint32_t *pixels, size_t stride_bytes, char *error, size_t error_size);

#endif
