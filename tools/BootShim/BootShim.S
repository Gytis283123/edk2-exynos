/* BootShim — payload-side loader for the PE-wrapped Samsung GKI boot image.
 *
 * Samsung's LK bootloader is a PE loader: it loads the boot.img "kernel"
 * section per the PE32+ headers and jumps to AddressOfEntryPoint. The
 * PE wrapper (tools/make-pe-wrap.py) places this stub at the entry RVA
 * and the UEFI FD right after it, page-aligned, so the FD's in-place
 * address = load (0x800B0000, ABL's fixed GKI kernel load address) + FD RVA.
 *
 * v7.6: the FD is NOT copied. Every v7.2+ build copied it to 0xA4000000
 * and clean-reset the phone on that copy (v7.1 - the last build whose FD
 * went to 0x90000000 - hung instead, proving everything after the copy).
 * 0xA4000000 is unproven DRAM; the load region is the one range S-Boot
 * itself wrote every byte of seconds earlier. The shim therefore only
 * verifies the FV magic at UEFI_BASE and jumps; if the load address is
 * not what the wrapper assumed, it parks (frozen splash) instead of
 * corrupting anything.
 *
 * Register contract: x0 = FDT pointer from ABL, passed through UNTOUCHED
 * (the EDK2 entry stub at the FV ZeroVector reads it).
 */

.text
.align 3


#if defined(SHIM_VEC) || defined(SHIM_DPUP)
	/* EL1 vectors at offset 0 (2 KiB aligned, no padding): the PE entry is
	   vector[0], which just branches past the table. All synchronous
	   exceptions - spurious sync slots, lower-EL sync, current-EL SPx sync -
	   go to .Lvh, which skips the faulting instruction and returns. */
	.align	11
	.macro	VENT dst
	b	\dst
	.space	0x80 - 4, 0
	.endm
_Head:
	b	.Lafter_vec			// 0x000  PE entry / sync SP0
	.space	0x80 - 4, 0
	VENT	.Lvi				// 0x080  irq
	VENT	.Lvi				// 0x0c0  fiq
	VENT	.Lvi				// 0x100  serror
	VENT	.Lvh				// 0x200  sync, current EL SPx
	VENT	.Lvi				// 0x280
	VENT	.Lvi
	VENT	.Lvi
	VENT	.Lvh				// 0x400  sync, lower EL AArch64
	VENT	.Lvi
	VENT	.Lvi
	VENT	.Lvi
	VENT	.Lvh				// 0x600  sync, lower EL AArch32
	VENT	.Lvi
	VENT	.Lvi
	VENT	.Lvi
.Lafter_vec:
#else
_Head:
#endif
#ifdef SHIM_DPUP
	/* ---- v10.0: paint where the DPU says it reads, faults caught ----
	   Everything so far assumed the panel is fed from the address in
	   S-Boot's bootargs (s3cfb.bootloaderfb=0xfa200000). Ten megabytes
	   written there changed nothing and broke nothing, so either the DPU
	   fetches from somewhere else, or the fetch is not from DRAM at all.
	   The DPU itself can answer that: each DPP has an RDMA shadow base
	   address register (cal_qt regs-dpp.h: RDMA_BASEADDR_P0 = 0x40,
	   DMA_SHD_OFFSET = 0x400 -> +0x440) holding the address it fetches.

	   v9.5 read those registers without vectors and the phone reset -
	   probably a bus error in the pd_dpu power domain. v10.0 installs real
	   EL1 vectors FIRST, so a faulting SFR access is skipped instead of
	   killing the boot, then paints solid WHITE over:
	     - the whole 20 MB window at 0xFA200000, and
	     - 8 MB at every DRAM-looking address the four DPPs report.
	   If any of those is what the panel shows, the screen goes white and
	   the whole display question is answered. Then it parks (no reset), so
	   the picture stays up. */
	mrs	x20, vbar_el1
	adr	x0, _Head
	msr	vbar_el1, x0
	isb

	movz	x8, #0x2000
	movk	x8, #0xfa20, lsl #16		// 0xFA200000
	movz	x2, #0xffff
	movk	x2, #0x00ff, lsl #16		// white
	mov	x4, x8
	movz	x5, #0x14, lsl #16		// 20 MB
.Ldp_fill0:
	stp	x2, x2, [x4], #16
	subs	x5, x5, #1
	b.ne	.Ldp_fill0

	movz	x6, #0x8900
	movk	x6, #0x1489, lsl #16		// DPP0 @ 0x14890000
	mov	x7, xzr
