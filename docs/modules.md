# Modules With a Manifest

A module with a `modules/<name>/module.json` describes everything the rest of the firmware needs to know about it: its sources, its hooks, its settings, its menu rows and the events it wants. The build turns the manifests of the selected modules into tables and links the code. Shared code never names such a module, so I can add or leave out one without touching any other file except `modules/registry.json`.

You never choose or reserve an address, a menu position, a bit in a shared mask or a file name.

This guide covers the manifest interface for new modules. The original modules use the same [automatic placement](architecture.md#automatic-placement) with custom compilation recipes and early startup fragments. Their shared ABI definitions remain in the resource registry.

## A small example

```json
{
  "schema": "z8-extended.module/v1",
  "id": "my-feature",
  "units": ["src/my_feature.c", "src/my_feature_hooks.S"],
  "include": [],
  "exports": [],
  "config": {
    "magic": "MYF1",
    "apply": "my_feature_apply",
    "values": [{"key": "mode", "max": 2}]
  },
  "menu": {
    "key": "mode",
    "title": {"en": "My feature", "sc": "我的功能", "tc": "我的功能", "ja": "マイ機能"},
    "help": {"en": "One line has at most\n40 characters.", "sc": "说明", "tc": "說明", "ja": "説明"},
    "choices": ["Off", "1", "2"]
  },
  "events": {"card": "my_feature_card"},
  "hooks": [
    {"va": "0x40ED91C0", "stock": "69000035", "kind": "B", "handler": "my_feature_entry", "why": "what the site does"}
  ]
}
```

The function `void my_feature_apply(const uint8_t *values)` gets the settings in the order of `values`. The module keeps them in a `static` variable and reads that in its hooks. That is all the glue there is.

Set the licence and defaults in `modules/registry.json`. Every feature declares `"depends": ["core"]`. Add shared facilities to core and request them in `services`. The build links a service once if any selected feature needs it. A feature cannot require another optional feature.

Check `python3 build.py --profile core --enable <name> --plan` for a single feature or `python3 build.py --profile full --disable <name> --plan` to remove it from the full preset. The output lists both `enabled_modules` and `core_services`. An explicit `--enable hs-rate` also needs the NFP adapter. Pose18 needs XM6 Core 2.

## Keys

| Key | Meaning |
| :--- | :--- |
| `schema`, `id` | `z8-extended.module/v1` and the directory name |
| `units`, `include` | `.c` and `.S` sources to compile and include directories, inside the module |
| `exports` | Functions that core may call. A build stops at any other reference into the module |
| `absent` | Optional. What an export returns in a build without the module, 0 to 65535. The build writes these functions, so users of the export need no `#ifdef`, and nobody writes a stub |
| `hooks` | One entry for each stock site, see below |
| `config` | Optional. The settings of the module, see below |
| `menu` | Optional. Its row in `Z8 Extensions` and the page behind it, see below |
| `events` | Optional. System events and the function to call for each |
| `texts`, `icons` | Optional. Texts and pictures for stock pages, see below |

### Hooks

`va` is the address, `stock` the bytes of every instruction that the handler replaces, and `why` says what the site does. The build stops if the stock bytes differ, or if two modules want the same instruction, also when one only covers it as part of a longer patch.

| `kind` | What is written |
| :--- | :--- |
| `B`, `BL` | A branch to the handler |
| `ADDR` | The address of the handler in place of a stock `movz` … `movk` pair, for callbacks that stock code registers |
| `PTR64` | The address of the handler in place of a pointer in a table |

Hooks in the middle of a function have their own rules for registers and flags, so each has its own entry in assembly. There is no common trampoline.

**Shared sites.** If another module or the core hooks a call already, name its handler in `before`. The build then calls your handler first and defines the symbol `<handler>_next`, which your code continues with. If the last handler is optional, register a core continuation in `media_selection.hook_targets` to replay the stock operation or continue into an adapter when it is absent.

### Settings

`magic` identifies the file, four characters from `A-Z0-9`. `values` lists up to 16 settings of one byte each, with a permanent `key` and the highest value `max`. **0 is always the behaviour of the stock camera**, and it is what the module gets after a start, without a card and in safe mode. `apply` runs on any task whenever a setting may have changed, so it should only store the values.

A value may have a `default` from 0 to `max`, for a feature that is on until the user turns it off. Without one it is 0. The module gets its defaults once the card is ready and holds no settings of the module, and when the user resets all settings. Settings that are damaged or that the camera cannot read give 0, since they may have said off.

Persistent module settings share the [Z8SET snapshots](settings-store.md). The old 8.3 names identify logical records and legacy inputs. Add new values at the end: a value that an old file does not have is 0, whatever its default.

For controls requiring a fresh choice, mark the entire config with `"session_only": true` and put `mode` first. Such a config has no defaults. The generated table leaves the file stem empty. This prevents reading and writing both slots, including files left by older releases. All controls in the group require an explicit menu choice. A worker cannot update them, even with an unchanged mode. The UI drops obsolete option pages at the next refresh or confirmation. All settings in that group return to zero on load, start, card change, shutdown and resume. Insertion and removal clear the session before forwarding the GUI message. Only the later card-change message sends the shared card event. The module still has to stop its own workers and release its resources.

### Menu

Without `rows`, the main list shows the setting named by `key`. With `rows`, the entry opens a page of up to 13 rows. Use left or tap the return arrow to go up one level. The menu supplies this navigation, so omit a Back row.

- `title` and `help` are one text for all languages, or one each for `en`, `sc`, `tc` and `ja`.
- For a binary switch (`max` 1), omit `choices` to use the standard Off/On labels. OK, right or a tap toggles it in place.
- For other values, supply `choices` from 0 to `max`. A custom list opens with the current choice highlighted, even for two choices. OK, right or a tap confirms. Left or the return arrow cancels.
- `show` names a function `void f(const uint8_t *values, char out[Z8_FEATURE_TEXT])` that writes the text instead. It runs on the GUI task and must not wait. A row with `show` and without `key` is read only.

The build stops if a row or a line of help is too long, and if the font lacks a character. Up to six modules fit on the main list. For seven to twenty modules, the first five stay on the main list and **More extensions** opens the rest. Diagnostics stays on the main list.

### Events

| Event | When | Task |
| :--- | :--- | :--- |
| `start` | The system is up | GUI |
| `shutdown` | Before power off, and before standby, which ends in a restart | GUI |
| `resume` | The shutdown was cancelled | GUI |
| `card` | A card was inserted or removed | GUI |
| `body_tick` | After boot probing and before `tick`, including confirmed card absence or a missing directory. Suppressed under `SAFE.FLAG`. | Background worker. Internal settings only, no file I/O |
| `tick` | Regularly | Background worker. The only one that may use files |

`core/include/z8_features.h` also offers `z8_system_state()`, which tells whether the camera must stay stock, and `z8_file_read()` and `z8_file_write()` for `tick`.

### Texts and icons for stock pages

A module that changes a stock page needs numbers for its own texts and pictures. `texts` gives each a C name and a text, `icons` a C name and a Python file of the module. The build assigns the numbers and defines `const uint32_t <name>`.

```json
"texts": {"my_feature_text": {"en": "My feature", "sc": "我的功能", "tc": "我的功能", "ja": "マイ機能"}},
"icons": {"my_feature_icon": "icons.py"}
```

The function `icon(name, stock)` in that file returns a PNG file as `bytes`. `stock` is the stock MAIN, because an icon may contain a stock one. Such a picture must not be in the repository.

`z8_feature_text()` and `z8_feature_icon()` return the text or the picture of a number, and `NULL` for a number of somebody else. The module hooks the stock lookups and calls them. The stock tables have 5 free text numbers and 18 free icon numbers for all modules together, and the build stops if the selected modules need more. Menu rows do not use any.

### Settings that a module changes itself

`z8_features_store(apply, values)` stores all values of the module that owns `apply`, for a setting that is not in the menu. It does not call `apply`. The file is written in the background.

## Modules with a build generator

`card-wav` is not a pure manifest module. It changes the stock sound menu tables in Stage 0 MAIN, and `modules/card-wav/gen_tables.py` writes these changes. `builder.py`, `features.py` and `verify.py` name `card-wav` for this reason. The build compiles `card_wav_tables.c` to LLVM IR and scans it for fixed addresses like any other zone unit.

`card-wav` reads and writes the card inside the stock sound menu callbacks, not in `tick`. These callbacks run in the stock menu, and the module does nothing when `z8_system_state()` is not `Z8_SYSTEM_READY`.

## Code and state

The linker places all selected modules one after the other in the feature zone, code first and writable state on the pages behind it. Adding, removing or resizing one moves the others. `<output-dir>/zone.json` lists the addresses of a build.

- Writable state is a plain `static` variable without an initial value. It is zero at every start, also after a restart that keeps the memory. Initialised writable data and custom sections are rejected.
- `handler`, `exports` and the functions named in the manifest are global. In assembly they need `.type name, %function`.
- A module can only use its own state. A build stops if its code names the state of another module or the borders of the zone.
- The code must not contain a fixed address of this repository: no ROM bank, no writable view of one and no DRAM block, whichever way the number is written. The build looks for them in the sources, in the LLVM IR of the C units and in the objects. Stock addresses are fine.
- To jump to a stock address from assembly, load it into a register that is free at that place. The assembler cannot encode `b <address>`, because the place of the code is not known yet.

## When a module is left out

Nothing of it is in the image: its hook sites keep the stock instructions, or what NFP or the next handler puts there, and there is no code, state, text or settings file of it. `tests/check_feature_residue.py` checks that in finished builds, and compares builds that differ by one module word for word:

```bash
python3 -B tests/check_feature_residue.py --stock <stock MAIN> <build directory>...
```
