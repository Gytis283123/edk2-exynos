function platform_build_bootimg(){
	# Samsung GKI packaging for the A54.
	#
	# Samsung's LK bootloader stage is a PE loader: the stock kernel
	# section is a PE32+ EFI-stub image (MZ @0, arm64 boot fields @0x38,
	# PE @0x40, machine 0xAA64) and LK loads it per the PE headers and
	# jumps to AddressOfEntryPoint. A raw BootShim+FD blob without PE
	# headers gives LK no entry point - the payload never runs and the
	# phone sits at the splash (the exact symptom of every early build).
	#
	# tools/make-pe-wrap.py therefore wraps BootShim+FD in a minimal PE
	# whose header template is the stock kernel's own first 64 KiB
	# (tools/pe-header-template.bin), with:
	#   - AddressOfEntryPoint = 0x10000 (the shim, right after the
	#     header block; the FD follows the shim)
	#   - arm64 image_size / PE SizeOfImage / section sizes patched to
	#     our payload
	#   - the beacon-carrying shim unchanged (see tools/BootShim)
	#
	# The v4 Android header stays kernel-only (no ramdisk/DTB): ABL
	# merges the stock init_boot/vendor_boot ramdisks and passes its own
	# device tree in x0; PrePi stores that pointer (PcdDeviceTreeStore).
	# The v4 signature block is zeros: AVB is disabled on unlocked
	# bootloaders (vbmeta-disabled flash), and the BORE history confirms
	# S-Boot jumped to every payload we sent.
	python3 "${ROOTDIR}/tools/make-pe-wrap.py" \
		"${ROOTDIR}/tools/pe-header-template.bin" \
		"${ROOTDIR}/tools/BootShim/BootShim.bin" \
		"${WORKSPACE}/Build/${DEVICE}/${_MODE}_${TOOLCHAIN}/FV/${SOC_PLATFORM}_UEFI.fd" \
		"${WORKSPACE}/uefi-${DEVICE}-kernel-pe" \
		||return "$?"

	python3 "${ROOTDIR}/tools/mkbootimg.py" \
		--header_version 4 \
		--pagesize 4096 \
		--os_version "13.0.0" \
		--os_patch_level "2023-07" \
		--kernel "${WORKSPACE}/uefi-${DEVICE}-kernel-pe" \
		-o "${WORKSPACE}/boot.img" \
		||return "$?"
	cd "${WORKSPACE}"
	tar -c \
		boot.img \
		-f boot.tar \
		||return "$?"
}
