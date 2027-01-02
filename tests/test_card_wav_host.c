/* SPDX-License-Identifier: GPL-3.0-only
 * Host ASan+UBSan tests for modules/card-wav:
 *  - adapter.c: single-shot, Cxx continuous burst (types A-E kinds 6/13/17/21/25
 *    and C15 kind 0), deterministic sequence-end tail release (m2_seq_end), and
 *    Live Photo custom WAV integration (z8_media_live_shutter_is_wanted,
 *    card_wav_live_buffer_hook, m2_live_done_check).
 *  - picker.c: relocated string ID range 0x0FAE..0x0FC2 and chaining of
 *    out-of-range IDs (including NFP 0x0C54 and SPAF 0x0FAD) to card_wav_text_next.
 *  - mark2_import.c & profile.c: RIFF/WAVE validation and M2SND profile codec.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "z8_features.h"
#include "mark2_import.h"
#include "profile.h"

/* Host stubs required by adapter.c (under CARD_WAV_HOST_TEST) and picker.c */
static uint32_t g_system_state = Z8_SYSTEM_READY;
uint32_t z8_system_state(void) { return g_system_state; }

static uint8_t g_native_u8_7009;
static uint32_t g_native_u32_7010;
static uint32_t g_native_u32_feb74;
static int g_live_wanted;
static int g_tail_calls;
static int g_notice_forwards;
static uint32_t g_last_forward_code;
static int g_text_next_calls;
static uint32_t g_last_next_id;

uint8_t card_wav_test_native_u8(uint64_t addr) {
    if (addr == 0xa03bc7009ULL) return g_native_u8_7009;
    return 0;
}

uint32_t card_wav_test_native_u32(uint64_t addr) {
    if (addr == 0xa03bc7010ULL) return g_native_u32_7010;
    if (addr == 0xa038feb74ULL) return g_native_u32_feb74;
    return 0;
}

void card_wav_test_cxx_tail_call(const void *req) {
    assert(req != NULL);
    g_tail_calls++;
}

void card_wav_test_notice_forward(uint32_t code, const void *data) {
    (void)data;
    g_notice_forwards++;
    g_last_forward_code = code;
}

int z8_media_live_shutter_is_wanted(void) {
    return g_live_wanted;
}

void card_wav_text_next(uint32_t language, uint32_t id, const uint16_t **text, uint32_t *bytes) {
    (void)language;
    g_text_next_calls++;
    g_last_next_id = id;
    if (text) *text = NULL;
    if (bytes) *bytes = 0;
}

/* Mock callback_slots[64] for adapter.c */
typedef void (*notice_fn)(uint32_t, const void *);
#define SLOT_FN(n) static void slot_fn_##n(uint32_t c, const void *d) { (void)c; (void)d; }
SLOT_FN(0)  SLOT_FN(1)  SLOT_FN(2)  SLOT_FN(3)  SLOT_FN(4)  SLOT_FN(5)  SLOT_FN(6)  SLOT_FN(7)
SLOT_FN(8)  SLOT_FN(9)  SLOT_FN(10) SLOT_FN(11) SLOT_FN(12) SLOT_FN(13) SLOT_FN(14) SLOT_FN(15)
SLOT_FN(16) SLOT_FN(17) SLOT_FN(18) SLOT_FN(19) SLOT_FN(20) SLOT_FN(21) SLOT_FN(22) SLOT_FN(23)
SLOT_FN(24) SLOT_FN(25) SLOT_FN(26) SLOT_FN(27) SLOT_FN(28) SLOT_FN(29) SLOT_FN(30) SLOT_FN(31)
SLOT_FN(32) SLOT_FN(33) SLOT_FN(34) SLOT_FN(35) SLOT_FN(36) SLOT_FN(37) SLOT_FN(38) SLOT_FN(39)
SLOT_FN(40) SLOT_FN(41) SLOT_FN(42) SLOT_FN(43) SLOT_FN(44) SLOT_FN(45) SLOT_FN(46) SLOT_FN(47)
SLOT_FN(48) SLOT_FN(49) SLOT_FN(50) SLOT_FN(51) SLOT_FN(52) SLOT_FN(53) SLOT_FN(54) SLOT_FN(55)
SLOT_FN(56) SLOT_FN(57) SLOT_FN(58) SLOT_FN(59) SLOT_FN(60) SLOT_FN(61) SLOT_FN(62) SLOT_FN(63)
const notice_fn callback_slots[64] = {
    slot_fn_0,  slot_fn_1,  slot_fn_2,  slot_fn_3,  slot_fn_4,  slot_fn_5,  slot_fn_6,  slot_fn_7,
    slot_fn_8,  slot_fn_9,  slot_fn_10, slot_fn_11, slot_fn_12, slot_fn_13, slot_fn_14, slot_fn_15,
    slot_fn_16, slot_fn_17, slot_fn_18, slot_fn_19, slot_fn_20, slot_fn_21, slot_fn_22, slot_fn_23,
    slot_fn_24, slot_fn_25, slot_fn_26, slot_fn_27, slot_fn_28, slot_fn_29, slot_fn_30, slot_fn_31,
    slot_fn_32, slot_fn_33, slot_fn_34, slot_fn_35, slot_fn_36, slot_fn_37, slot_fn_38, slot_fn_39,
    slot_fn_40, slot_fn_41, slot_fn_42, slot_fn_43, slot_fn_44, slot_fn_45, slot_fn_46, slot_fn_47,
    slot_fn_48, slot_fn_49, slot_fn_50, slot_fn_51, slot_fn_52, slot_fn_53, slot_fn_54, slot_fn_55,
    slot_fn_56, slot_fn_57, slot_fn_58, slot_fn_59, slot_fn_60, slot_fn_61, slot_fn_62, slot_fn_63,
};

