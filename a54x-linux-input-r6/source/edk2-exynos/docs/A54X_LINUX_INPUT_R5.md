# Galaxy A54 LinuxInput-r5: touch and three physical keys

Target: SM-A546B / A54X, Exynos 1380 S5E8835, minimal Linux from RAM.
This image resumes the Linux input work. NativeInput-r4 is a separate UEFI test.
All previous images are preserved. No device is flashed by the build tools.

## Findings and changes

The actual packed device tree is the captured
`kernel-ref/sboot-fdt-recovery-v1360.dtb`, 442,684 bytes, embedded at payload
offset `0x2110000`. Its SHA256 is
`65be25ed868ac899e7360858c5a4a6c20cfe1c893de6acda07f1cf491dbf7e42`.
The nodes already describe the A54 inputs correctly enough to proceed without
speculative DT changes. The kernel and its configuration also remain unchanged.

| Component | Hardware / loaded DT node | Linux driver / config |
| --- | --- | --- |
| Touch | Synaptics S3907 family, device-specific firmware name `s3907_a54x.bin`; I2C address `0x4b` below HSI2C `0x11520000` | `synaptics_ts`, Samsung SEC input framework, Exynos HSI2C |
| Volume Up | `/gpio_keys/button@3`, GPA1 pin 0, active low, 15 ms debounce, code 115 | Built-in `gpio-keys`, `CONFIG_KEYBOARD_GPIO=y` |
| Volume Down | `/acpm_mfd_bus@11960000/s2mpu15mfd@1f/s2mpu15-keys/button@2`, code 114 | `s2mpu15-power-keys`, `CONFIG_KEYBOARD_S2MPU15_8835=m` |
| Power | Same parent, `button@1`, code 116 | Same PMIC key driver; normal `KEY_POWER` events |

Touch IRQ uses GPA0 pin 3. The touch IO and AVDD fixed supplies use GPM23 pin 0
and GPG1 pin 2. The captured node declares no reset GPIO. Controller identity and
wiring come from the device tree and vendor source; a live controller ID response
on this particular test boot is still required. No firmware reflash is performed.

The packed node is enabled (`status="ok"`). Its on-state pinmux assigns GPA0-3
to external interrupt function 15 with no pull; the off state is GPIO input with
no pull. The vendor driver requests a level-low, one-shot threaded interrupt.
`sec,max_coords=<4096 4096>` gives the driver's initial 0..4095 coordinate range.
The frontend reads the registered evdev axis ranges and maps them to the current
framebuffer width/height. No unverified swap or inversion is added; edge accuracy
and physical orientation still require the procedure below. A decoded copy of
the exact packaged tree is delivered as `a54x-running-tree-reference.dts`.

The unchanged configuration has `CONFIG_INPUT`, `CONFIG_INPUT_EVDEV`,
`CONFIG_INPUT_KEYBOARD`, `CONFIG_KEYBOARD_GPIO`, `CONFIG_PINCTRL_EXYNOS`,
`CONFIG_GPIOLIB` and `CONFIG_GPIOLIB_IRQCHIP` built in. `CONFIG_I2C_EXYNOS5`,
`CONFIG_TOUCHSCREEN_SYNAPTICS`, `CONFIG_MFD_S2MPU15_8835`,
`CONFIG_MFD_S2MPU16_8835` and `CONFIG_KEYBOARD_S2MPU15_8835` are modules.

The v13.82 rootfs contained 39 modules, but omitted the configured PMIC key
drivers. R5 adds `pmic_class.ko`, `s2mpu16_mfd.ko`, `s2mpu15_mfd.ko`, and
`s2mpu15_key_8835.ko`, including their real dependencies. S2MPU16 is needed by
the existing S2MPU15 IRQ notifier implementation under the unchanged config.

The vendor PMIC key IRQ handlers queued work using one mutable state per key.
A press followed by release before that work executes overwrites the press.
The isolated `A54X_RAMROOT_INPUT` variant publishes each edge directly in the
existing threaded IRQ callback. It retains input-core duplicate filtering and
does not invent an extra press on resume. The normal source branch is retained.
No shutdown action or hard-reset notifier is added.

The touch framework advertised legacy `ABS_X` / `ABS_Y` but did not synchronize
them from its actual multitouch slots. R5 calls the standard kernel
`input_mt_sync_frame()` before existing filled-frame/release synchronization in
the opt-in RAM-root variant. This derives legacy coordinates from real contacts.
The existing MT position, tracking ID, slot and `BTN_TOUCH` reporting remains.

