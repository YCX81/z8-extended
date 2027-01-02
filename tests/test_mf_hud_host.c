/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mf_hud.h"
#include "mf_confirm_abi.h"
#include "z8_layer0_tap.h"

typedef struct {
    uint32_t system_ready;
    uint32_t now_ms;
    uint32_t mf_mode;
    uint32_t lens_type;
    int32_t  lens_per_mm;
    uint8_t  f8_reverse_ring;
    uint32_t dir_raw;
    uint8_t  in_focus;
    int32_t  defocus_signed;
    int32_t  thresh;
    int16_t  af_q12[4];
    int16_t  grid_xy[2];
    uint8_t  cam_pose;
    int      y_plane_ok;
    Z8Layer0YPlane y_plane;
    int      y_plane_still_valid;
    uint8_t  face_badge_on;
    uint8_t  af_manual_override;
    uint32_t af_area;
} mf_runtime_host_env_t;

mf_runtime_host_env_t mf_runtime_host_env;

static int sprite_has_rgb(const uint8_t *buf, uint32_t bytes,
                          uint8_t tr, uint8_t tg, uint8_t tb, int min_alpha)
{
    for (uint32_t off = sizeof(FxSceneImage); off + 4u <= bytes; off += 4u) {
        if (buf[off + 0u] == tr && buf[off + 1u] == tg &&
            buf[off + 2u] == tb && buf[off + 3u] >= (uint8_t)min_alpha) {
            return 1;
        }
    }
    return 0;
}

static void test_unified_sharpness_placement_and_clear_rails(void)
{
    /* LCD logical 720x480: unified Photo+Video right below Row 2 (188‰ -> y=90..106, 182x16) */
    mf_hud_input_t in = {
        .screen_w = 720u, .screen_h = 480u, .is_evf = 0u, .portrait_rot = 0u,
        .box_x = 342u, .box_y = 220u, .box_w = 36u, .box_h = 40u,
        .guide_on = MF_GUIDE_STYLE_CANON, .sharp_on = 1u, .ring_dir = 0u
    };
    mf_hud_layout_t lay;
    mf_hud_compute_layout(&in, &lay);
    assert(lay.sharp_w == 156u && lay.sharp_h == 14u && lay.sharp_total_w == 182u && lay.sharp_total_h == 16u);
    assert(lay.sharp_y == 90u && lay.sharp_y + lay.sharp_total_h == 106u);
    assert(lay.sharp_x == 269u && lay.sharp_x + lay.sharp_total_w == 451u);

    /* LCD physical 1024x682: 188‰ -> y=128..144 */
    in.screen_w = 1024u; in.screen_h = 682u;
    mf_hud_compute_layout(&in, &lay);
    assert(lay.sharp_y == 128u && lay.sharp_y + lay.sharp_total_h == 144u);

    /* LCD portrait 480x720: 189‰ -> y=136..152 normally (right below Photo/Video Row 3 131) */
    in.screen_w = 480u; in.screen_h = 720u; in.portrait_rot = 1u;
    mf_hud_compute_layout(&in, &lay);
    assert(lay.sharp_w == 156u && lay.sharp_total_w == 182u && lay.sharp_total_h == 16u);
    assert(lay.sharp_y == 136u && lay.sharp_y + lay.sharp_total_h == 152u);
    assert(lay.sharp_x == 149u && lay.sharp_x + lay.sharp_total_w == 331u);

    /* LCD portrait with Face Priority badge active (160..203, 144..187): yields to 298‰ -> y=214..230 */
    in.face_badge_on = 1u;
    mf_hud_compute_layout(&in, &lay);
    assert(lay.sharp_y == 214u && lay.sharp_y + lay.sharp_total_h == 230u);
    /* LCD physical portrait 682x1024 with Face Priority (227..287, 204..264): 298‰ -> y=305..321 */
    in.screen_w = 682u; in.screen_h = 1024u;
    mf_hud_compute_layout(&in, &lay);
    assert(lay.sharp_y == 305u && lay.sharp_y + lay.sharp_total_h == 321u);
    in.face_badge_on = 0u;

    /* EVF landscape 1280x960: unified 113‰ -> y=108..128 (right below Std EVF Row 2 100 & clears Horizon 198) */
    in.screen_w = 1280u; in.screen_h = 960u; in.is_evf = 1u; in.portrait_rot = 0u;
    mf_hud_compute_layout(&in, &lay);
    assert(lay.sharp_w == 210u && lay.sharp_h == 18u && lay.sharp_total_w == 240u && lay.sharp_total_h == 20u);
    assert(lay.sharp_y == 108u && lay.sharp_y + lay.sharp_total_h == 128u);
    assert(lay.sharp_x == 520u && lay.sharp_x + lay.sharp_total_w == 760u);

    /* EVF portrait 960x1280: auto-detects EVF via vh >= 1200, unified 122‰ -> y=156..176 (below Row 3 148) */
    in.screen_w = 960u; in.screen_h = 1280u; in.is_evf = 0u; in.portrait_rot = 2u;
    mf_hud_compute_layout(&in, &lay);
    assert(lay.sharp_w == 210u && lay.sharp_total_w == 240u && lay.sharp_total_h == 20u);
    assert(lay.sharp_y == 156u && lay.sharp_y + lay.sharp_total_h == 176u);
    assert(lay.sharp_x == 360u && lay.sharp_x + lay.sharp_total_w == 600u);
}

static void test_canon_and_turn_hint_styles_and_ring_linkage(void)
{
    static uint8_t buf_a[262144];
    static uint8_t buf_b[262144];
    uint16_t rect_a[4], rect_b[4];
    uint32_t bytes_a = 0u, bytes_b = 0u;

    /* 1. Mode 1 (Canon): independent of ring_dir, green on IN_FOCUS, gray on NONE (always visible) */
    mf_hud_input_t in = {
        .screen_w = 1024u, .screen_h = 682u, .is_evf = 0u,
        .box_x = 494u, .box_y = 321u, .box_w = 36u, .box_h = 40u,
        .guide_on = MF_GUIDE_STYLE_CANON, .sharp_on = 1u, .ring_dir = 0u
    };
    mf_guide_snapshot_t snap = {
        .dir = MF_GUIDE_DIR_FAR, .spread_q8 = 200u, .source_mode = 1u, .valid = 1u
    };
    assert(mf_hud_compose_guide_sprite(&in, &snap, buf_a, sizeof(buf_a), rect_a, &bytes_a) == 1);
    in.ring_dir = 1u;
    assert(mf_hud_compose_guide_sprite(&in, &snap, buf_b, sizeof(buf_b), rect_b, &bytes_b) == 1);
    assert(bytes_a == bytes_b && memcmp(buf_a, buf_b, bytes_a) == 0); /* Canon ignores ring_dir */
    assert(sprite_has_rgb(buf_a, bytes_a, 0xFFu, 0xFFu, 0xFFu, 250) == 1);

    /* Canon IN_FOCUS -> green #22D35E */
    snap.dir = MF_GUIDE_DIR_IN_FOCUS; snap.spread_q8 = 0u;
    assert(mf_hud_compose_guide_sprite(&in, &snap, buf_a, sizeof(buf_a), rect_a, &bytes_a) == 1);
    assert(sprite_has_rgb(buf_a, bytes_a, 0x22u, 0xD3u, 0x5Eu, 250) == 1);

    /* Canon Searching (NONE, valid=0) -> stays visible in neutral gray #AAB2BA */
    snap.dir = MF_GUIDE_DIR_NONE; snap.valid = 0u;
    assert(mf_hud_compose_guide_sprite(&in, &snap, buf_a, sizeof(buf_a), rect_a, &bytes_a) == 1);
    assert(sprite_has_rgb(buf_a, bytes_a, 0xAAu, 0xB2u, 0xBAu, 240) == 1);

    /* 2. Mode 2 (Focus Ring Turn Hint): linked to effective ring_dir (0=N, 1=R).
     * Nikon native standard (N): clockwise = focus farther, CCW = focus closer.
     * Front-focused (NEAR, need farther) -> turn clockwise -> LEFT arrow highlights ORANGE! */
    in.guide_on = MF_GUIDE_STYLE_TURN_HINT;
    in.ring_dir = 0u; /* Nikon standard (N) */
    snap.dir = MF_GUIDE_DIR_NEAR; /* Front-focused -> need farther -> turn CW -> LEFT arrow orange! */
    snap.valid = 1u; snap.spread_q8 = 200u;
    assert(mf_hud_compose_guide_sprite(&in, &snap, buf_a, sizeof(buf_a), rect_a, &bytes_a) == 1);

    FxSceneImage hdr;
    memcpy(&hdr, buf_a, sizeof(hdr));
    const uint8_t *pix = buf_a + hdr.pixels;
    uint32_t orange_left = 0u, orange_right = 0u;
    for (uint32_t y = 0u; y < hdr.height; ++y) {
        for (uint32_t x = 0u; x < hdr.width; ++x) {
            uint32_t o = (y * hdr.width + x) * 4u;
            if (pix[o] == 0xF5u && pix[o + 1u] == 0x9Eu && pix[o + 2u] == 0x0Bu && pix[o + 3u] == 0xFFu) {
                if (x < hdr.width / 2u) ++orange_left;
                else ++orange_right;
            }
        }
    }
    assert(orange_left > 20u && orange_right == 0u);

    /* Back-focused (FAR, need closer) under Nikon N -> turn CCW -> RIGHT arrow orange! */
    snap.dir = MF_GUIDE_DIR_FAR;
    assert(mf_hud_compose_guide_sprite(&in, &snap, buf_b, sizeof(buf_b), rect_b, &bytes_b) == 1);
    memcpy(&hdr, buf_b, sizeof(hdr));
    pix = buf_b + hdr.pixels;
    orange_left = 0u; orange_right = 0u;
    for (uint32_t y = 0u; y < hdr.height; ++y) {
        for (uint32_t x = 0u; x < hdr.width; ++x) {
            uint32_t o = (y * hdr.width + x) * 4u;
            if (pix[o] == 0xF5u && pix[o + 1u] == 0x9Eu && pix[o + 2u] == 0x0Bu && pix[o + 3u] == 0xFFu) {
                if (x < hdr.width / 2u) ++orange_left;
                else ++orange_right;
            }
        }
    }
    assert(orange_right > 20u && orange_left == 0u);

    /* Flip ring_dir=1 (R) -> same FAR optical error now needs CW -> LEFT arrow orange! */
    in.ring_dir = 1u;
    assert(mf_hud_compose_guide_sprite(&in, &snap, buf_b, sizeof(buf_b), rect_b, &bytes_b) == 1);
    memcpy(&hdr, buf_b, sizeof(hdr));
    pix = buf_b + hdr.pixels;
    orange_left = 0u; orange_right = 0u;
    for (uint32_t y = 0u; y < hdr.height; ++y) {
        for (uint32_t x = 0u; x < hdr.width; ++x) {
            uint32_t o = (y * hdr.width + x) * 4u;
            if (pix[o] == 0xF5u && pix[o + 1u] == 0x9Eu && pix[o + 2u] == 0x0Bu && pix[o + 3u] == 0xFFu) {
                if (x < hdr.width / 2u) ++orange_left;
                else ++orange_right;
            }
        }
    }
    assert(orange_left > 20u && orange_right == 0u);

    /* Integer-degree dirty hash alignment: sub-degree spread delta keeping same theta
     * must produce the exact same mf_hud_dirty_hash! */
    mf_guide_snapshot_t sa = snap, sb = snap;
    sa.spread_q8 = 100u;
    sb.spread_q8 = 101u; /* Both map to identical integer theta (31 deg) in Turn Hint */
    assert(mf_hud_dirty_hash(&in, &sa, NULL) == mf_hud_dirty_hash(&in, &sb, NULL));

    /* Edge-clipped focus box near top-left corner stays in bounds and passes fx_scene_validate */
    in.box_x = 10u; in.box_y = 10u; in.box_w = 36u; in.box_h = 40u;
    mf_meter_state_t meter;
    memset(&meter, 0, sizeof(meter));
    meter.valid = 1u; meter.fill_q8 = 180u;
    FxScene scene;
    FxSceneCommand cmds[8];
    assert(mf_hud_build_scene(&in, &snap, &meter, &scene, cmds, 8u, buf_a, sizeof(buf_a)) == 1);
    assert(fx_scene_validate(&scene) == FX_OK);

    /* Zero screen rejected */
    mf_hud_input_t zero_in;
    memset(&zero_in, 0, sizeof(zero_in));
    assert(mf_hud_build_scene(&zero_in, &snap, &meter, &scene, cmds, 8u, buf_a, sizeof(buf_a)) == 0);
}