/* Declarations from adapter.c and picker.c */
extern int m2_bind_file(uint8_t *pcm, uint32_t bytes, uint32_t generation);
extern int m2_native_selection(void);
extern uint32_t m2_custom_selected(void);
extern uint32_t m2_api(uint64_t *args);
extern void m2_pcm(uint64_t *args);
extern uint32_t m2_flags(uint32_t flags);
extern uint32_t m2_terminal(uintptr_t caller);
extern uint32_t m2_fast_timer(uintptr_t timer);
extern void m2_notice_slot(uint32_t slot, uint32_t code, const void *data);
extern void m2_notice_retired(void);
extern void m2_composite(void);
extern void m2_seq_end(void);
extern void m2_live_done_check(uint32_t code, const void *data);
extern uint32_t card_wav_live_buffer_hook(void *p);
extern void card_wav_cburst_notify(uint32_t state);
extern void card_wav_test_get_state(uint32_t *route, uint32_t *active, uint32_t *errors, uint32_t *cxx_enabled, uint32_t *cburst_full);
extern void m2_restore_for_audio(void);
extern void card_wav_text(uint32_t language, uint32_t id, const uint16_t **text, uint32_t *bytes);

/* Stubs only referenced by unreachable picker.c import paths during text tests */
int m2_native_import(const char *p, uint8_t *d, uint32_t c, struct m2_pcm_info *i) {
    (void)p; (void)d; (void)c; (void)i; return M2_OPEN;
}
int m2_native_import_buffered(const char *p, uint8_t *d, uint32_t c, struct m2_pcm_info *i, uint8_t *io, uint32_t n) {
    (void)p; (void)d; (void)c; (void)i; (void)io; (void)n; return M2_OPEN;
}
int m2_native_profile_read(const char *p, uint8_t *b) { (void)p; (void)b; return 1; }
int m2_native_profile_write(const char *p, const uint8_t *b) { (void)p; (void)b; return 1; }

static uint8_t g_pcm_buf[280128];

static void complete_slot(uint32_t slot, uint32_t kind) {
    uint32_t msg[2] = { kind, 0u };
    m2_notice_slot(slot, 0x4102004u, msg);
    m2_notice_slot(slot, 0x4102005u, msg);
    m2_notice_retired();
}