Only `sec_common_fn.ko` changes among the inherited touch/provider modules.
Kernel sources are temporarily overlaid for builds and restored with hash
checks. Staged source copies and patches are included beside the artifacts.

## Touch registration blocker

The earlier screen message `synaptics_ts driver not registered` is an observation,
not a confirmed controller failure. Ordinary client-probe errors generally leave
the I2C driver registered. A missing driver can mean module loading has not reached
it, a preceding display/provider gate is waiting, or module insertion/init failed.
The loader preserves the current module/stage, failed insertion output and matching
kernel error. Its display hold remains in place because it protects the existing
working framebuffer while GPIO/regulator providers bind.

Every final module is checked against actual kernel/preceding-module exports,
symbol CRCs and vermagic. The compiled kernel's GKI lookup functions are checked
against the matched Image: both use zero-entry protection lists. These checks
rule out the inspected static ABI/policy issues; they do not prove runtime insertion.
The original registration failure cannot be resolved conclusively until the new
Linux boot provides its loader and kernel evidence.

## Runtime evidence

`/input-inspect` is a read-only evdev inspector. It rescans as devices appear and
requires exact bound-driver and device-tree ancestry for Synaptics, GPIO keys or
S2MPU15. Product names and event numbers alone do not qualify. It never injects,
grabs, or writes input events, and never turns `KEY_POWER` into a shutdown action.

Four visible header rows show Touch, VolUp, VolDown and Power. `absent` means no
matching open device; `bound` is discovery only. `NOT TESTED` remains until the
required event sequence is observed. The two counters are observed presses and
releases. Touch additionally requires movement before `events observed`.
This label reports event evidence, not physical validation. The JSON always
leaves `physical_verified=false` for operator review.

Files live only in RAM:

- `/run/input-events.jsonl`: literal evdev timestamps, type, code, name and value;
  current and previous files are bounded to approximately 256 KiB each.
- `/run/input-report.json`: matched ancestry, capabilities, ranges, press/release,
  movement, contact, repeat, duplicate, invalid-event and loss counters.
- `/run/input-summary`: the four atomic header rows.
- `/run/input-runtime.log`: input inventory, modules, IRQs, GPIO, I2C, deferred
  devices, loader stage and retained failure evidence.
- `/run/input-dmesg.log`: bounded kernel log snapshot.
- `/run/running.dtb`: the actual kernel-exported FDT when available. Kernel or
  EFI boot-time fixups may make its hash differ from the reference; compare the
  input subtrees and captured boot arguments before concluding the wrong DT ran.

The existing `/run/touch.log`, `/run/modules.log`, `/run/module-failure`,
`/run/module-first-failure`, `/run/touch-bind-details` and related logs remain.
Registration alone never makes a physical test pass. An available ADB endpoint
at `127.0.0.1:16384` was identified as a KVM/ACPI/Xiaomi virtual environment, not
the physical A54; none of its events count as phone evidence. The user reported
the physical A54 was still running NativeInput-r4 during this work.

## Physical test procedure

1. Use `boot-a54x-linux-input-r5.tar` in the existing Odin AP workflow. It contains
   only `boot.img`. Allow the inherited firmware hold and Linux module loading to
   finish. The desktop must show **MINIMAL LINUX / Input-r5**.
2. Photograph the entire screen, including the current loading/failure line and
   all four input rows. A loading line that stays unchanged identifies where
   execution stopped; a first-failure line identifies which insertion failed.
3. Press/release Volume Up ten times, then Volume Down ten times, then Power ten
   times separately. Use short presses, avoiding hardware force-restart gestures.
   Require matching `KEY_VOLUMEUP` (115), `KEY_VOLUMEDOWN` (114), `KEY_POWER` (116)
   value 1 and value 0, separated by real `SYN_REPORT` frames, with no phantom pairs.
4. Tap, continuously drag and release; repeat at every screen edge. Try two fingers
   and release them separately. Require actual positions, tracking IDs/slots,
   `BTN_TOUCH`, frame boundaries and release. Compare coordinate ranges and the
   displayed cursor with the physical target locations.
5. Save the RAM logs before reboot whenever a usable console/export path is
   available. The image adds no USB transport or persistent-storage support.
   A full-screen photograph remains useful if touch is unavailable.

Expected real event records include `EV_KEY KEY_VOLUMEUP=1/0` and
`EV_ABS ABS_MT_POSITION_X/Y`, `ABS_MT_TRACKING_ID=-1` on slot release, and
`EV_SYN SYN_REPORT`. These are expectations, not captured phone results.

## Reproduce

From the project root, in the configured Ubuntu-24.04 WSL environment:

