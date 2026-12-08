# Galaxy A54 LinuxInput-r6: Synaptics registration and loader fixes

Target: SM-A546B / A54X, Exynos 1380 S5E8835, minimal Linux from RAM.
Use the new `boot-a54x-linux-input-r6.tar` in Odin AP. The archive contains only
`boot.img`. The build scripts do not flash or write phone partitions.

## Findings

Android on the physical USB-connected SM-A546B confirms `synaptics_ts` bound to
`4-004b` under `11520000.hsi2c`. Its `sec_touchscreen` evdev device has ten MT
slots and X/Y ranges 0..4095. Android reports Volume Up through `gpio_keys`, and
Volume Down / Power through `s2mpu15-power-keys`. These observations confirm the
driver and wiring reference; they do not validate input in this Linux image.

Android's unrooted shell denies access to the main module directory, raw FDT,
kernel log, and firmware contents. Direct extraction of the protected stock
driver binaries was not possible. No Android module is blindly substituted:
R6 uses the existing matched kernel ABI and isolated vendor-source adaptations.

R5's monitor displayed `synaptics_ts driver not registered` whenever its sysfs
driver directory was absent, even before the loader reached it. The mandatory
settle/dwell delays alone exceeded 48 seconds before Synaptics, excluding actual
probe time and display acknowledgements. The real R5 stop point was not captured.
The original physical registration failure therefore remains UNCONFIRMED.

## Implemented changes

- Synaptics now loads immediately after `acpm-mfd-bus`, before the four PMIC key
  modules. All first 38 providers keep their order. Both actual symbol imports
  and explicit pre-softdeps are checked. No other module is removed.
- Display readiness, each exact module presentation acknowledgement, and the
  real `held=1 enabled=1` supply observation have a 60-second deadline. A missed
  gate stops loading and preserves the failure; it never bypasses the gate.
- A separate visible wait line shows the stage and elapsed time. The exact
  `LOADING <module>` token used for renderer acknowledgement remains unchanged.
- `/module-insert` records the actual numeric syscall errno and result. It uses
  `finit_module` with flags zero and falls back to `init_module` only on ENOSYS.
  It forwards the existing module parameters, including the panel identifier.
- Each attempted module retains its own checkpoint, insertion output and result
  under `/run/module-attempts`. A reporter observes slow initialization without
  killing it or inserting the same module again.
- The isolated Synaptics init logs `A54X_TOUCH register enter` and
  `A54X_TOUCH register return=<errno>`, and returns the original registration
  result. The probe, power, IRQ and reporting protocol are unchanged.
- The monitor distinguishes not attempted, loading, insertion failure,
  registered/unbound, and successful probe. A separate PMIC failure does not
  veto the existing one-time normal touch reprobe after its own dependencies load.
  That retry runs immediately after successful Synaptics insertion, before any
  independent PMIC key probe can block it.

The kernel, kernel configuration, packed DTB, UEFI boot route, firmware wrapper,
and prior releases are preserved. Only the reserved initramfs and its length/CRC
stamp change. The R5 touch axis and key edge fixes and read-only event recorder
remain included. No injected input, power-button shutdown action, firmware
reflash or speculative controller register writes are added.

## Physical validation

1. Flash the R6 TAR through the existing Odin AP workflow. Confirm
   **MINIMAL LINUX / INPUT-R6** on screen.
2. Watch the loading line and new wait line. Photograph the complete screen if
   it stops, including any numeric errno and module name. Normal startup takes
   time because every module must first be presented on the physical screen.
3. Once registered and ready, tap, drag and release, test all edges, then try two
   fingers and release them separately. Require genuine positions, tracking IDs,
   `BTN_TOUCH` and `SYN_REPORT` frames, with correct physical coordinate mapping.
4. Press/release Volume Up, Volume Down and Power ten times each. Require codes
   115, 114 and 116 with matching value 1/0 pairs. Use short presses.
