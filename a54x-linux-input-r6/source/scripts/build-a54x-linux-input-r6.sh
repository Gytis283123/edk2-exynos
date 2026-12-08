#!/usr/bin/env bash
# Stage/build drivers separately first. This builds userspace and verifies the package.
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT"
OUT=out-a54x-linux-input-r6
INIT=edk2-exynos/tools/linux-init
mkdir -p "$OUT"
MODE=${1:-all}
case "$MODE" in all|--userspace-only|--finish) ;; *) exit 2 ;; esac
if [ "$MODE" != --finish ]; then
for script in minimal-init-input-r6.sh load-input-r6.sh input-snapshot-r6.sh touch-monitor-input-r6.sh; do
  /bin/sh -n "$INIT/$script"
done
aarch64-linux-gnu-gcc -Os -static -nostdlib -fno-stack-protector -fno-builtin \
  -fno-pie -no-pie -ffunction-sections -fdata-sections \
  -fno-unwind-tables -fno-asynchronous-unwind-tables -DA54X_LINUX_INPUT_R6 \
  -Wl,--gc-sections,--build-id=none,-z,max-page-size=4096 -s \
  -Wall -Wextra -Werror -Wno-unused-function -o "$OUT/fbterm" "$INIT/fbterm.c"
python3 scripts/test-linux-input-inspect.py --out "$OUT"
python3 scripts/test-linux-input-r6.py
gcc -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
  -Wall -Wextra -Werror -Wno-unused-function -DA54X_LINUX_INPUT_R6 \
  -o "$OUT/renderer-regression-tests" scripts/test-render1382.c
"$OUT/renderer-regression-tests" "$OUT/renderer-regression-tests.json"
fi
if [ "$MODE" = all ]; then
  python3 scripts/test-a54x-linux-loader-r6.py
  python3 scripts/test-a54x-linux-monitor-r6.py
fi
if [ "$MODE" != --userspace-only ]; then
python3 scripts/audit-a54x-linux-input-r6.py
python3 scripts/package-a54x-linux-input-r6.py
python3 scripts/package-a54x-linux-input-r6.py --verify-only
python3 scripts/report-a54x-linux-input-r6.py
fi
