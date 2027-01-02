/* SPDX-License-Identifier: GPL-3.0-only */
/* The menu text handler and the two stock continuations belong to the core.
 * The handler name is part of the chain used by LUT Dial, SPAF and WAV. */
#include <stdint.h>

extern void live_old_menu_text(int32_t, int32_t, const uint16_t **, uint32_t *);
extern int v71r7_photo_menu_lookup_text(int32_t, uint32_t, const uint16_t **, uint32_t *);
extern int v71nf_ext_menu_lookup_text(int32_t, uint32_t, const uint16_t **, uint32_t *);

void live_ui_menu_text(int32_t language,int32_t id,const uint16_t **text,uint32_t *bytes) {
    if(id>=0x1F40&&id<=0x1F4A&&v71r7_photo_menu_lookup_text(language,(uint32_t)id,text,bytes))return;
    if(id>=0x1F50&&id<=0x1F83&&v71nf_ext_menu_lookup_text(language,(uint32_t)id,text,bytes))return;
    live_old_menu_text(language,id,text,bytes);
}

/* Card WAV queries the core so it also works without the capture engine. */
int z8_media_live_shutter_is_wanted(void) {
#ifdef Z8_NO_LIVE_PHOTO
    return 0;
#else
    extern int live_shutter_is_wanted(void);
    return live_shutter_is_wanted();
#endif
}

/* C-burst notifies Card WAV through core so both stay independent optional modules. */
void z8_media_cburst_sound_notify(uint32_t state) {
    extern void card_wav_cburst_notify(uint32_t state);
    card_wav_cburst_notify(state);
}
