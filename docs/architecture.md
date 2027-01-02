# Architecture & ROM Bank Layout

The repository separates shared runtime code, selectable features and external adapters.

```text
z8-extended/
├── core/               # Pure-EL1 runtime base, Layer 0 preview, display binding, CJK font, standalone .bin codec
├── modules/            # Selectable features and their build recipes
└── compat/             # Registered external adapters for NFP and card WAV
```

## External compatibility

Each external checkout has one entry in `modules/registry.json`. Combine the
adapter flags in one build from stock. A firmware version or a set of flags
does not need its own adapter. The source audit rejects unregistered adapter
directories. Each plan reserves the banks for its active adapters.

Card WAV extends EG with separate table and code banks. Its Live
helpers come from the current link map. The shared menu chain is WAV →
the linked text handler, omitting disabled adapters. The same write ledger
checks the stock prefix, appended banks, and each continuation through the last
identity stamp. See [card WAV](../compat/wav/README.md) for coverage and deployment limits.

## Automatic placement

Every optional module depends only on core. `--profile core` starts empty. Adding or removing a module changes only that module and the core services it needs. The plan records the union of the selected modules' `services` as `core_services`. Core services have no feature bit or settings page of their own. The NFP adapter for `hs-rate` and XM6 Core 2 for `pose18` are external prerequisites.

| Service | Consumers | Responsibility |
| --- | --- | --- |
| `photo-pipeline` | FilmSim, LUT browser, LUT dial | Still image hooks, pool transitions and DSP interface |
| `lut-engine` | LUT browser, LUT dial | Parser, grading, catalog, journal and worker |
| `af-runtime` | AI AF, Face Priority, Bird AF, Pose18 | Frame capture, model loading and worker scheduling |
| `af-people` | AI AF, Face Priority, Pose18 | Person crops, geometry and coordination |

The core chains shared input hooks in selection order. Without the last feature handler it replays the displaced stock instruction or continues into the installed adapter. A shared hook is attributed to its first active handler.

| Placement | Inputs | How the address is chosen |
| --- | --- | --- |
| `manifest` | Modules with a [module.json](modules.md) | The linker groups each module's objects and allocates its private state. |
| `linked` | AI AF, Face Priority, Bird AF, FilmSim, LUT, S&Q, USB diagnostics | The build keeps each compilation recipe, groups the read-only sections by owner and resolves entry points from the linked ELF. |
| `early` | Portrait video | The builder measures the handlers and places them in the first copy of the firmware. |
| `early+linked` | C64 and Live Photo | Startup tables and early handlers use the first copy. The other units use the shared feature zone. |

The first-copy allocator subdivides the nine `early_rx_*` ranges in [the registry](../modules/registry.json). It respects alignment, gaps and the relative offset between the two C64 menu segments. The early mapping and zeroing of shared RAM also run without C64. The core routes key presses, icons, menu text and file notifications to their selected consumers.

The main link uses `[0x41360000, 0x41600000)`. Use `--zone-start 0x41380000` to test a different page within it. The small `feature_zone_trial` window is for synthetic linker tests. The build stops if a pool fills, two writes conflict or code would overwrite writable state. It never expands into a retired bank. The original 36 KiB `.ai_ext` range at `[0x40976000, 0x4097F000)` must be empty in the final MAIN. The following page belongs to NFP.

For a given output directory, consult these files.

- `manifest.json` lists selected and disabled modules, placement methods and protected banks.
- `zone.json` gives the actual code and private state ranges, early fragments and remaining bytes in the shared feature zone. Range ends are exclusive. The free space excludes the early pool and retired banks.
- `ownership.json` records hook handlers and changed words. The build checks these against [the resource registry](../modules/resources.json). Original firmware hook sites, shared DRAM interfaces and XM6 entry slots keep their ABI addresses.

## Feature Zone: Modules Without Fixed Addresses

A module with a `modules/<name>/module.json` has no ROM bank and no DRAM block of its own. The linker places the linked units of selected modules in the feature zone, code first and writable state on the pages behind it, so adding, removing or resizing one moves the others. Nothing has to be reserved in advance. `<output-dir>/zone.json` lists the addresses of a build. `hs-rate`, `burst-precapture`, `c-burst`, `video-dual-card` and `dx-fx` work this way.

[docs/modules.md](modules.md) explains the manifest, the rules for the code, settings, menu rows and events. Shared code does not name a module with a manifest: the build generates its tables from the manifests of the selected modules (`core/pipeline/features.py`), and `core/runtime/features/` works from them.

