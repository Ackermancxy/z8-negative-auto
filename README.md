# Negative Auto · In-camera film inversion for the Nikon Z8

English · [简体中文](README.zh-CN.md) · [日本語](README.ja.md)

Photograph a color negative and let the Z8 analyze the JPEG. Negative Auto looks for unexposed film base and builds a 33×33×33 3D LUT for that frame. Load it through the camera's **Select LUT** menu to see the positive in the viewfinder or on the rear screen, then take a new JPEG with the LUT applied. The whole workflow runs in the camera.

**A note from the author.** I still don't have a decent film-copying setup. Getting the negative flat and the backlight even takes more fiddling than I'd like. Being able to check the positive on the camera saves me a trip back to the computer.

## Install

The photo picker, crop tools, and preview with color adjustments are available in the [v0.6.0-rc.1 test build](https://github.com/Ackermancxy/z8-negative-auto/releases/tag/v0.6.0-rc.1).

This plugin targets **Nikon Z8 C3.11 with Fenestra V71.7-r7** and its built-in 3D LUT support. Copy `negative_auto.wlm` into `FENESTRA/` on the memory card and restart the camera. Check **Setup Menu → Fenestra → Plugin Manager**. Keep the existing `lut.wlm`. To upgrade, replace the previous `negative_auto.wlm` in the same folder. [Download the WLM](https://github.com/Ackermancxy/z8-negative-auto/releases/latest/download/negative_auto.wlm) · [Release notes and checksum](https://github.com/Ackermancxy/z8-negative-auto/releases/latest)

## Use it on the camera

1. Set **Photo Shooting Menu → Select LUT** to **Off**. Photograph the negative with a steady backlight, leaving some unexposed film edge in the shot. For 35 mm film, include a row of sprocket holes and the orange strip beside it. Use sRGB and either JPEG or RAW+JPEG. A separate blank frame is unnecessary.
2. Open **Negative Auto → Sampling (取样调试) → Scan latest JPG (检测最新 JPG)**. The default mode checks DCIM on both cards. The page shows the chosen file and the progress of the search, read, decode, and analysis. Use the photo-slot setting to select A (CFexpress) or B (SD) manually.
3. Review the film-base RGB, sample count, and density range. Pick soft, standard, or high contrast, then choose **Export LUT (写出 LUT)**. The plugin writes a file named like `NC1_XXXXXXXX.cube` to `FENESTRA/LUTS/Negative-Auto/` on the card used by **Select LUT**.
4. Open **Photo Shooting Menu → Select LUT → Negative-Auto**, choose the new file, and take the positive JPEG. Rescan and generate a fresh LUT when the negative, backlight, exposure, or white balance changes.

After scanning, **Choose photo (选择照片)** lists up to 48 recent JPEGs from the scanned slots, grouped into pages. Each entry shows the slot, folder, and filename. Picking a file analyzes that frame again. The **Preview and color tuning (预览与色彩微调)** page offers brightness, warmth, green–magenta tint, and saturation. Open **View positive preview (查看转正预览)** to inspect the effect on the selected photo. Go back to change the settings and return to the preview. **Export LUT (写出 LUT)** includes the current adjustments and contrast.

### Crop a captured JPEG

Open **Auto crop (自动裁切)** after scanning or choosing a photo. Select **Image only (只保留画面)** to remove the detected film borders, or **Keep film edges and sprockets (保留片边和齿孔)** to retain the film strip and trim the detected holder. Use **View crop outline (查看裁切边框)** to check the result before saving. An edge without sufficient evidence stays in the picture.

**Save cropped JPG (另存裁切 JPG)** writes a separate copy to `FENESTRA/Negative-Auto-JPG/` on the source card, then reads the copy back to verify it. The crop works on baseline JPEG blocks without requantization. It rounds outward at block boundaries and preserves orientation. Other EXIF metadata and the embedded thumbnail are omitted. The crop preserves the selected JPEG's colors.

Originals are kept by default. Once a new crop has been saved and verified, **Delete original JPG (删除原图 JPG)** lets you confirm removal of that JPEG. The plugin checks that the original still matches the scanned file. Protected files and RAW files are kept.

### Manage LUT files

Open **Negative Auto → LUT Manager (LUT 管理)**, choose a folder and a file, then select **Delete selected LUT (删除所选 LUT)**. The confirmation displays the filename. You can browse the Negative-Auto folder, other top-level categories, and LUTs in the FENESTRA root. The picker supports pagination and refresh. To delete the active LUT, first set **Select LUT** to **Off**. After switching slots, return to the folder list to refresh it.

### How base sampling works

The plugin streams baseline JPEG data and accumulates color statistics at reduced resolution, so it can analyze a 45 MP frame without holding the decoded image in RAM. It looks for a continuous strip of orange film base with a clear transition into the picture, excludes open sprocket holes and outliers, and averages the remaining regions. A partly visible edge can provide enough evidence even when no holes are visible. The screen distinguishes continuous-film-edge results from weaker estimates. If the evidence is insufficient, retake the photo with more unexposed film edge visible.

The measured film base defines zero density. The plugin converts transmission to relative optical density in approximate linear RGB and implements a fixed-point version of metering and inversion informed by NegPy's neutral darkroom print model. Exposure, white balance, and the camera's JPEG processing all affect the result. The LUT transforms colors across the frame. Frame the negative as you want it to appear in the final image. The camera's LUT pipeline applies to the preview and JPEG, and leaves NEF data intact.

## Build from source

On Linux, install Git, Bash, Python 3, and Clang/LLD with AArch64 support. The build was verified with LLVM 21. The standalone WLM can be built without a Nikon firmware image.

```sh
git clone https://github.com/Ackermancxy/z8-negative-auto.git
cd z8-negative-auto
git clone https://github.com/YCX81/fenestra-z8.git r7-sdk
git -C r7-sdk checkout --detach 8d18ee5be3dab774b69e6034f6c20e57435cd72e
./build-wlm
```

The module is in `build/negative_auto.wlm`, with checksum and build details in `build/module.json`. Set `Z8_SDK` to use a writable SDK checkout at the same revision, or `Z8_PYTHON` to choose a Python executable. The build script stages the module source under `modules/negative_auto` in the SDK checkout.

Optional host regression tests use Clang and Pillow. With the SDK in place, run `./tests/run-workflow`. It generates two synthetic negatives and simulates the user interface and card I/O to test JPEG discovery, LUT export, and deletion. The same workflow was also exercised with a real 45 MP JPEG. The LUT Manager has passed host tests and is awaiting on-camera validation.

## Z8 emulation

Use YCX81's `z8-qemu` for an optional whole-camera boot probe. The test card includes the WLM and a synthetic negative. The public emulator passed the machine check, and the r7 guest rendered the native shooting overlay. The Negative Auto menu and LUT workflow still await whole-guest verification. [Setup and test commands](docs/z8-qemu.md)

The original module source is MIT-licensed. Dependencies and reference projects retain their own terms. [Dependencies, credits, and licenses](THIRD_PARTY_NOTICES.md)
