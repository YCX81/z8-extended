/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Pure-C binary ABI contract shared between z8-extended Stage 1 firmware
 * (ext_menu_ui.c, z8_face_lvgl_bridge.c) and external Z8UI (port/z8ui_entry.h).
 *
 * Zero LVGL or ROM header dependencies so every caller includes this single
 * definition instead of hand-copying structs and padding arrays.
 */
#ifndef Z8UI_ENTRY_ABI_H
#define Z8UI_ENTRY_ABI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define Z8UI_ENTRY_ABI_MAGIC   UINT32_C(0x4955385A) /* "Z8UI" in little-endian */
#define Z8UI_ENTRY_ABI_VERSION 2u

#define Z8UI_ABI_PAGE_MAX_ROWS  32u
#define Z8UI_ABI_LABEL_MAX      96u
#define Z8UI_ABI_VALUE_MAX      96u
#define Z8UI_ABI_HELP_MAX       256u

typedef struct {
    uint32_t epoch;
    uint16_t target, width, height;
    int16_t  vx, vy, vw, vh;
} Z8UiAbiOutput;

typedef struct {
    bool (*get_glyph_dsc)(void *user_data, uint32_t unicode,
                          uint16_t *adv_w, uint16_t *box_w, uint16_t *box_h,
                          int16_t *ofs_x, int16_t *ofs_y);
    bool (*rasterize_a8)(void *user_data, uint32_t unicode,
                         uint8_t *dst, uint32_t stride,
                         uint16_t box_w, uint16_t box_h);
    void *user_data;
} Z8UiAbiFontProvider;

typedef struct {
    uint16_t id;
    uint8_t  kind;
    uint8_t  state;
    uint8_t  checked;
    uint8_t  tile;
    char     code[4];
    char     label[Z8UI_ABI_LABEL_MAX];
    char     value[Z8UI_ABI_VALUE_MAX];
    char     help[Z8UI_ABI_HELP_MAX];
} Z8UiAbiPageRow;

typedef struct {
    uint16_t       page_id;
    uint8_t        count;
    uint8_t        mode;
    uint8_t        has_back;
    uint8_t        title_tile;
    char           hint[Z8UI_ABI_HELP_MAX];
    char           title[Z8UI_ABI_LABEL_MAX];
    char           help_close_hint[32];
    Z8UiAbiPageRow rows[Z8UI_ABI_PAGE_MAX_ROWS];
} Z8UiAbiPageModel;

enum { Z8UI_ABI_PAGE_LIST = 0u, Z8UI_ABI_PAGE_NUMBER = 1u };

typedef struct {
    uint32_t kind;
    int16_t  x;
    int16_t  y;
    int16_t  steps;
} Z8UiAbiPageInput;

enum {
    Z8UI_ABI_IN_NONE = 0u,
    Z8UI_ABI_IN_UP   = 1u,
    Z8UI_ABI_IN_DOWN = 2u,
    Z8UI_ABI_IN_OK   = 5u,
    Z8UI_ABI_IN_BACK = 6u,
    Z8UI_ABI_IN_HELP = 7u
};

typedef struct {
    int  (*build_model)(void *user_data, Z8UiAbiPageModel *out_model);
    void *user_data;
} Z8UiAbiPageProvider;

/*
 * Single source of truth for the Z8UI read-only entry table layout (328 bytes).
 * Z8UI/port/z8ui_entry.h instantiates z8ui_entry_table_t with strong C types;
 * Stage 1 firmware instantiates Z8UiEntryTableAbi with pure-C ABI types.
 * Both structs are guaranteed identical in field order and byte offsets.
 */