**Start-up.** The stock firmware copies its code from flash to DRAM only up to `0x412A31F4`, and it skips the copy when it believes that DRAM kept the last one. Two hooks in the `boot_zone` bank extend this. The copy hook also copies the zone. The check hook compares a marker in DRAM with the build ID: after an update, a failed copy or an interrupted one the marker does not match, and everything is copied again. The marker is written last. The stock code maps the copies even if the DMA engine reported an error, so in that case the CPU completes the copy, also of the stock code, and the marker stays empty. Every build has both hooks, because one without a module in the zone also must not run the kept code of another build.

The [extension menu](ui-framework.md) uses the selected features and keeps the stored identifiers stable. The builder obtains the RAM initialization targets for the extension, S&Q, f2 and LUT menus from this link.

## Physical alias checks

Nikon Z8 C 3.11 maps code pages to writable memory through the uncached and cached address views. The builder scans the Stage 1 MAIN for 64-bit literals and ARM64 `MOVZ` and `MOVK` pairs that refer to protected pages. A module may reference its own state, and the boot hooks may reference the boundaries of that state. The final checks compare the boot and feature code against Stage 1 and verify that space behind writable memory, retired code ranges and the NFP Log workspace remain empty.

## LUT controls and the shared engine

`lut-3d` owns the browser on Photo Shooting Menu row 47 and the LUT settings. `lut-dial` owns the Picture Control shortcut and photo i-menu selection. When both are present, turning the master switch off restores stock controls. Dial-only builds use the default preview and JPEG stages after normal boot and ignore saved browser settings. Safe bypass still takes precedence.

`core/runtime/lut/` is linked for either control. Omit both with `--disable lut-3d --disable lut-dial` to link the scalar stub. The Layer 0 hook, recorder, SMP pool and NEON sentinel stay available for HDF and grain.

## How `ai-af` Keeps the Chosen Person

The camera's own tracker can hand a number to somebody else when people come close to each other. While AF is held, `z8_people_keep.c` follows everybody in the detector result by position and size, before the tracker at `0x40FEEDF4` sees the boxes. Afterwards it looks up the number that carries the boxes of the chosen person, and the subject policy asks for that number the way it asks for a registered person. A person who is hidden is waited for during 24 results; the frame does not go to a neighbour in that time.

- A registered person has priority over this rule.
- Manual subject selection, single-point AF, enrollment and a running Bird AF switch it off.
- The hits come in through the hook at `0x40FE9E8C`, so without `bird-af` in the build the rule stays inactive.
- It knows positions and sizes only. When two heads cover each other completely, it can come out on the wrong person.

## How `bird-af` Runs and How It Is Left Out

`modules/bird-af/` runs in photo mode while the subject is `Birds`, in the automatic area, the wide areas, the custom ones, dynamic-area AF and 3D-tracking. Single-point and Dynamic-area subject detection are managed by `modules/subject-af/`; 3D-tracking has a switch on the Bird AF page. What the module knows counts only for the AF area and the image area that the camera asks for at that moment.

The subject is the one in effect, not only the setting: `z8_subject_in_effect` (`modules/face-priority/include/z8_faceprio_abi.h`) follows the order of the camera at `0x40F18554`, first what auto capture waits for, then what `Recall shooting functions` calls up while its button is held, then the setting of photo or video. The AF area is the one in effect as well, with `AF-area mode` of a button counted in. `bird-af`, `face-priority`, `ai-af` and the scene that follows the subject all ask for the same subject, so they change over together and never want the second accelerator for two subjects at once.

The linker places the code in the feature zone. The camera build uses the AAPCS64 soft-float calling convention, integer lane operations and strict alignment. On AArch64 hosts the same test cases also run against NEON for comparison. [Bird AF reference](bird-af-reference.md) documents the tracking and focus rules.

The shared AF runtime supplies live frames to the selected AF modules. Its live-picture hook is installed when at least one consumer is linked. Six additional call sites belong exclusively to Bird AF.

