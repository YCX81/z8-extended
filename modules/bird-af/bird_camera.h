/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef BIRD_CAMERA_H
#define BIRD_CAMERA_H

#include <stdint.h>

typedef uint64_t (*stock_call)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
#define STOCK(at, ...) STOCK_OF(at, __VA_ARGS__, 0, 0, 0, 0, 0, 0, 0)
#define STOCK_OF(at, a, b, c, d, e, f, g, h, ...) ((stock_call)(uintptr_t)(at))(a, b, c, d, e, f, g, h)
#define OTHERS uintptr_t c, uintptr_t d, uintptr_t e, uintptr_t f, uintptr_t g, uintptr_t h

static inline int byte(uintptr_t at) { return *(const volatile uint8_t *)at; }
static inline int half(uintptr_t at) { return *(const volatile int16_t *)at; }
static inline int32_t word(uintptr_t at) { return *(const volatile int32_t *)at; }
static inline int64_t wide(uintptr_t at) { return *(const volatile int64_t *)at; }
static inline void put_byte(uintptr_t at, int v) { *(volatile uint8_t *)at = (uint8_t)v; }
static inline void put_half(uintptr_t at, int v) { *(volatile uint16_t *)at = (uint16_t)v; }
static inline void put_word(uintptr_t at, int32_t v) { *(volatile int32_t *)at = v; }
static inline int in_dram(uintptr_t at) { return (at >= 0xA00000000u && at < 0xA80000000u) || (at >= 0xE00000000u && at < 0xE80000000u); }

#define CAMERA_TAKES_HITS 0x40FEEDF4u
#define CAMERA_WINDOW 0x410B4ECCu
#define WINDOW_FIELD_W 0xA047CE260u
#define WINDOW_FIELD_H 0xA047CE268u
#define LENS_TABLE 0x40DB2A1Cu
#define LENS_STEPS_OF 0x40DB76B0u
#define FOCUS_CELLS 0x40E20E70u
#define CAMERA_CHOOSES_CELLS 0x40E1D6A0u
#define LENS_PLACE 0x40DB7D28u
#define CAMERA_LEADS_LENS 0x40E0F660u
#define CAMERA_TICKS 0x40DB3F5Cu
#define WAY_OF_FOCUS 0x40DBDD20u
#define WAITS_FOR_FLAGS 0x40D2BD64u
#define KEEPS_TO_CONTRAST 0x40DBEF10u
#define FOCUS_ROUND 0x40DB3BFCu
#define ADDS_CONTRAST 0x40DBF394u
#define HAS_LOCKED 0x40DB6E50u
#define FOCUS_BY 0x40D713D4u
#define CAMERA_SAYS 0xA037567E8u
#define MISSES_IN_ROW 0xA03766DA4u
#define LENS_NEWEST 0x4117A320u
#define LENS_RECORD_OF 0x4117A4E0u
#define LENS_STATES 0xA037DBF50u
#define TOKENS 0x41F87A44u
#define TOKEN_CURVES 0x41F87A74u
#define PICTURES_KIND 0x410439ACu
#define TRY_LOCK 0x40D2C698u
#define LET_GO 0x40D2C660u
#define TAKE_LOCK 0x40D2C674u
#define NEXT_FRAME 0x40D2BD04u
#define CELLS_ARE_READ 0x40DB3CE0u
#define HANDS_OVER 0x40E2B988u
#define NEXT_ROW 0x40E2BAC0u
#define NEXT_BUFFER 0x40E2BB00u
#define BUFFER_OF_NOW 0x40CB0D98u
#define READING_LOCK 0xA03751380u
#define READING_NOW 0xA037567D4u
#define SHUTTER_BULB 0xA03D7C760u
#define CAMERA_STATE 0xA038FAAC0u
#define LENS_MOUNT 0xA045A58E0u
#define LENS_STANDS 0x40DB3F90u
#define LENS_ENDS 0x40DF11F4u
#define STEPS_BY_METRES 0x410832D0u
#define LENS_NUMBER 0x41069408u
#define LIMITS_TO_LENS 0x40FD11ECu
#define READ_SETTING 0x403EC398u
#define SET_SETTING 0x403EC39Cu
#define SETTINGS_CHANGED 0x40EC4E64u
#define READ_FOR_RULES 0x41012C84u
#define READ_FOR_PHOTOS 0x40EC44E4u
#define ALLOWED_NOW 0x403EC5F8u
#define NOTE_EXPOSURE 0x40F9DBD8u
#define PAGE_OF_NOW 0x403DBDB4u
#define DISPLAY_KIND 0xA032D0669u
#define SIGNS 0x42AE79A0u
#define PLACE_WIDGET 0x403F6204u
#define FILL_WIDGET 0x403F61ECu
#define BACK_OF_WIDGET 0x403F657Cu
#define FONT_OF_WIDGET 0x403F620Cu
#define HEIGHT_OF_FONT 0x40695E14u
#define BACK_OF_WORDS 0x403F625Cu
#define COLOUR_WIDGET 0x403F65B4u
#define SHOW_WIDGET 0x403F621Cu
#define SAY 0x403F2920u
#define TAKES_PHOTOS 0xA03D74254u
#define PLAYS_BACK 0xA03BD062Cu
#define SHOWN_VIEW 0xA032280C8u
#define SAVES_POWER 0xA03BB9C60u
#define SCREEN_DRAWS 0x4103D430u
#define SCREEN_TO_PHOTO 0x4103E328u
#define FRAME_OF_TIME 0x40F2EAA0u
#define SCREEN_SIZE 0x410FD094u
#define SCREEN_INSIDE 0x410FD1BCu
#define RELEASE_KEY 0xA03BD0560u
#define HALF_KEY 0xA03BD055Cu
#define FOCUS_KEYS 0xA03BD05BCu
#define BUTTON_PASSES 0x40D4DF58u
#define READ_SETTINGS 0x403EC3C4u
#define SET_SETTINGS 0x403EC3C8u
#define RELEASE_MODE 0xA03D7C7A4u
#define MODE_AT_WORK 0xA03BC6BC8u
#define C120_RUNS 0xA03BC2AB0u
#define C120_STEP 0xA03BC2AF4u
#define C120_NEXT 0xA03BC2D68u
#define BURST_OF_ITS_OWN 0xA03BB9C80u
#define MAPS_AT ((const uintptr_t *)(uintptr_t)0xA037D9710u)
#define DRAM 0xA00000000u
#define SHUTTER_SPEED 0xA03D7C710u
enum { EXPOSES_BY_TIME = 2, EXPOSES_BY_BULB = 3 };
static inline int open_by_hand(void) { return word(SHUTTER_BULB) == EXPOSES_BY_TIME || word(SHUTTER_BULB) == EXPOSES_BY_BULB; }
#define LIVE_VIEW_HZ 0xA038FBC8Cu
#define PICTURES_LOCK 0xA03B6B53Cu
#define PICTURES_POOL 0xA03B6B538u
#define SECOND_STATE 0xA02E7FA64u
#define CACHED_WINDOW 0x400000000u

