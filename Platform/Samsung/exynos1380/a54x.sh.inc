function platform_build_bootimg(){
	# GKI packaging: the A54 (Android 13, kernel 5.15) boots header v4
	# kernel-only images, like every GKI 2.0 device.
	#
	# - No load addresses exist in a v4 header; ABL loads the kernel at
	#   its own fixed address and jumps. (The old v2 packaging copied the
	#   S10 board's kernel_addr 0x10008000 / ramdisk 0x11000000, which are
	#   outside this SoC's DRAM - s5e8835 DRAM starts at 0x80000000 - and
	#   froze the phone on the logo.)
	# - No ramdisk and no DTB in the image: ABL merges the stock
	#   init_boot/vendor_boot ramdisks and passes its own device tree to
	#   the kernel in x0. PrePi stores that pointer (PcdDeviceTreeStore),
	#   so the payload gets the live A54 DTB instead of a stale blob.
	# - The v4 signature block is written as zeros: the bootloader never
	#   verifies it (AVB covers the partition, and custom flashes require
	#   an unlocked bootloader anyway).
	python3 "${ROOTDIR}/tools/mkbootimg.py" \
		--header_version 4 \
		--pagesize 4096 \
		--os_version "13.0.0" \
		--os_patch_level "2023-07" \
		--kernel "${WORKSPACE}/uefi-${DEVICE}-kernel" \
		-o "${WORKSPACE}/boot.img" \
		||return "$?"
	cd "${WORKSPACE}"
	tar -c \
		boot.img \
		-f boot.tar \
		||return "$?"
}