| Where | File | What it does |
| :--- | :--- | :--- |
| Recognition, `0x40FE9E8C` | `bird_hooks.c` | takes the hits of the finder and hands the track manager the one bird that the rules hold |
| Recognition, `0x4103C954` | `bird_hooks.c` | sets the window of the finder's next look |
| Live view, `0x40E98DF4` | `z8_faceprio_hook.c` | says which picture is complete, and when it was |
| Worker on CPU 1 | `bird_task.c` | runs the rules: a turn for every picture of the live view and every answer of a network |
| Task on CPU 2 | `bird_net.c` | runs the examiner beside it. Without room for its stack the worker does its work, one after the other |
| Phase cells, `0x40E1A774` | `bird_lens.c` | has the camera compute the cells round the bird |
| Focus, `0x40E11440` | `bird_lens.c` | reads the distance of the bird where the frame stands, orders the lens inside its range and the limiter, and says whether the bird is in focus; without any distance it searches |
| Lens drive, `0x40DB13F4` | `bird_lens.c` | keeps the lens with phase detection while the module leads, and leaves it to contrast AF after a search without a find |
| Subject, `0x40E2B520` | `bird_lens.c` | lets the focus go on without the subject of the camera while a bird is held or tried |
| Lens, `0x40E0F8F4`, `0x40E0F05C` | `bird_lens.c`, `bird_lens_kind.S` | rounds an order of the module to the nearest step of the lens, and slows a lens on the FTZ near its goal instead of stopping it |
| Display, `0x410EDCDC` (Hook B1) | `bird_packet.c` | puts the AF frame on the bird |
| Screen, `0x4103D040`, `0x4103D0A8`, and the photo, `0x40F2E934` | `bird_screen.c` | draws the frame where the bird was in the picture that is shown, and writes it into the photo by its exposure |
| Rates, `0x40F2AD40`, `0x40F2987C`, `0x40DEDC54` | `bird_rates.c` | 120 pictures and readings a second, 60 on the monitor at rest, and 120 orders a second for a lens on the FTZ |
| Phase cells in a burst, `0x40DABAA0`, `0x40E2B3E8` and three more | `bird_rates.c` | hands on the cells of a picture that came while the last ones were at work, instead of dropping it |
| Second accelerator, `0x40FEBC68`, `0x40FEBC88` | `z8_faceprio_hook.c` | keeps Core 2 on in C15, C30, C60 and C120 while birds are wanted, so the examiner works there too |
| Dynamic-area and single-point AF, 23 places | `bird_areas.S` | adds the areas to the 15 lists of areas with a kind of subject, reports the bird from them, and shows their points and the frame of the bird together |
| Settings, on the worker of CPU 2 | `bird_options.c` | puts the areas, the limiter, the VR and the buttons of the page into effect |
| Limiter page, seven places | `bird_options.c`, `bird_lens.c` | lets the stock page set a lens on the FTZ, and answers what it asks about the lens |
| VR, `0x40F39FE8`, `0x40F7B164`, `0x40F6CEEC` | `bird_options.c` | puts the mode of the tier in the place of the setting |
| Lens buttons, `0x40D2739C` | `bird_options.c` | reads `Fn` and `Fn2` of the lens; those of the body come from the reading that `sq-video` hooks |
| Release mode, `0x40FD9350` and three more | `bird_modes.c` | goes to C120 and back at the press of a button; the shutter button waits until the mode is there |
| Sign, `0x40413064` | `bird_sign.c` | a bird with `ON` or `OFF` for a second after the button of Bird AF |
| Menu | `bird_menu.c` | the rows, texts and help of the page, and the texts of its functions in `f2`. They lie in the feature zone, not in the banks of the menu |

**Lock.** One sum of log-odds says how likely a thing is the bird: the best hit of the finder and every look of the examiner. What a look has said fades within a second. Two looks close to each other agree anyway, so a look counts by the time since the last one, not by their number. A candidate takes the lock when the sum is high enough and the look that decides shows it. From a held bird it takes the lock when its looks say clearly more in the mean, not in the sum: the held bird gets more looks than any other. A held bird whose looks are sure in the mean keeps the lock for as long as it is in sight. After 250 ms out of sight the frame goes; the bird is let go once a3 has run out.

**Place.** The image tracker carries the bird from picture to picture, from a patch of a part that a network has just seen and never of one that it followed itself. The way of the camera is measured from the whole picture and taken out, so what remains is the way of the bird. A course is laid through the places seen, each weighed by its error. What a network says is about an earlier picture: the bird goes back to where it was in that picture, is judged there, and goes the same way forward again. From the shutter time of `Flight from` on, 1/1250 s as it comes, the flight tier, the head is followed in every picture through a chain of pieces round it. A bird that is not found flies on by its course for 150 ms, or for as long as a3 says behind something that is known to cover it.

**Head and eye.** The networks often show two heads on a bird with open wings, the true one and the tip of a wing or the tail. `find_head()` keeps one place of the head on the bird. A head near it, or near where the picture has carried the last one, speaks for the place; one elsewhere speaks against it and takes over once nothing is left. While two heads contradict each other the frame is on the body. The eye comes and goes when the looks together say so: ten to one moves the frame. The frame stands on the eye, else on the head, else on the body.

**Distance.** The lens focuses where the frame stands. `bird_focus.c` pools the cells of the last pictures, line by line, and takes the layer that is frequent on the bird and rare around it. How far a cell scatters is learned from the cells of the bird itself, and every reading counts by its own scatter. A filter follows place and speed as a mixture of sitting, flying and turning; what a bird can do is set in metres and seconds and becomes a way of the lens through focal length and magnification. A reading far from the forecast is another layer and has to last. What lies nearer than the bird can have come is in front of it, and the lens passes it over.

