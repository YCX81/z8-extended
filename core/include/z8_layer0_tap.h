/* SPDX-License-Identifier: GPL-3.0-only
 * Read-only accessor for the latest completed Pool 0 NV12 Y plane
 * published by core/layer0/layer0_provider.c.
 */
#ifndef Z8_LAYER0_TAP_H
#define Z8_LAYER0_TAP_H

#include <stdint.h>

typedef struct {
    uint64_t seq;
    uint64_t y_va;
    uint16_t width;
    uint16_t height;
    uint16_t y_stride;
} Z8Layer0YPlane;

int z8_layer0_latest_y_plane(Z8Layer0YPlane *out);
int z8_layer0_y_plane_still_valid(uint64_t seq);

#endif /* Z8_LAYER0_TAP_H */
