/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "image.h"

#include "fractional-scale-v1-client-protocol.h"
#include "viewporter-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "xdg-output-unstable-v1-client-protocol.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <synapse/core.h>
#include <sys/inotify.h>
#include <sys/mman.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wayland-client.h>

#ifndef SYNAPSE_BACKGROUND_VERSION
#define SYNAPSE_BACKGROUND_VERSION "development"
#endif

#define SB_MAX_OUTPUTS 16U
#define SB_MAX_BUFFERS_PER_OUTPUT 3U
#define SB_SCALE_DENOMINATOR 120U
#define SB_MIN_SCALE 60U
#define SB_MAX_SCALE 960U
#define SB_ERROR_SIZE 256U
#define SB_OUTPUT_NAME_SIZE 64U
#define SB_THEME_FILE_LIMIT (64U * 1024U)
#define SB_INOTIFY_BUFFER_SIZE (16U * 1024U)

typedef struct sb_app sb_app;
typedef struct sb_output sb_output;

typedef struct sb_buffer {
    struct wl_buffer *proxy;
    void *mapping;
    size_t size;
    int width;
    int height;
    bool busy;
    struct sb_buffer *next;
    sb_output *output;
} sb_buffer;

struct sb_output {
    sb_app *app;
    uint32_t global_name;
    char name[SB_OUTPUT_NAME_SIZE];
    struct wl_output *proxy;
    struct zxdg_output_v1 *xdg_output;
    struct wl_surface *surface;
    struct zwlr_layer_surface_v1 *layer_surface;
    struct wp_fractional_scale_v1 *fractional_scale;
    struct wp_viewport *viewport;
    uint32_t preferred_scale;
    int logical_width;
    int logical_height;
    bool active;
    bool configured;
    bool closed;
    sb_buffer *buffers;
    sb_buffer *current;
};

struct sb_app {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct zwlr_layer_shell_v1 *layer_shell;
    struct wp_fractional_scale_manager_v1 *fractional_manager;
    struct wp_viewporter *viewporter;
    struct zxdg_output_manager_v1 *xdg_output_manager;
    sb_output outputs[SB_MAX_OUTPUTS];
    size_t output_count;
    const char *wallpaper;
    const char *output_filter;
    char canonical_wallpaper[SYNAPSE_PATH_MAX];
    char theme_watch_directory[SYNAPSE_PATH_MAX];
    uint32_t background_xrgb;
    bool json;
    bool italian;
    bool failed;
    bool registry_ready;
    bool follow_theme;
};

static void usage(FILE *stream, bool italian) {
    if (italian) {
        fputs("Uso:\n"
              "  synapse-background --wallpaper FILE [--output NAME] [--background #RRGGBB] "
              "[--format text|json]\n"
              "  synapse-background --follow-theme [--output NAME] [--format text|json]\n"
              "  synapse-background --check FILE [--width N --height N] [--format text|json]\n"
              "  synapse-background --version\n",
              stream);
    } else {
        fputs("Usage:\n"
              "  synapse-background --wallpaper FILE [--output NAME] [--background #RRGGBB] "
              "[--format text|json]\n"
              "  synapse-background --follow-theme [--output NAME] [--format text|json]\n"
              "  synapse-background --check FILE [--width N --height N] [--format text|json]\n"
              "  synapse-background --version\n",
              stream);
    }
}

static bool locale_is_italian(void) {
    const char *locale = getenv("LC_ALL");
    if (!locale || !*locale)
        locale = getenv("LC_MESSAGES");
    if (!locale || !*locale)
        locale = getenv("LANG");
    return locale && (strncmp(locale, "it_", 3) == 0 || strcmp(locale, "it") == 0);
}

