#!/usr/bin/env bash
# Link only the stock physical-key dependency closure against the tested Image.
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
SRC="$ROOT/kernel-a54x/Kernel.tar/Kernel"
BUILD=/home/gycioc/a54x-v1372-kbuild
ORIGINAL=/home/gycioc/a54x
OUT="$ROOT/out-a54x-linux-input-r5"
mkdir -p "$OUT"
export PLATFORM_VERSION=13 TARGET_SOC=s5e8835 ARCH=arm64 LLVM=1 KBUILD_OUTPUT="$BUILD"
cmp "$ORIGINAL/arch/arm64/boot/Image" "$ROOT/kernel-ref/a54x-kernel-v1369.Image"
cmp "$ORIGINAL/.config" "$BUILD/.config"
cmp "$ORIGINAL/.config" "$ROOT/out-v1382-linux/kernel.config"
cmp "$ORIGINAL/vmlinux.symvers" "$BUILD/vmlinux.symvers"
if [ ! -e "$OUT/before-key-build-modules-only.symvers" ]; then
  cp -p "$BUILD/modules-only.symvers" "$OUT/before-key-build-modules-only.symvers"
fi
targets=(
  drivers/regulator/samsung/pmic/pmic_class.ko
  drivers/mfd/samsung/pmic/s2mpu16_mfd.ko
  drivers/mfd/samsung/pmic/s2mpu15_mfd.ko
  drivers/input/keyboard/samsung/pmic/s2mpu15_key_8835.ko
)
variant=()
if [ "${A54X_KEYS_EDGE:-0}" = 1 ]; then
  variant+=(CFLAGS_s2mpu15_key_8835.o=-DA54X_RAMROOT_INPUT)
  targets=(drivers/input/keyboard/samsung/pmic/s2mpu15_key_8835.lto.o "${targets[@]}")
fi
# This vendor tree reads KBUILD_EXTRA_SYMBOLS only for external modules. Its
# in-tree modpost input must explicitly include the pinned provider versions.
make -j"${JOBS:-8}" -C "$SRC" O="$BUILD" KBUILD_MIXED_TREE="$ORIGINAL" \
  "input-symdump=$ORIGINAL/vmlinux.symvers $ROOT/out-v1382-linux/modules-only.symvers" \
  ARCH=arm64 LLVM=1 WERROR=0 \
  KCFLAGS='-Wno-error=strict-prototypes -Wno-error=implicit-int -Wno-error=implicit-function-declaration -Wno-error=implicit-fallthrough -Wno-error=incompatible-pointer-types -Wno-error=int-conversion -Wno-error=unused-function -Wno-error=deprecated-non-prototype -Wno-error=missing-prototypes -Wno-error=enum-conversion -Wno-error=absolute-value -Wno-error=uninitialized' \
  "${variant[@]}" "${targets[@]}" > "$OUT/key-module-build.log" 2>&1 || {
    tail -n 100 "$OUT/key-module-build.log"
    exit 1
  }
for target in "${targets[@]}"; do test -s "$BUILD/$target"; done
cp -p "$BUILD/modules-only.symvers" "$OUT/key-build-modules-only.symvers"
cmp "$ORIGINAL/arch/arm64/boot/Image" "$ROOT/kernel-ref/a54x-kernel-v1369.Image"
cmp "$ORIGINAL/.config" "$BUILD/.config"
if [ "${A54X_KEYS_PREPARE:-1}" = 1 ]; then
  python3 "$ROOT/scripts/prepare-a54x-linux-keys-r5.py"
fi
