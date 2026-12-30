# Negative Auto — scanning film and exporting LUTs

[简体中文](negative-auto.zh-CN.md) · [3D LUT controls](features-and-usage.md) · [Build instructions](ai-build-prompt.md)

This experimental module is off by default. Build with `--enable negative-auto`, switch to photo mode and open **Setup → Z8 Extensions → 3D LUT Grading → Negative Auto**. Turn on **3D LUT Master** first. The module reads existing JPGs. It never releases the shutter or edits an existing photo. No extra model is required.

## Scan a roll

1. Keep the light, exposure and white balance fixed. Turn off **Still JPEG** grading and other effects before calibration. Use JPG or NEF + JPG. With two cards, save the JPG on the active card containing `FWEXT/`. NEF alone cannot supply the in-camera thumbnail.
2. Photograph a frame with tonal detail and a clean strip of unexposed, developed film. The orange film between the picture and the perforations is useful. Keep lettering, the holder and the backlight through holes away from the sample area. Avoid clipping red. Wait for the card write to finish.
3. Set **Film** to **Color**, or **B&W** for monochrome without tint correction. Set **From newest** to 1 for the last shot.
4. Press right once on **Auto + save LUT**. Wait for **Saved FWEXT/NEG01.cube** or another file number on the next row. A source photo number alone does not confirm a save. Move the cursor up and down if the row needs a refresh. Another successful run creates another file.
5. For file export alone, stop here. To inspect the result, turn on **Apply LUT** and **Viewfinder Preview** one level up. To make a positive JPG, enable **Still JPEG**, shoot again and check playback. Keep processed positives out of the calibration set.
6. Reuse the print for the same roll and lighting. Recalibrate after changing stock, light, exposure or white balance. Select **Exit / restore** to leave film mode. This can restore a previous regular LUT. Switch off the master for ungraded shooting and restore your usual Picture Control, white balance and exposure.

## When there is no usable edge

Use the same light, exposure and white balance for both pictures. Take A with clean blank film filling the center, then B with a detailed image. Do not take any intervening pictures.

| Step | Operation | Result |
| --- | --- | --- |
| 1 | Set **Recent JPGs** to at least 3, **From newest** to 2. Run **Sample JPG center**. | Base from A, no scene metering yet |
| 2 | Stay on the same roll. Select 1, then **Keep base + meter JPG**. | Base from A, tone from B |
| 3 | Preview, fine-tune and use **Save current LUT**. | Save without measuring again |

For a single bordered negative, use **Measure only** to try it before saving. Recent counts are 1, 3 (default), 5, 10, 20 and 48. Set the count before the index. Auto sorts by camera directory and file numbers, filters unusable inputs and looks for a similar base in a strict majority of valid candidates. It uses one representative image. Pick a single index if the group is ambiguous.

## Fine-tune and reuse

- **RGB / tone / undo** gives four temporary roll slots, contrast, exposure, tone reset while keeping the base, and one-step undo. Save before a card change or shutdown. Going back one page leaves the film session available.
- Under **Color and base**, try Tint +1 for green, Warmth +1 for blue or lower saturation for strong skin tones. Adjust exposure before shadows and highlights. Change one value at a time, reapply and compare. Warmth, tint, saturation, shadows and highlights wrap from +4 to −4.
- **RGB step** affects only Base R/G/B. Choose +1, −1, +5 or −5 within the channel range 12–254. After editing a base, keep it and re-meter before manual color edits. Cast removal has Off, Normal and High settings. Color adjustments do not apply in B&W.
- In color, the module tries a print and samples a 16 × 16 grid. It needs at least 12 near-neutral points in at least two quadrants before it adjusts tint using the median green excess over the red/blue mean. The result ranges from 0 to +4. Single-color scenes, colored lighting and red clipping can mislead the estimate. Metering again recalculates tint. **Use Save current LUT after manual edits.**
- Each 33³ LUT has 35,937 nodes. Select the file in **Photo Shooting Menu → Select LUT** under the root LUTs. You can also back up and move it to `FWEXT/LUTS/Negative/` to use a category. If a cached list is stale, wait for writes to finish and restart normally.

## Troubleshooting

| Symptom | Check |
| --- | --- |
| No entry | Check the plan for negative-auto, lut-3d and CJK fonts, then the active card and safe bypass flag |
| Preset or fixed tone | Selecting a mode alone does not measure or save |
| JPG not found or unusable thumbnail | Check card, index and original camera JPG. Only the Exif IFD1 baseline JPEG thumbnail within the first 69,632 bytes is decoded, with 4:2:2 or 4:2:0 sampling. Edited files may lack it |
| Use negative JPG, No base or Pick one JPG | Disable grading, exclude positives and mixed rolls, try the two-shot method. Very faint masks can be rejected |
| Estimated R or too little contrast | Reduce exposure to protect red. Meter a detailed scene instead of blank film |
| Busy, timeout or low memory | The scan has a 30-second limit. OK on the status row requests cancellation. A save already committing can still finish. Try one picture and check the card |
| All slots full or Save failed | Check free space and write access. Slots 01–99 skip both existing .cube and .TMP names. Let writes finish before removing the card. Back up old files and keep models and settings |

## Build from source

From the repository root, follow the [toolchain guide](ai-build-prompt.md) for Python dependencies and LLVM. Supply your own stock Z8 C 3.11 file. Replace the example paths and use fresh output directories. Stop on any failed check.

```bash
stock=/path/to/Z_8_0311.bin
out=/tmp/z8-film
python3 -B compat/nfp/packager.py --probe-toolchain
python3 -B compat/nfp/packager.py --check-stock "$stock"
python3 -B verify.py --audit-source
python3 -B build.py --check-paths --profile full
python3 -B build.py --check-paths --profile core-no-lut
python3 -B build.py --check-paths --profile full --enable negative-auto
python3 -B -m unittest discover -s tests -v
bash tests/run_host_c_tests.sh
```

Use the standard module selector. The default full profile omits this module. Do not combine it with `core-no-lut`, `--disable lut-3d` or `--skip-fontzh`.

```bash
python3 -B compat/nfp/packager.py --patch --stock "$stock" \
  --output "$out/Z_8_0471.bin" --profile full --enable negative-auto \
  --version 04.71 --tag p3 --dry-run
python3 -B compat/nfp/packager.py --patch --stock "$stock" \
  --output "$out/Z_8_0471.bin" --profile full --enable negative-auto \
  --version 04.71 --tag p3
python3 -B verify.py --check-package "$out/Z_8_0471.bin"
```

For all four NFP groups, use a separate unmodified NikonFirmwarePatch v0.5.2 checkout outside this repository and the following alternative. Confirm the effective groups, modules, fonts and version in the dry run before building.

```bash
nfp=/path/to/NikonFirmwarePatch
out=/tmp/z8-film-nfp
python3 -B compat/nfp/packager.py --list --with-nfp "$nfp"
python3 -B build.py --plan --profile full --enable negative-auto --with-nfp "$nfp"
groups=video-recording,log-colour,still-photo-tools,raw-precapture
python3 -B compat/nfp/packager.py --patch --stock "$stock" \
  --output "$out/Z_8_0471.bin" --profile full --enable negative-auto \
  --with-nfp "$nfp" --groups "$groups" --version 04.71 --tag p3 --dry-run
python3 -B compat/nfp/packager.py --patch --stock "$stock" \
  --output "$out/Z_8_0471.bin" --profile full --enable negative-auto \
  --with-nfp "$nfp" --groups "$groups" --version 04.71 --tag p3
python3 -B verify.py --check-package "$out/Z_8_0471.bin"
```

Inspect `stage3/negative-auto.json`, `ownership.json` and the package verification report. Use a new directory as `--output` to retain the intermediate reports. With a single .bin destination some artifacts may be temporary. Follow upstream card preparation only after all checks pass. A zero-byte `FWEXT/SAFE.FLAG` and legacy directory handling retain the normal safe bypass. With NFP, restore the photo image area to **FX** before returning to stock 3.11. Package validation cannot establish camera compatibility.

## Offline export

The optional Chinese-language CLI uses a C11 compiler, Python 3 and Pillow. NEF input also needs LibRaw's `dcraw_emu`. Its rendering may differ from in-camera JPG. These examples use automatic measurement, a separate blank frame, manual RGB and monochrome respectively.

```bash
tools=modules/negative-auto/tools
bash "$tools/build.sh" "$tools/negative-engine"
"$tools/negative-auto" --help
"$tools/negative-auto" FRAME.JPG --green-fix -o RollA.cube
"$tools/negative-auto" FRAME.JPG --reference BASE.JPG --green-fix -o RollB.cube
"$tools/negative-auto" FRAME.JPG --base 234,156,76 --tint 1 --warmth 1 -o Trial.cube
"$tools/negative-auto" BW.JPG --mono -o Mono.cube
```

Use an existing local directory with hard-link support. The basename accepts 1–26 ASCII letters, digits, underscores or hyphens. Existing files are protected. Copy the result to the card after exporting. Use `--center` for center sampling only or `--fixed` for fixed tone. Do not combine `--green-fix` with monochrome, fixed tone, center-only sampling or a nonzero manual tint. The engine reparses each cube with the camera parser before publishing it.

## Integration and regression

The native manifest uses automatic feature-zone placement with no private ROM bank, stock hook or fixed address. Menu and worker share the existing LUT ticket and media epoch. Scan scratch is bounded below 304 KiB. Export writes a temporary file, then renames it. An interrupted write may leave a .TMP file, which future saves skip.

Run `bash modules/negative-auto/tests/check-math.sh` and `bash modules/negative-auto/tests/check-menu.sh` for focused checks. Both run under the normal host C suite. In QEMU, check no card, safe bypass, active card, restart, two consecutive saves and restoration of a regular LUT. On hardware, also check two slots, standby, live preview, still output and other modules together. Keep stock firmware, personal photos and models out of the repository.
