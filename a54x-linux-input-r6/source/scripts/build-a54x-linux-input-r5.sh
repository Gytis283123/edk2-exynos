#!/usr/bin/env bash
# Userspace + final package. Kernel driver build steps are documented separately.
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT"
OUT=out-a54x-linux-input-r5
mkdir -p "$OUT"
INIT=edk2-exynos/tools/linux-init
for script in minimal-init-input-r5.sh load-input-r5.sh input-snapshot-r5.sh touch-monitor-v1382.sh; do
  /bin/sh -n "$INIT/$script"
done
aarch64-linux-gnu-gcc -Os -static -nostdlib -fno-stack-protector -fno-builtin \
  -fno-pie -no-pie -ffunction-sections -fdata-sections \
  -fno-unwind-tables -fno-asynchronous-unwind-tables -DA54X_LINUX_INPUT_R5 \
  -Wl,--gc-sections,--build-id=none,-z,max-page-size=4096 -s \
  -Wall -Wextra -Werror -Wno-unused-function -o "$OUT/fbterm" "$INIT/fbterm.c"
python3 scripts/test-linux-input-inspect.py
python3 scripts/test-linux-input-r5.py
gcc -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
  -Wall -Wextra -Werror -Wno-unused-function -DA54X_LINUX_INPUT_R5 \
  -o "$OUT/renderer-regression-tests" scripts/test-render1382.c
"$OUT/renderer-regression-tests" "$OUT/renderer-regression-tests.json"
python3 scripts/audit-a54x-linux-input-r5.py
python3 scripts/package-a54x-linux-input-r5.py
python3 scripts/package-a54x-linux-input-r5.py --verify-only
