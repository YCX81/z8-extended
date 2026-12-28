/* SPDX-License-Identifier: GPL-3.0-only
 * Pure hardware-independent session policy engine for Video Dual-Card Recording.
 */
#ifndef VDC_POLICY_H
#define VDC_POLICY_H

#include <stdint.h>

#include "z8_video_dual.h"

typedef struct {
    uint32_t mode;
    uint32_t block_start;
    uint32_t primary_slot;
    uint32_t secondary_slot;
    uint32_t need_4gb_stop;
    uint32_t suppress_split;
} Z8VdcDecision;

int z8_vdc_is_raw_filetype(uint32_t movie_file_type);
int z8_vdc_is_std_filetype(uint32_t movie_file_type);

void z8_vdc_decide_session(uint32_t rec_mode,
                           uint32_t movie_file_type,
                           const Z8VdcCardInfo *card_info,
                           uint32_t raw_proxy_mode,
                           uint32_t std_video_mode,
                           Z8VdcDecision *out);

uint64_t z8_vdc_4gb_limit(uint32_t movie_file_type, uint32_t proxy_stream);

int z8_vdc_should_trigger_4gb_stop(uint32_t need_4gb_stop,
                                   uint32_t already_triggered,
                                   uint64_t max_pos_after_write,
                                   uint64_t limit_bytes);

uint32_t z8_vdc_proxy_chunk_len(uint32_t remaining);

#endif /* VDC_POLICY_H */
