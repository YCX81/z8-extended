/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

extern void live_ui_menu_text(int32_t, int32_t, const uint16_t **, uint32_t *);
extern int z8_media_live_shutter_is_wanted(void);
extern void z8_media_cburst_sound_notify(uint32_t state);

static int stock, extension;
static int cburst_calls;
static uint32_t cburst_last_state;
void card_wav_cburst_notify(uint32_t state) {
    ++cburst_calls;
    cburst_last_state = state;
}
#ifndef Z8_NO_LIVE_PHOTO
static int want;
int live_shutter_is_wanted(void) { return want; }
#endif

void live_old_menu_text(int32_t lang, int32_t id, const uint16_t **text, uint32_t *bytes) {
    ++stock;
}
int v71r7_photo_menu_lookup_text(int32_t lang, uint32_t id, const uint16_t **text, uint32_t *bytes) {
    return 0;
}
int v71nf_ext_menu_lookup_text(int32_t lang, uint32_t id, const uint16_t **text, uint32_t *bytes) {
    ++extension;
    return id >= 0x1F70u;
}

int main(void) {
    const uint16_t *text = NULL;
    uint32_t bytes = 0;
    for (int id = 0x1F70; id <= 0x1F83; ++id)
        live_ui_menu_text(0, id, &text, &bytes);
    assert(extension == 20 && stock == 0);
    live_ui_menu_text(0, 0x1F84, &text, &bytes);
    assert(extension == 20 && stock == 1);
    live_ui_menu_text(0, 0x1F6F, &text, &bytes);
    assert(extension == 21 && stock == 2);
    assert(!z8_media_live_shutter_is_wanted());
#ifndef Z8_NO_LIVE_PHOTO
    want = 1;
    assert(z8_media_live_shutter_is_wanted());
#endif
    z8_media_cburst_sound_notify(1u);
    assert(cburst_calls == 1 && cburst_last_state == 1u);
    z8_media_cburst_sound_notify(0u);
    assert(cburst_calls == 2 && cburst_last_state == 0u);
    puts("Bird f2 text range, stock fallback, shutter query and cburst notify OK");
    return 0;
}
