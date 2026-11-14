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

.text
.align 4

_Payload:
	/* Your code will get ran right after this binary */
