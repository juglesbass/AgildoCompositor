#ifndef AGILDO_WLR_BRIDGE_H
#define AGILDO_WLR_BRIDGE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct AgildoBackend AgildoBackend;

typedef struct AgildoConfig {
    const char *xkb_layout;
    const char *xkb_model;
    const char *xkb_variant;
    const char *xkb_options;
    const char *control_fifo;
    const char *wallpaper_path;
    float output_scale;
    int32_t repeat_rate;
    int32_t repeat_delay;
    bool debug_logging;
} AgildoConfig;

AgildoBackend *agildo_backend_create(const AgildoConfig *config);
bool agildo_backend_start(AgildoBackend *backend, const char **out_socket_name);
void agildo_backend_run(AgildoBackend *backend);
void agildo_backend_request_quit(AgildoBackend *backend);
void agildo_backend_destroy(AgildoBackend *backend);

#ifdef __cplusplus
}
#endif

#endif // AGILDO_WLR_BRIDGE_H