static bool valid_output_name(const char *value) {
    size_t length;

    if (!value)
        return false;
    length = strlen(value);
    if (length == 0U || length >= SB_OUTPUT_NAME_SIZE)
        return false;
    for (size_t index = 0; index < length; ++index) {
        unsigned char character = (unsigned char)value[index];
        if ((character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
            (character >= '0' && character <= '9') || character == '-' || character == '_' ||
            character == '.' || character == ':')
            continue;
        return false;
    }
    return true;
}

static int parse_positive(const char *value, int *result) {
    char *end = NULL;
    long parsed;

    if (!value || !*value || !result) {
        errno = EINVAL;
        return -1;
    }
    errno = 0;
    parsed = strtol(value, &end, 10);
    if (errno != 0 || !end || *end != '\0' || parsed <= 0 || parsed > SB_MAX_DIMENSION) {
        errno = EINVAL;
        return -1;
    }
    *result = (int)parsed;
    return 0;
}

static int bounded_path(char *result, size_t size, const char *root, const char *suffix) {
    int written;

    if (!result || !root || !suffix) {
        errno = EINVAL;
        return -1;
    }
    written = snprintf(result, size, "%s/%s", root, suffix);
    if (written < 0 || (size_t)written >= size) {
        errno = ENAMETOOLONG;
        return -1;
    }
    return 0;
}

static int read_theme_background_color(const char *path, uint32_t *color) {
    size_t size = 0;
    char *data = synapse_read_file(path, SB_THEME_FILE_LIMIT, &size);
    char *save = NULL;
    bool found = false;

    if (!data)
        return -1;
    if (size >= SB_THEME_FILE_LIMIT) {
        free(data);
        errno = EFBIG;
        return -1;
    }
    for (char *line = strtok_r(data, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char *text = synapse_trim(line);
        if (strncmp(text, "background=", 11U) != 0)
            continue;
        if (found || sb_parse_color(synapse_trim(text + 11), color) != 0) {
            free(data);
            errno = EINVAL;
            return -1;
        }
        found = true;
    }
    free(data);
    if (!found) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

static int resolve_theme_state(sb_app *app, char *wallpaper, size_t wallpaper_size,
                               uint32_t *background) {
    char state_home[SYNAPSE_PATH_MAX];
    char config_home[SYNAPSE_PATH_MAX];
    char background_link[SYNAPSE_PATH_MAX];
    char theme_file[SYNAPSE_PATH_MAX];
    char error[SB_ERROR_SIZE] = "";
    const char *state = synapse_xdg_state_home(state_home, sizeof(state_home));
    const char *config = synapse_xdg_config_home(config_home, sizeof(config_home));

    if (!state || !config ||
        bounded_path(app->theme_watch_directory, sizeof(app->theme_watch_directory), state,
                     "synapse/current") != 0 ||
        bounded_path(background_link, sizeof(background_link), app->theme_watch_directory,
                     "background") != 0 ||
        bounded_path(theme_file, sizeof(theme_file), config, "synapse/theme.conf") != 0)
        return -1;
    if (sb_canonicalize_image(background_link, wallpaper, wallpaper_size, error, sizeof(error)) !=
            0 ||
        read_theme_background_color(theme_file, background) != 0)
        return -1;
    return 0;
}

static void print_check_json(const char *path, const sb_crop_plan *plan, size_t bytes) {
    fputs("{\"schema\":\"synapse.background.check/v1\",\"path\":", stdout);
    synapse_json_string(stdout, path);
    printf(",\"sourceWidth\":%d,\"sourceHeight\":%d,"
           "\"scaledWidth\":%d,\"scaledHeight\":%d,"
           "\"cropX\":%d,\"cropY\":%d,"
           "\"outputWidth\":%d,\"outputHeight\":%d,\"bytes\":%zu}\n",
           plan->source_width, plan->source_height, plan->scaled_width, plan->scaled_height,
           plan->crop_x, plan->crop_y, plan->output_width, plan->output_height, bytes);
}

static int run_check(const char *path, int width, int height, uint32_t background, bool json,
                     bool italian) {
    char canonical[SYNAPSE_PATH_MAX];
    char error[SB_ERROR_SIZE] = "";
    int source_width;
    int source_height;
    sb_crop_plan plan;
    uint32_t *pixels;
    size_t stride;
    size_t bytes;

    if (sb_inspect_image(path, &source_width, &source_height, canonical, sizeof(canonical), error,
                         sizeof(error)) != 0 ||
        sb_plan_crop(source_width, source_height, width, height, &plan) != 0) {
        fprintf(stderr, "%s: %s\n", italian ? "Immagine rifiutata" : "Image rejected",
                error[0] ? error : strerror(errno));
        return 2;
    }
    stride = (size_t)width * sizeof(uint32_t);
    if ((size_t)height > SIZE_MAX / stride) {
        fputs(italian ? "Dimensioni di uscita eccessive\n" : "Output dimensions are too large\n",
              stderr);
        return 2;
    }
    bytes = stride * (size_t)height;
    pixels = malloc(bytes);
    if (!pixels) {
        perror("malloc");
        return 1;
    }
    if (sb_render_image(canonical, &plan, background, pixels, stride, error, sizeof(error)) != 0) {
        fprintf(stderr, "%s: %s\n", italian ? "Decodifica fallita" : "Decode failed", error);
        free(pixels);
        return 1;
    }
    free(pixels);

    if (json)
        print_check_json(canonical, &plan, bytes);
    else
        printf(italian ? "Immagine valida: %dx%d -> %dx%d, buffer %zu byte\n"
                       : "Valid image: %dx%d -> %dx%d, %zu-byte buffer\n",
               source_width, source_height, width, height, bytes);
    return 0;
}

static void buffer_destroy(sb_buffer *buffer) {
    if (!buffer)
        return;
    if (buffer->proxy)
        wl_buffer_destroy(buffer->proxy);
    if (buffer->mapping && buffer->mapping != MAP_FAILED)
        (void)munmap(buffer->mapping, buffer->size);
    free(buffer);
}

static void output_unlink_buffer(sb_output *output, sb_buffer *buffer) {
    sb_buffer **cursor = &output->buffers;
    while (*cursor && *cursor != buffer)
        cursor = &(*cursor)->next;
    if (*cursor == buffer)
        *cursor = buffer->next;
}

static void buffer_release(void *data, struct wl_buffer *proxy) {
    sb_buffer *buffer = data;
    (void)proxy;
    buffer->busy = false;
    if (buffer->output->current != buffer) {
        output_unlink_buffer(buffer->output, buffer);
        buffer_destroy(buffer);
    }
}

static const struct wl_buffer_listener buffer_listener = {
    .release = buffer_release,
};

static size_t output_buffer_count(const sb_output *output) {
    size_t count = 0;
    for (const sb_buffer *buffer = output->buffers; buffer; buffer = buffer->next)
        ++count;
    return count;
}

typedef struct {
    int status;
    int saved_errno;
    sb_crop_plan plan;
    char error[SB_ERROR_SIZE];
} sb_decode_result;

static int read_complete(int fd, void *data, size_t size) {
    unsigned char *cursor = data;
    while (size > 0U) {
        ssize_t amount = read(fd, cursor, size);
        if (amount < 0 && errno == EINTR)
            continue;
        if (amount <= 0)
            return -1;
        cursor += (size_t)amount;
        size -= (size_t)amount;
    }
    return 0;
}

static int decode_in_child(sb_output *output, int width, int height, void *mapping, size_t stride) {
    int descriptors[2];
    pid_t child;
    sb_decode_result result = {0};
    struct pollfd poll_descriptor;
    int wait_status = 0;

    if (pipe2(descriptors, O_CLOEXEC) != 0)
        return -1;
    child = fork();
    if (child < 0) {
        close(descriptors[0]);
        close(descriptors[1]);
        return -1;
    }
    if (child == 0) {
        char canonical[SYNAPSE_PATH_MAX];
        int source_width = 0;
        int source_height = 0;

        close(descriptors[0]);
        if (sb_inspect_image(output->app->canonical_wallpaper, &source_width, &source_height,
                             canonical, sizeof(canonical), result.error,
                             sizeof(result.error)) != 0 ||
            sb_plan_crop(source_width, source_height, width, height, &result.plan) != 0 ||
            sb_render_image(canonical, &result.plan, output->app->background_xrgb, mapping, stride,
                            result.error, sizeof(result.error)) != 0) {
            result.status = -1;
            result.saved_errno = errno;
        }
        ssize_t written = write(descriptors[1], &result, sizeof(result));
        close(descriptors[1]);
        _exit(written == (ssize_t)sizeof(result) ? 0 : 1);
    }

    close(descriptors[1]);
    poll_descriptor = (struct pollfd){.fd = descriptors[0], .events = POLLIN};
    int ready = poll(&poll_descriptor, 1, 10000);
    if (ready <= 0 || (poll_descriptor.revents & POLLIN) == 0 ||
        read_complete(descriptors[0], &result, sizeof(result)) != 0) {
        int saved_errno = ready == 0 ? ETIMEDOUT : errno;
        close(descriptors[0]);
        (void)kill(child, SIGKILL);
        while (waitpid(child, &wait_status, 0) < 0 && errno == EINTR)
            ;
        errno = saved_errno;
        return -1;
    }
    close(descriptors[0]);
    while (waitpid(child, &wait_status, 0) < 0 && errno == EINTR)
        ;
    if (!WIFEXITED(wait_status) || WEXITSTATUS(wait_status) != 0 || result.status != 0) {
        errno = result.saved_errno ? result.saved_errno : EIO;
        fprintf(stderr, "%s: %s\n",
                output->app->italian ? "Decodifica sfondo fallita" : "Wallpaper decode failed",
                result.error[0] ? result.error : strerror(errno));
        return -1;
    }
    return 0;
}

static sb_buffer *buffer_create(sb_output *output, int width, int height) {
    size_t stride = (size_t)width * sizeof(uint32_t);
    size_t size;
    int fd;
    struct wl_shm_pool *pool;
    sb_buffer *buffer;

    if ((size_t)height > SIZE_MAX / stride ||
        output_buffer_count(output) >= SB_MAX_BUFFERS_PER_OUTPUT) {
        errno = EOVERFLOW;
        return NULL;
    }
    size = stride * (size_t)height;
    fd = memfd_create("synapse-background", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (fd < 0 || ftruncate(fd, (off_t)size) != 0) {
        if (fd >= 0)
            close(fd);
        return NULL;
    }

    buffer = calloc(1, sizeof(*buffer));
    if (!buffer) {
        close(fd);
        return NULL;
    }
    buffer->mapping = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (buffer->mapping == MAP_FAILED) {
        close(fd);
        free(buffer);
        return NULL;
    }
    buffer->size = size;
    buffer->width = width;
    buffer->height = height;
    buffer->output = output;

    if (decode_in_child(output, width, height, buffer->mapping, stride) != 0) {
        close(fd);
        buffer_destroy(buffer);
        return NULL;
    }
    if (mprotect(buffer->mapping, size, PROT_READ) != 0) {
        close(fd);
        buffer_destroy(buffer);
        return NULL;
    }

    pool = wl_shm_create_pool(output->app->shm, fd, (int32_t)size);
    close(fd);
    if (!pool) {
        buffer_destroy(buffer);
        return NULL;
    }
    buffer->proxy =
        wl_shm_pool_create_buffer(pool, 0, width, height, (int32_t)stride, WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool);
    if (!buffer->proxy) {
        buffer_destroy(buffer);
        return NULL;
    }
    wl_buffer_add_listener(buffer->proxy, &buffer_listener, buffer);
    if (munmap(buffer->mapping, buffer->size) != 0) {
        wl_buffer_destroy(buffer->proxy);
        buffer->proxy = NULL;
        buffer_destroy(buffer);
        return NULL;
    }
    buffer->mapping = NULL;
    buffer->next = output->buffers;
    output->buffers = buffer;
    return buffer;
}

static int output_physical_size(const sb_output *output, int *width, int *height) {
    uint64_t physical_width;
    uint64_t physical_height;

    if (!output->configured || output->closed || output->logical_width <= 0 ||
        output->logical_height <= 0)
        return 1;
    physical_width =
        ((uint64_t)output->logical_width * output->preferred_scale + SB_SCALE_DENOMINATOR - 1U) /
        SB_SCALE_DENOMINATOR;
    physical_height =
        ((uint64_t)output->logical_height * output->preferred_scale + SB_SCALE_DENOMINATOR - 1U) /
        SB_SCALE_DENOMINATOR;
    if (physical_width == 0U || physical_height == 0U || physical_width > SB_MAX_DIMENSION ||
        physical_height > SB_MAX_DIMENSION ||
        physical_width * physical_height > SB_MAX_SOURCE_PIXELS) {
        errno = EOVERFLOW;
        return -1;
    }
    *width = (int)physical_width;
    *height = (int)physical_height;
    return 0;
}

static void output_report(const sb_output *output, const sb_buffer *buffer) {
    if (output->app->json) {
        printf("{\"schema\":\"synapse.background.surface/v1\","
               "\"output\":%u,\"logicalWidth\":%d,\"logicalHeight\":%d,"
               "\"scale120\":%u,\"bufferWidth\":%d,\"bufferHeight\":%d,"
               "\"bytes\":%zu}\n",
               output->global_name, output->logical_width, output->logical_height,
               output->preferred_scale, buffer->width, buffer->height, buffer->size);
    } else {
        printf(output->app->italian
                   ? "Sfondo pronto sull’uscita %u: %dx%d logici, buffer %dx%d (%zu byte)\n"
                   : "Background ready on output %u: %dx%d logical, %dx%d buffer (%zu bytes)\n",
               output->global_name, output->logical_width, output->logical_height, buffer->width,
               buffer->height, buffer->size);
    }
    fflush(stdout);
}

static void output_commit_buffer(sb_output *output, sb_buffer *buffer) {
    sb_buffer *previous = output->current;
    output->current = buffer;
    buffer->busy = true;
    wp_viewport_set_destination(output->viewport, output->logical_width, output->logical_height);
    wl_surface_attach(output->surface, buffer->proxy, 0, 0);
    wl_surface_damage_buffer(output->surface, 0, 0, buffer->width, buffer->height);
    wl_surface_commit(output->surface);
    if (previous && !previous->busy) {
        output_unlink_buffer(output, previous);
        buffer_destroy(previous);
    }
    output_report(output, buffer);
}

static int output_render(sb_output *output) {
    int width = 0;
    int height = 0;
    int dimensions = output_physical_size(output, &width, &height);
    sb_buffer *buffer;

    if (dimensions != 0)
        return dimensions > 0 ? 0 : -1;
    if (output->current && output->current->width == width && output->current->height == height)
        return 0;
    buffer = buffer_create(output, width, height);
    if (!buffer)
        return -1;
    output_commit_buffer(output, buffer);
    return 0;
}

static void layer_configure(void *data, struct zwlr_layer_surface_v1 *layer_surface,
                            uint32_t serial, uint32_t width, uint32_t height) {
    sb_output *output = data;
    zwlr_layer_surface_v1_ack_configure(layer_surface, serial);
    if (width == 0U || height == 0U || width > INT_MAX || height > INT_MAX) {
        output->app->failed = true;
        return;
    }
    output->logical_width = (int)width;
    output->logical_height = (int)height;
    output->configured = true;
    if (output_render(output) != 0) {
        perror("synapse-background: render");
        output->app->failed = true;
    }
}

static void layer_closed(void *data, struct zwlr_layer_surface_v1 *layer_surface) {
    sb_output *output = data;
    (void)layer_surface;
    output->closed = true;
    fprintf(stderr, "%s %u\n",
            output->app->italian ? "Superficie chiusa sull’uscita" : "Surface closed on output",
            output->global_name);
}

static const struct zwlr_layer_surface_v1_listener layer_listener = {
    .configure = layer_configure,
    .closed = layer_closed,
};

static void fractional_preferred_scale(void *data, struct wp_fractional_scale_v1 *fractional_scale,
                                       uint32_t scale) {
    sb_output *output = data;
    (void)fractional_scale;
    if (scale < SB_MIN_SCALE || scale > SB_MAX_SCALE) {
        output->app->failed = true;
        return;
    }
    if (output->preferred_scale == scale)
        return;
    output->preferred_scale = scale;
    if (output_render(output) != 0) {
        perror("synapse-background: scale render");
        output->app->failed = true;
    }
}

static const struct wp_fractional_scale_v1_listener fractional_listener = {
    .preferred_scale = fractional_preferred_scale,
};

static void output_geometry(void *data, struct wl_output *output, int32_t x, int32_t y,
                            int32_t physical_width, int32_t physical_height, int32_t subpixel,
                            const char *make, const char *model, int32_t transform) {
    (void)data;
    (void)output;
    (void)x;
    (void)y;
    (void)physical_width;
    (void)physical_height;
    (void)subpixel;
    (void)make;
    (void)model;
    (void)transform;
}

static void output_mode(void *data, struct wl_output *output, uint32_t flags, int32_t width,
                        int32_t height, int32_t refresh) {
    (void)data;
    (void)output;
    (void)flags;
    (void)width;
    (void)height;
    (void)refresh;
}

static void output_done(void *data, struct wl_output *output) {
    (void)data;
    (void)output;
}

static void output_scale(void *data, struct wl_output *output, int32_t factor) {
    (void)data;
    (void)output;
    (void)factor;
}

static int output_setup(sb_output *output);

static bool output_selected(const sb_output *output) {
    return !output->app->output_filter || strcmp(output->name, output->app->output_filter) == 0;
}

static void output_set_name(sb_output *state, const char *name) {
    if (!valid_output_name(name)) {
        state->app->failed = true;
        return;
    }
    memcpy(state->name, name, strlen(name) + 1U);
    if (state->app->registry_ready && output_selected(state) && !state->layer_surface &&
        output_setup(state) != 0)
        state->app->failed = true;
}

static void output_name(void *data, struct wl_output *output, const char *name) {
    (void)output;
    output_set_name(data, name);
}

static void output_description(void *data, struct wl_output *output, const char *description) {
    (void)data;
    (void)output;
    (void)description;
}

static const struct wl_output_listener output_listener = {
    .geometry = output_geometry,
    .mode = output_mode,
    .done = output_done,
    .scale = output_scale,
    .name = output_name,
    .description = output_description,
};

static void xdg_output_logical_position(void *data, struct zxdg_output_v1 *xdg_output, int32_t x,
                                        int32_t y) {
    (void)data;
    (void)xdg_output;
    (void)x;
    (void)y;
}

static void xdg_output_logical_size(void *data, struct zxdg_output_v1 *xdg_output, int32_t width,
                                    int32_t height) {
    (void)data;
    (void)xdg_output;
    (void)width;
    (void)height;
}

static void xdg_output_done(void *data, struct zxdg_output_v1 *xdg_output) {
    (void)data;
    (void)xdg_output;
}

static void xdg_output_name(void *data, struct zxdg_output_v1 *xdg_output, const char *name) {
    (void)xdg_output;
    output_set_name(data, name);
}

static void xdg_output_description(void *data, struct zxdg_output_v1 *xdg_output,
                                   const char *description) {
    (void)data;
    (void)xdg_output;
    (void)description;
}

static const struct zxdg_output_v1_listener xdg_output_listener = {
    .logical_position = xdg_output_logical_position,
    .logical_size = xdg_output_logical_size,
    .done = xdg_output_done,
    .name = xdg_output_name,
    .description = xdg_output_description,
};

static int output_attach_name_listener(sb_output *output) {
    if (output->xdg_output)
        return 0;
    if (!output->app->xdg_output_manager) {
        errno = ENOTSUP;
        return -1;
    }
    output->xdg_output =
        zxdg_output_manager_v1_get_xdg_output(output->app->xdg_output_manager, output->proxy);
    if (!output->xdg_output)
        return -1;
    return zxdg_output_v1_add_listener(output->xdg_output, &xdg_output_listener, output);
}

static void output_destroy(sb_output *output) {
    sb_buffer *buffer = output->buffers;
    while (buffer) {
        sb_buffer *next = buffer->next;
        buffer_destroy(buffer);
        buffer = next;
    }
    if (output->fractional_scale)
        wp_fractional_scale_v1_destroy(output->fractional_scale);
    if (output->xdg_output)
        zxdg_output_v1_destroy(output->xdg_output);
    if (output->viewport)
        wp_viewport_destroy(output->viewport);
    if (output->layer_surface)
        zwlr_layer_surface_v1_destroy(output->layer_surface);
    if (output->surface)
        wl_surface_destroy(output->surface);
    if (output->proxy)
        wl_output_destroy(output->proxy);
    memset(output, 0, sizeof(*output));
}

static size_t active_output_count(const sb_app *app) {
    size_t count = 0;
    for (size_t index = 0; index < SB_MAX_OUTPUTS; ++index)
        if (app->outputs[index].active)
            ++count;
    return count;
}

static size_t selected_output_count(const sb_app *app) {
    size_t count = 0;
    for (size_t index = 0; index < SB_MAX_OUTPUTS; ++index)
        if (app->outputs[index].active && output_selected(&app->outputs[index]))
            ++count;
    return count;
}

static int reload_theme_state(sb_app *app) {
    typedef struct {
        sb_output *output;
        sb_buffer *buffer;
    } staged_buffer;
    staged_buffer staged[SB_MAX_OUTPUTS] = {{0}};
    size_t staged_count = 0;
    char wallpaper[SYNAPSE_PATH_MAX];
    char previous_wallpaper[SYNAPSE_PATH_MAX];
    uint32_t background = app->background_xrgb;
    uint32_t previous_background = app->background_xrgb;

    if (resolve_theme_state(app, wallpaper, sizeof(wallpaper), &background) != 0)
        return -1;
    if (strcmp(wallpaper, app->canonical_wallpaper) == 0 && background == app->background_xrgb)
        return 0;
    memcpy(previous_wallpaper, app->canonical_wallpaper, sizeof(previous_wallpaper));
    memcpy(app->canonical_wallpaper, wallpaper, strlen(wallpaper) + 1U);
    app->background_xrgb = background;

    for (size_t index = 0; index < SB_MAX_OUTPUTS; ++index) {
        sb_output *output = &app->outputs[index];
        int width = 0;
        int height = 0;
        if (!output->active || !output_selected(output) || !output->layer_surface)
            continue;
        int dimensions = output_physical_size(output, &width, &height);
        if (dimensions > 0)
            continue;
        if (dimensions < 0)
            goto fail;
        sb_buffer *buffer = buffer_create(output, width, height);
        if (!buffer)
            goto fail;
        staged[staged_count++] = (staged_buffer){.output = output, .buffer = buffer};
    }
    for (size_t index = 0; index < staged_count; ++index)
        output_commit_buffer(staged[index].output, staged[index].buffer);

    if (app->json) {
        fputs("{\"schema\":\"synapse.background.reload/v1\",\"wallpaper\":", stdout);
        synapse_json_string(stdout, app->canonical_wallpaper);
        printf(",\"outputs\":%zu}\n", staged_count);
    } else {
        printf(app->italian ? "Sfondo aggiornato su %zu uscite\n"
                            : "Background updated on %zu outputs\n",
               staged_count);
    }
    fflush(stdout);
    return 0;

fail:
    for (size_t index = 0; index < staged_count; ++index) {
        output_unlink_buffer(staged[index].output, staged[index].buffer);
        buffer_destroy(staged[index].buffer);
    }
    memcpy(app->canonical_wallpaper, previous_wallpaper, sizeof(previous_wallpaper));
    app->background_xrgb = previous_background;
    return -1;
}

static int output_setup(sb_output *output) {
    sb_app *app = output->app;

    output->preferred_scale = SB_SCALE_DENOMINATOR;
    output->surface = wl_compositor_create_surface(app->compositor);
    if (!output->surface)
        return -1;
    output->viewport = wp_viewporter_get_viewport(app->viewporter, output->surface);
    output->fractional_scale = wp_fractional_scale_manager_v1_get_fractional_scale(
        app->fractional_manager, output->surface);
    output->layer_surface = zwlr_layer_shell_v1_get_layer_surface(
        app->layer_shell, output->surface, output->proxy, ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND,
        "synapse-background-candidate");
    if (!output->viewport || !output->fractional_scale || !output->layer_surface)
        return -1;

    wp_fractional_scale_v1_add_listener(output->fractional_scale, &fractional_listener, output);
    zwlr_layer_surface_v1_add_listener(output->layer_surface, &layer_listener, output);
    zwlr_layer_surface_v1_set_anchor(
        output->layer_surface,
        ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
            ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_exclusive_zone(output->layer_surface, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        output->layer_surface, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    zwlr_layer_surface_v1_set_size(output->layer_surface, 0, 0);
    wl_surface_commit(output->surface);
    return 0;
}

static void registry_global(void *data, struct wl_registry *registry, uint32_t name,
                            const char *interface, uint32_t version) {
    sb_app *app = data;

    if (strcmp(interface, wl_compositor_interface.name) == 0) {
        app->compositor =
            wl_registry_bind(registry, name, &wl_compositor_interface, version < 6U ? version : 6U);
    } else if (strcmp(interface, wl_shm_interface.name) == 0) {
        app->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
    } else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
        app->layer_shell = wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface,
                                            version < 4U ? version : 4U);
    } else if (strcmp(interface, wp_fractional_scale_manager_v1_interface.name) == 0) {
        app->fractional_manager =
            wl_registry_bind(registry, name, &wp_fractional_scale_manager_v1_interface, 1);
    } else if (strcmp(interface, wp_viewporter_interface.name) == 0) {
        app->viewporter = wl_registry_bind(registry, name, &wp_viewporter_interface, 1);
    } else if (strcmp(interface, zxdg_output_manager_v1_interface.name) == 0) {
        app->xdg_output_manager = wl_registry_bind(
            registry, name, &zxdg_output_manager_v1_interface, version < 3U ? version : 3U);
    } else if (strcmp(interface, wl_output_interface.name) == 0 &&
               active_output_count(app) < SB_MAX_OUTPUTS) {
        sb_output *output = NULL;
        for (size_t index = 0; index < SB_MAX_OUTPUTS; ++index)
            if (!app->outputs[index].active) {
                output = &app->outputs[index];
                break;
            }
        if (!output)
            return;
        output->app = app;
        output->active = true;
        output->global_name = name;
        output->proxy =
            wl_registry_bind(registry, name, &wl_output_interface, version < 4U ? version : 4U);
        wl_output_add_listener(output->proxy, &output_listener, output);
        ++app->output_count;
        if (app->registry_ready) {
            if (app->output_filter) {
                if (output_attach_name_listener(output) != 0)
                    app->failed = true;
            } else if (output_setup(output) != 0)
                app->failed = true;
        }
    }
}

static void registry_global_remove(void *data, struct wl_registry *registry, uint32_t name) {
    sb_app *app = data;
    (void)registry;
    for (size_t index = 0; index < SB_MAX_OUTPUTS; ++index) {
        if (!app->outputs[index].active || app->outputs[index].global_name != name)
            continue;
        output_destroy(&app->outputs[index]);
        if (app->output_count > 0U)
            --app->output_count;
        break;
    }
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

static int drain_theme_events(int descriptor, bool *changed) {
    union {
        struct inotify_event alignment;
        char bytes[SB_INOTIFY_BUFFER_SIZE];
    } buffer;

    *changed = false;
    for (;;) {
        ssize_t amount = read(descriptor, buffer.bytes, sizeof(buffer.bytes));
        if (amount < 0 && errno == EINTR)
            continue;
        if (amount < 0 && errno == EAGAIN)
            return 0;
        if (amount <= 0)
            return -1;
        size_t offset = 0;
        while (offset + sizeof(struct inotify_event) <= (size_t)amount) {
            const struct inotify_event *event =
                (const struct inotify_event *)(const void *)(buffer.bytes + offset);
            size_t event_size = sizeof(*event) + event->len;
            if (event_size > (size_t)amount - offset)
                return -1;
            if ((event->mask & IN_Q_OVERFLOW) != 0U)
                *changed = true;
            if ((event->mask & IN_IGNORED) != 0U)
                return -1;
            if (event->len > 0U && strnlen(event->name, event->len) < event->len &&
                strcmp(event->name, "background") == 0)
                *changed = true;
            offset += event_size;
        }
        if (offset != (size_t)amount)
            return -1;
    }
}

static int dispatch_loop(sb_app *app) {
    sigset_t mask;
    int signal_fd;
    int theme_fd = -1;
    int display_fd = wl_display_get_fd(app->display);
    int status = 0;

    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    if (sigprocmask(SIG_BLOCK, &mask, NULL) != 0)
        return -1;
    signal_fd = signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);
    if (signal_fd < 0)
        return -1;
    if (app->follow_theme) {
        theme_fd = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
        if (theme_fd < 0 ||
            inotify_add_watch(theme_fd, app->theme_watch_directory,
                              IN_MOVED_TO | IN_CREATE | IN_DELETE | IN_ATTRIB) < 0) {
            if (theme_fd >= 0)
                close(theme_fd);
            close(signal_fd);
            return -1;
        }
    }

    while (!app->failed) {
        struct pollfd descriptors[3] = {
            {.fd = display_fd, .events = POLLIN},
            {.fd = signal_fd, .events = POLLIN},
            {.fd = theme_fd, .events = POLLIN},
        };
        nfds_t descriptor_count = theme_fd >= 0 ? 3U : 2U;
        while (wl_display_prepare_read(app->display) != 0) {
            if (wl_display_dispatch_pending(app->display) < 0) {
                status = -1;
                goto done;
            }
        }
        if (wl_display_flush(app->display) < 0 && errno != EAGAIN) {
            wl_display_cancel_read(app->display);
            status = -1;
            goto done;
        }
        int ready = poll(descriptors, descriptor_count, -1);
        if (ready < 0) {
            wl_display_cancel_read(app->display);
            if (errno == EINTR)
                continue;
            status = -1;
            goto done;
        }
        if ((descriptors[1].revents & POLLIN) != 0) {
            struct signalfd_siginfo info;
            wl_display_cancel_read(app->display);
            ssize_t consumed = read(signal_fd, &info, sizeof(info));
            if (consumed < 0 && errno != EAGAIN)
                status = -1;
            break;
        }
        if (theme_fd >= 0 && (descriptors[2].revents & POLLIN) != 0) {
            bool changed = false;
            wl_display_cancel_read(app->display);
            if (drain_theme_events(theme_fd, &changed) != 0) {
                status = -1;
                goto done;
            }
            if (changed && reload_theme_state(app) != 0)
                fprintf(stderr, "%s: %s\n",
                        app->italian ? "Aggiornamento sfondo rifiutato"
                                     : "Background update rejected",
                        strerror(errno));
            continue;
        }
        if (theme_fd >= 0 && (descriptors[2].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
            wl_display_cancel_read(app->display);
            status = -1;
            goto done;
        }
        if ((descriptors[0].revents & POLLIN) != 0) {
            if (wl_display_read_events(app->display) < 0 ||
                wl_display_dispatch_pending(app->display) < 0) {
                status = -1;
                goto done;
            }
        } else {
            wl_display_cancel_read(app->display);
            if ((descriptors[0].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
                status = -1;
                goto done;
            }
        }
    }

done:
    if (theme_fd >= 0)
        close(theme_fd);
    close(signal_fd);
    return status;
}

static void app_destroy(sb_app *app) {
    for (size_t index = 0; index < SB_MAX_OUTPUTS; ++index)
        if (app->outputs[index].active)
            output_destroy(&app->outputs[index]);
    if (app->xdg_output_manager)
        zxdg_output_manager_v1_destroy(app->xdg_output_manager);
    if (app->viewporter)
        wp_viewporter_destroy(app->viewporter);
    if (app->fractional_manager)
        wp_fractional_scale_manager_v1_destroy(app->fractional_manager);
    if (app->layer_shell)
        zwlr_layer_shell_v1_destroy(app->layer_shell);
    if (app->shm)
        wl_shm_destroy(app->shm);
    if (app->compositor)
        wl_compositor_destroy(app->compositor);
    if (app->registry)
        wl_registry_destroy(app->registry);
    if (app->display)
        wl_display_disconnect(app->display);
}

static int run_background(sb_app *app) {
    char error[SB_ERROR_SIZE] = "";

    if (app->follow_theme) {
        if (resolve_theme_state(app, app->canonical_wallpaper, sizeof(app->canonical_wallpaper),
                                &app->background_xrgb) != 0) {
            fprintf(stderr, "%s: %s\n",
                    app->italian ? "Stato tema rifiutato" : "Theme state rejected",
                    strerror(errno));
            return 2;
        }
    } else if (sb_canonicalize_image(app->wallpaper, app->canonical_wallpaper,
                                     sizeof(app->canonical_wallpaper), error, sizeof(error)) != 0) {
        fprintf(stderr, "%s: %s\n", app->italian ? "Sfondo rifiutato" : "Wallpaper rejected",
                error);
        return 2;
    }

    app->display = wl_display_connect(NULL);
    if (!app->display) {
        fprintf(stderr, "%s\n",
                app->italian ? "Impossibile collegarsi al compositore Wayland"
                             : "Cannot connect to the Wayland compositor");
        return 1;
    }
    app->registry = wl_display_get_registry(app->display);
    wl_registry_add_listener(app->registry, &registry_listener, app);
    if (wl_display_roundtrip(app->display) < 0 || !app->compositor || !app->shm ||
        !app->layer_shell || !app->fractional_manager || !app->viewporter ||
        active_output_count(app) == 0U) {
        fprintf(stderr, "%s\n",
                app->italian ? "Protocolli Wayland richiesti non disponibili"
                             : "Required Wayland protocols are unavailable");
        app_destroy(app);
        return 1;
    }
    if (app->output_filter) {
        if (!app->xdg_output_manager) {
            fprintf(stderr, "%s\n",
                    app->italian ? "Selezione uscita Wayland non disponibile"
                                 : "Wayland output selection is unavailable");
            app_destroy(app);
            return 1;
        }
        for (size_t index = 0; index < SB_MAX_OUTPUTS; ++index)
            if (app->outputs[index].active &&
                output_attach_name_listener(&app->outputs[index]) != 0) {
                app_destroy(app);
                return 1;
            }
        if (wl_display_roundtrip(app->display) < 0 || selected_output_count(app) == 0U) {
            fprintf(stderr, "%s: %s\n",
                    app->italian ? "Uscita Wayland non trovata" : "Wayland output not found",
                    app->output_filter);
            app_destroy(app);
            return 1;
        }
    }
    for (size_t index = 0; index < SB_MAX_OUTPUTS; ++index) {
        if (!app->outputs[index].active || !output_selected(&app->outputs[index]))
            continue;
        if (output_setup(&app->outputs[index]) != 0) {
            perror("synapse-background: output setup");
            app_destroy(app);
            return 1;
        }
    }
    app->registry_ready = true;
    if (wl_display_roundtrip(app->display) < 0 || wl_display_roundtrip(app->display) < 0) {
        app_destroy(app);
        return 1;
    }
    int status = dispatch_loop(app);
    if (status != 0 || app->failed)
        status = 1;
    app_destroy(app);
    return status;
}

int main(int argc, char **argv) {
    sb_app app = {
        .background_xrgb = UINT32_C(0xff10151f),
        .italian = locale_is_italian(),
    };
    const char *check_path = NULL;
    int check_width = 2304;
    int check_height = 1440;
    bool background_set = false;

    for (int index = 1; index < argc; ++index) {
        if (strcmp(argv[index], "--version") == 0) {
            printf("synapse-background %s\n", SYNAPSE_BACKGROUND_VERSION);
            return 0;
        }
        if (strcmp(argv[index], "--help") == 0) {
            usage(stdout, app.italian);
            return 0;
        }
        if ((strcmp(argv[index], "--wallpaper") == 0 || strcmp(argv[index], "--check") == 0 ||
             strcmp(argv[index], "--output") == 0 || strcmp(argv[index], "--background") == 0 ||
             strcmp(argv[index], "--format") == 0 || strcmp(argv[index], "--width") == 0 ||
             strcmp(argv[index], "--height") == 0) &&
            index + 1 >= argc) {
            usage(stderr, app.italian);
            return 2;
        }
        if (strcmp(argv[index], "--follow-theme") == 0) {
            if (app.follow_theme) {
                usage(stderr, app.italian);
                return 2;
            }
            app.follow_theme = true;
        } else if (strcmp(argv[index], "--wallpaper") == 0) {
            if (app.wallpaper) {
                usage(stderr, app.italian);
                return 2;
            }
            app.wallpaper = argv[++index];
        } else if (strcmp(argv[index], "--check") == 0) {
            if (check_path) {
                usage(stderr, app.italian);
                return 2;
            }
            check_path = argv[++index];
        } else if (strcmp(argv[index], "--output") == 0) {
            const char *output_name_value = argv[++index];
            if (app.output_filter || !valid_output_name(output_name_value)) {
                usage(stderr, app.italian);
                return 2;
            }
            app.output_filter = output_name_value;
        } else if (strcmp(argv[index], "--background") == 0) {
            if (sb_parse_color(argv[++index], &app.background_xrgb) != 0) {
                fputs(app.italian ? "Colore non valido\n" : "Invalid color\n", stderr);
                return 2;
            }
            background_set = true;
        } else if (strcmp(argv[index], "--format") == 0) {
            const char *format = argv[++index];
            if (strcmp(format, "json") == 0)
                app.json = true;
            else if (strcmp(format, "text") != 0) {
                usage(stderr, app.italian);
                return 2;
            }
        } else if (strcmp(argv[index], "--width") == 0) {
            if (parse_positive(argv[++index], &check_width) != 0) {
                usage(stderr, app.italian);
                return 2;
            }
        } else if (strcmp(argv[index], "--height") == 0) {
            if (parse_positive(argv[++index], &check_height) != 0) {
                usage(stderr, app.italian);
                return 2;
            }
        } else {
            usage(stderr, app.italian);
            return 2;
        }
    }

    if ((check_path && (app.wallpaper || app.output_filter || app.follow_theme)) ||
        (app.follow_theme && (app.wallpaper || background_set))) {
        usage(stderr, app.italian);
        return 2;
    }
    if (check_path)
        return run_check(check_path, check_width, check_height, app.background_xrgb, app.json,
                         app.italian);
    if (!app.wallpaper && !app.follow_theme) {
        usage(stderr, app.italian);
        return 2;
    }
    return run_background(&app);
}
