/* Early framebuffer beacon (see _Start below). Defaults target the
   Galaxy A54 (Exynos 1380): fb 0xFA200000, 1080x2340. FB_PIXELS=0
   disables the beacon. Overridable from the Makefile. */
#ifndef FB_BASE
#define FB_BASE 0xFA200000
#endif
#ifndef FB_PIXELS
#define FB_PIXELS 0x268FE0
#endif

_Head:
	/* Set _Entry address */
	adr	x1, _Payload

	/* Jump to the real code */
	b	_Start

	/* Fake Linux kernel header */

_StackBase0: //has to be 0 on some devices
	/* Text Offset */
	.quad 0

_StackSize0:
	/* Image Size */
	.quad 0

	/* Flags */
	.quad 0

	/* Reserved */
	.quad 0

	/* Reserved */
	.quad 0

	/* Reserved */
	.quad 0

	/* ARM64 Magic */
	.ascii "ARM\x64"

	/* Reserved */
	.long 0

	.ascii "EDK2-MSM"

_StackBase:
	/* Text Offset */
	.quad UEFI_BASE

_StackSize:
	/* Image Size */
	.quad UEFI_SIZE

_Start:
	/* Earliest-possible beacon: paint the S-Boot splash framebuffer
	   white BEFORE the FD is relocated or anything else runs. This is
	   the first instruction sequence of the whole payload after the
	   bootloader jump, so the screen alone answers three questions:

	     splash unchanged -> S-Boot never jumped, or the fb write is
	                         blocked this early
	     white screen     -> the jump happened, this stub runs and the
	                         splash buffer is CPU-writable

	   White (0x00FFFFFF) renders identically in RGB and BGR. The
	   defaults target the Galaxy A54 (Exynos 1380): fb at 0xFA200000,
	   1080x2340 pixels. Override FB_BASE / FB_PIXELS on the make
	   command line for other devices; FB_PIXELS=0 disables the
	   beacon entirely. */
#if FB_PIXELS != 0
	ldr	x9, beacon_base
	mov	w10, #0xffff
	movk	w10, #0x00ff, lsl #16	// w10 = 0x00FFFFFF
	ldr	w11, beacon_pixels

1:	str	w10, [x9], #4
	subs	w11, w11, #1
	b.ne	1b
#endif

	mov	x4, x1
	ldr	x5, _StackBase
	cmp	x4, x5
	beq	_Entry
	ldr	x6,	_StackSize

_CopyLoop:
	ldp	x2, x3, [x4], #16
	stp	x2, x3, [x5], #16
	subs	x6, x6, #16
	b.ne	_CopyLoop
	ldr	x5, _StackBase

_Entry:
	/* Record where S-Boot loaded this payload into DRAM base + 8,
	   right next to the FDT pointer that the EDK2 entry stub stores
	   at DRAM base + 0 ("oh my fdt"). x1 still holds the address of
	   _Payload inside the loaded image, i.e. load address + the size
	   of this stub. Purely informational: PrePi prints both values on
	   the debug UART so the bootloader's kernel load address and any
	   overlap with UEFI_BASE can be diagnosed from one boot log.
	   DRAM base + 8 is free memory on every supported SoC. */
	mov	x7, #0x80000000
	str	x1, [x7, #8]

	br	x5

_Dead:
	/* We should never get here */
	b	_Dead

#if FB_PIXELS != 0
.align	3
beacon_base:
	.quad	FB_BASE
beacon_pixels:
	.long	FB_PIXELS
#endif

.text
.align 4

_Payload:
	/* Your code will get ran right after this binary */
