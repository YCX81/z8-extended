/* SPDX-License-Identifier: GPL-3.0-only */
/* No photo processor is present. Preserve display pool and storage ownership
 * while Live Photo uses its direct path. A failed slot claim is always -1. */
#include "filmsim_runtime.h"

extern int v71r7_layer0_pool_suspend(void);
extern void v71r7_layer0_pool_resume(void);
extern void v71r7_layer0_lifecycle_stop(void);
extern void v71r7_photo_menu_on_card_change(void);

void filmsim_runtime_ui_poll(void) {}
void filmsim_runtime_on_stop(void) { v71r7_layer0_lifecycle_stop(); }
void filmsim_runtime_on_card_change(void) { v71r7_photo_menu_on_card_change(); }
void filmsim_play_pressed(void) {}
uint32_t filmsim_play_sequence(void) { return 0u; }
uint32_t filmsim_runtime_pool_suspend(void)
{
    return ((uint32_t)v71r7_layer0_pool_suspend() & 3u) << 4;
}
void filmsim_runtime_pool_resume(void) { v71r7_layer0_pool_resume(); }
void filmsim_runtime_release_idle_arenas(void) {}
void filmsim_runtime_playback_enter(void) { (void)v71r7_layer0_pool_suspend(); }
void filmsim_runtime_playback_mark(void) {}
void filmsim_runtime_playback_sync(void) {}
void filmsim_runtime_playback_exit(void) { v71r7_layer0_pool_resume(); }
int filmsim_runtime_async_is_busy(void) { return 0; }
int filmsim_hda_path_pending(const char *path) { (void)path; return 0; }
uint32_t filmsim_hda_storage_claim(void) { return 0u; }
int filmsim_still_slots_busy(void) { return 0; }
void filmsim_async_notify_dcf_closed(const char *path, uint64_t size, uint32_t epoch, uint32_t generation)
{
    (void)path; (void)size; (void)epoch; (void)generation;
}
int filmsim_runtime_live_mode(void) { return FILMSIM_LIVE_MODE_OFF; }
uint32_t filmsim_runtime_live_is_busy(void) { return 0u; }
int filmsim_runtime_live_begin_submit_nv12(unsigned w, unsigned h, uint8_t **y, uint8_t **uv,
                                           unsigned *y_stride, unsigned *uv_stride)
{
    (void)w; (void)h; (void)y; (void)uv; (void)y_stride; (void)uv_stride;
    return -1;
}
void filmsim_runtime_live_commit_submit_nv12(int slot, unsigned w, unsigned h, uint64_t t, int commit)
{
    (void)slot; (void)w; (void)h; (void)t; (void)commit;
}
int filmsim_runtime_live_acquire_nv12(const uint8_t **y, const uint8_t **uv, unsigned *w,
                                       unsigned *h, uint64_t *generation, const int8_t **grain)
{
    (void)y; (void)uv; (void)w; (void)h; (void)generation; (void)grain;
    return 0;
}
const int8_t *filmsim_runtime_live_acquire_grain_tile(void) { return 0; }
void filmsim_runtime_live_release(void) {}
int filmsim_runtime_service_call(uint32_t op, const void *req, uint32_t size, void *out, uint32_t *bytes)
{
    (void)op; (void)req; (void)size; (void)out;
    if (bytes) *bytes = 0;
    return -3;
}