```sh
# Build/stage the stock key dependency closure, then the isolated key-edge variant.
bash scripts/build-a54x-linux-keys-r5.sh
sudo python3 scripts/build-a54x-linux-key-edge-r5.py
# Build the isolated touch common module; kernel and configuration stay pinned.
sudo python3 scripts/build-a54x-linux-touch-r5.py
python3 scripts/test-a54x-linux-touch-r5.py
# Integrate the staged touch module and manifests, then build/check userspace/package.
python3 scripts/integrate-a54x-linux-input-r5.py
bash scripts/build-a54x-linux-input-r5.sh
python3 scripts/package-a54x-linux-input-r5.py --verify-only
python3 scripts/report-a54x-linux-input-r5.py
```

See the delivered source/provenance and logs for exact tool commands and results.
Shared cached kernel builds must run sequentially. The package retains the exact
v13.82 header, boot wrapper, FD, ESP, shims, kernel and DT. Only the reserved
2 MiB initramfs slot and its 256-byte length/CRC stamp change.

## Delivered build and source inventory

The finished Odin AP archive is `boot-a54x-linux-input-r5.tar`, 37,242,880 bytes,
containing only `boot.img`. SHA256:

```text
74b2c0b87f5e242fec3029255be90ef4a7330c616bb6a315dc4bb0f4723180f9
```

The raw image is 37,232,640 bytes. SHA256:

```text
6f205a9bef0c5e810eb8832d7f9d3eb1da72105e03e63223ff4ed87011c1a183
```

The initramfs uses 1,294,116 of 2,097,152 reserved bytes, leaving 803,036 bytes.
All 43 modules passed actual export/import ordering, 1,816 symbol CRC checks,
vermagic, duplicate-export and compiled GKI policy checks. Full archive readback
verified every rootfs entry, executable architecture, device nodes and symlinks,
the boot header, DT, kernel and all payload bytes outside the two reserved ranges.

Host ASan/UBSan tests passed for the actual touch reporting functions and kernel
MT helpers, including two contacts, handoff, release, edges and 2,200 repeated
frames. Actual PMIC callbacks reproduced the original lost-edge case and passed
45 press/release pairs with the fix. The recorder passed native sanitizers and
ARM64/QEMU tests, including event loss, same-position retouch and reopening.
Frontend tests passed header layout, untouched-frame rendering, stride padding,
reference rendering and bounded terminal output. The host-rendered preview is a
fixture, not a photo or captured phone events.

Source changes for this Linux revision are:

- `edk2-exynos/tools/linux-init/fbterm.c`: opt-in R5 header and layout.
- `edk2-exynos/tools/linux-init/linux-input-inspect.c`: read-only event recorder.
- `edk2-exynos/tools/linux-init/minimal-init-input-r5.sh`, `load-input-r5.sh`,
  `input-snapshot-r5.sh`: startup, existing loader integration and RAM snapshots.
- `out-a54x-linux-input-r5/driver-source/legacy-axis-fix.patch` and
  `key-driver-source/key-edge-fix.patch`: isolated driver fixes with staged sources.
  Other delivered touch patches are the inherited v13.82 baseline adaptations.
- `scripts/*r5.py`, `scripts/*r5.sh`, `test-linux-input-inspect.c` and
  `test-linux-input-inspect.py`: build, integration, audit, packaging and host checks.

No DTS/DTSI or kernel configuration is modified. `kernel.config` and the exact
reference DTB are included. `SHA256SUMS`, `packaging-verification.json`,
`module-audit.json`, driver build/provenance reports, individual test reports and
`investigation-results.json` provide exact artifact/source hashes and results.
`final-verification.log` records the final package and source-restoration checks.
The report also verifies that both previously delivered NativeInput-r4 artifacts
retain their original hashes.

## Hardware test report

| Component | Runtime detection | Driver build / static integration | Physical test |
| --- | --- | --- | --- |
| Touchscreen | NOT TESTED | PASS | NOT TESTED |
| Volume Up | NOT TESTED | PASS (existing built-in driver / DT) | NOT TESTED |
| Volume Down | NOT TESTED | PASS | NOT TESTED |
| Power | NOT TESTED | PASS | NOT TESTED |

The deliverable is an implemented, built and structurally verified input test
image. Successful physical A54 finger/key events remain the completion criterion.
The current blocker is access to a physical **LinuxInput-r5** boot: the phone is
running the UEFI r4 test and the connected ADB endpoint belongs to an emulator.
Initialization logs, IRQ delivery and real evdev events for this new image have
therefore not been captured. A Linux r5 boot and the complete header photograph
are the next required hardware evidence.