5. Save RAM evidence before reboot if a console/export path is available:
   `/run/module-stage`, `/run/module-wait`, `/run/module-attempts`,
   `/run/module-failure`, `/run/input-runtime.log`, `/run/input-dmesg.log`,
   `/run/input-report.json`, `/run/input-events.jsonl`, and `/run/running.dtb`.
   This revision adds no USB transport or persistent storage requirement.

| Component | Android reference detection | R6 driver/static integration | R6 physical test |
| --- | --- | --- | --- |
| Touchscreen | Bound at 4-004b | PASS | NOT TESTED |
| Volume Up | gpio_keys / code 115 | PASS | NOT TESTED |
| Volume Down | s2mpu15-power-keys / code 114 | PASS | NOT TESTED |
| Power | s2mpu15-power-keys / code 116 | PASS | NOT TESTED |

Registration is an intermediate checkpoint. Only actual finger/key events can
complete the hardware objective. Android registration metadata and host/QEMU
fixtures are not physical R6 test results.

## Delivered artifacts and checks

The Odin AP archive is `boot-a54x-linux-input-r6.tar` (37,242,880 bytes),
containing only `boot.img` (37,232,640 bytes). SHA-256:

```text
1a10b86af5eb347ecd6775753d4cd797c7c119c55712088ab4ffcbdd7e05f447  boot-a54x-linux-input-r6.tar
08a7793e2e4ec338db95a7aaa8a9e06ffc5859d72040507b2db66e29faf05e7c  boot-a54x-linux-input-r6.img
```

The initramfs occupies 1,328,875 of the reserved 2,097,152 bytes, leaving
768,277 bytes free. Readback verifies the TAR member, boot wrapper, initramfs
length/CRC, compressed rootfs, every packed file and executable mode, static ARM
executables, and exact inherited BusyBox. All 43 modules pass import order,
pre-softdeps, symbol CRC, vermagic, duplicate export and compiled GKI policy
checks. The other 42 module binaries match R5 exactly. All 110 recorded R5 files
and the previous R4 image/archive retain their original hashes.

The monitor passed 78 lifecycle/safety checks across native fixtures and the
exact packaged ARM BusyBox under QEMU. The loader passed 12 scenarios with that
same BusyBox, including each gate timeout, blocked insertion, duplicate-run
protection, immutable error evidence, and touch retry before a blocked key probe.
Helper tests cover syscall flags, parameter forwarding, exact errno, and
ENOSYS-only fallback. Actual Synaptics init/macro tests preserve all seven tested
return values and one registration call; the final binary contains both markers.
The frontend, snapshot, event decoder and renderer checks passed, including
ASan/UBSan, ARM/QEMU decoder execution, bounded redraw, and unchanged-frame zero
scanout writes. These checks use fixtures rather than physical input.

The remaining blocker is a physical R6 boot and its loader/probe/event evidence.
The original failure cannot be attributed to firmware, IRQ wiring, or controller
protocol until that evidence shows where loading or probing stops. No physical
R6 touch or key success is claimed.

## Reproduce and inspect

From the project root in the configured Ubuntu-24.04 WSL environment:

```sh
python3 scripts/prepare-a54x-linux-input-r6.py
sudo python3 scripts/build-a54x-linux-touch-r6.py
python3 scripts/integrate-a54x-linux-input-r6.py
bash scripts/build-a54x-linux-input-r6.sh
python3 scripts/package-a54x-linux-input-r6.py --verify-only
```

The preparation script verifies the delivered R5 boot hashes and records hashes
of every R5 output. The driver build uses the existing matched WSL kernel cache,
temporarily overlays only its staged source inputs and restores them afterward.
Shared cache builds must run sequentially.

R6 source changes are isolated in the new loader/monitor/helper and build/test
scripts, the opt-in `A54X_LINUX_INPUT_R6` frontend branch, and the staged
registration patch. `driver-source` and `key-driver-source` include the inherited
R5 patches and provenance. No DTS/DTSI or kernel configuration changes are needed.

`SHA256SUMS`, `packaging-verification.json`, `module-audit.json`, the individual
test reports and `investigation-results.json` record artifact/source hashes,
checks and physical-validation limits. `final-verification.log` records final
package, source restoration, and prior-release preservation checks.