static void test_single_shot_and_live_photo(void) {
    g_live_wanted = 0;
    g_native_u8_7009 = 0;
    g_native_u32_7010 = 0;
    g_native_u32_feb74 = 0;
    g_notice_forwards = 0;

    assert(m2_bind_file(g_pcm_buf, 280128u, 1u) == 0);
    assert(m2_custom_selected() == 1u);

    /* 1. Normal single shot (> 65535 frames => 2 segments, callback slot installed) */
    uint64_t args[11] = {0};
    args[0] = 1u;
    args[1] = 1u;
    args[3] = 0x40f9d194u;
    args[8] = 0x40e31308u;
    assert(m2_api(args) == 0u);
    assert(args[1] == 2u);
    assert(args[3] == (uintptr_t)callback_slots[0]);

    uint64_t pcm_args[4] = { 0x1111u, 4800u, 1u, 0u };
    m2_pcm(pcm_args);
    assert(pcm_args[0] == (uintptr_t)g_pcm_buf);
    assert(pcm_args[2] == 2u);
    assert(pcm_args[1] == 280128u / 2u);

    complete_slot(0u, 1u);
    assert(g_notice_forwards == 2);
    assert(g_last_forward_code == 0x4102005u);

    /* 2. Live Photo active: keep stock callback 0x40f9d194, 1 segment, cap 262140 B */
    g_live_wanted = 1;
    memset(args, 0, sizeof args);
    args[0] = 1u;
    args[1] = 1u;
    args[3] = 0x40f9d194u;
    args[8] = 0x40e31308u;
    assert(m2_api(args) == 0u);
    assert(args[1] == 1u);
    assert(args[3] == 0x40f9d194u);

    /* live_shutter_buffer calls card_wav_live_buffer_hook(desc) */
    struct { uint64_t pcm_ptr; uint32_t bytes; uint32_t pad; } desc = { 0x11112222u, 4096u, 0u };
    assert(card_wav_live_buffer_hook(&desc) == 1u);
    assert(desc.pcm_ptr == (uintptr_t)g_pcm_buf);
    assert(desc.bytes == 262140u);

    /* Stock DONE hook retires Live Photo ticket and restores full 280128 B */
    uint32_t live_msg[2] = { 1u, 0u };
    m2_live_done_check(0x4102004u, live_msg);
    m2_live_done_check(0x4102005u, live_msg);
    /* Next buffer hook call must not touch descriptor once retired */
    desc.pcm_ptr = 0x33334444u;
    desc.bytes = 1234u;
    assert(card_wav_live_buffer_hook(&desc) == 0u);
    assert(desc.pcm_ptr == 0x33334444u && desc.bytes == 1234u);

    /* 3. Subsequent normal shot sees restored 280128 B (2 segments) */
    g_live_wanted = 0;
    memset(args, 0, sizeof args);
    args[0] = 1u;
    args[1] = 1u;
    args[3] = 0x40f9d194u;
    args[8] = 0x40e31308u;
    assert(m2_api(args) == 0u);
    assert(args[1] == 2u);
    assert(args[3] != 0x40f9d194u);
    complete_slot(2u, 1u);
}

