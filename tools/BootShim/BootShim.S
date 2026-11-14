/* BootShim — payload-side loader for the PE-wrapped Samsung GKI boot image.
 *
 * Samsung's LK bootloader is a PE loader: it loads the boot.img "kernel"
 * section per the PE32+ headers and jumps to AddressOfEntryPoint. The
 * PE wrapper (tools/make-pe-wrap.py) places this stub at the entry RVA
 * with the UEFI FD immediately after it, so:
 *
 *   _Head    = entry  (LR garbage, x0 = FDT ptr from ABL)
 *   _Payload = start of the FD, right after the stub
 *
 * The stub is position-independent: it paints the splash framebuffer
 * (earliest possible beacon), copies the FD to UEFI_BASE, records the
 * load address at DRAM base+8 and jumps into the FD.
 *
 * Beacon defaults target the Galaxy A54 (fb 0xFA200000, 1080x2340);
 * override FB_BASE / FB_PIXELS from the Makefile. DISABLED by default:
 * the beacon runs BEFORE any exception vectors exist, so a locked
 * splash buffer turns its first write into an instant monitor reset
 * (observed on hardware with the PE entry fix - LK finally jumped
 * into the payload and the pre-vector beacon reset the phone <1 s).
 * PrePi paints the fb with vectors armed instead.
 */
#ifndef FB_BASE
#define FB_BASE 0xFA200000
#endif
#ifndef FB_PIXELS
#define FB_PIXELS 0
#endif

.text
.align 3


_Head:
	/* x1 = address of the FD (immediately after this stub) */
	adr	x1, _Payload

	/* Jump to the real code */
	b	_Start

_Start:
	/* RAM console reset + entry marker (SerialPortLib.c mirrors every
	   later print here): 0xFD010000 is served back as /proc/last_kmsg
	   after the reset, so even a fault before PrePi leaves its trace.
	   magic "A54X", count 0, marker "SHIMRUN\n". */
	ldr	x9, ramcon_base
	ldr	w10, ramcon_magic
	str	w10, [x9]
	str	wzr, [x9, #4]
	ldr	x10, shim_mark
	add	x11, x9, #0x40
	str	x10, [x11]
	mov	w12, #8
	str	w12, [x9, #4]

	/* Earliest-possible beacon: white over the S-Boot splash.
	   Disabled by default - see the FB_PIXELS comment above. */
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
	ldr	x5, uefi_base
	cmp	x4, x5
	beq	_Entry
	ldr	x6, uefi_size

_CopyLoop:
	ldp	x2, x3, [x4], #16
	stp	x2, x3, [x5], #16
	subs	x6, x6, #16
	b.ne	_CopyLoop

_Entry:
	/* Record the payload copy source at DRAM base+8, next to the FDT
	   pointer the EDK2 entry stub stores at DRAM base+0 ("oh my fdt").
	   x1 = FD source address = S-Boot's load address + stub size. */
	mov	x7, #0x80000000
	str	x1, [x7, #8]

	ldr	x5, uefi_base
	br	x5

_Dead:
	b	_Dead

.align	3
uefi_base:
	.quad	UEFI_BASE
uefi_size:
	.quad	UEFI_SIZE
#if FB_PIXELS != 0
beacon_base:
	.quad	FB_BASE
beacon_pixels:
	.long	FB_PIXELS
#endif
ramcon_base:
	.quad	0xFD010000
ramcon_magic:
	.long	0x58343541
shim_mark:
	.quad	0x0A4E55424D494853

/* _Payload marks the first byte AFTER this stub - the FD starts there. */
_Payload:
