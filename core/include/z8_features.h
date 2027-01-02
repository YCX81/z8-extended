/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Settings, menu rows and system events of the modules with a module.json.
 *
 * The builder writes the tables from the manifests of the selected modules
 * (core/pipeline/features.py), so shared code never names a module. See docs/modules.md.
 */
#ifndef Z8_FEATURES_H
#define Z8_FEATURES_H

#include <stdint.h>

#define Z8_FEATURE_VALUES  16u   /* settings of one module, one byte each. 0 is always the stock behaviour */
#define Z8_FEATURE_TEXT    32u   /* room for a text that a module writes, with its terminator */

typedef struct Z8Text {
    const uint16_t *en, *sc, *tc, *ja;
} Z8Text;

/* Writes ASCII. Called by the GUI task: no card access, no waiting. */
typedef void (*Z8FeatureShow)(const uint8_t *values, char out[Z8_FEATURE_TEXT]);

#define Z8_ROW_ANY 0xFFu         /* choice 1 when any setting differs from stock */

typedef struct Z8FeatureRow {
    Z8Text title, help;
    const Z8Text *choices;       /* the texts of a setting, or */
    Z8FeatureShow show;          /* a function that writes the text */
    uint8_t value;               /* the setting, or Z8_ROW_ANY */
    uint8_t count;               /* number of options, 0 for read-only rows */
    uint8_t toggle;              /* Off/On only, use the stock switch */
} Z8FeatureRow;

typedef struct Z8Feature {
    void (*apply)(const uint8_t *values);   /* settings changed. Any task */
    Z8FeatureRow root;                      /* the row in the main list */
    const Z8FeatureRow *rows;               /* its page */
    uint32_t row_count;                     /* 0 for a single setting or a status */
    uint32_t magic;                         /* of the settings file */
    char file[8];                           /* stem without slot digit, empty for volatile settings */
    uint8_t values;
    uint8_t max[Z8_FEATURE_VALUES];
    uint8_t defaults[Z8_FEATURE_VALUES];    /* until the settings are saved for the first time */
} Z8Feature;

typedef struct Z8FeatureState {
    uint32_t seq;                /* of the newer file */
    uint8_t slot;
    uint8_t changed;             /* needs saving */
    uint8_t value[Z8_FEATURE_VALUES];
} Z8FeatureState;

enum {
    Z8_EVENT_START = 1,          /* the system is up. GUI task */
    Z8_EVENT_SHUTDOWN,           /* before power off and before standby, which ends in a restart. GUI task */
    Z8_EVENT_RESUME,             /* the shutdown was cancelled. GUI task */
    Z8_EVENT_CARD,               /* a card was inserted or removed. GUI task */
    Z8_EVENT_TICK,               /* regularly on the background worker. The only one that may use files */
    Z8_EVENT_BODY_TICK,          /* worker, including confirmed no card or missing directory. No file I/O */
};

typedef struct Z8FeatureEvent {
    uint32_t event;
    void (*handler)(void);
} Z8FeatureEvent;

typedef struct Z8FeatureIcon {
    const uint8_t *png;
    uint32_t bytes;
} Z8FeatureIcon;

/* Generated. Modules with a menu come first. */
extern const Z8Feature z8_features[];
extern const uint32_t z8_feature_count, z8_feature_menus;
extern Z8FeatureState z8_feature_state[];
extern const Z8FeatureEvent z8_feature_events[];
extern const uint32_t z8_feature_event_count;
extern const Z8Text z8_feature_texts[];
extern const uint32_t z8_feature_text_count;
extern const Z8FeatureIcon z8_feature_icons[];
extern const uint32_t z8_feature_icon_count;

/* ---- for modules ---- */

enum {
    Z8_SYSTEM_STARTING,          /* the cards have not been searched yet */
    Z8_SYSTEM_STOCK,             /* no card, or safe mode: only an explicit body_tick can run without a card */
    Z8_SYSTEM_READY,
};
uint32_t z8_system_state(void);
/* Internal settings worker. Recheck before mutating storage. */
uint32_t z8_body_epoch(void);
int z8_body_permitted(uint32_t epoch);
void z8_body_result(int ok);

/* Texts and pictures of modules for stock pages. The manifest gives each a name, and the builder gives it
 * a free ID of the stock resource tables in `extern const uint32_t <name>`. These functions return NULL
 * for any other ID. The module that uses them hooks the stock lookups (0x4032E130 for texts, 0x4032DC80
 * and 0x4032DD60 for pictures). Any task. */
#define Z8_TEXT_FIRST 0x1F4Bu
#define Z8_ICON_FIRST 0x810Eu
const uint16_t *z8_feature_text(uint32_t language, uint32_t id, uint32_t *bytes);
const uint8_t *z8_feature_icon(uint32_t id, uint32_t *bytes);

/* A module changes its own settings: all its values, with the function apply that names the module. They
 * are saved like a choice in the menu, but apply is not called. A session-only group belongs to the
 * menu and cannot be changed by a worker. Returns 0 if the system is not ready or a
 * value is too large. Any task. */
int z8_features_store(void (*apply)(const uint8_t *values), const uint8_t *values);

/* FWEXT records. Persistent settings keys share the active Z8SET snapshot. Only on the background worker. A read returns the
 * number of bytes, 0 if there is no such file. A write takes up to 128 bytes and returns 1 if it is done. */
uint32_t z8_file_read(const char *name, void *to, uint32_t capacity);
int z8_file_write(const char *name, const void *from, uint32_t bytes);
/* 1 if the store could be read in full, so that a missing settings record was never saved. Background worker. */
int z8_files_complete(void);

/* ---- for the core ---- */

/* Background worker: read all settings records and apply them. A module without one gets its defaults. */
void z8_features_load(void);
/* Background worker: write what changed. Files written, plus failures << 16. */
uint32_t z8_features_save(void);
/* Back to the defaults, and save them. */
void z8_features_reset(void);
/* No card or safe mode: stock behaviour. The settings return with z8_features_load(). */
void z8_features_off(void);
/* The current settings. All zero while the features are off. */
void z8_features_get(uint32_t feature, uint8_t values[Z8_FEATURE_VALUES]);
/* Commit one explicit selection, without applying intermediate choices. */
void z8_features_select(uint32_t feature, const Z8FeatureRow *row, uint32_t choice);
/* Advance a switch by one step. */
void z8_features_press(uint32_t feature, const Z8FeatureRow *row);
/* Which of row->choices to show. */
uint32_t z8_features_choice(const Z8FeatureRow *row, const uint8_t *values);
#ifndef Z8_ALL_CONFIGS_PERSIST
/* GUI task, before handing card edges to the next dispatcher. Does not broadcast CARD. */
void z8_features_revoke_session(void);
/* A menu choice opened in an older session must be discarded. */
uint32_t z8_features_session_epoch(void);
#endif
void z8_features_event(uint32_t event);

#endif /* Z8_FEATURES_H */