**Search.** When the cells read nothing although the lens should be near enough for them, the lens is taken along its range at the pace at which the cells still get enough readings of every place. The blur that the examiner sees says how far off the bird can be, and with it where the search begins and ends. What the readings of the search agree on is the bird.

**The settings of the camera** steer the focus on birds as they do the stock one:

| Setting | What it does while the module leads |
| :--- | :--- |
| a3, blocked shot response 1 to 5 | Something else than the bird has to last 500, 700, 1000, 1400 or 2000 ms before the focus goes there, and a bird out of sight is held for as long |
| a3, subject motion | Steady: the filter expects half the change of speed (`STEADY`), so the lens runs smoother. Erratic: the full change (`SWING`) |
| Limiter, in the menu or on the lens | The lens is sent no farther than its ends. A bird beyond them is not in focus. With `FTZ focus limiter` on, the limiter of the menu holds for a lens on the FTZ too |
| a1, a2, release or focus first | The stock firmware releases as always, but by the answer of the module |

**The settings of the module** (`struct z8_bird_options`, 70 bytes of `AFOPT0/1.CFG`, all zero as it comes) stand on a page of the menu, and ten functions can go on a button in `f2`. The first 64 bytes of the record are what older firmware reads and writes; the rest lies behind them with a check sum of its own, so a card goes back and forth between versions and only loses the buttons that the older one does not know.

- **Dynamic-area AF** recognizes birds in the cells that its points on the display enclose: 3 × 3 at S, 5 × 5 at M, 11 × 9 at L. The module chooses the bird and focuses on it; without one it focuses on what lies under the points, the middle one first. The points stay on the display, and the frame of the bird is added to them in the size of what is recognized, eye, head or bird; the stock firmware takes one from a table for each of S, M and L. Each of the 20 places gives the stock result while the module does not lead.
- **120 a second**: the camera reads the phase cells with every picture of the live view, so the rate of the one is that of the other. `Screen 120 times/s` asks for the rate of C120 in every photo mode, as soon as the shutter time fits into 1/120 s. In a burst the camera leaves out a picture whose predecessor is still at work; `AF 120 times/s` keeps its cells and hands them on before the next one. For a lens on the FTZ the camera drops an order within 14 ms of the last; `FTZ AF 120 times/s` lets each go out.
- **The frame** is drawn for the picture that it lies on. The module keeps the way of the bird for the last pictures, and the display asks it by the time of its picture, so the frame neither runs ahead of the bird nor trails it.
- **VR for each tier**: the camera works out the mode in effect from its setting; there the mode of the tier takes the place of the setting, and from then on all is stock, a lens with a VR switch of its own included. The setting stays untouched and holds again with another subject or with the module switched off. The mode changes only while no photo is taken.
- **The focus limiter with a lens on the FTZ** is set on the stock page. The stock firmware cuts its orders for Z lenses alone, so `bird_lens.c` obeys the distances, and only while the module leads the lens. The page counts in steps of the lens, whose zero and ends an F lens does not tell; for such a lens it counts in parts of a dioptre instead, so every distance of the page can be set.

**In focus** is the answer of the module and not of the stock firmware, which asks only whether the lens stands where the reading is. The green frame, the dot in the finder and the release go by it. Yes: the part in the frame is in its box, and the lens, where it stands now, is off the place that the bird has reached by less than a sharp picture allows at this aperture, 13 um for each f-number, with what is not known about that place counted against it. No: while something else has the lens, while the focus tries a candidate, and while it waits for a bird that was just lost. Without a bird the answer is that of the stock firmware.

`rules/` is plain C without a call to the firmware; `bird_camera.h` is the only way from the module to the memory and the code of the camera.

**Networks.** `FWEXT/BIRDFIND.BIN` (finder, a body of PCNNP 744 for the main path) and `FWEXT/BIRDEXAM.BIN` (examiner, `BC2U` for Core 2) belong together: the header of the examiner names the finder it goes with. The same header says how the examiner is run and read (`struct bird_net` in `rules/bird.h`, at `0x200`). What a score is worth is measured on these two networks and stands in `rules/bird_tune.h`. The work memory may take up to 3,335,808 bytes, the file up to 3,735,552 bytes.

**Without it.** A missing or damaged file leaves the focus to the stock firmware. A look that fails or comes late does not: the rules go on with what they know. When built with `--disable bird-af`, `modules/bird-af/stub/bird_af_stub.c` answers 0 to the calls of the shared code, its hooks, its page and its functions in `f2` are left out, and birds are entirely those of the stock firmware.