.Ldp_next:
	mov	x9, xzr
	ldr	w9, [x6, #0x440]		// faults are skipped, x9 stays 0
	movz	x10, #0x8000, lsl #16
	cmp	x9, x10
	b.lo	.Ldp_skip
	movz	x10, #0xc000, lsl #16
	cmp	x9, x10
	b.hs	.Ldp_skip
	mov	x4, x9
	movz	x5, #0x8, lsl #16		// 8 MB
.Ldp_fill:
	stp	x2, x2, [x4], #16
	subs	x5, x5, #1
	b.ne	.Ldp_fill
.Ldp_skip:
	add	x6, x6, #0x1000
	add	x7, x7, #1
	cmp	x7, #4
	b.lo	.Ldp_next
.Ldp_park:
	wfi
	b	.Ldp_park
#endif /* SHIM_DPUP */

#ifdef SHIM_DPUK
	/* ---- v10.3: kick the DECON so it re-sends a frame ----
	   The stock kernel's own log (kernel-ref/debug-partition.bin) says:

	     decon-0: 2340 x 1080 (bpc:8)
	     decon-int: max win8, command mode, hw trigger
	     Display 1st window(2) xres(1080) yres(2340) win_start_pos(0)
	     Reserved IOMMU mapping [0xfa200000..0xfb600000)

	   COMMAND MODE with a HARDWARE (TE) trigger. That single line explains
	   every display result so far: in command mode the DECON does not scan
	   out continuously - it pushes exactly one frame each time the panel's
	   TE pulse arrives, and until then the panel keeps showing whatever it
	   last received (the S-Boot splash). So repainting 0xfa200000 can never
	   change the screen on its own; nothing is asking the DECON for a frame.

	   So: fill the DECON's own reserved window (0xFA200000..0xFB600000,
	   20 MB) with WHITE, then re-arm the trigger forever -
	     SHD_REG_UP_REQ   (0x50) bit 31  global shadow update
	     TRIG_CON         (0x30) bit 4  clear HW_TRIG_MASK_DECON
	                             bit 0  set   HW_TRIG_EN
	   If the panel's TE is still running the next pulse hands our frame to
	   the DSIM and the screen turns white. If the read of GLOBAL_CON below
	   raises instead, that means the DPU power domain is down and the SFR
	   access killed the boot (v9.5) - a different, equally useful answer. */
	mrs	x0, CurrentEL
	ubfx	x0, x0, #2, #2
	cmp	x0, #2
	b.lo	.Ldk
	movz	x0, #0x8000, lsl #16		// HCR_EL2: RW=1, VM=0
	msr	hcr_el2, x0
	mov	x0, #3
	msr	cnthctl_el2, x0
	msr	cntvoff_el2, xzr
	adr	x0, .Ldk
	msr	elr_el2, x0
	mov	x0, #0x3c5			// EL1h, DAIF masked
	msr	spsr_el2, x0
	eret
.Ldk:
	movz	x2, #0xffff
	movk	x2, #0x00ff, lsl #16		// white
	movz	x4, #0x2000
	movk	x4, #0xfa20, lsl #16		// 0xFA200000
	movz	x5, #0x14, lsl #16		// 20 MB
.Ldk_fill:
	stp	x2, x2, [x4], #16
	subs	x5, x5, #1
	b.ne	.Ldk_fill

	movz	x6, #0x0000
	movk	x6, #0x1494, lsl #16		// DECON_MAIN @ 0x14940000
	ldr	w0, [x6, #0x20]			// GLOBAL_CON
	and	x1, x0, #0x3
	cmp	x1, #0x3
	b.eq	.Ldk_loop
	orr	x0, x0, #0x3			// DECON_EN + mask
	str	w0, [x6, #0x20]
.Ldk_loop:
	movz	x0, #0x8000, lsl #16		// SHD_REG_UP_REQ_GLOBAL
	str	w0, [x6, #0x50]			// global shadow update request
	ldr	w1, [x6, #0x30]			// TRIG_CON
	and	x1, x1, #0xffffffffffffffef	// clear HW_TRIG_MASK_DECON
	orr	x1, x1, #0x1			// set HW_TRIG_EN
	str	w1, [x6, #0x30]
	mrs	x9, cntfrq_el0			// ~1/16 s between kicks
	lsr	x9, x9, #4
	mrs	x10, cntpct_el0
	add	x10, x10, x9
.Ldk_dly:
	mrs	x11, cntpct_el0
	cmp	x11, x10
	b.lo	.Ldk_dly
	b	.Ldk_loop
#endif /* SHIM_DPUK */

#ifdef SHAPE_MODE
	/* v8.2: stock-shaped image. This stub sits at a DEEP entry RVA
	   (S-Boot's PE-loader path validates the image shape and resets
	   non-stock-shaped blobs before they execute - v7.0..v7.9 all died
	   there). The FD lives at its normal slot (RVA 0x11000, linked for
	   load+0x11000). The stub computes the FD address relative to
	   ITSELF (position-independent), verifies the FV magic, records
	   the FD address in S-Boot's handoff scratch, and jumps.
	   x0 (FDT pointer) passes through untouched. */
	adr	x28, _Head
	ldr	x10, .Lsm_delta
	sub	x28, x28, x10			// x28 = FD, in place
	mov	x27, x0				// keep ABL's FDT pointer

#ifdef SHIM_PING
	/* ---- v9.2: liveness ping, ZERO memory writes ----
	   Everything else has been unobservable: the sec_debug_next report never
	   shows up in /proc/last_kmsg, S-Boot's BORE ring has been frozen since
	   2026-11-14 21:27, and TWRP has no /dev/mem, /proc/kcore or devmem, so
	   there is no way to read what the payload did. This build therefore
	   proves execution through TIME, not memory:

	     read CurrentEL  ->  spin 2 s (EL1) or 14 s (EL2 and up)
	                     ->  PSCI SYSTEM_RESET over HVC (the live DT says
	                         psci/method = "hvc"), then over SMC
	                     ->  if both return: park (only the watchdog resets)

	   No stores at all, so nothing can be dropped, denied or trapped on.
	   Reading:
	     phone reboot-loops every ~4-6 s   -> EL1: our code RUNS
	     phone reboot-loops every ~16-20 s -> EL2+: our code RUNS, at EL2
	     phone sits on the logo for good   -> our code never ran (or the
	                                          PSCI calls are refused)
	   The cycle time includes S-Boot's own ~3-4 s, hence the two windows. */
	mrs	x0, CurrentEL			// bits [3:2] = exception level
	ubfx	x0, x0, #2, #2
	mov	x1, #14				// assume EL2+ (HVC is EL1-only)
	cmp	x0, #1
	b.ne	.Lpg_spin
	mov	x1, #2				// EL1: the kernel-side case
.Lpg_spin:
	mov	x2, #0x10000000			// ~0.6 s of subs/b.ne at ~1 GHz
.Lpg_outer:
	mov	x3, x2
.Lpg_inner:
	subs	x3, x3, #1
	b.ne	.Lpg_inner
	subs	x1, x1, #1
	b.ne	.Lpg_outer

	movz	x0, #0x0009
	movk	x0, #0x8400, lsl #16		// PSCI SYSTEM_RESET
	mov	x1, xzr
	mov	x2, xzr
	hvc	#0
	movz	x0, #0x0009
	movk	x0, #0x8400, lsl #16
	smc	#0
.Lpg_park:
	wfi
	b	.Lpg_park
#endif /* SHIM_PING */

#ifdef SHIM_VEC
	/* ---- v9.8: take the fault away from the monitor, then reboot late ----
	   v9.6/v9.7 showed a fast reset loop with no measurable delay, i.e. the
	   payload never reached its own "wait then reboot" code - something it
	   executed earlier killed the boot, and with no vectors installed the
	   monitor got to decide (reset). So install real EL1 vectors first:
	   every synchronous exception (data abort, instruction abort, ...) lands
	   in .Lvh, which skips the faulting instruction, sets a flag and
	   returns - the payload survives its own bad accesses and can report.

	   Then, with faults survivable, run three write tests and paint:
	     A  store+read-back at 0x91380000  (sec_debug_next + 0x180000)
	     B  store+read-back at 0xFA200000  (splash framebuffer)
	     C  store+read-back at FD+0x200000 (our own loaded image)
	     then a full 10 MB WHITE paint at 0xFA200000
	   ... and only THEN reboot, after a deliberate delay that encodes what
	   happened, so the white screen (if any) is visible for that long too:

	     delay = 4 s  + 6 s if any write landed + 12 s if any write faulted
	           = 4 / 10 / 16 / 22 s, then HVC -> instant reset

	   4 s        nothing landed, no fault   (writes silently dropped)
	   10 s       a write landed             (memory is writable)
	   16 s       a write raised an abort    (write permission denied loudly)
	   22 s       both happened              (mixed: some regions writable) */
	mrs	x0, CurrentEL
	ubfx	x0, x0, #2, #2
	cmp	x0, #2
	b.lo	.Lvs
	movz	x0, #0x8000, lsl #16		// HCR_EL2: RW=1, VM=0
	msr	hcr_el2, x0
	mov	x0, #3
	msr	cnthctl_el2, x0
	msr	cntvoff_el2, xzr
	adr	x0, .Lvs
	msr	elr_el2, x0
	mov	x0, #0x3c5			// EL1h, DAIF masked
	msr	spsr_el2, x0
	eret
.Lvs:
	mrs	x20, vbar_el1			// keep S-Boot's table: restoring it and
	adr	x0, _Head			// faulting is the only reset primitive left
	msr	vbar_el1, x0
	isb
	mov	x18, xzr			// faulted
	mov	x19, xzr			// landed

	/* A: sec_debug_next + 0x180000 */
	movz	x10, #0x0eee
	movk	x10, #0xc0ff, lsl #16
	movz	x9, #0x3800
	movk	x9, #0x9138, lsl #16
	str	w10, [x9]
	ldr	w11, [x9]
	cmp	w11, w10
	cinc	x19, x19, eq

	/* B: splash framebuffer */
	movz	x9, #0x2000
	movk	x9, #0xfa20, lsl #16
	movz	x10, #0x00ff
	movk	x10, #0x00ff, lsl #16
	str	w10, [x9]
	ldr	w11, [x9]
	cmp	w11, w10
	cinc	x19, x19, eq

	/* C: our own loaded image (the region S-Boot just filled) */
	add	x9, x28, #0x200000
	movz	x10, #0x5a5a
	movk	x10, #0xa5a5, lsl #16
	str	w10, [x9]
	ldr	w11, [x9]
	cmp	w11, w10
	cinc	x19, x19, eq

	/* visible marker: 10 MB white at the splash address */
	movz	x8, #0x2000
	movk	x8, #0xfa20, lsl #16
	movz	x2, #0xffff
	movk	x2, #0x00ff, lsl #16
	mov	x4, x8
	movz	x5, #0xa, lsl #16
.Lvs_fill:
	stp	x2, x2, [x4], #16
	subs	x5, x5, #1
	b.ne	.Lvs_fill

	/* r = landed + 2*faulted  ->  delay = 10 + 10*r seconds (10/20/30/40)
	   With the delay made unmistakable, the reboot itself is produced by
	   restoring S-Boot's original vector table and issuing the HVC that
	   killed v9.3: with no handler in place that fault becomes the
	   monitor's reset again - a reset primitive we can time. */
	mov	x23, #10
	cbz	x19, .Lvs_d1
	add	x23, x23, #10
.Lvs_d1:
	cbz	x18, .Lvs_d2
	add	x23, x23, #20
.Lvs_d2:
	mrs	x1, cntfrq_el0
	mul	x1, x23, x1
	mrs	x2, cntpct_el0
	add	x3, x2, x1
.Lvs_wait:
	mrs	x2, cntpct_el0
	cmp	x2, x3
	b.lo	.Lvs_wait

	msr	vbar_el1, x20			// unhandled vectors again
	isb
	movz	x0, #0x0121
	movk	x0, #0xc600, lsl #16
	mov	x1, xzr
	mov	x2, xzr
	mov	x3, xzr
	mov	x4, xzr
	hvc	#0
.Lvs_park:
	wfi
	b	.Lvs_park


#endif /* SHIM_VEC */

#if defined(SHIM_VEC) || defined(SHIM_DPUP)
.Lvh:						// skip the faulting instruction and resume
	mov	x18, #1
	mrs	x16, elr_el1
	add	x16, x16, #4
	msr	elr_el1, x16
	eret
.Lvi:
	eret
#endif /* vector handlers */

#ifdef SHIM_WTEST
	/* ---- v9.6: the reset primitive becomes the transmitter ----
	   v9.3 proved that an HVC issued at EL1 makes H-Arx reset the phone
	   instantly and reliably. So a reset can now carry one bit, and a
	   *delay before it* can carry more. This build answers the question
	   everything else depends on: do our stores actually land?

	     test A: store 0x00C0FFEE at 0x91380000 (sec_debug_next+0x180000),
	             read it back, compare
	     test B: store 0x00FF00FF at 0xFA200000 (splash fb), read, compare
	     r = 2*A + B   ->  wait 3 + 7*r seconds  ->  HVC (instant reset)

	   Cycle time after the Samsung logo appears:
	     ~0 s  (r=0)  both stores were dropped - the payload cannot write
	                  memory at all, and no EDK2 build can ever run
	     ~7 s  (r=1)  only the framebuffer write landed
	     ~14 s (r=2)  only the sec_debug_next write landed
	     ~21 s (r=3)  both landed - memory is writable, EDK2 is viable
	   If the HVC does not reset (impossible so far), the stub parks. */
	mrs	x0, CurrentEL
	ubfx	x0, x0, #2, #2
	cmp	x0, #2
	b.lo	.Lwt
	movz	x0, #0x8000, lsl #16
	msr	hcr_el2, x0
	mov	x0, #3
	msr	cnthctl_el2, x0
	msr	cntvoff_el2, xzr
	adr	x0, .Lwt
	msr	elr_el2, x0
	mov	x0, #0x3c5
	msr	spsr_el2, x0
	eret
.Lwt:
	movz	x10, #0x0eee
	movk	x10, #0xc0ff, lsl #16		// 0x00C0FFEE
	movz	x9, #0x3800
	movk	x9, #0x9138, lsl #16		// 0x91380000
	str	w10, [x9]
	ldr	w11, [x9]
	cmp	w11, w10
	cset	x20, eq

	movz	x9, #0x2000
	movk	x9, #0xfa20, lsl #16
	movz	x10, #0x00ff
	movk	x10, #0x00ff, lsl #16		// 0x00FF00FF
	str	w10, [x9]
	ldr	w11, [x9]
	cmp	w11, w10
	cset	x21, eq

	orr	x22, x20, x21			// did ANY store stick?
	cbz	x22, .Lwt_hvc			// none: reboot at once (short cycle)
	mov	x23, #20			// any: 20 s of silence first
	mrs	x1, cntfrq_el0
	mul	x1, x23, x1
	mrs	x2, cntpct_el0
	add	x3, x2, x1
.Lwt_wait:
	mrs	x2, cntpct_el0
	cmp	x2, x3
	b.lo	.Lwt_wait
.Lwt_hvc:

	movz	x0, #0x0121			// known-fatal HVC at EL1
	movk	x0, #0xc600, lsl #16
	mov	x1, xzr
	mov	x2, xzr
	mov	x3, xzr
	mov	x4, xzr
	hvc	#0
.Lwt_park:
	wfi
	b	.Lwt_park
#endif /* SHIM_WTEST */

#ifdef SHIM_EL1
	/* ---- v9.3: do the display work at EL1, where HVC reaches H-Arx ----
	   HVC is defined only at EL1: executed at EL2 it is UNDEFINED and traps
	   to EL3, which is why every monitor grant this project ever attempted
	   either did nothing or hung. If S-Boot handed us EL2, drop to EL1
	   first (HCR_EL2.RW=1, stage-2 off, no traps), then run the whole
	   display attempt there - exactly the context the Samsung kernel uses
	   when it asks the monitor for S2MPU permissions.

	   Visible outcome, in order:
	     paint #1 ungranted (BLUE)  -> if it appears, the fb address is
	                                   right and ungranted writes land
	     grants (CHECK + 5x2 MB SET_S2MPU x DPU/TZMP2_DPU/SYSTEM)
	     paint #2 (WHITE) only if every grant returned 0
	   blue  = ungranted writes work, grants did not
	   white = grants accepted AND writes land: display path open
	   logo  = still nothing (code did not run, or writes are blocked) */
	mrs	x0, CurrentEL
	ubfx	x0, x0, #2, #2
	cmp	x0, #2
	b.lo	.Lel1				// already EL1: straight to the work
	movz	x0, #0x8000, lsl #16		// HCR_EL2 = 0x80000000: RW=1, VM=0
	msr	hcr_el2, x0
	mov	x0, #3
	msr	cnthctl_el2, x0
	msr	cntvoff_el2, xzr
	adr	x0, .Lel1
	msr	elr_el2, x0
	mov	x0, #0x3c5			// EL1h, DAIF masked
	msr	spsr_el2, x0
	eret
.Lel1:
#if SHIM_EL1_MODE < 2
	/* test A: the EL drop alone. No writes, no HVCs. */
.Lel1_park_a:
	wfi
	b	.Lel1_park_a
#else
	/* v9.5: paint BOTH DPU windows the hardware description gives us.
	   The splash we see may be the panel holding its last frame, or the
	   DPU fetching from the other window - one build settles it because
	   the two windows get unmistakably different colours:
	     window @0xFA200000 (20 MB) -> solid WHITE
	     window @0xFB600000 (40 MB) -> solid BLACK
	   Evidence that these writes are safe: v9.4b stored 10 MB into
	   0xFA200000 at EL1 and the phone neither reset nor hung - it just
	   never changed the picture. */
	movz	x8, #0x2000
	movk	x8, #0xfa20, lsl #16		// 0xFA200000
	movz	x2, #0xffff
	movk	x2, #0x00ff, lsl #16		// 0x00FFFFFF white
	mov	x4, x8
	movz	x5, #0x14, lsl #16		// 20 MB
.Lel1_w1:
	stp	x2, x2, [x4], #16
	subs	x5, x5, #1
	b.ne	.Lel1_w1

	movz	x8, #0x6000
	movk	x8, #0xfb60, lsl #16		// 0xFB600000
	mov	x4, x8
	movz	x5, #0x14, lsl #16
.Lel1_w2:
	stp	xzr, xzr, [x4], #16		// black
	subs	x5, x5, #1
	b.ne	.Lel1_w2

	/* Third chance: ask the DPU where it actually reads from. Each DPP
	   block has an RDMA shadow base-address register at +0x440 (cal_qt
	   regs-dpp.h: RDMA_BASEADDR_P0 0x40, DMA_SHD_OFFSET 0x400). If the
	   hardware reports a DRAM address, paint GREEN right there - that is
	   the buffer the panel is fed from, whatever our assumptions said. */
	movz	x6, #0x8900
	movk	x6, #0x1489, lsl #16		// DPP0 @ 0x14890000
	mov	x7, xzr
.Lel1_dpp:
	ldr	w9, [x6, #0x440]			// DSPP RDMA shadow base P0
	movz	x10, #0x8000, lsl #16
	cmp	x9, x10
	b.lo	.Lel1_dpp_next
	movz	x10, #0xc000, lsl #16
	cmp	x9, x10
	b.hs	.Lel1_dpp_next
	movz	x2, #0xff00			// green
	mov	x4, x9
	movz	x5, #0x4, lsl #16		// 4 MB
.Lel1_gfill:
	stp	x2, x2, [x4], #16
	subs	x5, x5, #1
	b.ne	.Lel1_gfill
.Lel1_dpp_next:
	add	x6, x6, #0x1000
	add	x7, x7, #1
	cmp	x7, #4
	b.lo	.Lel1_dpp
#endif /* SHIM_EL1_MODE >= 2 */

#if SHIM_EL1_MODE >= 3
	movz	x0, #0x0121			// CHECK_S2MPU_ENABLE
	movk	x0, #0xc600, lsl #16
	mov	x1, xzr
	mov	x2, xzr
	mov	x3, xzr
	mov	x4, xzr
	hvc	#0
	mov	x21, xzr
	mov	x22, xzr
	mov	x23, xzr
	mov	x9, xzr
.Lel1_chunk:
	mov	x6, #11				// DPU
	bl	.Lel1_grant
	orr	x21, x21, x0
	mov	x6, #17				// TZMP2_DPU
	bl	.Lel1_grant
	orr	x22, x22, x0
	mov	x6, #14				// SYSTEM
	bl	.Lel1_grant
	orr	x23, x23, x0
	add	x9, x9, #1
	cmp	x9, #5
	b.lo	.Lel1_chunk

	orr	x24, x21, x22
	orr	x24, x24, x23
	cbnz	x24, .Lel1_park		// any grant refused: leave the blue up
	movz	x2, #0xffff
	movk	x2, #0x00ff, lsl #16		// 0x00FFFFFF white
	mov	x4, x8
	movz	x5, #0xa, lsl #16
.Lel1_fill2:
	stp	x2, x2, [x4], #16
	subs	x5, x5, #1
	b.ne	.Lel1_fill2
#endif /* SHIM_EL1_MODE >= 3 */
.Lel1_park:
	wfi
	b	.Lel1_park

#if SHIM_EL1_MODE >= 3
.Lel1_grant:					// x6 = subsystem, x8 = base, x9 = chunk
	movz	x0, #0x0100
	movk	x0, #0xc600, lsl #16		// SET_S2MPU
	mov	x1, x6
	add	x2, x8, x9, lsl #21		// base + chunk * 2 MB
	movz	x3, #0x20, lsl #16
	mov	x4, #3				// AP read/write
	hvc	#0
	ret
#endif /* SHIM_EL1_MODE >= 3 */
#endif /* SHIM_EL1 */

#ifdef SHIM_DISPLAY
	/* ---- v9.1: display probe from the loader, before EDK2 ----
	   Every conclusion in this port about framebuffer writes and monitor
	   HVCs was measured on shape-doomed images (7.4 MB, entry 0x10000),
	   i.e. on payloads that never executed. This stub is the first code
	   that runs in the fixed regime that is allowed to touch the display,
	   and it does it with nothing else loaded: no EDK2, no memory map.

	   Order matters - each step is recorded so a single readback answers
	   every open question:
	     R1 entry (does the stub run at all, what FDT pointer)
	     R2 FDT magic/totalsize (is x0 really a device tree)
	     paint #1 UNGRANTED, read back first word  (v7.1-era "lottery")
	     R3 probe #1
	     CHECK_S2MPU_ENABLE + BACKUP_RESTORE + 5x2 MB SET_S2MPU grants
	     paint #2 GRANTED, read back first word
	     R4 grant returns, R5 probe #2, then jump into the FD
	   Records go to sec_debug_next+0x180000 (one 4 KiB slot per stage,
	   same safe write class PrePi already uses) and are served as
	   /proc/last_kmsg by the next Android/TWRP boot.
	   The paint colour is BLUE, deliberately not the white PrePi beacon:
	   blue = the loader painted, white+digits = EDK2 painted after it. */
	movz	x19, #0x9120, lsl #16
	add	x19, x19, #0x180000		// record cursor, slot 0

	/* ---- R1: entry ---- */
	adr	x1, .Lm1
	mov	x0, x19
	bl	.Lputs
	mov	x1, x27
	bl	.Lhex

	/* ---- R2: FDT header, only if the pointer looks like DRAM ---- */
	add	x19, x19, #0x1000
	movz	x10, #0x8000, lsl #16
	cmp	x27, x10
	b.lo	.Lsd_skip2
	movz	x10, #0xc000, lsl #16
	cmp	x27, x10
	b.hs	.Lsd_skip2
	adr	x1, .Lm2
	mov	x0, x19
	bl	.Lputs
	ldr	w6, [x27]			// FDT magic is big-endian
	rev	w6, w6
	mov	x1, x6
	bl	.Lhex
	adr	x1, .Lm3
	bl	.Lputs
	ldr	w7, [x27, #4]			// totalsize, big-endian
	rev	w7, w7
	mov	x1, x7
	bl	.Lhex
.Lsd_skip2:

	/* ---- paint #1: UNGRANTED, 10 MB of blue at the splash address ----
	   MMU is off, so these are Device-nGnRnE stores: no cache to flush
	   and the read-back below is a real bus read. */
	add	x19, x19, #0x1000
	movz	x8, #0x2000			// 0xFA200000
	movk	x8, #0xfa20, lsl #16
	movz	x2, #0xff			// blue in one byte order, red in the other
	mov	x4, x8
	movz	x5, #0xa, lsl #16		// 0xA0000 x 16 B = 10 MB
.Lsd_fill1:
	stp	x2, x2, [x4], #16
	subs	x5, x5, #1
	b.ne	.Lsd_fill1
	ldr	w6, [x8]
	mov	x26, x6				// probe #1 read-back

	/* ---- R3: probe #1 ---- */
	adr	x1, .Lm4
	mov	x0, x19
	bl	.Lputs
	mov	x1, x26
	bl	.Lhex

	/* ---- grants: CHECK_S2MPU_ENABLE(0) + BACKUP_RESTORE(1, DPU/TZMP2) ---- */
	movz	x0, #0x0121
	movk	x0, #0xc600, lsl #16
	mov	x1, xzr
	mov	x2, xzr
	mov	x3, xzr
	mov	x4, xzr
	hvc	#0
	mov	x25, x0				// bitmap

	movz	x0, #0x0108
	movk	x0, #0xc600, lsl #16
	mov	x1, #1				// 1 = restore
	mov	x2, #11				// DPU
	mov	x3, xzr
	mov	x4, xzr
	hvc	#0
	mov	x24, x0
	movz	x0, #0x0108
	movk	x0, #0xc600, lsl #16
	mov	x1, #1
	mov	x2, #17				// TZMP2_DPU
	mov	x3, xzr
	mov	x4, xzr
	hvc	#0
	orr	x24, x24, x0

	/* ---- SET_S2MPU: 5 x 2 MB chunks x {DPU 11, TZMP2 17, SYSTEM 14}
	   harx 0x14008878 accepts only 4 KB / 64 KB / 2 MB, so a 32 MB
	   grant (every build before v8.8) was rejected outright. */
	mov	x21, xzr
	mov	x22, xzr
	mov	x23, xzr
	mov	x9, xzr
.Lsd_chunk:
	mov	x6, #11
	bl	.Lsd_grant
	orr	x21, x21, x0
	mov	x6, #17
	bl	.Lsd_grant
	orr	x22, x22, x0
	mov	x6, #14
	bl	.Lsd_grant
	orr	x23, x23, x0
	add	x9, x9, #1
	cmp	x9, #5
	b.lo	.Lsd_chunk

	/* ---- paint #2: same 10 MB, now GRANTED ---- */
	mov	x4, x8
	mov	x2, xzr				// black: distinguishable from paint #1
	movz	x5, #0xa, lsl #16
.Lsd_fill2:
	stp	x2, x2, [x4], #16
	subs	x5, x5, #1
	b.ne	.Lsd_fill2
	ldr	w6, [x8]
	mov	x20, x6				// probe #2 read-back

	/* ---- R4..R6 ---- */
	add	x19, x19, #0x1000
	adr	x1, .Lm5
	mov	x0, x19
	bl	.Lputs
	mov	x1, x25
	bl	.Lhex
	adr	x1, .Lm6
	bl	.Lputs
	mov	x1, x24
	bl	.Lhex

	add	x19, x19, #0x1000
	adr	x1, .Lm7
	mov	x0, x19
	bl	.Lputs
	mov	x1, x21
	bl	.Lhex
	adr	x1, .Lm8
	bl	.Lputs
	mov	x1, x22
	bl	.Lhex
	adr	x1, .Lm9
	bl	.Lputs
	mov	x1, x23
	bl	.Lhex

	add	x19, x19, #0x1000
	adr	x1, .Lm10
	mov	x0, x19
	bl	.Lputs
	mov	x1, x20
	bl	.Lhex
	adr	x1, .Lm11
	bl	.Lputs

	/* ---- helpers: x0 = destination cursor, preserved by convention ---- */
.Lputs:							// x1 = NUL-terminated string
	ldrb	w2, [x1], #1
	cbz	w2, .Lputs_done
	strb	w2, [x0], #1
	b	.Lputs
.Lputs_done:
	ret

.Lhex:							// x1 = value, 16 uppercase hex digits
	mov	x2, #60
.Lhex_loop:
	lsr	x3, x1, x2
	and	x3, x3, #0xf
	cmp	x3, #9
	b.hi	.Lhex_alpha
	add	w3, w3, #0x30			// '0'
	b	.Lhex_store
.Lhex_alpha:
	add	w3, w3, #0x37			// 'A' - 10
.Lhex_store:
	strb	w3, [x0], #1
	subs	x2, x2, #16
	b.pl	.Lhex_loop
	ret

.Lsd_grant:						// x6 = subsystem, x8 = fb base, x9 = chunk
	movz	x0, #0x0100			// 0xC6000100 SET_S2MPU
	movk	x0, #0xc600, lsl #16
	mov	x1, x6
	add	x2, x8, x9, lsl #21		// base + chunk * 2 MB
	movz	x3, #0x20, lsl #16		// 2 MB
	mov	x4, #3				// AP read/write
	hvc	#0
	ret

	.align	3
.Lm1:	.asciz	"\r\nA54XS 1 entry fdt="
.Lm2:	.asciz	"\r\nA54XS 2 fdt magic="
.Lm3:	.asciz	" tot="
.Lm4:	.asciz	"\r\nA54XS 3 p1ungranted="
.Lm5:	.asciz	"\r\nA54XS 4 bm="
.Lm6:	.asciz	" rs="
.Lm7:	.asciz	"\r\nA54XS 5 gD="
.Lm8:	.asciz	" gT="
.Lm9:	.asciz	" gS="
.Lm10:	.asciz	"\r\nA54XS 6 p2granted="
.Lm11:	.asciz	" jump\r\n"
#endif /* SHIM_DISPLAY */

	ldr	w11, [x28, #0x28]
	ldr	w12, .Lsm_fvh
	cmp	w11, w12
	b.ne	.Lsm_park
	mov	x0, x27				// FDT pointer restored for EDK2
	mov	x7, #0x80000000
	str	x28, [x7, #8]
	br	x28
.Lsm_park:
	wfi
	b	.Lsm_park
.Lsm_delta:
	.quad	(ENTRY_RVA - 0x11000)
.Lsm_fvh:
	.long	0x4856465F
#endif
#ifdef PARK_ONLY
	/* v7.9 falsification build: park IMMEDIATELY. No stores, no SFR
	   writes, no reads of anything but this instruction stream. If this
	   still resets, the monitor rejects payloads regardless of their
	   behavior; if it hangs, every write is gated by the per-boot S2MPU
	   handoff state. */
1:	wfi
	b	1b
#endif
	/* Verify the FD landed at UEFI_BASE (FV header magic at FV + 0x28).
	   With load == 0x800B0000 and the wrapper's page-aligned FD RVA this
	   is always true; a mismatch parks instead of copying (v7.2+ lesson). */
	ldr	x5, uefi_base
	ldr	w10, [x5, #0x28]
	ldr	w11, fvh_magic
	cmp	w10, w11
	b.ne	4f

	/* Record the FD address in S-Boot's handoff scratch at DRAM base+8,
	   next to the FDT pointer the EDK2 entry stub stores at base+0.
   Proven writable: v7.1 hung well past this store. */
	mov	x7, #0x80000000
	adr	x1, _Payload
	str	x1, [x7, #8]

	/* Jump into the FV. x0 (FDT) untouched; x5 = UEFI_BASE. */
	br	x5

4:	wfi
	b	4b

.align	3
uefi_base:
	.quad	UEFI_BASE
fvh_magic:
	.long	0x4856465F			// "_FVH"

/* _Payload marks the first byte AFTER this stub; the FD starts at the
   next 4 KiB boundary (padding added by make-pe-wrap.py). */
_Payload:
