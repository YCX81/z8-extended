/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * System messages of the stock GUI task. This replaces the first instruction of the stock dispatcher at
 * 0x40D60EC8, tells the modules what happens, and continues with Live Photo, which ends in the stock code.
 */
#include "z8_features.h"

/* At +0x20 of a message. */
enum { SHUTDOWN = 7, POWER_DOWN_CANCELLED = 15, UP = 19, CARD_CHANGE = 24 };

extern uint64_t live_ui_system_dispatch(void *message, uint32_t sync);

uint64_t z8_system_dispatch(void *message, uint32_t sync)
{
    uint32_t code = message ? *(const uint32_t *)((const uint8_t *)message + 0x20) : 0;
    uint64_t result;

    if (code == SHUTDOWN)
        z8_features_event(Z8_EVENT_SHUTDOWN);
    result = live_ui_system_dispatch(message, sync);
    if (code == POWER_DOWN_CANCELLED)
        z8_features_event(Z8_EVENT_RESUME);
    else if (code == UP)
        z8_features_event(Z8_EVENT_START);
    else if (code == CARD_CHANGE)
        z8_features_event(Z8_EVENT_CARD);
    return result;
}
