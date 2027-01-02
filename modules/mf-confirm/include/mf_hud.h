/* SPDX-License-Identifier: GPL-3.0-only
 * Dual-style Radial Focus Guide (Canon EOS R & Focus Ring Turn Hint),
 * and Nikon Focus-Distance-style Sharpness Peak Bar with left waveform icon.
 */
#ifndef Z8_MF_HUD_H
#define Z8_MF_HUD_H

#include <stdint.h>
#include "mf_signal.h"
#include "mf_meter.h"
#include "z8_display_scene.h"

/* Focus Guide style values stored in ZMF1 config byte MF_CFG_GUIDE */
enum {
    MF_GUIDE_STYLE_OFF       = 0u,
    MF_GUIDE_STYLE_CANON     = 1u, /* Authentic Canon EOS R radial-orbit 3-pointer guide */
    MF_GUIDE_STYLE_TURN_HINT = 2u  /* Radial-inward 3-pointer + 1 px subtle ring + orange turn hint */
};

/* Colors (RGB888) */
#define MF_RGB_IN_FOCUS         0x22D35Eu /* Bright focus green */
#define MF_RGB_WHITE            0xFFFFFFu /* Pure high-contrast white */
#define MF_RGB_AMBER            0xF59E0Bu /* Directional orange highlight (Turn Hint) */
#define MF_RGB_SEARCH           0xAAB2BAu /* Neutral gray when searching / out of range */
#define MF_RGB_OUTLINE          0x000000u /* 2 px pure-black outer stroke */
#define MF_RGB_BAR_OUTLINE      0x000000u /* Nikon stock 2 px pure-black outer stroke */
#define MF_RGB_BAR_FILL         0xFFFFFFu /* Nikon stock pure-white U-bracket & fill */
#define MF_RGB_BAR_PEAK         MF_RGB_IN_FOCUS /* Bright green recent-max peak-hold marker */

typedef struct {
    uint16_t screen_w;
    uint16_t screen_h;
    uint8_t  is_evf;
    uint8_t  portrait_rot; /* Camera pose: 0=landscape, 1=90 CCW, 2=90 CW (when screen_w < screen_h) */
    uint16_t box_x;
    uint16_t box_y;
    uint16_t box_w;
    uint16_t box_h;
    uint8_t  guide_on;     /* 0 = Off, 1 = Canon, 2 = Focus Ring Turn Hint */
    uint8_t  sharp_on;
    uint8_t  ring_dir;     /* 0 = Nikon (N), 1 = Reversed (R) */
    uint8_t  face_badge_on;/* 1 when 60x60 Face Priority badge is displayed on LiveView */
} mf_hud_input_t;

typedef struct {
    uint16_t guide_x;
    uint16_t guide_y;
    uint16_t guide_w;
    uint16_t guide_h;
    uint16_t sharp_x;
    uint16_t sharp_y;
    uint16_t sharp_w;
    uint16_t sharp_h;
    uint16_t sharp_total_w; /* Covers left peak icon + gap + sharpness bar */
    uint16_t sharp_total_h;
    uint16_t sharp_icon_w;
    uint16_t sharp_icon_gap;
} mf_hud_layout_t;
#ifdef V71R7_HOST_TEST
void     mf_hud_invalidate_guide_cache(void);
#endif
void     mf_hud_invalidate_caches(void);
uint16_t mf_hud_spread_to_theta_q4(uint8_t style, uint8_t dir, uint16_t spread_q12);
void     mf_hud_project_af_box(int16_t cx_q12, int16_t cy_q12, int16_t w_q12, int16_t h_q12,
                               uint16_t vw, uint16_t vh, uint8_t cam_pose,
                               uint16_t *out_x, uint16_t *out_y,
                               uint16_t *out_w, uint16_t *out_h);
void     mf_hud_compute_layout(const mf_hud_input_t *in, mf_hud_layout_t *out);
uint32_t mf_hud_dirty_hash(const mf_hud_input_t *in,
                           const mf_guide_snapshot_t *snap,
                           const mf_meter_state_t *meter);
int      mf_hud_compose_guide_sprite(const mf_hud_input_t *in,
                                     const mf_guide_snapshot_t *snap,
                                     uint8_t *buf, uint32_t cap,
                                     uint16_t out_rect[4], uint32_t *out_bytes);
int      mf_hud_compose_sharp_sprite(const mf_hud_input_t *in,
                                     const mf_meter_state_t *meter,
                                     uint8_t *buf, uint32_t cap,
                                     uint16_t out_rect[4], uint32_t *out_bytes);
#ifdef V71R7_HOST_TEST
int      mf_hud_build_scene(const mf_hud_input_t *in,
                            const mf_guide_snapshot_t *snap,
                            const mf_meter_state_t *meter,
                            FxScene *scene,
                            FxSceneCommand *cmds, uint32_t cmd_cap,
                            uint8_t *data_buf, uint32_t data_cap);
#endif

#endif /* Z8_MF_HUD_H */