#define Z8UI_ENTRY_TABLE_FIELDS(                                                           RES_T, HOST_T, ZP_OUT_T, ZP_BACK_T, ZP_NAT_T, ZP_SESS_T, ZP_PLUG_T, ZP_VIEW_T,        SNAP_T, CTRL_T, UI_T, BCTX_T, FONT_PROV_T, PAGE_PROV_T, PAGE_IN_T, FACE_MOD_T,        VG_OPS_T, HOST_INPUT_FIELD, INPUT_FROM_ZP_FIELD)                                       uint32_t magic;                                                                        uint32_t version;                                                                      uint32_t struct_size;                                                                  uint32_t host_bytes;                                                                   uint32_t context_bytes;                                                                uint32_t backend_bytes;                                                                uint32_t controller_bytes;                                                             uint32_t zp_native_bytes;                                                              uint32_t zp_session_bytes;                                                             uint32_t reserved0;                                                                    const ZP_BACK_T *zp_backend;                                                           int (*view_is_config)(uint32_t view_id);                                               RES_T (*host_open)(HOST_T *host,                                                                          void *page,                                                                            const ZP_OUT_T *output,                                                                uint32_t initial_view,                                                                 uint32_t lang,                                                                         void (*read_snapshot)(void *user_data, SNAP_T *out),                                   void *user_data);                                                   RES_T (*host_sync)(HOST_T *host);                                                      RES_T (*host_sync_state)(HOST_T *host,                                                                          uint32_t view_id,                                                                      uint32_t lang,                                                                         uint32_t focus_row);                                          HOST_INPUT_FIELD;                                                                      RES_T (*host_input_page)(HOST_T *host, const PAGE_IN_T *in);                           RES_T (*host_close)(HOST_T *host);                                                     int (*ctrl_init)(CTRL_T *ctrl,                                                                          UI_T *ui,                                                                              uint32_t initial_page,                                                                 uint32_t lang,                                                                         void (*read_snapshot)(void *user_data, SNAP_T *out),                                   void *user_data);                                                     int (*ctrl_sync)(CTRL_T *ctrl);                                                        int (*ctrl_input)(CTRL_T *ctrl, const PAGE_IN_T *in);                                  void (*ctrl_deinit)(CTRL_T *ctrl);                                                     INPUT_FROM_ZP_FIELD;                                                                   void (*request_repaint)(BCTX_T *bctx, ZP_NAT_T *native);                               int (*zp_open)(ZP_SESS_T *s, const ZP_PLUG_T *plugin, const ZP_VIEW_T *view);         void (*zp_close)(ZP_SESS_T *s);                                                        RES_T (*zp_native_retarget)(ZP_NAT_T *n, ZP_SESS_T *s,                                                             const ZP_VIEW_T *old, const ZP_OUT_T *next);               RES_T (*zp_native_set_backend)(ZP_NAT_T *n, const ZP_BACK_T *b, void *ctx);            RES_T (*zp_native_present)(ZP_NAT_T *n, void *page, ZP_SESS_T *s,                                                 const ZP_VIEW_T *view, uint32_t now_ms);                    RES_T (*zp_native_release)(ZP_NAT_T *n);                                               void (*zp_native_request)(ZP_NAT_T *n);                                                uint32_t (*zp_native_wait)(const ZP_NAT_T *n, uint32_t now, uint32_t stock);           /* Appended after offset 208 (preserves all existing ABI offsets 0..208). */           RES_T (*host_set_fonts)(HOST_T *host,                                                                          const FONT_PROV_T *title_prov,                                                         int32_t title_lh, int32_t title_bl,                                                    const FONT_PROV_T *body_prov,                                                          int32_t body_lh, int32_t body_bl,                                                      const FONT_PROV_T *small_prov,                                                         int32_t small_lh, int32_t small_bl);                           RES_T (*host_set_provider)(HOST_T *host, const PAGE_PROV_T *provider);                 uint32_t (*host_get_focus)(const HOST_T *host);                                        int (*host_is_modal_open)(const HOST_T *host);                                         RES_T (*host_set_alert)(HOST_T *host,                                                                          const char *title_utf8,                                                                const char *body_utf8);                                        RES_T (*host_view_input)(HOST_T *host, const PAGE_IN_T *in);                           size_t (*utf16_to_utf8)(char *dst, size_t dst_cap, const uint16_t *src);               FACE_MOD_T *(*host_face_model_buf)(HOST_T *host);                                      RES_T (*host_paint_face_overlay)(HOST_T *host,                                                                          const VG_OPS_T *vg,                                                                    int32_t vp_x, int32_t vp_y,                                                            int32_t vp_w, int32_t vp_h,                                                            int32_t surf_h,                                                                        uint8_t clear_transp);                                RES_T (*host_release_face_overlay)(HOST_T *host, const VG_OPS_T *vg);                  int (*host_prepare_face_overlay)(HOST_T *host,                                                                          uint32_t status, uint32_t vw, uint32_t vh,                                             uint16_t rot_deg, uint8_t *out_clear_transp);         void (*host_set_defer_open)(HOST_T *host, uint8_t defer, uint32_t initial_focus);      int (*host_is_defer_pending)(const HOST_T *host); \
    RES_T (*host_set_menu_fonts)(HOST_T *host, const FONT_PROV_T *provs, \
                                 const int32_t *line_heights, const int32_t *base_lines)

typedef struct {
    Z8UI_ENTRY_TABLE_FIELDS(
        uint32_t, void, Z8UiAbiOutput, void, void, void, void, void,
        void, void, void, void, Z8UiAbiFontProvider, Z8UiAbiPageProvider,
        Z8UiAbiPageInput, void, void,
        void *host_input, void *input_from_zp);
} Z8UiEntryTableAbi;

_Static_assert(offsetof(Z8UiEntryTableAbi, view_is_config) == 48u, "Z8UI ABI view_is_config");
_Static_assert(offsetof(Z8UiEntryTableAbi, host_open) == 56u, "Z8UI ABI host_open");
_Static_assert(offsetof(Z8UiEntryTableAbi, host_close) == 96u, "Z8UI ABI host_close");
_Static_assert(offsetof(Z8UiEntryTableAbi, zp_native_wait) == 208u, "Z8UI ABI zp_native_wait");
_Static_assert(offsetof(Z8UiEntryTableAbi, host_set_fonts) == 216u, "Z8UI ABI host_set_fonts");
_Static_assert(offsetof(Z8UiEntryTableAbi, host_paint_face_overlay) == 280u, "Z8UI ABI paint_face");
_Static_assert(offsetof(Z8UiEntryTableAbi, host_is_defer_pending) == 312u, "Z8UI ABI defer_pending");
_Static_assert(offsetof(Z8UiEntryTableAbi, host_set_menu_fonts) == 320u, "Z8UI ABI menu_fonts");
_Static_assert(sizeof(Z8UiEntryTableAbi) == 328u, "Z8UI ABI entry table size");

#endif /* Z8UI_ENTRY_ABI_H */
