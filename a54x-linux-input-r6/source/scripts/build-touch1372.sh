#!/usr/bin/env bash
# Link the cached touchscreen dependency closure against the original kernel.
set -euo pipefail
ROOT=/mnt/c/Users/gycioc/Documents/EDK2-A54X
SRC="$ROOT/kernel-a54x/Kernel.tar/Kernel"
OUT=/home/gycioc/a54x-v1372-kbuild
ORIGINAL=/home/gycioc/a54x
LOG="$ROOT/out-v1372-linux/touch-only-build.log"
export PLATFORM_VERSION=13 TARGET_SOC=s5e8835 ARCH=arm64 LLVM=1 KBUILD_OUTPUT="$OUT"
cmp "$ORIGINAL/arch/arm64/boot/Image" "$ROOT/kernel-ref/a54x-kernel-v1369.Image"
cmp "$ORIGINAL/.config" "$OUT/.config"
test -s "$ORIGINAL/vmlinux.symvers"
if ! cmp -s "$ORIGINAL/vmlinux.symvers" "$OUT/vmlinux.symvers"; then
  cp -p "$ORIGINAL/vmlinux.symvers" "$OUT/vmlinux.symvers"
fi
mapfile -t targets < <(python3 -c 'import json,sys; d=json.load(open(sys.argv[1])); assert not d["unresolved"]; print("\n".join(d["modules"]))' "$ROOT/out-v1373-linux/touch-dependency-scan.json")
test "${#targets[@]}" -gt 0
printf 'Linking %s cached modules with %s jobs against the original kernel.\n' "${#targets[@]}" "${JOBS:-8}"
make -j"${JOBS:-8}" -C "$SRC" O="$OUT" KBUILD_MIXED_TREE="$ORIGINAL" ARCH=arm64 LLVM=1 WERROR=0 KCFLAGS='-Wno-error=strict-prototypes -Wno-error=implicit-int -Wno-error=implicit-function-declaration -Wno-error=implicit-fallthrough -Wno-error=incompatible-pointer-types -Wno-error=int-conversion -Wno-error=unused-function -Wno-error=deprecated-non-prototype -Wno-error=missing-prototypes -Wno-error=enum-conversion -Wno-error=absolute-value -Wno-error=uninitialized' "${targets[@]}" > "$LOG" 2>&1 || { tail -n 120 "$LOG"; exit 1; }
for target in "${targets[@]}"; do test -s "$OUT/$target"; done
printf 'Built %s module files.\n' "${#targets[@]}"
tail -n 35 "$LOG"
