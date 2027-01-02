#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Generate card-WAV sound-type menu tables from stock ROM and build MAIN patches.

No stock Nikon table bytes are checked into this repository.  At build time the
five stock sound rows (0x43D64D94) and five stock event bindings (0x43D64E70)
are read from the verified Stage 0 image and extended into read-only C arrays
linked into the fixed-size feature zone.
"""
from __future__ import annotations

import struct

BASE = 0x40160000
DATA_VA_LO = 0xA02808000
DATA_VA_HI = 0xA02AB5000
DATA_FILE_OFF = 0x4B13000

STOCK_ROWS_VA = 0x43D64D94
STOCK_EVENTS_VA = 0x43D64E70
ROW_BYTES = 44
STOCK_ROW_COUNT = 5
EVENT_BYTES = 8
STOCK_EVENT_COUNT = 5
EXTRA_EVENT_COUNT = 21  # 'Load WAV from card' + up to 20 scanned filenames

CARD_WAV_LABEL_BASE = 0x0FAE  # relocated from 0x0C54 to avoid NFP (0x0C41..0x0CBE) and reserved 0x0FAD
CARD_WAV_LOAD_ID = 0x7E20

# Initialized RAM/ROM table sites in fixed-size MAIN.
ROWS_PTR_VA = 0xA028CB040
EVENTS_PTR_VA = 0xA028CB048
ROW_COUNT_VA = 0xA028CB050
RECT_H1_VA = 0xA028CB058
RECT_H2_VA = 0xA028CB060
SUBMIT_VAS = (0x43D9EE68, 0x43D9EE88, 0x43D9EF28)
REFRESH_VA = 0xA028ED100

STOCK_SUBMIT_VA = 0x405A5878
STOCK_REFRESH_VA = 0x405A57F4
STOCK_RECT_H = 480
PATCHED_RECT_H = 416


def va_to_file_offset(va: int) -> int:
    if DATA_VA_LO <= va < DATA_VA_HI:
        return va - DATA_VA_LO + DATA_FILE_OFF
    return va - BASE


def verify_preimages(stage0: bytes) -> None:
    """Verify every stock word that card-wav updates in Stage 0 MAIN."""
    checks = [
        (ROWS_PTR_VA, 8, struct.pack('<Q', STOCK_ROWS_VA), 'card-wav rows_ptr'),
        (EVENTS_PTR_VA, 8, struct.pack('<Q', STOCK_EVENTS_VA), 'card-wav events_ptr'),
        (ROW_COUNT_VA, 2, struct.pack('<H', STOCK_ROW_COUNT), 'card-wav row_count'),
        (RECT_H1_VA, 2, struct.pack('<H', STOCK_RECT_H), 'card-wav rect_h1'),
        (RECT_H2_VA, 2, struct.pack('<H', STOCK_RECT_H), 'card-wav rect_h2'),
        (REFRESH_VA, 8, struct.pack('<Q', STOCK_REFRESH_VA), 'card-wav refresh_fn'),
        *((va, 8, struct.pack('<Q', STOCK_SUBMIT_VA), f'card-wav submit {va:#x}') for va in SUBMIT_VAS),
    ]
    for va, size, expected, label in checks:
        off = va_to_file_offset(va)
        got = stage0[off:off + size]
        if got != expected:
            raise ValueError(f'{label} at {va:#x} (off {off:#x}): expected {expected.hex()}, got {got.hex()}')


def _format_c_array(name: str, data: bytes) -> str:
    rows = []
    for i in range(0, len(data), 16):
        chunk = ', '.join(f'0x{b:02x}' for b in data[i:i + 16])
        rows.append(f'    {chunk},')
    body = '\n'.join(rows)
    return f'__attribute__((aligned(8))) const unsigned char {name}[{len(data)}] = {{\n{body}\n}};\n'


def generate_tables_c(stage0: bytes) -> str:
    """Emit C source defining card_wav_rows and card_wav_events in .rodata."""
    verify_preimages(stage0)
    rows_off = STOCK_ROWS_VA - BASE
    stock_rows = stage0[rows_off:rows_off + STOCK_ROW_COUNT * ROW_BYTES]
    load_row = bytearray(stock_rows[-ROW_BYTES:])
    struct.pack_into('<H', load_row, 0, CARD_WAV_LABEL_BASE)
    struct.pack_into('<I', load_row, 24, CARD_WAV_LOAD_ID)
    rows_blob = stock_rows + bytes(load_row)

    events_off = STOCK_EVENTS_VA - BASE
    stock_events = stage0[events_off:events_off + STOCK_EVENT_COUNT * EVENT_BYTES]
    events_blob = stock_events + EXTRA_EVENT_COUNT * stock_events[:EVENT_BYTES]

    return (
        '/* SPDX-License-Identifier: GPL-3.0-only */\n'
        '/* Auto-generated at build time from verified stock Stage 0 MAIN. */\n'
        + _format_c_array('card_wav_rows', rows_blob)
        + _format_c_array('card_wav_events', events_blob)
    )


def build_ram_init_patches(stage0: bytes, symbols: dict[str, int]) -> list[dict]:
    """Return MAIN patch records matching builder.py's ram_patches format."""
    verify_preimages(stage0)
    specs = [
        ('card_wav_rows_ptr', ROWS_PTR_VA, 8, struct.pack('<Q', STOCK_ROWS_VA), struct.pack('<Q', symbols['card_wav_rows'])),
        ('card_wav_events_ptr', EVENTS_PTR_VA, 8, struct.pack('<Q', STOCK_EVENTS_VA), struct.pack('<Q', symbols['card_wav_events'])),
        ('card_wav_row_count', ROW_COUNT_VA, 2, struct.pack('<H', STOCK_ROW_COUNT), struct.pack('<H', STOCK_ROW_COUNT + 1)),
        ('card_wav_rect_h1', RECT_H1_VA, 2, struct.pack('<H', STOCK_RECT_H), struct.pack('<H', PATCHED_RECT_H)),
        ('card_wav_rect_h2', RECT_H2_VA, 2, struct.pack('<H', STOCK_RECT_H), struct.pack('<H', PATCHED_RECT_H)),
        ('card_wav_refresh_fn', REFRESH_VA, 8, struct.pack('<Q', STOCK_REFRESH_VA), struct.pack('<Q', symbols['mark2_sound_refresh'])),
        *(
            (f'card_wav_submit_{i}', va, 8, struct.pack('<Q', STOCK_SUBMIT_VA), struct.pack('<Q', symbols['mark2_discovery_submit']))
            for i, va in enumerate(SUBMIT_VAS)
        ),
    ]
    return [
        {
            'name': name,
            'file_offset': hex(va_to_file_offset(va)),
            'bytes': size,
            'old_hex': old.hex(),
            'new_hex': new.hex(),
        }
        for name, va, size, old, new in specs
    ]