enum { EXAMINER_PRIORITY = 38, LOCK_PRIORITY = 15 };

struct task { uint32_t attributes, reserved; uintptr_t context, entry; uint32_t priority, reserved2; uint64_t stack_bytes; uintptr_t stack; uint32_t processor, affinity; };
_Static_assert(sizeof(struct task) == 56u && __builtin_offsetof(struct task, processor) == 48u, "task record of C 3.11");

static inline int start_task(void (*entry)(void *), uint32_t priority, uint32_t processor, uintptr_t stack, uint32_t bytes)
{
    const struct task q = { .entry = (uintptr_t)entry, .priority = priority, .stack_bytes = bytes, .stack = stack, .processor = processor, .affinity = 1u << (processor - 1u) };
    const int32_t id = (int32_t)STOCK(0x40185064u, (uintptr_t)&q);

    return id > 0 && !(int32_t)STOCK(0x401855E0u, (uintptr_t)id) ? id : 0;
}

static inline void sleep_task(uint32_t ms) { (void)STOCK(0x40186F14u, ms); }
static inline void wake_task(int32_t id) { (void)STOCK(0x401870A0u, (uintptr_t)id); }
static inline void set_priority(uint32_t priority) { (void)STOCK(0x401861B0u, 0, priority); }

static inline void rest_task(uint32_t ms) { (void)STOCK(0x40187B00u, ms); }
static inline uintptr_t from_heap(uint32_t bytes)
{
    const uintptr_t raw = (uintptr_t)STOCK(0x40D2C408u, bytes + 64u, 0);

    return raw ? (raw + 63u) & ~(uintptr_t)63u : 0;
}

static inline uintptr_t cached(uintptr_t at) { return (uintptr_t)STOCK(0x41186718u, at); }

static inline void flush(uintptr_t at, uint32_t bytes)
{
    for (uint32_t n; bytes; at += n, bytes -= n) {
        n = bytes > 0x80000u ? 0x80000u : bytes;
        (void)STOCK(0x40D2B9C8u, at, n);
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

#endif