static void test_continuous_burst_types_a_to_e_and_seq_end(void) {
    const uint32_t repeat_kinds[5] = { 6u, 13u, 17u, 21u, 25u };
    g_live_wanted = 0;

    /* Non-repeat kind must NOT take over loop burst */
    m2_composite();
    {
        uint64_t args[11] = {0};
        args[0] = 7u;
        args[1] = 0u;
        args[3] = 0x40f9d194u;
        args[8] = 0x40e314a8u;
        assert(m2_api(args) == 0u);
        assert(args[3] == 0x40f9d194u);
    }

    /* All 5 shutter-sound types A..E (kinds 6, 13, 17, 21, 25) must bootstrap and release tail on m2_seq_end */
    for (unsigned idx = 0; idx < 5; idx++) {
        uint32_t kind = repeat_kinds[idx];
        int tail_before = g_tail_calls;
        m2_composite();

        uint64_t args[11] = {0};
        args[0] = kind;
        args[1] = 0u;
        args[2] = 0u;
        args[3] = 0x40f9d194u;
        args[8] = 0x40e314a8u;
        assert(m2_api(args) == 0u);
        assert(args[3] != 0x40f9d194u);

        /* Locate assigned slot */
        uint32_t slot = 0;
        while (slot < 64u && (uintptr_t)callback_slots[slot] != args[3]) slot++;
        assert(slot < 64u);

        /* Deterministic sequence teardown at 0x40F9D06C releases tail */
        m2_seq_end();
        g_native_u8_7009 = 0;
        g_native_u32_7010 = 0;
        complete_slot(slot, kind);
        assert(g_tail_calls == tail_before + 1);

        /* Tail request arrives on 0x40e314a8 with kind=0, args[1]=0 */
        memset(args, 0, sizeof args);
        args[0] = 0u;
        args[1] = 0u;
        args[3] = 0x40f9d194u;
        args[8] = 0x40e314a8u;
        assert(m2_api(args) == 0u);
        assert(args[3] != 0x40f9d194u);
        uint32_t tail_slot = 0;
        while (tail_slot < 64u && (uintptr_t)callback_slots[tail_slot] != args[3]) tail_slot++;
        assert(tail_slot < 64u);
        complete_slot(tail_slot, 0u);
    }

    /* C15 budgeted loop (caller 0x40e31514, kind 0, budget > 0) */
    m2_composite();
    {
        uint64_t args[11] = {0};
        args[0] = 0u;
        args[1] = 0u;
        args[2] = 16u;
        args[3] = 0x40f9d194u;
        args[8] = 0x40e31514u;
        assert(m2_api(args) == 0u);
        assert(args[3] != 0x40f9d194u);
        /* 280128 B >= 9600 B => 50 ms prefix, budget unchanged at 16 */
        assert(args[2] == 16u);
        uint32_t slot = 0;
        while (slot < 64u && (uintptr_t)callback_slots[slot] != args[3]) slot++;
        assert(slot < 64u);
        m2_seq_end();
        complete_slot(slot, 0u);
        /* Drain the C15 tail request so adapter state returns to idle */
        memset(args, 0, sizeof args);
        args[0] = 0u;
        args[1] = 0u;
        args[3] = 0x40f9d194u;
        args[8] = 0x40e314a8u;
        assert(m2_api(args) == 0u);
        uint32_t tail_slot = 0;
        while (tail_slot < 64u && (uintptr_t)callback_slots[tail_slot] != args[3]) tail_slot++;
        assert(tail_slot < 64u);
        complete_slot(tail_slot, 0u);
    }
}

static void test_picker_relocated_string_ids(void) {
    const uint16_t *out = NULL;
    uint32_t bytes = 0;
    g_text_next_calls = 0;

    /* 0x0FAE -> "Load WAV from card" */
    card_wav_text(0u, 0x0FAEu, &out, &bytes);
    assert(g_text_next_calls == 0);
    assert(out != NULL && bytes == 18u * 2u);
    assert(out[0] == 'L' && out[5] == 'W' && out[17] == 'd');

    /* Old ID 0x0C54 (now NFP range) and 0x0FAD (SPAF) must chain to card_wav_text_next */
    card_wav_text(0u, 0x0C54u, &out, &bytes);
    assert(g_text_next_calls == 1 && g_last_next_id == 0x0C54u);
    card_wav_text(0u, 0x0FADu, &out, &bytes);
    assert(g_text_next_calls == 2 && g_last_next_id == 0x0FADu);
    card_wav_text(0u, 0x0FC3u, &out, &bytes);
    assert(g_text_next_calls == 3 && g_last_next_id == 0x0FC3u);
}

struct mem_file { const uint8_t *data; uint32_t size; uint32_t pos; };
static int mem_open(void *ctx, const char *p, int *owned) { (void)ctx; (void)p; *owned = 1; return 0; }
static int mem_size(void *ctx, uint64_t *bytes) { *bytes = ((struct mem_file *)ctx)->size; return 0; }
static int mem_read(void *ctx, uint8_t *dst, uint32_t req, uint32_t *actual) {
    struct mem_file *f = ctx;
    uint32_t rem = f->size - f->pos;
    uint32_t n = req < rem ? req : rem;
    memcpy(dst, f->data + f->pos, n);
    f->pos += n;
    *actual = n;
    return 0;
}
static int mem_close(void *ctx) { (void)ctx; return 0; }

