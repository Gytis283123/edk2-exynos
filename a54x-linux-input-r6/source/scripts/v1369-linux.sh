#!/bin/bash
# v13.69: the boot was never blocked on the initramfs.
#
# v13.67's photo ends in "[DEFEX] Signature mismatch." on PID 1, and the line
# before it is console_on_rootfs()'s "Warning: unable to open an initial
# console." - not a VFS panic.  That pair says two things at once:
#
#   * init_eaccess("/init") returned 0, because prepare_namespace() - and the
#     mount_block_root() panic v13.66 printed - never ran.  The rootfs has an
#     /init: the 2 MiB newc archive this payload hands over WAS unpacked, so
#     the /chosen range, the allocated copy and the stamp are all doing their
#     jobs, and GATE 0x0306 is a checksum disagreement about bytes the kernel
#     read correctly anyway.
#   * DEFEX panicked.  kernel_init_freeable() ends with defex_load_rules(), and
#     security/samsung/defex_lsm/core/defex_rules_proc.c panics unless
#     boot_state_unlocked is set.  Exactly one function writes that flag,
#     verifiedboot_state_setup() in defex_lsm.c, and it is the __setup handler
#     for "androidboot.verifiedbootstate=" - with the value "orange", compared
#     for sizeof("orange") bytes.
#
# So the command line gains androidboot.verifiedbootstate=orange, plus
# androidboot.warranty_bit=1 for the stock-like "Warranty bit setup" line.  Both
# handlers print their verdict early in the boot ("Device is unlocked and DEFEX
# will be disabled"), which is the cheapest proof that the token arrived.
#
# The archive also gains the device nodes it was missing.  console_on_rootfs()
# opens /dev/console before PID 1 exists, and the dev/ directory this rootfs
# shipped was empty, so the warning above was printed and PID 1 started with
# closed stdin/stdout/stderr.  dev/console (5:1), dev/null (1:3), dev/zero
# (1:5), dev/tty (5:0) and dev/kmsg (1:11) are now real char-device entries
# (root.dev), and /init mounts devtmpfs first and only then picks /dev/kmsg.
# Every "A54X INIT-<n>" record therefore reaches printk, and printk still
# reaches the efifb bootconsole keep_bootcon left registered: with DEFEX gone
# the next photo should be the first user-space text this port ever painted.
#
# Unchanged from v13.67: the payload layout (FD base 0x800C1000, kernel at
# RVA 0x1090000, DTB at 0x2110000, stamp at 0x217FF00, archive at 0x2180000),
# the ESP, the boot image header, the allocated LoaderData slot below
# 0xB0000000, the three gate checksums and the two-word root token.
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
. "${ROOT}/scripts/windows-env.sh"

X="${TC}/aarch64-none-linux-gnu-"
[ -x "${X}gcc" ] || { echo "no cross gcc: ${X}gcc"; exit 1; }

KERNEL="${ROOT}/kernel-ref/a54x-kernel-v1369.Image"
PACKED="${ROOT}/kernel-ref/a54x-kernel-v1369.Image.efi"
DTB="${ROOT}/kernel-ref/sboot-fdt-recovery-v1360.dtb"
[ -f "${DTB}" ] || { echo "no v13.60 tree: ${DTB}"; exit 1; }
TIA="${ROOT}/edk2-exynos/Common/edk2/BaseTools/Source/C/bin/TianoCompress.exe"
LINUX_INIT="${ROOT}/edk2-exynos/tools/linux-init"
BB="${ROOT}/workspace/busybox-1.36.1/busybox"
[ -f "${BB}" ] || BB="${LINUX_INIT}/busybox"
[ -f "${KERNEL}" ] || { echo "no kernel: ${KERNEL}"; exit 1; }
[ -f "${DTB}" ] || { echo "no dtb: ${DTB}"; exit 1; }
[ -x "${TIA}" ] || { echo "no TianoCompress: ${TIA}"; exit 1; }
[ -f "${BB}" ] || { echo "no static busybox: ${BB}"; exit 1; }
[ -f "${LINUX_INIT}/init.sh" ] || { echo "no init script: ${LINUX_INIT}/init.sh"; exit 1; }
[ -f "${LINUX_INIT}/root.dev" ] || { echo "no device list: ${LINUX_INIT}/root.dev"; exit 1; }

cd "${ROOT}/edk2-exynos"
echo "=== v13.69 DEBUG linux handoff build $(date) ==="
echo "branch $(git branch --show-current) at $(git describe --tags --always)"
GITCOMMIT="$(git describe --tags --always 2>/dev/null || echo unknown)"
mkdir -p Common/edk2/Conf
cp tools/build_rule.txt tools/tools_def.txt Common/edk2/Conf/
export PYTHONPATH="${EDK_TOOLS_PATH}/Source/Python"

_SIMPLE_INIT="${ROOT}/edk2-exynos/GPLDrivers/Library/SimpleInit"
mkdir -p "${_SIMPLE_INIT}/build" "${_SIMPLE_INIT}/root/usr/share/locale"
for i in "${_SIMPLE_INIT}/po/"*.po; do
[ -f "${i}" ] || continue
_name="$(basename "${i}" .po)"
mkdir -p "${_SIMPLE_INIT}/root/usr/share/locale/${_name}/LC_MESSAGES"
msgfmt -o "${_SIMPLE_INIT}/root/usr/share/locale/${_name}/LC_MESSAGES/simple-init.mo" "${i}" || true
done
_SI_BUILD="${_SIMPLE_INIT}/build"
_SI_ROOT="${_SIMPLE_INIT}/root"
gcc -Wall -Wextra -Werror -g -I"${_SIMPLE_INIT}/include" \
"${_SIMPLE_INIT}/src/host/rootfs.c" -o "${_SI_BUILD}/assets"
"${_SI_BUILD}/assets" "${_SI_ROOT}" "${_SI_BUILD}" assets_rootfs
rm -f "${_SI_BUILD}/rootfs_data.o"
( cd "${_SI_BUILD}" && "${X}gcc" -r -Wl,-b,binary -o rootfs_data.o rootfs.bin )
"${X}readelf" -h "${_SI_BUILD}/rootfs_data.o" | grep -q AArch64 || {
echo "rootfs_data.o is not AArch64"; exit 1; }
echo "rootfs_data.o $(stat -c%s "${_SI_BUILD}/rootfs_data.o") bytes, AArch64"