static void test_plane3_box_observer_and_runtime_lifecycle(void)
{
    /* Use real non-square landscape dimensions (320x214, stride=352 > height)
     * so rotated (stride, w, h) arguments would immediately fail mf_meter_step! */
    static uint8_t ybuf[352 * 214];
    for (uint32_t y = 0u; y < 214u; ++y) {
        for (uint32_t x = 0u; x < 320u; ++x) {
            ybuf[y * 352u + x] = (uint8_t)(((x ^ y) & 1u) ? 220u : 20u);
        }
    }
    extern void mf_runtime_host_reset_slots(void);
    mf_runtime_host_reset_slots();
    memset(&mf_runtime_host_env, 0, sizeof(mf_runtime_host_env));
    mf_runtime_host_env.system_ready = 1u;
    mf_runtime_host_env.now_ms = 1000u;
    mf_runtime_host_env.mf_mode = 0u;
    mf_runtime_host_env.lens_type = 3u;     /* Z-mount electronic CPU lens */
    mf_runtime_host_env.lens_per_mm = 50000;
    mf_runtime_host_env.f8_reverse_ring = 0u;
    mf_runtime_host_env.dir_raw = Z8_MF_RAW_NONE; /* Searching state */
    mf_runtime_host_env.defocus_signed = Z8_MF_DEFOCUS_INVALID;
    mf_runtime_host_env.thresh = 8192;
    mf_runtime_host_env.y_plane_ok = 1;
    mf_runtime_host_env.y_plane.seq = 5u;
    mf_runtime_host_env.y_plane.y_va = (uint64_t)(uintptr_t)ybuf;
    mf_runtime_host_env.y_plane.width = 320u;
    mf_runtime_host_env.y_plane.height = 214u;
    mf_runtime_host_env.y_plane.y_stride = 352u;
    mf_runtime_host_env.y_plane_still_valid = 1;

    /* Enable Mode 2 (Focus Ring Turn Hint) + Sharpness Bar with master=0 (CPU lens MF) */
    uint8_t cfg[4] = { 0u, MF_GUIDE_STYLE_TURN_HINT, 1u, 0u };
    mf_confirm_apply(cfg);
    assert(mf_confirm_enabled_flag == 0u); /* 4 non-CPU unlock hooks stay OFF */

    /* Feed synthetic Plane-3 af_frame (inline draw_mode=7) with black shadow, yellow face, and RED user box */
    uint8_t af_frame[0x38 + 3 * 16];
    memset(af_frame, 0, sizeof(af_frame));
    *(uint32_t *)(af_frame + 0x00) = 7u;      /* inline */
    *(int16_t  *)(af_frame + 0x0C) = 1024;    /* disp_w */
    *(int16_t  *)(af_frame + 0x0E) = 682;     /* disp_h */
    *(uint16_t *)(af_frame + 0x20) = 3u;      /* cnt */
    /* Record 0: black shadow */
    *(int16_t  *)(af_frame + 0x38 + 4)  = 100;
    *(int16_t  *)(af_frame + 0x38 + 6)  = 100;
    *(int16_t  *)(af_frame + 0x38 + 8)  = 40;
    *(int16_t  *)(af_frame + 0x38 + 10) = 40;
    *(uint32_t *)(af_frame + 0x38 + 12) = 5u; /* black */
    /* Record 1: yellow subject box far away */
    *(int16_t  *)(af_frame + 0x48 + 4)  = 800;
    *(int16_t  *)(af_frame + 0x48 + 6)  = 500;
    *(int16_t  *)(af_frame + 0x48 + 8)  = 80;
    *(int16_t  *)(af_frame + 0x48 + 10) = 80;
    *(uint32_t *)(af_frame + 0x48 + 12) = 3u; /* yellow */
    /* Record 2: RED active user MF box at (240, 200, 36, 40) -> center (258, 220) */
    *(int16_t  *)(af_frame + 0x58 + 4)  = 240;
    *(int16_t  *)(af_frame + 0x58 + 6)  = 200;
    *(int16_t  *)(af_frame + 0x58 + 8)  = 36;
    *(int16_t  *)(af_frame + 0x58 + 10) = 40;
    *(uint32_t *)(af_frame + 0x58 + 12) = 7u; /* Nikon red */
    mf_confirm_plane3_observe_c(1u, af_frame);

    /* Even with PDAF dir_raw == NONE (searching), Focus Guide MUST stay active in MF mode! */
    uint32_t sharp_st = 0u;
    uint32_t guide_st = z8_mf_confirm_overlay_poll(1024u, 682u, &sharp_st);
    assert(guide_st != 0u && sharp_st != 0u);

    static uint8_t sbuf[262144];
    uint16_t r[4];
    uint32_t bytes = 0u;
    assert(z8_mf_confirm_overlay_compose_guide(1024u, 682u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    /* Guide must be centered right on the RED box center (258, 220) */
    uint32_t gcx = r[0] + r[2] / 2u;
    uint32_t gcy = r[1] + r[3] / 2u;
    assert(gcx >= 256u && gcx <= 260u && gcy >= 218u && gcy <= 222u);

    /* Move RED box to Video Wide-L at (500, 260, 292, 184) -> center (646, 352) */
    *(int16_t  *)(af_frame + 0x58 + 4)  = 500;
    *(int16_t  *)(af_frame + 0x58 + 6)  = 260;
    *(int16_t  *)(af_frame + 0x58 + 8)  = 292;
    *(int16_t  *)(af_frame + 0x58 + 10) = 184;
    mf_confirm_plane3_observe_c(1u, af_frame);
    mf_runtime_host_env.now_ms = 1050u;
    guide_st = z8_mf_confirm_overlay_poll(1024u, 682u, &sharp_st);
    assert(guide_st != 0u);
    assert(z8_mf_confirm_overlay_compose_guide(1024u, 682u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    gcx = r[0] + r[2] / 2u;
    gcy = r[1] + r[3] / 2u;
    assert(gcx >= 644u && gcx <= 648u && gcy >= 350u && gcy <= 354u);
    /* Entire guide sprite (134x134) fits strictly INSIDE Wide-L (292x184) with zero collision */
    assert(r[0] > 500u && r[0] + r[2] < 500u + 292u);
    assert(r[1] > 260u && r[1] + r[3] < 260u + 184u);

    /* Verify stock Focus-Distance-style sharpness bar pixels */
    assert(z8_mf_confirm_overlay_compose_sharp(1024u, 682u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    assert(r[1] == 128u && r[1] + r[3] == 144u); /* Upper-center right below Row 2 (1024x682 @ 188‰) */
    assert(sprite_has_rgb(sbuf, bytes, 0xFFu, 0xFFu, 0xFFu, 255) == 1);
    assert(sprite_has_rgb(sbuf, bytes, 0x00u, 0x00u, 0x00u, 255) == 1);
    assert(sprite_has_rgb(sbuf, bytes, 0x54u, 0xDEu, 0xDCu, 1) == 0);

    /* Torn Pool 0 read (still_valid=0) must NOT alter sharp_st */
    mf_runtime_host_env.now_ms = 1100u;
    mf_runtime_host_env.y_plane_still_valid = 0;
    uint32_t sharp_before = sharp_st;
    (void)z8_mf_confirm_overlay_poll(1024u, 682u, &sharp_st);
    assert(sharp_st == sharp_before);

    /* Pool 0 silence > 300 ms resets mf_meter.valid so sharpness bar clears */
    mf_runtime_host_env.y_plane_ok = 0;
    mf_runtime_host_env.now_ms = 1450u;
    (void)z8_mf_confirm_overlay_poll(1024u, 682u, &sharp_st);
    assert(sharp_st == 0u);

    /* Shutdown -> 0, resume -> restores active */
    extern void mf_confirm_shutdown(void);
    extern void mf_confirm_resume(void);
    mf_confirm_shutdown();
    mf_runtime_host_env.now_ms = 1500u;
    assert(z8_mf_confirm_overlay_poll(1024u, 682u, &sharp_st) == 0u && sharp_st == 0u);
    mf_confirm_resume();
    mf_runtime_host_env.y_plane_ok = 1;
    mf_runtime_host_env.y_plane_still_valid = 1;
    mf_runtime_host_env.now_ms = 1550u;
    assert(z8_mf_confirm_overlay_poll(1024u, 682u, &sharp_st) != 0u && sharp_st != 0u);

    /* Switching CPU lens to AF-C (mf_mode=2, af_manual_override=0) immediately hides both HUD layers */
    mf_runtime_host_env.mf_mode = 2u;
    mf_runtime_host_env.af_manual_override = 0u;
    mf_runtime_host_env.now_ms = 1650u;
    assert(z8_mf_confirm_overlay_poll(1024u, 682u, &sharp_st) == 0u && sharp_st == 0u);

    /* Turning focus ring in AF-S/AF-C (a14 M/A override -> af_manual_override=1) automatically
     * activates BOTH Focus Guide and Sharpness Peak Indicator and ingests live PDAF ticks;
     * returning to AF (af_manual_override=0) hides both immediately. */
    static uint8_t fake_cam_ma[0x1200];
    memset(fake_cam_ma, 0, sizeof(fake_cam_ma));
    *(uint32_t *)(fake_cam_ma + Z8_MF_CAM_MF_MODE_OFF)   = 2u; /* AF-C */
    *(uint32_t *)(fake_cam_ma + Z8_MF_CAM_LENS_TYPE_OFF) = 1u;
    struct { uintptr_t cam_ptr; uint32_t verdict; int32_t defocus; } ma_a0 = {
        (uintptr_t)fake_cam_ma, 2u, -79000
    };
    uint32_t ma_dir = Z8_MF_RAW_NEG;
    mf_runtime_host_env.af_manual_override = 1u;
    mf_runtime_host_env.y_plane_ok = 1;
    mf_runtime_host_env.y_plane_still_valid = 1;
    mf_runtime_host_env.now_ms = 1680u;
    mf_confirm_pdaf_observe_c((uintptr_t)&ma_a0, (uintptr_t)&ma_dir, 1u);
    assert(ma_dir == Z8_MF_RAW_NEG); /* CPU lens rangefinder arrow never swapped */
    uint32_t ma_guide = z8_mf_confirm_overlay_poll(1024u, 682u, &sharp_st);
    assert(ma_guide != 0u && sharp_st != 0u);
    /* Exit AF+M/A override back to pure AF-C -> immediately hides both */
    mf_runtime_host_env.af_manual_override = 0u;
    mf_runtime_host_env.now_ms = 1720u;
    assert(z8_mf_confirm_overlay_poll(1024u, 682u, &sharp_st) == 0u && sharp_st == 0u);

    /* Auto-area AF (af_area == Z8_MF_AF_AREA_AUTO): Focus Guide MUST ignore stale
     * off-center Plane-3 box & grid_xy and stay strictly centered in both Landscape and Portrait */
    mf_runtime_host_env.mf_mode = 0u;
    mf_runtime_host_env.grid_xy[0] = 5;
    mf_runtime_host_env.grid_xy[1] = 4;
    mf_runtime_host_env.af_area = Z8_MF_AF_AREA_AUTO;
    mf_runtime_host_env.now_ms = 1760u;
    assert(z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st) != 0u);
    assert(z8_mf_confirm_overlay_compose_guide(720u, 480u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    assert(r[0] + r[2] / 2u == 360u && r[1] + r[3] / 2u == 240u);
    mf_runtime_host_env.cam_pose = 1u;
    mf_runtime_host_env.now_ms = 1800u;
    assert(z8_mf_confirm_overlay_poll(480u, 720u, &sharp_st) != 0u);
    assert(z8_mf_confirm_overlay_compose_guide(480u, 720u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    assert(r[0] + r[2] / 2u == 240u && r[1] + r[3] / 2u == 360u);
    mf_runtime_host_env.af_area = 0u;
    mf_runtime_host_env.cam_pose = 0u;

    /* Safe Bypass (system_ready=0) immediately returns 0 */
    mf_runtime_host_env.mf_mode = 0u;
    mf_runtime_host_env.system_ready = 0u;
    mf_runtime_host_env.now_ms = 1700u;
    assert(z8_mf_confirm_overlay_poll(1024u, 682u, &sharp_st) == 0u && sharp_st == 0u);
}

static int px_is_rgb(const uint8_t *pix, uint32_t stride, uint32_t x, uint32_t y,
                     uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    const uint8_t *p = pix + y * stride + x * 4u;
    return (p[0] == r && p[1] == g && p[2] == b && p[3] == a) ? 1 : 0;
}

static void test_hud_peak_icon_and_green_peak_marker(void)
{
    static uint8_t sbuf[65536];
    uint16_t r[4];
    uint32_t bytes = 0u;

    /* Test both LCD (182x16, bx=26, tick_w=3) and EVF (240x20, bx=30, tick_w=4) */
    for (uint8_t evf = 0u; evf <= 1u; ++evf) {
        uint16_t sw = evf ? 1280u : 720u;
        uint16_t sh = evf ? 960u  : 480u;
        uint32_t icon_w = evf ? 22u : 20u;
        uint32_t bx     = evf ? 30u : 26u;
        uint32_t bw     = evf ? 210u : 156u;
        uint32_t bh     = evf ? 18u : 14u;
        uint32_t tick_w = evf ? 4u : 3u;
        uint32_t by     = 1u;
        uint32_t fill_bot = by + bh - 5u;

        mf_hud_input_t in = {
            .screen_w = sw, .screen_h = sh, .is_evf = evf,
            .box_x = 300u, .box_y = 200u, .box_w = 40u, .box_h = 40u,
            .guide_on = MF_GUIDE_STYLE_CANON, .sharp_on = 1u, .ring_dir = 0u
        };
        mf_meter_state_t meter;
        memset(&meter, 0, sizeof(meter));
        meter.valid = 1u;

        /* 1. Attached state (fill == peak == 220/255):
         *    - Overall horizontally centered: left margin == right margin
         *    - Left Option A peak icon has symmetric white waveform + 2 px black halo
         *    - Single 2 px black vertical boundary separates white fill and green peak block
         *    - Unbroken 2 px white bottom U-bracket rail + uniform 1 px black inner gap */
        meter.fill_q8 = 220u;
        meter.peak_q8 = 220u;
        mf_hud_invalidate_caches();
        assert(mf_hud_compose_sharp_sprite(&in, &meter, sbuf, (uint32_t)sizeof(sbuf), r, &bytes) == 1);
        assert(r[0] == (uint16_t)((sw - r[2]) / 2u));
        assert(r[2] == (uint16_t)(bx + bw));

        FxSceneImage hdr;
        memcpy(&hdr, sbuf, sizeof(hdr));
        const uint8_t *pix = sbuf + hdr.pixels;

        /* Left peak icon symmetry check (x mirrors icon_w - 1 - x) */
        int icon_white = 0;
        for (uint32_t y = 0u; y < hdr.height; ++y) {
            for (uint32_t x = 0u; x < icon_w; ++x) {
                uint32_t mx = icon_w - 1u - x;
                const uint8_t *p1 = pix + y * hdr.stride + x * 4u;
                const uint8_t *p2 = pix + y * hdr.stride + mx * 4u;
                assert(p1[0] == p2[0] && p1[1] == p2[1] && p1[2] == p2[2] && p1[3] == p2[3]);
                if (p1[0] == 255u && p1[1] == 255u && p1[2] == 255u && p1[3] == 255u) ++icon_white;
            }
        }
        assert(icon_white >= 30);
        /* Icon baseline aligns pixel-for-pixel with U-bracket white bottom rail (by+bh-4..by+bh-3) */
        assert(px_is_rgb(pix, hdr.stride, 2u, by + bh - 4u, 255u, 255u, 255u, 255u) == 1);
        assert(px_is_rgb(pix, hdr.stride, 2u, by + bh - 3u, 255u, 255u, 255u, 255u) == 1);

        /* Compute exact green peak x inside bar */
        uint32_t max_fill = bw - 14u;
        uint32_t pk_px = (max_fill * 220u + 127u) / 255u;
        uint32_t tx = 7u + pk_px - tick_w;
        uint32_t mid_y = by + 4u;
        /* Attached seam: [white at tx-3] [black at tx-2, tx-1] [green at tx..tx+tick_w-1] [black at tx+tick_w, tx+tick_w+1] */
        assert(px_is_rgb(pix, hdr.stride, bx + tx - 3u, mid_y, 255u, 255u, 255u, 255u) == 1);
        assert(px_is_rgb(pix, hdr.stride, bx + tx - 2u, mid_y, 0u, 0u, 0u, 255u) == 1);
        assert(px_is_rgb(pix, hdr.stride, bx + tx - 1u, mid_y, 0u, 0u, 0u, 255u) == 1);
        for (uint32_t gx = 0u; gx < tick_w; ++gx) {
            /* Green extends 1 px taller at top (by + 1) and stops cleanly at fill_bot - 1 */
            assert(px_is_rgb(pix, hdr.stride, bx + tx + gx, by + 1u, 0x22u, 0xD3u, 0x5Eu, 255u) == 1);
            assert(px_is_rgb(pix, hdr.stride, bx + tx + gx, mid_y,   0x22u, 0xD3u, 0x5Eu, 255u) == 1);
            /* Uniform 1 px black inner gap at y = fill_bot */
            assert(px_is_rgb(pix, hdr.stride, bx + tx + gx, fill_bot, 0u, 0u, 0u, 255u) == 1);
            /* Unbroken 2 px white bottom U-bracket rail right beneath green block! */
            assert(px_is_rgb(pix, hdr.stride, bx + tx + gx, by + bh - 4u, 255u, 255u, 255u, 255u) == 1);
            assert(px_is_rgb(pix, hdr.stride, bx + tx + gx, by + bh - 3u, 255u, 255u, 255u, 255u) == 1);
        }
        assert(px_is_rgb(pix, hdr.stride, bx + tx + tick_w,      mid_y, 0u, 0u, 0u, 255u) == 1);
        assert(px_is_rgb(pix, hdr.stride, bx + tx + tick_w + 1u, mid_y, 0u, 0u, 0u, 255u) == 1);

        /* 2. Detached state (fill=120, peak=220): transparent gap between white bar and green peak */
        meter.fill_q8 = 120u;
        meter.peak_q8 = 220u;
        assert(mf_hud_compose_sharp_sprite(&in, &meter, sbuf, (uint32_t)sizeof(sbuf), r, &bytes) == 1);
        /* Transparent pixel between white fill right border and green peak left border */
        assert(px_is_rgb(pix, hdr.stride, bx + tx - 4u, mid_y, 0u, 0u, 0u, 0u) == 1);
        /* Green peak stays visible at exact same tx with unbroken white bottom rail */
        assert(px_is_rgb(pix, hdr.stride, bx + tx, mid_y, 0x22u, 0xD3u, 0x5Eu, 255u) == 1);
        assert(px_is_rgb(pix, hdr.stride, bx + tx, by + bh - 4u, 255u, 255u, 255u, 255u) == 1);
    }
}

static void put_p3_rec(uint8_t *dst, int16_t bx, int16_t by, int16_t bw, int16_t bh, uint32_t col)
{
    memset(dst, 0, 16u);
    *(int16_t  *)(dst + 4u)  = bx;
    *(int16_t  *)(dst + 6u)  = by;
    *(int16_t  *)(dst + 8u)  = bw;
    *(int16_t  *)(dst + 10u) = bh;
    *(uint32_t *)(dst + 12u) = col;
}

static void test_plane3_thin_edges_and_wide_area(void)
{
    memset(&mf_runtime_host_env, 0, sizeof(mf_runtime_host_env));
    mf_runtime_host_env.system_ready = 1u;
    mf_runtime_host_env.now_ms = 2000u;
    mf_runtime_host_env.mf_mode = 0u;
    mf_runtime_host_env.defocus_signed = Z8_MF_DEFOCUS_INVALID;
    mf_runtime_host_env.thresh = 100;

    /* Test BOTH Mode 1 (Canon) and Mode 2 (Turn Hint) tracking Nikon's real draw_mode=1
     * 4-edge 2 px single-point focus box + stale 5th tail record beyond cnt! */
    uint8_t recs[6 * 16];
    memset(recs, 0, sizeof(recs));
    put_p3_rec(recs + 0 * 16, 238, 322, 36, 2, 2u); /* top edge */
    put_p3_rec(recs + 1 * 16, 238, 322, 2, 40, 2u); /* left edge */
    put_p3_rec(recs + 2 * 16, 272, 322, 2, 40, 2u); /* right edge */
    put_p3_rec(recs + 3 * 16, 238, 360, 36, 2, 2u); /* bottom edge */
    put_p3_rec(recs + 4 * 16, 494, 360, 36, 2, 2u); /* stale record beyond cnt=4 -> MUST ignore */

    uint8_t af_frame[0x40];
    memset(af_frame, 0, sizeof(af_frame));
    *(uint32_t *)(af_frame + 0x00) = 1u;    /* draw_mode=1 single-point */
    *(int16_t  *)(af_frame + 0x0C) = 1024;
    *(int16_t  *)(af_frame + 0x0E) = 682;
    uintptr_t arr_ptr = (uintptr_t)recs;
    memcpy(af_frame + 0x18, &arr_ptr, sizeof(arr_ptr));
    *(uint16_t *)(af_frame + 0x20) = 4u;    /* cnt=4 */

    mf_confirm_plane3_observe_c(1u, af_frame);

    /* Switch to Mode 1 (Canon) on LCD 720x480 global overlay viewport */
    uint8_t cfg_canon[5] = { 1u, MF_GUIDE_STYLE_CANON, 1u, 0u, 0u };
    mf_confirm_apply(cfg_canon);
    uint32_t sharp_st = 0u;
    assert(z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st) != 0u);

    static uint8_t sbuf[262144];
    uint16_t r[4];
    uint32_t bytes = 0u;
    assert(z8_mf_confirm_overlay_compose_guide(720u, 480u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    /* Union box (238,322,36,40) scaled 1024x682 -> 720x480:
     * sx=167, sy=226, sw=25, sh=28 -> center (179, 240).
     * Canon window: x in [179-81, 179+81] = [98, 260], y in [240-81, 240+4] = [159, 244]. */
    assert(r[0] >= 96u && r[0] <= 100u);
    assert(r[0] + r[2] / 2u >= 177u && r[0] + r[2] / 2u <= 181u);
    assert(r[1] + r[3] >= 242u && r[1] + r[3] <= 246u);

    /* Now test draw_mode=7 (Video Wide-L) where outer Wide-L box lives in *(f + 0x18)
     * as 4 corner/edge bars while inline f + 0x38 is empty (MF mode, no detected faces). */
    memset(recs, 0, sizeof(recs));
    put_p3_rec(recs + 0 * 16, 620, 120, 200, 3, 7u); /* top */
    put_p3_rec(recs + 1 * 16, 620, 120, 3, 140, 7u); /* left */
    put_p3_rec(recs + 2 * 16, 817, 120, 3, 140, 7u); /* right */
    put_p3_rec(recs + 3 * 16, 620, 257, 200, 3, 7u); /* bottom */
    *(uint32_t *)(af_frame + 0x00) = 7u; /* draw_mode=7 Wide-Area */
    *(uint16_t *)(af_frame + 0x20) = 4u;
    mf_confirm_plane3_observe_c(1u, af_frame);

    mf_runtime_host_env.now_ms = 2100u;
    uint8_t cfg_hint[5] = { 1u, MF_GUIDE_STYLE_TURN_HINT, 1u, 1u, 1u };
    mf_confirm_apply(cfg_hint);
    assert(z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st) != 0u);
    assert(z8_mf_confirm_overlay_compose_guide(720u, 480u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    /* Wide-L union (620,120,200,140) scaled 1024x682 -> 720x480:
     * sx=435, sy=84, sw=140, sh=98 -> center (505, 133). */
    uint32_t gcx = r[0] + r[2] / 2u;
    uint32_t gcy = r[1] + r[3] / 2u;
    assert(gcx >= 503u && gcx <= 507u && gcy >= 131u && gcy <= 135u);

    /* Extreme top-left corner clip (box at 0,0,36,40) in BOTH Canon & Turn Hint modes */
    memset(recs, 0, sizeof(recs));
    put_p3_rec(recs + 0 * 16, 0, 0, 36, 2, 7u);
    put_p3_rec(recs + 1 * 16, 0, 0, 2, 40, 7u);
    put_p3_rec(recs + 2 * 16, 34, 0, 2, 40, 7u);
    put_p3_rec(recs + 3 * 16, 0, 38, 36, 2, 7u);
    *(uint32_t *)(af_frame + 0x00) = 1u;
    mf_confirm_plane3_observe_c(1u, af_frame);
    for (uint8_t style = 1u; style <= 2u; ++style) {
        uint8_t c[5] = { 1u, style, 1u, 0u, 0u };
        mf_confirm_apply(c);
        mf_runtime_host_env.now_ms += 50u;
        assert(z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st) != 0u);
        assert(z8_mf_confirm_overlay_compose_guide(720u, 480u, sbuf, sizeof(sbuf), r, &bytes) == 1);
        assert(r[0] == 0u && r[1] == 0u && r[2] > 0u && r[3] > 0u);
    }
}

static void test_fast_move_coalesce_and_guide_sprite_cache(void)
{
    memset(&mf_runtime_host_env, 0, sizeof(mf_runtime_host_env));
    mf_runtime_host_env.system_ready = 1u;
    mf_runtime_host_env.now_ms = 5000u;
    mf_runtime_host_env.mf_mode = 0u;
    mf_runtime_host_env.defocus_signed = Z8_MF_DEFOCUS_INVALID;
    mf_runtime_host_env.thresh = 100;

    uint8_t cfg[4] = { 1u, MF_GUIDE_STYLE_CANON, 1u, 0u };
    mf_confirm_apply(cfg);

    uint8_t recs[4 * 16];
    uint8_t af_frame[0x40];
    memset(af_frame, 0, sizeof(af_frame));
    *(uint32_t *)(af_frame + 0x00) = 1u;
    *(int16_t  *)(af_frame + 0x0C) = 1024;
    *(int16_t  *)(af_frame + 0x0E) = 682;
    uintptr_t arr_ptr = (uintptr_t)recs;
    memcpy(af_frame + 0x18, &arr_ptr, sizeof(arr_ptr));
    *(uint16_t *)(af_frame + 0x20) = 4u;

    /* Initial interior box at (400, 300, 36, 40) */
    put_p3_rec(recs + 0 * 16, 400, 300, 36, 2, 2u);
    put_p3_rec(recs + 1 * 16, 400, 300, 2, 40, 2u);
    put_p3_rec(recs + 2 * 16, 434, 300, 2, 40, 2u);
    put_p3_rec(recs + 3 * 16, 400, 338, 36, 2, 2u);
    mf_confirm_plane3_observe_c(1u, af_frame);

    uint32_t sharp_st = 0u;
    uint32_t tok0 = z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st);
    assert(tok0 != 0u);

    static uint8_t sbuf[262144];
    memset(sbuf, 0, sizeof(FxSceneImage));
    uint16_t r0[4], r1[4];
    uint32_t bytes0 = 0u, bytes1 = 0u;
    assert(z8_mf_confirm_overlay_compose_guide(720u, 480u, sbuf, sizeof(sbuf), r0, &bytes0) == 1);

    /* Move box at +5 ms (< 8 ms coalesce cap): must stay coalesced */
    put_p3_rec(recs + 0 * 16, 540, 300, 36, 2, 2u);
    put_p3_rec(recs + 1 * 16, 540, 300, 2, 40, 2u);
    put_p3_rec(recs + 2 * 16, 574, 300, 2, 40, 2u);
    put_p3_rec(recs + 3 * 16, 540, 338, 36, 2, 2u);
    mf_confirm_plane3_observe_c(1u, af_frame);
    mf_runtime_host_env.now_ms = 5005u;
    uint32_t tok_coalesced = z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st);
    assert(tok_coalesced == tok0);

    /* At +17 ms (>= 16 ms VSync coalesce cap, still below 33 ms): MUST update immediately! */
    mf_runtime_host_env.now_ms = 5017u;
    uint32_t tok_fast = z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st);
    assert(tok_fast != 0u && tok_fast != tok0);

    /* Inject a harmless sentinel byte in a transparent corner pixel (0,0) of sbuf:
     * on interior cache hit, compose_guide skips re-rasterization and preserves sbuf,
     * while updating out_rect to the moved box center! */
    sbuf[sizeof(FxSceneImage) + 0u] = 0xA5u;
    assert(z8_mf_confirm_overlay_compose_guide(720u, 480u, sbuf, sizeof(sbuf), r1, &bytes1) == 1);
    assert(bytes1 == bytes0);
    assert(r1[0] > r0[0] + 80u); /* moved right ~98 px in 720x480 space */
    assert(sbuf[sizeof(FxSceneImage) + 0u] == 0xA5u); /* verified zero-copy cache hit */

    /* Switching style (Canon -> Turn Hint) MUST miss cache and overwrite sbuf cleanly */
    cfg[1] = MF_GUIDE_STYLE_TURN_HINT;
    mf_confirm_apply(cfg);
    mf_runtime_host_env.now_ms = 5050u;
    assert(z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st) != 0u);
    assert(z8_mf_confirm_overlay_compose_guide(720u, 480u, sbuf, sizeof(sbuf), r1, &bytes1) == 1);
    assert(sbuf[sizeof(FxSceneImage) + 0u] == 0u); /* cache missed and re-rasterized */

    /* Freshly zeroed header (simulating reallocated L->buf) MUST miss cache and re-render */
    sbuf[sizeof(FxSceneImage) + 0u] = 0x5Au;
    memset(sbuf, 0, sizeof(FxSceneImage));
    assert(z8_mf_confirm_overlay_compose_guide(720u, 480u, sbuf, sizeof(sbuf), r1, &bytes1) == 1);
    assert(sbuf[sizeof(FxSceneImage) + 0u] == 0u);
}

static int count_orange_side(const uint8_t *sbuf, int want_left)
{
    FxSceneImage hdr;
    memcpy(&hdr, sbuf, sizeof(hdr));
    const uint8_t *pix = sbuf + hdr.pixels;
    int cnt = 0;
    for (uint32_t y = 0u; y < hdr.height; ++y) {
        for (uint32_t x = 0u; x < hdr.width; ++x) {
            uint32_t o = (y * hdr.width + x) * 4u;
            if (pix[o] == 0xF5u && pix[o + 1u] == 0x9Eu &&
                pix[o + 2u] == 0x0Bu && pix[o + 3u] == 0xFFu) {
                if ((want_left && x < hdr.width / 2u) || (!want_left && x >= hdr.width / 2u)) {
                    ++cnt;
                }
            }
        }
    }
    return cnt;
}

static void test_pdaf_sync_hook_f8_exclusivity_and_noncpu_rangefinder_swap(void)
{
    extern void mf_runtime_host_reset_slots(void);
    mf_runtime_host_reset_slots();
    memset(&mf_runtime_host_env, 0, sizeof(mf_runtime_host_env));
    mf_runtime_host_env.system_ready = 1u;
    mf_runtime_host_env.now_ms = 8000u;
    mf_runtime_host_env.mf_mode = 0u;
    mf_runtime_host_env.thresh = 8192;

    static uint8_t fake_cam[0x1200];
    static uint8_t sbuf[262144];
    uint16_t r[4];
    uint32_t bytes = 0u, sharp_st = 0u;

    struct {
        uintptr_t cam_ptr;
        uint32_t  verdict;
        int32_t   defocus;
    } arg0;
    arg0.cam_ptr = (uintptr_t)fake_cam;
    arg0.verdict = 2u;
    arg0.defocus = 24000; /* +3x thresh -> front-focused (NEAR, need focus farther) */

    /* 1. Non-CPU lens (lens_type=0), master=1, ring_dir=1 (R):
     *    - *arg_x1 MUST swap 2 (POS) -> 3 (NEG) for Nikon's bottom-left rangefinder arrows!
     *    - Focus Guide MUST keep raw optical NEAR + apply R once -> RIGHT arrow orange! */
    memset(fake_cam, 0, sizeof(fake_cam));
    *(uint32_t *)(fake_cam + Z8_MF_CAM_MF_MODE_OFF)   = 0u; /* MF */
    *(uint32_t *)(fake_cam + Z8_MF_CAM_LENS_TYPE_OFF) = 0u; /* non-CPU */
    *(int32_t  *)(fake_cam + Z8_MF_CAM_PER_MM_OFF)    = 0;
    mf_runtime_host_env.f8_reverse_ring = 0u; /* f8 ignored for non-CPU */

    uint8_t cfg[4] = { 1u, MF_GUIDE_STYLE_TURN_HINT, 0u, 1u }; /* master=1, TurnHint, R */
    mf_confirm_apply(cfg);

    uint32_t dir_out = Z8_MF_RAW_POS; /* 2 */
    mf_confirm_pdaf_observe_c((uintptr_t)&arg0, (uintptr_t)&dir_out, 1u);
    assert(dir_out == Z8_MF_RAW_NEG); /* bottom-left arrow flipped 2 -> 3! */

    /* Verify NEG -> POS swap too, while IN_FOCUS (1) and NONE (0) stay untouched */
    uint32_t dir_neg = Z8_MF_RAW_NEG;
    arg0.defocus = -24000;
    mf_confirm_pdaf_observe_c((uintptr_t)&arg0, (uintptr_t)&dir_neg, 1u);
    assert(dir_neg == Z8_MF_RAW_POS);
    uint32_t dir_ok = Z8_MF_RAW_IN_FOCUS;
    arg0.verdict = 1u; arg0.defocus = 500;
    mf_confirm_pdaf_observe_c((uintptr_t)&arg0, (uintptr_t)&dir_ok, 1u);
    assert(dir_ok == Z8_MF_RAW_IN_FOCUS);

    /* Feed fresh NEAR (POS, +24000) and verify Turn Hint highlights RIGHT (not double-inverted!) */
    mf_runtime_host_reset_slots();
    mf_confirm_apply(cfg);
    arg0.verdict = 2u; arg0.defocus = 24000;
    dir_out = Z8_MF_RAW_POS;
    mf_runtime_host_env.now_ms = 8100u;
    mf_confirm_pdaf_observe_c((uintptr_t)&arg0, (uintptr_t)&dir_out, 1u);
    assert(dir_out == Z8_MF_RAW_NEG);
    assert(z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st) != 0u);
    assert(z8_mf_confirm_overlay_compose_guide(720u, 480u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    assert(count_orange_side(sbuf, 0) > 20 && count_orange_side(sbuf, 1) == 0); /* RIGHT orange */

    /* 2. Electronic Z AF lens (lens_type=3, per_mm=50000):
     *    - NEVER mutates *arg_x1
     *    - ALWAYS follows f8 (0=N -> LEFT orange on NEAR), IGNORING menu ring_dir=1 (R)! */
    *(uint32_t *)(fake_cam + Z8_MF_CAM_LENS_TYPE_OFF) = 3u;
    *(int32_t  *)(fake_cam + Z8_MF_CAM_PER_MM_OFF)    = 50000;
    mf_runtime_host_env.f8_reverse_ring = 0u; /* f8 OFF */
    mf_runtime_host_env.now_ms = 8150u;
    dir_out = Z8_MF_RAW_POS;
    mf_confirm_pdaf_observe_c((uintptr_t)&arg0, (uintptr_t)&dir_out, 1u);
    assert(dir_out == Z8_MF_RAW_POS); /* Untouched for CPU lens! */
    assert(z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st) != 0u);
    assert(z8_mf_confirm_overlay_compose_guide(720u, 480u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    assert(count_orange_side(sbuf, 1) > 20 && count_orange_side(sbuf, 0) == 0); /* LEFT orange (f8=OFF) */

    /* Turn f8 ON with menu ring_dir=0 (N):
     * - Within 500 ms cache TTL (+100 ms), cached f8=OFF still holds (no redundant ROM call)
     * - After >= 500 ms TTL (+550 ms), cache refreshes and Z AF lens follows f8=ON (RIGHT orange)! */
    cfg[3] = 0u; /* menu N */
    mf_confirm_apply(cfg);
    mf_runtime_host_env.f8_reverse_ring = 1u; /* f8 ON */
    mf_runtime_host_env.now_ms = 8250u;
    dir_out = Z8_MF_RAW_POS;
    mf_confirm_pdaf_observe_c((uintptr_t)&arg0, (uintptr_t)&dir_out, 1u);
    assert(dir_out == Z8_MF_RAW_POS);
    assert(z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st) != 0u);
    assert(z8_mf_confirm_overlay_compose_guide(720u, 480u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    assert(count_orange_side(sbuf, 1) > 20 && count_orange_side(sbuf, 0) == 0); /* Cached f8=OFF within 500 ms */

    mf_runtime_host_env.now_ms = 8700u; /* +550 ms >= 500 ms TTL -> refreshes f8=ON */
    dir_out = Z8_MF_RAW_POS;
    mf_confirm_pdaf_observe_c((uintptr_t)&arg0, (uintptr_t)&dir_out, 1u);
    assert(dir_out == Z8_MF_RAW_POS);
    assert(z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st) != 0u);
    assert(z8_mf_confirm_overlay_compose_guide(720u, 480u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    assert(count_orange_side(sbuf, 0) > 20 && count_orange_side(sbuf, 1) == 0); /* RIGHT orange (f8=ON) */

    /* 3. Mechanical Z CPU lens (lens_type=3, per_mm=0) & F-mount (lens_type=1):
     *    Do NOT honor f8 -> MUST ignore f8=ON and follow menu ring_dir=0 (N -> LEFT orange)! */
    *(uint32_t *)(fake_cam + Z8_MF_CAM_LENS_TYPE_OFF) = 3u;
    *(int32_t  *)(fake_cam + Z8_MF_CAM_PER_MM_OFF)    = 0; /* mechanical Z CPU */
    mf_runtime_host_env.now_ms = 8800u;
    dir_out = Z8_MF_RAW_POS;
    mf_confirm_pdaf_observe_c((uintptr_t)&arg0, (uintptr_t)&dir_out, 1u);
    assert(dir_out == Z8_MF_RAW_POS); /* non-CPU swap NOT applied to CPU lens */
    assert(z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st) != 0u);
    assert(z8_mf_confirm_overlay_compose_guide(720u, 480u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    assert(count_orange_side(sbuf, 1) > 20 && count_orange_side(sbuf, 0) == 0); /* LEFT orange (menu N) */

    *(uint32_t *)(fake_cam + Z8_MF_CAM_LENS_TYPE_OFF) = 1u; /* F-mount via FTZ */
    *(int32_t  *)(fake_cam + Z8_MF_CAM_PER_MM_OFF)    = 50000;
    mf_runtime_host_env.now_ms = 8900u;
    dir_out = Z8_MF_RAW_POS;
    mf_confirm_pdaf_observe_c((uintptr_t)&arg0, (uintptr_t)&dir_out, 1u);
    assert(dir_out == Z8_MF_RAW_POS);
    assert(z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st) != 0u);
    assert(z8_mf_confirm_overlay_compose_guide(720u, 480u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    assert(count_orange_side(sbuf, 1) > 20 && count_orange_side(sbuf, 0) == 0); /* LEFT orange (menu N) */

    /* 4. Static Plane-3 redraw (identical box coords) must NOT trigger fast 16 ms poll! */
    uint8_t recs[4 * 16];
    uint8_t af_frame[0x40];
    memset(af_frame, 0, sizeof(af_frame));
    *(uint32_t *)(af_frame + 0x00) = 1u;
    *(int16_t  *)(af_frame + 0x0C) = 1024;
    *(int16_t  *)(af_frame + 0x0E) = 682;
    uintptr_t arr_ptr = (uintptr_t)recs;
    memcpy(af_frame + 0x18, &arr_ptr, sizeof(arr_ptr));
    *(uint16_t *)(af_frame + 0x20) = 4u;
    put_p3_rec(recs + 0 * 16, 400, 300, 36, 2, 7u);
    put_p3_rec(recs + 1 * 16, 400, 300, 2, 40, 7u);
    put_p3_rec(recs + 2 * 16, 434, 300, 2, 40, 7u);
    put_p3_rec(recs + 3 * 16, 400, 338, 36, 2, 7u);
    mf_confirm_plane3_observe_c(1u, af_frame);
    mf_runtime_host_env.now_ms = 9000u;
    uint32_t tok_a = z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st);
    assert(tok_a != 0u);
    /* Re-observe same geometry with color flip (7 red -> 2 green), advance +10 ms (< 33 ms),
     * change PDAF magnitude while staying NEAR: steady-state 33 ms throttle MUST hold tok_a
     * (proving static redraw did NOT bump Plane-3 seq), while 5 ms PDAF ingestion still runs! */
    put_p3_rec(recs + 0 * 16, 400, 300, 36, 2, 2u);
    put_p3_rec(recs + 1 * 16, 400, 300, 2, 40, 2u);
    put_p3_rec(recs + 2 * 16, 434, 300, 2, 40, 2u);
    put_p3_rec(recs + 3 * 16, 400, 338, 36, 2, 2u);
    mf_confirm_plane3_observe_c(1u, af_frame);
    mf_runtime_host_env.now_ms = 9010u;
    arg0.verdict = 2u; arg0.defocus = 220000; dir_out = Z8_MF_RAW_POS;
    mf_confirm_pdaf_observe_c((uintptr_t)&arg0, (uintptr_t)&dir_out, 1u);
    uint32_t tok_throttled = z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st);
    assert(tok_throttled == tok_a); /* Proves static redraw did NOT bump seq! */
    /* At +35 ms (>= 33 ms), 30 Hz easing advances toward larger spread */
    mf_runtime_host_env.now_ms = 9035u;
    arg0.verdict = 2u; arg0.defocus = 220000; dir_out = Z8_MF_RAW_POS;
    mf_confirm_pdaf_observe_c((uintptr_t)&arg0, (uintptr_t)&dir_out, 1u);
    uint32_t tok_b = z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st);
    assert(tok_b != 0u && tok_b != tok_a);

    /* 5. Stale mf_pdaf_slot (> 350 ms) must NOT leak IN_FOCUS into Trap Focus! */
    mf_runtime_host_env.now_ms = 9060u;
    mf_confirm_host_now_ms = 9060u;
    arg0.verdict = 1u; arg0.defocus = 100; dir_out = Z8_MF_RAW_IN_FOCUS;
    mf_confirm_pdaf_observe_c((uintptr_t)&arg0, (uintptr_t)&dir_out, 1u);
    (void)z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st);
    assert(z8_mf_confirm_get_state(NULL) == MF_TRAP_CONFIRMED);
    mf_runtime_host_env.now_ms = 9600u; /* +540 ms > 350 ms stale */
    mf_confirm_host_now_ms = 9600u;
    (void)z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st);
    assert(z8_mf_confirm_get_state(NULL) == MF_TRAP_UNKNOWN);

    /* 5b. Zero-overhead all-off early exit (PERF-2): when all ZMF1 cfg bytes are 0,
     *     mf_confirm_pdaf_observe_c MUST NOT publish to mf_pdaf_slot or swap *arg_x1! */
    mf_runtime_host_reset_slots();
    uint8_t all_off[4] = { 0u, 0u, 0u, 0u };
    mf_confirm_apply(all_off);
    arg0.verdict = 1u; arg0.defocus = 50; dir_out = Z8_MF_RAW_IN_FOCUS;
    mf_runtime_host_env.now_ms = 9620u;
    mf_confirm_host_now_ms = 9620u;
    mf_confirm_pdaf_observe_c((uintptr_t)&arg0, (uintptr_t)&dir_out, 1u);
    mf_confirm_apply(cfg);
    (void)z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st);
    assert(z8_mf_confirm_get_state(NULL) == MF_TRAP_UNKNOWN); /* slot stayed empty! */

    /* 6. Plane-3 Warm Display palette (20 active vs 24 shadow & 23 gray) + upper-16-bit flags */
    memset(recs, 0, sizeof(recs));
    put_p3_rec(recs + 0 * 16, 100, 100, 60, 60, 0x00010018u); /* 24 = Warm shadow -> reject */
    put_p3_rec(recs + 1 * 16, 800, 500, 60, 60, 0x00020017u); /* 23 = unselected gray -> reject */
    put_p3_rec(recs + 2 * 16, 300, 200, 40, 2,  0x00030014u); /* 20 = Warm active top */
    put_p3_rec(recs + 3 * 16, 300, 238, 40, 2,  0x00030014u); /* 20 = Warm active bottom */
    mf_confirm_plane3_observe_c(1u, af_frame);
    mf_runtime_host_env.now_ms = 9660u;
    assert(z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st) != 0u);
    assert(z8_mf_confirm_overlay_compose_guide(720u, 480u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    /* Union (300,200,40,40) scaled 1024x682 -> 720x480: center ~(224, 154) */
    uint32_t wcx = r[0] + r[2] / 2u;
    uint32_t wcy = r[1] + r[3] / 2u;
    assert(wcx >= 220u && wcx <= 228u && wcy >= 150u && wcy <= 158u);
}

static void test_portrait_plane3_tracking_and_subdegree_easing(void)
{
    static uint8_t sbuf[262144];
    uint16_t r[4] = {0};
    uint32_t bytes = 0u, sharp_st = 0u;

    /* 1. Sub-degree Q4 angle mapping: Canon 9.0..60.0 deg, Turn Hint 8.0..58.0 deg */
    assert(mf_hud_spread_to_theta_q4(MF_GUIDE_STYLE_CANON, MF_GUIDE_DIR_NEAR, 0u) == 144u);
    assert(mf_hud_spread_to_theta_q4(MF_GUIDE_STYLE_CANON, MF_GUIDE_DIR_NEAR, 4096u) == 960u);
    assert(mf_hud_spread_to_theta_q4(MF_GUIDE_STYLE_TURN_HINT, MF_GUIDE_DIR_NEAR, 0u) == 128u);
    assert(mf_hud_spread_to_theta_q4(MF_GUIDE_STYLE_TURN_HINT, MF_GUIDE_DIR_NEAR, 4096u) == 928u);
    assert(mf_hud_spread_to_theta_q4(MF_GUIDE_STYLE_CANON, MF_GUIDE_DIR_IN_FOCUS, 4096u) == 0u);

    /* 0.25-deg distinct dirty hash + distinct sub-degree rendered pixels */
    mf_hud_input_t hin = {
        .screen_w = 720u, .screen_h = 480u, .is_evf = 0u,
        .box_x = 342u, .box_y = 220u, .box_w = 36u, .box_h = 40u,
        .guide_on = MF_GUIDE_STYLE_CANON, .sharp_on = 0u, .ring_dir = 0u
    };
    mf_guide_snapshot_t sa = { .dir = MF_GUIDE_DIR_NEAR, .theta_q4 = 320u, .valid = 1u }; /* 20.00 deg */
    mf_guide_snapshot_t sb = { .dir = MF_GUIDE_DIR_NEAR, .theta_q4 = 324u, .valid = 1u }; /* 20.25 deg */
    assert(mf_hud_dirty_hash(&hin, &sa, NULL) != mf_hud_dirty_hash(&hin, &sb, NULL));

    /* 2. Portrait Plane-3 tracking: Nikon Plane-3 stays landscape (1024x682 LCD / 1280x960 EVF)
     *    while overlay.inc transposes OpenVG viewport to portrait (480x720 LCD / 960x1280 EVF).
     *    Verify 0-px edge drift for BOTH cam_pose == 1 (CCW90) and cam_pose == 2 (CW90)! */
    extern void mf_runtime_host_reset_slots(void);
    extern void mf_confirm_resume(void);
    mf_runtime_host_reset_slots();
    uint8_t cfg[4] = { 1u, MF_GUIDE_STYLE_CANON, 1u, 0u };
    mf_confirm_apply(cfg);
    mf_confirm_resume();
    mf_runtime_host_env.system_ready = 1u;
    mf_runtime_host_env.mf_mode = 0u;
    mf_runtime_host_env.grid_xy[0] = 0; /* Deliberately wrong grid_xy so Tier-1 Plane-3 MUST win */
    mf_runtime_host_env.grid_xy[1] = 0;

    uint8_t recs[4 * 16];
    uint8_t af_frame[0x40];
    memset(af_frame, 0, sizeof(af_frame));
    *(uint32_t *)(af_frame + 0x00) = 1u;
    *(int16_t  *)(af_frame + 0x0C) = 1024;
    *(int16_t  *)(af_frame + 0x0E) = 682;
    uintptr_t arr_ptr = (uintptr_t)recs;
    memcpy(af_frame + 0x18, &arr_ptr, sizeof(arr_ptr));
    *(uint16_t *)(af_frame + 0x20) = 4u;

    /* Near top-left corner of landscape sensor: box=(100, 60, 40, 40), center=(120, 80) */
    put_p3_rec(recs + 0 * 16, 100, 60, 40, 2,  7u);
    put_p3_rec(recs + 1 * 16, 100, 60, 2,  40, 7u);
    put_p3_rec(recs + 2 * 16, 138, 60, 2,  40, 7u);
    put_p3_rec(recs + 3 * 16, 100, 98, 40, 2,  7u);
    mf_confirm_plane3_observe_c(1u, af_frame);

    /* cam_pose == 1 (CCW90): sx = by*480/682 -> cx = 80*480/682 = 56, cy = (1024-120)*720/1024 = 636 */
    mf_runtime_host_env.cam_pose = 1u;
    mf_runtime_host_env.now_ms = 12000u;
    assert(z8_mf_confirm_overlay_poll(480u, 720u, &sharp_st) != 0u);
    assert(z8_mf_confirm_overlay_compose_guide(480u, 720u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    /* Guide window clips cleanly at left/bottom edges; verify sprite anchor covers (56, 636) */
    assert(r[0] == 0u && r[0] + r[2] > 56u && r[1] <= 636u && r[1] + r[3] >= 636u);

    /* Interior box (240, 200, 40, 40), center=(260, 220) -> pose=1: (155, 537); pose=2: (325, 183) */
    put_p3_rec(recs + 0 * 16, 240, 200, 40, 2,  7u);
    put_p3_rec(recs + 1 * 16, 240, 200, 2,  40, 7u);
    put_p3_rec(recs + 2 * 16, 278, 200, 2,  40, 7u);
    put_p3_rec(recs + 3 * 16, 240, 238, 40, 2,  7u);
    mf_confirm_plane3_observe_c(1u, af_frame);
    mf_runtime_host_env.cam_pose = 1u;
    mf_runtime_host_env.now_ms = 12050u;
    assert(z8_mf_confirm_overlay_poll(480u, 720u, &sharp_st) != 0u);
    assert(z8_mf_confirm_overlay_compose_guide(480u, 720u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    int32_t cx1 = (int32_t)r[0] + (int32_t)(r[2] / 2u);
    int32_t cy1 = (int32_t)r[1] + (int32_t)r[3] - 4; /* Canon upper-arc bbox has ry_bot = 4 */
    assert(cx1 >= 153 && cx1 <= 157 && cy1 >= 535 && cy1 <= 539);

    /* Switch to cam_pose == 2 (CW90): center = ((682-220)*480/682, 260*720/1024) = (325, 183) */
    mf_runtime_host_env.cam_pose = 2u;
    mf_runtime_host_env.now_ms = 12060u;
    assert(z8_mf_confirm_overlay_poll(480u, 720u, &sharp_st) != 0u);
    assert(z8_mf_confirm_overlay_compose_guide(480u, 720u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    int32_t cx2 = (int32_t)r[0] + (int32_t)(r[2] / 2u);
    int32_t cy2 = (int32_t)r[1] + (int32_t)r[3] - 4;
    assert(cx2 >= 323 && cx2 <= 327 && cy2 >= 181 && cy2 <= 185);

    /* EVF Portrait 960x1280 from landscape Plane-3 1280x960 (exact 1:1 pixel match!) */
    *(int16_t *)(af_frame + 0x0C) = 1280;
    *(int16_t *)(af_frame + 0x0E) = 960;
    put_p3_rec(recs + 0 * 16, 300, 260, 60, 2,  7u);
    put_p3_rec(recs + 1 * 16, 300, 260, 2,  60, 7u);
    put_p3_rec(recs + 2 * 16, 358, 260, 2,  60, 7u);
    put_p3_rec(recs + 3 * 16, 300, 318, 60, 2,  7u);
    mf_confirm_plane3_observe_c(2u, af_frame);
    mf_runtime_host_env.cam_pose = 1u; /* center = (290, 1280 - 330) = (290, 950) */
    mf_runtime_host_env.now_ms = 12100u;
    assert(z8_mf_confirm_overlay_poll(960u, 1280u, &sharp_st) != 0u);
    assert(z8_mf_confirm_overlay_compose_guide(960u, 1280u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    int32_t ecx = (int32_t)r[0] + (int32_t)(r[2] / 2u);
    int32_t ecy = (int32_t)r[1] + (int32_t)r[3] - 4;
    assert(ecx >= 288 && ecx <= 292 && ecy >= 948 && ecy <= 952);

    /* 3. Sharpness bitmap cache hit + 2 px peak-hold tick rendering & cache invalidation */
    mf_meter_state_t ms;
    memset(&ms, 0, sizeof(ms));
    ms.valid = 1u; ms.fill_q8 = 80u; ms.peak_q8 = 80u;
    hin.sharp_on = 1u;
    uint16_t sr1[4], sr2[4];
    uint32_t sb1 = 0u, sb2 = 0u;
    assert(mf_hud_compose_sharp_sprite(&hin, &ms, sbuf, sizeof(sbuf), sr1, &sb1) == 1);
    assert(mf_hud_compose_sharp_sprite(&hin, &ms, sbuf, sizeof(sbuf), sr2, &sb2) == 1);
    assert(sb1 == sb2 && memcmp(sr1, sr2, sizeof(sr1)) == 0);
    /* Raise peak_q8 above fill_q8 -> dirty hash MUST change and peak tick renders white pixels */
    uint32_t h_no_tick = mf_hud_dirty_hash(&hin, NULL, &ms);
    ms.peak_q8 = 220u;
    uint32_t h_tick = mf_hud_dirty_hash(&hin, NULL, &ms);
    assert(h_tick != h_no_tick);
    static uint8_t sbuf_tick[65536];
    assert(mf_hud_compose_sharp_sprite(&hin, &ms, sbuf_tick, sizeof(sbuf_tick), sr2, &sb2) == 1);
    assert(sb2 == sb1 && memcmp(sbuf, sbuf_tick, sb1) != 0);

    /* 4. 30 Hz visual easing + decoupled 5 ms PDAF ingestion:
     *    Start IN_FOCUS -> jump to 15x NEAR -> eases smoothly over 33 ms ticks, then settles
     *    with identical dirty token (zero residual redraws once aligned!). */
    static uint8_t fake_cam2[0x1200];
    memset(fake_cam2, 0, sizeof(fake_cam2));
    *(uint32_t *)(fake_cam2 + Z8_MF_CAM_MF_MODE_OFF)   = 0u;
    *(uint32_t *)(fake_cam2 + Z8_MF_CAM_LENS_TYPE_OFF) = 2u;
    *(int32_t  *)(fake_cam2 + Z8_MF_CAM_PER_MM_OFF)    = 50000;
    mf_runtime_host_env.thresh = 8192;
    mf_runtime_host_reset_slots();
    mf_runtime_host_env.mf_mode = 1u; /* force clean reset */
    mf_runtime_host_env.now_ms = 15000u;
    (void)z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st);
    mf_runtime_host_env.mf_mode = 0u;

    struct { uintptr_t cam_ptr; uint32_t verdict; int32_t defocus; } a0 = { (uintptr_t)fake_cam2, 1u, 100 };
    uint32_t dout = Z8_MF_RAW_IN_FOCUS;
    mf_runtime_host_env.now_ms = 15100u;
    mf_confirm_pdaf_observe_c((uintptr_t)&a0, (uintptr_t)&dout, 1u);
    uint32_t t_infocus = z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st);
    assert(t_infocus != 0u);

    /* Fast escape (> 2.0x raw for 2 cycles @ 16 ms = 60 Hz) while polling every 5 ms:
     * must ingest BOTH 60 Hz PDAF cycles even between 33 ms display ticks! */
    a0.verdict = 2u; a0.defocus = 15 * 8192; dout = Z8_MF_RAW_POS;
    mf_runtime_host_env.now_ms = 15116u;
    mf_confirm_pdaf_observe_c((uintptr_t)&a0, (uintptr_t)&dout, 1u);
    (void)z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st); /* 5 ms ingest cycle 1 */
    mf_runtime_host_env.now_ms = 15132u;
    mf_confirm_pdaf_observe_c((uintptr_t)&a0, (uintptr_t)&dout, 1u);
    uint32_t t_open0 = z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st); /* cycle 2 exits IN_FOCUS! */
    assert(t_open0 != t_infocus);
    /* Subsequent 33 ms ticks ease toward 15x target and then stabilize with identical token */
    uint32_t t_prev = t_open0;
    int saw_step = 0;
    for (uint32_t k = 1u; k <= 14u; ++k) {
        mf_runtime_host_env.now_ms = 15132u + k * 35u;
        mf_confirm_pdaf_observe_c((uintptr_t)&a0, (uintptr_t)&dout, 1u);
        uint32_t tk = z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st);
        if (k <= 4u && tk != t_prev) saw_step = 1;
        t_prev = tk;
    }
    assert(saw_step == 1);
    /* Once settled, additional polls at same defocus produce ZERO dirty-hash changes */
    mf_runtime_host_env.now_ms = 15132u + 15u * 35u;
    mf_confirm_pdaf_observe_c((uintptr_t)&a0, (uintptr_t)&dout, 1u);
    uint32_t t_settle1 = z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st);
    mf_runtime_host_env.now_ms = 15132u + 16u * 35u;
    mf_confirm_pdaf_observe_c((uintptr_t)&a0, (uintptr_t)&dout, 1u);
    uint32_t t_settle2 = z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st);
    assert(t_settle1 == t_settle2);

    /* 5. Letterbox-aware raw landscape Pool 0 sampling (Video EVF 1280x720 on 1280x960 canvas,
     *    120 px top/bottom letterbox) + Portrait cam_pose == 0 transient safety:
     *    Put a sharp edge ONLY at y=40..120 (corresponding to Plane-3 y=160..240 after -120 lb_y),
     *    while keeping y=160..240 flat! Without letterbox subtraction, meter would read 0! */
    static uint8_t evf_vid_y[1280 * 720];
    memset(evf_vid_y, 80, sizeof(evf_vid_y));
    for (int y = 40; y < 120; ++y) {
        for (int x = 280; x < 360; ++x) {
            evf_vid_y[y * 1280 + x] = (x >= 320) ? 230u : 30u;
        }
    }
    *(int16_t *)(af_frame + 0x0C) = 1280;
    *(int16_t *)(af_frame + 0x0E) = 960;
    /* Plane-3 box centered at (320, 200) -> after -120 letterbox maps to (320, 80) in 1280x720! */
    put_p3_rec(recs + 0 * 16, 296, 176, 48, 2,  7u);
    put_p3_rec(recs + 1 * 16, 296, 176, 2,  48, 7u);
    put_p3_rec(recs + 2 * 16, 342, 176, 2,  48, 7u);
    put_p3_rec(recs + 3 * 16, 296, 222, 48, 2,  7u);
    mf_confirm_plane3_observe_c(2u, af_frame);

    mf_runtime_host_env.y_plane_ok = 1;
    mf_runtime_host_env.y_plane_still_valid = 1;
    mf_runtime_host_env.y_plane.seq = 99u;
    mf_runtime_host_env.y_plane.y_va = (uint64_t)(uintptr_t)evf_vid_y;
    mf_runtime_host_env.y_plane.width = 1280u;
    mf_runtime_host_env.y_plane.height = 720u;
    mf_runtime_host_env.y_plane.y_stride = 1280u;
    /* Even with Portrait viewport 960x1280 AND transient cam_pose == 0, raw landscape sampling
     * MUST hit the sharp edge at (320, 80) instead of flipping 180 deg! */
    mf_runtime_host_env.cam_pose = 0u;
    mf_runtime_host_env.now_ms = 17000u;
    uint32_t sharp_st_lb = 0u;
    (void)z8_mf_confirm_overlay_poll(960u, 1280u, &sharp_st_lb);
    assert(sharp_st_lb != 0u);
    assert(z8_mf_confirm_overlay_compose_sharp(960u, 1280u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    /* Verify live fill bar actually filled (white pixels in interior x=60..140, y=5..10 of bar) */
    FxSceneImage shdr;
    memcpy(&shdr, sbuf, sizeof(shdr));
    const uint8_t *spix = sbuf + shdr.pixels;
    int fill_white = 0;
    for (uint32_t x = 40u; x < 140u; ++x) {
        uint32_t o = (6u * shdr.width + x) * 4u;
        if (spix[o] == 255u && spix[o + 1u] == 255u && spix[o + 2u] == 255u && spix[o + 3u] == 255u) {
            ++fill_white;
        }
    }
    assert(fill_white >= 50);
    mf_runtime_host_env.y_plane_ok = 0;
}

int main(void)
{
    test_unified_sharpness_placement_and_clear_rails();
    test_canon_and_turn_hint_styles_and_ring_linkage();
    test_plane3_box_observer_and_runtime_lifecycle();
    test_plane3_thin_edges_and_wide_area();
    test_fast_move_coalesce_and_guide_sprite_cache();
    test_pdaf_sync_hook_f8_exclusivity_and_noncpu_rangefinder_swap();
    test_hud_peak_icon_and_green_peak_marker();
    test_portrait_plane3_tracking_and_subdegree_easing();
    printf("PASS: test_mf_hud_host\n");
    return 0;
}