static void test_wav_import_and_profile(void) {
    uint8_t wav[44 + 192];
    memset(wav, 0, sizeof wav);
    memcpy(wav + 0, "RIFF", 4);
    uint32_t riff_sz = (uint32_t)(sizeof wav - 8u);
    memcpy(wav + 4, &riff_sz, 4);
    memcpy(wav + 8, "WAVE", 4);
    memcpy(wav + 12, "fmt ", 4);
    uint32_t fmt_sz = 16u;
    memcpy(wav + 16, &fmt_sz, 4);
    uint16_t pcm_tag = 1u, chans = 2u, align = 4u, bits = 16u;
    uint32_t rate = 48000u, byte_rate = 192000u;
    memcpy(wav + 20, &pcm_tag, 2);
    memcpy(wav + 22, &chans, 2);
    memcpy(wav + 24, &rate, 4);
    memcpy(wav + 28, &byte_rate, 4);
    memcpy(wav + 32, &align, 2);
    memcpy(wav + 34, &bits, 2);
    memcpy(wav + 36, "data", 4);
    uint32_t data_sz = 192u;
    memcpy(wav + 40, &data_sz, 4);

    struct mem_file mf = { wav, (uint32_t)sizeof wav, 0u };
    const struct m2_file_ops ops = { mem_open, mem_size, mem_read, mem_close, NULL };
    uint8_t dst[256];
    struct m2_pcm_info info;
    assert(m2_import(&ops, &mf, "A:\\CUSTOM_SOUND\\TEST.WAV", dst, sizeof dst, &info) == M2_OK);
    assert(info.play_bytes == 192u);

    uint8_t prof_buf[M2_PROFILE_BYTES];
    assert(m2_profile_encode(prof_buf, 7u, 1u, "A:\\CUSTOM_SOUND\\TEST.WAV") == 0);
    struct m2_profile dec;
    assert(m2_profile_decode(prof_buf, sizeof prof_buf, &dec) == 0);
    assert(dec.sequence == 7u && dec.enabled == 1u);
    assert(strcmp(dec.path, "A:\\CUSTOM_SOUND\\TEST.WAV") == 0);
    prof_buf[20] ^= 1u;
    assert(m2_profile_decode(prof_buf, sizeof prof_buf, &dec) != 0);
}

static void test_safe_bypass_gates_runtime(void) {
    static uint8_t pcm_buf[19200];
    memset(pcm_buf, 0x33, sizeof pcm_buf);
    g_system_state = Z8_SYSTEM_READY;
    assert(m2_bind_file(pcm_buf, (uint32_t)sizeof pcm_buf, 0u) == 0);
    assert(m2_custom_selected() == 1u);

    /* Both Z8_SYSTEM_STARTING and Z8_SYSTEM_STOCK (no card / no FWEXT / SAFE.FLAG) must bypass. */
    const uint32_t bypass_states[2] = { Z8_SYSTEM_STARTING, Z8_SYSTEM_STOCK };
    for (unsigned s = 0; s < 2u; s++) {
        g_system_state = bypass_states[s];
        assert(m2_custom_selected() == 0u);

        /* Single-shot audio entry must pass through to stock without substituting callback */
        uint64_t args[11] = {0};
        args[0] = 1u;
        args[1] = 1u;
        args[3] = 0x40f9d194u;
        args[8] = 0x40e31308u;
        assert(m2_api(args) == 0u);
        assert(args[3] == 0x40f9d194u);

        /* Burst entry must also leave stock path untouched */
        m2_composite();
        memset(args, 0, sizeof args);
        args[0] = 6u;
        args[1] = 0u;
        args[3] = 0x40f9d194u;
        args[8] = 0x40e314a8u;
        assert(m2_api(args) == 0u);
        assert(args[3] == 0x40f9d194u);

        /* Live buffer hook, cburst notify, seq_end, flags, terminal, fast_timer must bypass */
        struct { uintptr_t ptr; uint32_t len; uint32_t pad; } desc = { 0x1234u, 9600u, 0u };
        assert(card_wav_live_buffer_hook(&desc) == 0u);
        assert(desc.ptr == 0x1234u && desc.len == 9600u);
        card_wav_cburst_notify(1u);
        m2_seq_end();
        uint32_t cbf = 99u;
        card_wav_test_get_state(NULL, NULL, NULL, NULL, &cbf);
        assert(cbf == 0u);
        assert(m2_flags(4u) == 0u);
        assert(m2_terminal(0u) == 0u);
        assert(m2_fast_timer(0xa03bc6fc0ULL) == 0u);

        /* Audio auto-restore must return immediately without touching ROM/card I/O */
        m2_restore_for_audio();
    }

    /* Leaving Safe Bypass restores custom WAV selection cleanly */
    g_system_state = Z8_SYSTEM_READY;
    assert(m2_custom_selected() == 1u);
}