# The root filesystem the kernel gets. Static BusyBox plus the /init script;
# the applet symlinks come from root.links and the device nodes from root.dev,
# because a Windows host can create neither of them in the tree itself, so
# mkrootfs.py emits the cpio symlink and char-device entries by hand.
"${X}readelf" -h "${BB}" | grep -q AArch64 || { echo "busybox is not AArch64"; exit 1; }
if "${X}readelf" -l "${BB}" | grep -q INTERP; then
echo "busybox is dynamically linked - rebuild with CONFIG_STATIC=y"; exit 1
fi
RF="${LINUX_INIT}/root"
rm -rf "${RF}"
mkdir -p "${RF}/bin" "${RF}/sbin" "${RF}/dev" "${RF}/proc" "${RF}/sys" "${RF}/tmp" "${RF}/etc" "${RF}/run"
cp "${BB}" "${RF}/bin/busybox"
cp "${LINUX_INIT}/init.sh" "${RF}/init"
cp "${LINUX_INIT}/fbtext" "${RF}/fbtext"
chmod 0755 "${RF}/init" "${RF}/bin/busybox" "${RF}/fbtext"
python "${LINUX_INIT}/mkrootfs.py" "${RF}" \
"${LINUX_INIT}/initramfs.cpio" "${LINUX_INIT}/initramfs.len" 0x200000 \
--links "${LINUX_INIT}/root.links" --devices "${LINUX_INIT}/root.dev" \
--exec init --exec bin/busybox --exec fbtext --format cpio
INITRD_SIZE=$(stat -c%s "${LINUX_INIT}/initramfs.cpio")
echo "initramfs ${INITRD_SIZE} bytes (slot 0x200000), busybox $(stat -c%s "${BB}") bytes"
[ "${INITRD_SIZE}" -le 2097152 ] || { echo "initramfs does not fit the slot"; exit 1; }

python "${EDK_TOOLS_PATH}/Source/Python/build/build.py" \
-s -n 0 -a AARCH64 -t GCC5 -b DEBUG \
-p "${ROOT}/edk2-exynos/Platform/Samsung/exynos1380/a54x.dsc" \
-D FIRMWARE_VER="${GITCOMMIT}" -D USE_UART=0 -D FIX_CLANG=0 \
-D NO_EXCEPTION_DISPLAY=0 -D FD_BASE=0x800C1000 -D FD_SIZE=0x00700000 \
-D ENABLE_LINUX_UTILS=
FD="workspace/Build/a54x/DEBUG_GCC5/FV/EXYNOS1380_UEFI.fd"
[ -f "${FD}" ] || { echo "no FD: ${FD}"; exit 1; }

"${TIA}" -e -o "${PACKED}" "${KERNEL}"
python tools/mkesp.py tools/esp-payload esp-v1369.img --size 0x43EE00 --mode linux
rm -f tools/BootShim/BootShim.elf tools/BootShim/BootShim.bin
make -C tools/BootShim CROSS_COMPILE="${X}" \
UEFI_BASE=0x800C1000 UEFI_SIZE=0x00700000 \
SHAPE_MODE=1 ENTRY_RVA=0x2100000 >/dev/null
python tools/make-pe-wrap.py tools/pe-header-template.bin \
tools/BootShim/BootShim.bin "${FD}" uefi-a54x-v1369-linux-kernel \
0x2100000 0x2380000 --esp esp-v1369.img 0x711000 \
--file "${PACKED}" 0x1090000 --file "${DTB}" 0x2110000 \
--file "${LINUX_INIT}/initramfs.len" 0x217FF00 \
--file "${LINUX_INIT}/initramfs.cpio" 0x2180000
python tools/mkbootimg.py --header_version 4 --pagesize 4096 \
--os_version 13.0.0 --os_patch_level 2023-07 \
--kernel uefi-a54x-v1369-linux-kernel -o boot-v1369-linux.img
rm -rf workspace/stage-v1369 && mkdir -p workspace/stage-v1369
cp boot-v1369-linux.img workspace/stage-v1369/boot.img
tar -cf boot-v1369-linux.tar -C workspace/stage-v1369 boot.img
python "${ROOT}/scripts/verify1369.py" "${FD}"
mkdir -p "${ROOT}/out-v1369-linux"
cp boot-v1369-linux.img boot-v1369-linux.tar uefi-a54x-v1369-linux-kernel \
esp-v1369.img "${FD}" "${ROOT}/out-v1369-linux/"
cp "${LINUX_INIT}/initramfs.cpio" "${LINUX_INIT}/initramfs.len" \
"${LINUX_INIT}/init.sh" "${LINUX_INIT}/root.links" "${LINUX_INIT}/root.dev" "${ROOT}/out-v1369-linux/"
cp "${BB}" "${ROOT}/out-v1369-linux/busybox"
cd "${ROOT}/out-v1369-linux"
md5sum boot-v1369-linux.tar boot-v1369-linux.img
ls -la
