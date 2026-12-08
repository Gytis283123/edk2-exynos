#!/usr/bin/env bash
# Called by the Python wrapper while it holds the shared cache/source lock.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
SRC="$ROOT/kernel-a54x/Kernel.tar/Kernel"
CACHE=/home/gycioc/a54x-v1372-kbuild
ORIGINAL=/home/gycioc/a54x
LOG="$ROOT/out-a54x-linux-input-r5/touch-module-build.log"
export PLATFORM_VERSION=13 TARGET_SOC=s5e8835 ARCH=arm64 LLVM=1 KBUILD_OUTPUT="$CACHE"
cmp "$ORIGINAL/arch/arm64/boot/Image" "$ROOT/kernel-ref/a54x-kernel-v1369.Image"
cmp "$ORIGINAL/.config" "$CACHE/.config"
cmp "$ORIGINAL/.config" "$ROOT/out-v1382-linux/kernel.config"
cmp "$ORIGINAL/vmlinux.symvers" "$CACHE/vmlinux.symvers"
# Pin preceding providers for in-tree modpost; exclude the rebuilt module's
# old exports so modpost checks its new definitions normally.
python3 - "$ROOT/out-v1382-linux/modules-only.symvers" "$ROOT/out-a54x-linux-input-r5/touch-provider.symvers" <<'PY'
from pathlib import Path
import sys
source, target = map(Path, sys.argv[1:])
target.write_text(''.join(row + '\n' for row in source.read_text().splitlines()
                          if row.split()[2] != 'drivers/input/sec_input/sec_common_fn'))
PY
make -j"${JOBS:-4}" -C "$SRC" O="$CACHE" KBUILD_MIXED_TREE="$ORIGINAL" \
  "input-symdump=$ORIGINAL/vmlinux.symvers $ROOT/out-a54x-linux-input-r5/touch-provider.symvers" \
  ARCH=arm64 LLVM=1 WERROR=0 \
  KCFLAGS='-Wno-error=strict-prototypes -Wno-error=implicit-int -Wno-error=implicit-function-declaration -Wno-error=implicit-fallthrough -Wno-error=incompatible-pointer-types -Wno-error=int-conversion -Wno-error=unused-function -Wno-error=deprecated-non-prototype -Wno-error=missing-prototypes -Wno-error=enum-conversion -Wno-error=absolute-value -Wno-error=uninitialized' \
  'CFLAGS_sec_common_fn.o=-DA54X_RAMROOT_TOUCH' \
  drivers/input/sec_input/sec_common_fn.lto.o drivers/input/sec_input/sec_common_fn.ko \
  > "$LOG" 2>&1 || { tail -n 80 "$LOG"; exit 1; }
test -s "$CACHE/drivers/input/sec_input/sec_common_fn.ko"
cmp "$ORIGINAL/arch/arm64/boot/Image" "$ROOT/kernel-ref/a54x-kernel-v1369.Image"
cmp "$ORIGINAL/.config" "$CACHE/.config"
cmp "$ORIGINAL/.config" "$ROOT/out-v1382-linux/kernel.config"
tail -n 15 "$LOG"