static uint32_t find_slot(uintptr_t cb) {
    for (uint32_t slot = 0; slot < 64u; slot++) {
        if ((uintptr_t)callback_slots[slot] == cb) return slot;
    }
    assert(0 && "callback slot not found");
    return 0u;
}

static void test_cburst_full_buffer_short_pulse_and_reburst(void) {
    g_system_state = Z8_SYSTEM_READY;
    g_live_wanted = 0;
    g_native_u8_7009 = 0;
    g_native_u32_7010 = 0;
    g_native_u32_feb74 = 0;

    assert(m2_bind_file(g_pcm_buf, 280128u, 2u) == 0);
    uint32_t route = 0, active = 0, errors0 = 0, errors = 0, cxx_en = 0, cbf = 0;
    card_wav_test_get_state(&route, &active, &errors0, &cxx_en, &cbf);
    assert(cbf == 0u);

    /* 1. C30/C60/C120 burst enters full buffer: notify(1), stop without m2_seq_end */
    int tail_before = g_tail_calls;
    m2_composite();
    uint64_t args[11] = {0};
    args[0] = 6u;
    args[1] = 0u;
    args[3] = 0x40f9d194u;
    args[8] = 0x40e314a8u;
    assert(m2_api(args) == 0u);
    uint32_t boot_slot = find_slot((uintptr_t)args[3]);

    card_wav_cburst_notify(1u);
    complete_slot(boot_slot, 6u);
    card_wav_test_get_state(&route, &active, &errors, &cxx_en, &cbf);
    assert(g_tail_calls == tail_before);
    assert(errors == errors0);
    assert(route == 0u && active == 0u && cxx_en == 0u && cbf == 1u);

    /* 2. Three full-buffer single-shot pulses play 40 ms (7680 B, 1 segment), not 280128 B */
    for (int i = 0; i < 3; i++) {
        /* Even if live-photo query returns 1, full-buffer pulse must stay on short pulse path */
        g_live_wanted = (i == 1) ? 1 : 0;
        memset(args, 0, sizeof args);
        args[0] = 1u;
        args[1] = 1u;
        args[3] = 0x40f9d194u;
        args[8] = 0x40e31308u;
        assert(m2_api(args) == 0u);
        assert(args[1] == 1u);
        uint32_t pslot = find_slot((uintptr_t)args[3]);

        uint64_t pcm_args[4] = { 0x1111u, 4800u, 1u, 0u };
        m2_pcm(pcm_args);
        assert(pcm_args[0] == (uintptr_t)g_pcm_buf);
        assert(pcm_args[2] == 1u);
        assert(pcm_args[1] == 7680u);

        complete_slot(pslot, 1u);
        card_wav_test_get_state(&route, &active, &errors, &cxx_en, &cbf);
        assert(route == 0u && active == 0u && errors == errors0);
    }
    g_live_wanted = 0;

    /* 3. Race: release clears cburst_full between m2_api() and m2_pcm(); armed==5 still yields 7680 B */
    memset(args, 0, sizeof args);
    args[0] = 1u;
    args[1] = 1u;
    args[3] = 0x40f9d194u;
    args[8] = 0x40e31308u;
    assert(m2_api(args) == 0u);
    assert(args[1] == 1u);
    uint32_t race_slot = find_slot((uintptr_t)args[3]);

    m2_seq_end();
    card_wav_cburst_notify(0u);
    uint64_t pcm_race[4] = { 0x2222u, 4800u, 1u, 0u };
    m2_pcm(pcm_race);
    assert(pcm_race[0] == (uintptr_t)g_pcm_buf);
    assert(pcm_race[2] == 1u);
    assert(pcm_race[1] == 7680u);
    complete_slot(race_slot, 1u);

    card_wav_test_get_state(&route, &active, &errors, &cxx_en, &cbf);
    assert(g_tail_calls == tail_before);
    assert(route == 0u && active == 0u && errors == errors0 && cxx_en == 0u && cbf == 0u);

    /* 4. Reverse release order (notify(0) then m2_seq_end) on C15 (50 ms = 9600 B prefix) */
    m2_composite();
    memset(args, 0, sizeof args);
    args[0] = 0u;
    args[1] = 0u;
    args[2] = 16u;
    args[3] = 0x40f9d194u;
    args[8] = 0x40e31514u;
    assert(m2_api(args) == 0u);
    uint32_t c15_boot = find_slot((uintptr_t)args[3]);
    card_wav_cburst_notify(1u);
    complete_slot(c15_boot, 0u);

    memset(args, 0, sizeof args);
    args[0] = 1u;
    args[1] = 1u;
    args[3] = 0x40f9d194u;
    args[8] = 0x40e31308u;
    assert(m2_api(args) == 0u);
    assert(args[1] == 1u);
    uint32_t c15_pulse = find_slot((uintptr_t)args[3]);
    uint64_t pcm_c15[4] = { 0x3333u, 4800u, 1u, 0u };
    m2_pcm(pcm_c15);
    assert(pcm_c15[0] == (uintptr_t)g_pcm_buf);
    assert(pcm_c15[2] == 1u);
    assert(pcm_c15[1] == 9600u);
    complete_slot(c15_pulse, 1u);

    card_wav_cburst_notify(0u);
    m2_seq_end();
    card_wav_test_get_state(&route, &active, &errors, &cxx_en, &cbf);
    assert(g_tail_calls == tail_before);
    assert(route == 0u && active == 0u && errors == errors0 && cxx_en == 0u && cbf == 0u);

    /* 5. Race: m2_seq_end fires right after notify(1) BEFORE bootstrap 0x4102005 arrives */
    m2_composite();
    memset(args, 0, sizeof args);
    args[0] = 6u;
    args[1] = 0u;
    args[3] = 0x40f9d194u;
    args[8] = 0x40e314a8u;
    assert(m2_api(args) == 0u);
    uint32_t early_boot = find_slot((uintptr_t)args[3]);
    card_wav_cburst_notify(1u);
    m2_seq_end();
    complete_slot(early_boot, 6u);
    assert(g_tail_calls == tail_before + 1);
    /* Drain the scheduled tail request */
    memset(args, 0, sizeof args);
    args[0] = 0u;
    args[1] = 0u;
    args[3] = 0x40f9d194u;
    args[8] = 0x40e314a8u;
    assert(m2_api(args) == 0u);
    uint32_t tail_slot = find_slot((uintptr_t)args[3]);
    complete_slot(tail_slot, 0u);
    card_wav_test_get_state(&route, &active, &errors, &cxx_en, &cbf);
    assert(route == 0u && active == 0u && errors == errors0 && cxx_en == 0u && cbf == 0u);

    /* 6. Normal single shot S restores full 280128 B (2 segments) & keeps route==1 for m2_flags(4) */
    memset(args, 0, sizeof args);
    args[0] = 1u;
    args[1] = 1u;
    args[3] = 0x40f9d194u;
    args[8] = 0x40e31308u;
    assert(m2_api(args) == 0u);
    assert(args[1] == 2u);
    uint32_t single_slot = find_slot((uintptr_t)args[3]);
    uint64_t pcm_single[4] = { 0x4444u, 4800u, 1u, 0u };
    m2_pcm(pcm_single);
    assert(pcm_single[0] == (uintptr_t)g_pcm_buf);
    assert(pcm_single[2] == 2u);
    assert(pcm_single[1] == 280128u / 2u);
    complete_slot(single_slot, 1u);
    assert(m2_flags(4u) == 1u);
    card_wav_test_get_state(&route, &active, &errors, &cxx_en, &cbf);
    assert(route == 1u && active == 0u && errors == errors0 && cbf == 0u);

    /* 7. Rapid re-burst via SOUND_LATE (0x40F80BFC -> caller 0x40F80C00) while route==1 arms custom loop */
    assert(m2_terminal(0x12345678u) == 1u); /* unrelated caller still suppressed while route==1 */
    assert(m2_terminal(0x40f80c00u) == 0u);
    card_wav_test_get_state(&route, &active, &errors, &cxx_en, &cbf);
    assert(route == 0u);
    memset(args, 0, sizeof args);
    args[0] = 6u;
    args[1] = 0u;
    args[3] = 0x40f9d194u;
    args[8] = 0x40e314a8u;
    assert(m2_api(args) == 0u);
    assert(args[3] != 0x40f9d194u);
    uint32_t late_boot = find_slot((uintptr_t)args[3]);
    m2_seq_end();
    complete_slot(late_boot, 6u);
    assert(g_tail_calls == tail_before + 2);
    memset(args, 0, sizeof args);
    args[0] = 0u;
    args[1] = 0u;
    args[3] = 0x40f9d194u;
    args[8] = 0x40e314a8u;
    assert(m2_api(args) == 0u);
    complete_slot(find_slot((uintptr_t)args[3]), 0u);

    /* 8. Short custom WAV (< 7680 B) after switching via m2_bind_file clamps pulse safely */
    assert(m2_bind_file(g_pcm_buf, 3840u, 3u) == 0);
    card_wav_cburst_notify(1u);
    memset(args, 0, sizeof args);
    args[0] = 1u;
    args[1] = 1u;
    args[3] = 0x40f9d194u;
    args[8] = 0x40e31308u;
    assert(m2_api(args) == 0u);
    assert(args[1] == 1u);
    uint32_t short_slot = find_slot((uintptr_t)args[3]);
    uint64_t pcm_short[4] = { 0x5555u, 4800u, 1u, 0u };
    m2_pcm(pcm_short);
    assert(pcm_short[0] == (uintptr_t)g_pcm_buf);
    assert(pcm_short[2] == 1u);
    assert(pcm_short[1] == 3840u);
    complete_slot(short_slot, 1u);
    card_wav_cburst_notify(0u);
    m2_seq_end();
    card_wav_test_get_state(&route, &active, &errors, &cxx_en, &cbf);
    assert(route == 0u && active == 0u && errors == errors0 && cxx_en == 0u && cbf == 0u);
    /* Rebind full buffer and exercise SLOTS (64) wraparound: a recycled BOOT_CBURST_PULSE
     * slot reused by a normal single shot S must reset s->bootstrap to 0 and keep route==1. */
    assert(m2_bind_file(g_pcm_buf, 280128u, 4u) == 0);
    card_wav_cburst_notify(1u);
    uint32_t wrapped_pulse_slot = 0u;
    for (unsigned n = 0; n < 70u; n++) {
        memset(args, 0, sizeof args);
        args[0] = 1u;
        args[1] = 1u;
        args[3] = 0x40f9d194u;
        args[8] = 0x40e31308u;
        assert(m2_api(args) == 0u);
        assert(args[1] == 1u);
        wrapped_pulse_slot = find_slot((uintptr_t)args[3]);
        uint64_t pcm_wrap[4] = { 0x6666u, 4800u, 1u, 0u };
        m2_pcm(pcm_wrap);
        assert(pcm_wrap[2] == 1u && pcm_wrap[1] == 7680u);
        complete_slot(wrapped_pulse_slot, 1u);
    }
    card_wav_cburst_notify(0u);
    m2_seq_end();
    /* Next single shot S reuses a retired BOOT_CBURST_PULSE slot (slot 0) */
    memset(args, 0, sizeof args);
    args[0] = 1u;
    args[1] = 1u;
    args[3] = 0x40f9d194u;
    args[8] = 0x40e31308u;
    assert(m2_api(args) == 0u);
    assert(args[1] == 2u);
    uint32_t reused_slot = find_slot((uintptr_t)args[3]);
    assert(reused_slot == 0u);
    uint64_t pcm_reused[4] = { 0x7777u, 4800u, 1u, 0u };
    m2_pcm(pcm_reused);
    assert(pcm_reused[2] == 2u && pcm_reused[1] == 280128u / 2u);
    complete_slot(reused_slot, 1u);
    assert(m2_flags(4u) == 1u);
    card_wav_test_get_state(&route, &active, &errors, &cxx_en, &cbf);
    assert(route == 1u && active == 0u && errors == errors0 && cbf == 0u);
}

int main(void) {
    test_single_shot_and_live_photo();
    test_safe_bypass_gates_runtime();
    test_continuous_burst_types_a_to_e_and_seq_end();
    test_cburst_full_buffer_short_pulse_and_reburst();
    test_picker_relocated_string_ids();
    test_wav_import_and_profile();
    printf("test_card_wav_host: ALL PASSED\n");
    return 0;
}
