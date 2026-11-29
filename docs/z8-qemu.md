# Negative Auto on z8-qemu

These optional tests use the `nikon-z8-bringup` machine from YCX81's `z8-qemu` project. You need Linux, Python 3 with Pillow and NumPy, exfatprogs, permission to mount a loop image, and a locally built or extracted **V71.7-r7 MAIN**. The probe expects the 81,807,709-byte image with SHA-256 `362ee2a5491859a762b35ed8459cf22c212ae5babb38915daa15e3b801533c8a`. Keep MAIN and the r7 runtime files local. [z8-qemu build guide](https://github.com/YCX81/z8-qemu/tree/7e1d0d80a88d10ea72dec2cbc56abf01fb53e12d) · [Fenestra r7 runtime and build guide](https://github.com/YCX81/fenestra-z8/tree/8d18ee5be3dab774b69e6034f6c20e57435cd72e)

From the Negative Auto repository, with a built emulator and the r7 files above, set these paths and run the probes.

```sh
Z8_QEMU_SRC=/path/to/z8-qemu
Z8_QEMU_BIN=/path/to/qemu-system-aarch64
R7_MAIN=/path/to/r7.main
R7_CARD_FILES=/path/to/r7/FENESTRA
WLM=build/negative_auto.wlm

python3 "$Z8_QEMU_SRC/tests/check_z8_machine.py" --qemu "$Z8_QEMU_BIN"
./tests/prepare-z8-qemu-card "$Z8_QEMU_SRC" "$R7_CARD_FILES" "$WLM" virtual-card
./tests/probe-z8-qemu --source "$Z8_QEMU_SRC" --qemu "$Z8_QEMU_BIN" \
  --firmware "$R7_MAIN" --card virtual-card/card.raw --output z8-probe
```

The first command verifies the emulator without firmware. The second creates a sparse exFAT image using the upstream card helper, adds the local runtime files and WLM, and generates a synthetic negative at `DCIM/100NCZ_8/DSC_0001.JPG`. It unmounts the virtual partition after writing and records its exFAT file catalog. The third boots the verified r7 MAIN using a private copy of the prepared image. It reuses the upstream MCU key route, sends the wake and two MENU contacts, and saves the guest log and screenshots under `z8-probe/guest/`. Both output directories must be new. Use `--menu-actions` to try a comma-separated sequence of `menu`, `up`, `down`, `left`, `right`, and `j` contacts.

## Results so far

The public machine model passed its synthetic machine check. The guest accepted the r7 boot checkpoints, produced virtual sensor frames, rendered the shooting overlay, and opened Nikon's native Photo Shooting Menu on the second MENU contact. Reading the virtual card after shutdown confirmed that Fenestra wrote its boot flag there and the Negative Auto WLM still matched the release binary byte for byte. The upstream r7 receipts record successful Fenestra menu and LUT checks on a different QEMU build. [Upstream r7 test receipts](https://github.com/YCX81/fenestra-z8/tree/8d18ee5be3dab774b69e6034f6c20e57435cd72e/research/z8-live/build-tools/livediag/feat-onemov/v71r7-lut-preview/tests/verify_qemu_final/results)

Whole-guest acceptance for Negative Auto requires the Fenestra menu to list the module, the scan to select the virtual card's JPEG, the export to create a 33×33×33 cube under `FENESTRA/LUTS/Negative-Auto/`, and the manager to remove the selected inactive LUT while preserving the other files. The host workflow tests already exercise these operations with simulated services.
