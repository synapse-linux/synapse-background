/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "image.h"

#include <assert.h>
#include <errno.h>
#include <stdint.h>

int main(void) {
    sb_crop_plan plan;
    uint32_t color;

    assert(sb_plan_crop(6016, 3384, 2304, 1440, &plan) == 0);
    assert(plan.scaled_width == 2560);
    assert(plan.scaled_height == 1440);
    assert(plan.crop_x == 128);
    assert(plan.crop_y == 0);

    assert(sb_plan_crop(1000, 2000, 1920, 1080, &plan) == 0);
    assert(plan.scaled_width == 1920);
    assert(plan.scaled_height == 3840);
    assert(plan.crop_x == 0);
    assert(plan.crop_y == 1380);

    assert(sb_plan_crop(1920, 1080, 1080, 1920, &plan) == 0);
    assert(plan.scaled_width == 3414);
    assert(plan.scaled_height == 1920);
    assert(plan.crop_x == 1167);
    assert(plan.crop_y == 0);

    errno = 0;
    assert(sb_plan_crop(0, 1080, 1920, 1080, &plan) == -1);
    assert(errno == EINVAL);
    errno = 0;
    assert(sb_plan_crop(1, SB_MAX_DIMENSION, SB_MAX_DIMENSION, 1, &plan) == -1);
    assert(errno == EOVERFLOW);

    assert(sb_parse_color("#10151f", &color) == 0);
    assert(color == UINT32_C(0xff10151f));
    assert(sb_parse_color("#FFFFFF", &color) == 0);
    assert(color == UINT32_C(0xffffffff));
    assert(sb_parse_color("10151f", &color) == -1);
    assert(sb_parse_color("#12345g", &color) == -1);
    assert(sb_parse_color("#1234567", &color) == -1);

    return 0;
}
