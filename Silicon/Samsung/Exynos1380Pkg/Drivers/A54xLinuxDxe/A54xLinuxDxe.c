/** @file
  A54xLinuxDxe - hand the embedded Linux kernel to its own EFI stub.

  v13.7. This board has no input device at all: exynos1380.fdf carries
  UsbBusDxe/UsbMouseDxe/UsbMassStorageDxe but no UsbKbDxe and no XHCI/EHCI
  host controller driver, and USE_UART=0 leaves SimpleTextInOutSerial out,
  so the "Press ESC in 1 seconds" prompt cannot be answered and the shell
  cannot be typed into. Rather than wait for a human, this driver performs
  the next experiment on its own once DXE is finished:

    1. unpacks the Tiano-compressed kernel Image that
       tools/make-pe-wrap.py embedded at RVA 0x01090000 (15.4 MiB instead
       of 31 MiB, so the whole payload stays below the RVA 0x02100000 the
       BootShim is copied to),
    2. installs the Samsung device tree (RVA 0x02110000) as the FDT
       configuration table b1b621d5-f19c-41a5-830b-d9152c69aae0, which is
       where the arm64 EFI stub of the kernel looks for it,
    3. paints the panel a solid blue so a photo separates "the kernel took
       the display away from UEFI" from "UEFI is still running",
    4. LoadImage/StartImage's the kernel with the stock cmdline fragments
       that matter for an early bring-up (console=ram, nokaslr, the panel
       parameters), no disk involved.

  Nothing is read from storage: the blobs live in the image's zero
  padding, so the ESP/disk question does not gate this experiment.

v13.62 stops the kernel from calling EFI runtime services. v13.61's screen is
the first one that gets past paging_init: 8 GiB RAM, 6 GiB of Normal zone,
every vendor driver probing, the rootfs image unpacked - and then, at 4.96 s,
a workqueue panic on a runtime call: "Unable to handle kernel execute from
non-executable memory at virtual address 000000000200f3e10", ESR 0x9600000f,
EC 0x21 (IABT at EL1), FSC 0x0f (level 3 permission fault), Workqueue:
efi_rts_wq efi_call_rts, lr __efi_rt_asm_wrapper+0x3c. That address is not
DRAM: it sits in the window the arm64 EFI stub hands to SetVirtualAddressMap()
as EFI_RT_VIRTUAL_BASE (SZ_512M = 0x20000000, SZ_512M wide). The stub called
SVAM, EDK2 relocated its runtime pointers into that window, and
efi_virtmap_init() mapped each descriptor's virt_addr to its phys_addr in
efi_mm. A permission fault, not a translation fault, says the mapping exists
and the page is marked non-executable: create_mapping_protection() returns
PAGE_KERNEL (PXN) for any descriptor carrying EFI_MEMORY_XP that is not
EFI_RUNTIME_SERVICES_CODE, and every Conventional row this platform publishes
is WRITE_BACK_XN - DXE hands out the runtime drivers' pages from Conventional
memory, so their descriptors inherit execute-never. Repairing that means
publishing executable runtime regions and proving it on hardware; it does not
have to gate the boot. Nothing in this payload needs EFI variables, EFI
pstore, rtc-efi or EFI reset, so the command line now says efi=noruntime:
arm_enable_runtime_services() returns before efi_virtmap_init() and before
efi_native_runtime_setup(), EFI_RUNTIME_SERVICES stays clear, and
efi_queue_work() refuses each call instead of queueing it onto efi_rts_wq.
The memory map, ACPI tables, frame buffer and initramfs are unaffected.
v13.61 is the same handoff with the one number v13.60 forgot. The packaged
tree went back to S-Boot's 442684 bytes, but DTB_SIZE stayed at the 0x6C064
v13.51 wrote for the pruned tree, and ReadFdtInitrdRange() rejects a tree whose
fdt_totalsize is larger than the limit it is handed. So A54xLinuxStart printed
"packaged FDT rejected ... size-limit=0x6c064 status=Bad Buffer Size" and
jumped to Cleanup before LoadImage: v13.60 as committed starts no kernel at
all. The define, the RVA table's byte count and the version strings move
together now, and scripts/verify1361.py compares DTB_SIZE against the
totalsize the payload actually carries instead of against a second copy of the
constant - a check that would have caught it.

v13.60 hands the kernel the memory the phone actually has. Fifteen builds
stopped at the same address - __va(0x9FEC00298), 39.98 GiB, the base of
el2_earlymem and the top of DRAM free memory - read through a linear map that
ends at 4 GiB, so the read is a level 1 translation fault with pgd=0. Every
explanation of that fault needed one thing to be true: a page the kernel owns
in a bank the platform never publishes. So this build publishes it. A stock
boot's /proc/iomem says the second bank is "880000000-9ffffffff : System RAM",
one contiguous 6 GiB from 34 to 40 GiB, and S-Boot's device tree describes it
as three /memory nodes at 34, 36 and 38 GiB. PlatformMemoryMapLib now carries
all three as Conventional write-back memory: the kernel runs on 8 GiB instead
of 1.9 GiB, and map_mem() puts the whole bank in the direct map, so every page
its allocator can be handed has an alias - the top of the bank included. What
keeps the modem, the log ring and EL2 out of that allocator is the tree's job,
and the tree is S-Boot's own again, byte for byte: the six high windows v13.59
cut out (el2_earlymem, cp_rmem, cp_rmem1, mfc_fw_rmem, log_itmon_history,
sec_rdx_bootdev) are memory that exists now, and the kernel reserves them on
its own. mem=39G goes for the reason it was added: it truncates the bank this
build publishes. The panel census should read RSV n=36 hi=6 end=40960M
instead of v13.59's n=30 hi=0 end=4096M.

v13.58 asks the other seven cores a question. The device tree this driver
already hands the kernel is the platform's own declaration of them: eight
/cpus nodes (four ananke, four hercules, enable-method psci), a /psci node
naming hvc, and /exynos-acme with one domain per cluster carrying the whole
frequency ladder - 533-2210 MHz over nine steps for cpus 0-3, 533-2704 MHz
over twelve for cpus 4-7, which is the table the stock kernel's exynos_acme
driver builds its cpufreq policy from. The panel now prints that ladder per
core next to the PSCI answer for every MPIDR: AFFINITY_INFO returns ON or
OFF for a core the monitor knows and INVALID_PARAMETERS for one it does not,
so 8/8 is the smallest statement that all eight can be registered before the
kernel is asked to do it. The probe runs after the table is on screen, so a
monitor that faults on the call leaves the inventory photographed rather
than a blank panel. If the tree's conduit is the one that fails, the tree is
corrected in place to the one that answered, which is the same fix the
kernel would need for its own CPU_ON.

v13.48 ended on a console the kernel owned: the photo after that flash is
480x1920 text on the panel S-Boot set up, copied line for line - panic,
_printk, uprintk, machine_restart - repeating with the yellow band this driver
painted still visible down one edge. That is not a display fault; it is the
panic reboot path printing through the console, each print taking a new panic,
until the ring dropped 458,575 messages. The real Oops is still in there,
buried under copies of the storm that followed it.

v13.50 asks the kernel to show its own memory map. The v13.49 screen finally
gave a clean stop: unmap_pages_pte_range walking the page tables of a vmalloc
area built by init_irq_stacks, and the pmd page it wants to read sits at
__va(0x9F099C00298) - above the 39G cap, where memblock_enforce_memory_limit()
has deleted memory and the linear map has no entry. The same shape as v13.46,
which faulted at __va(0x9FEC00298), the base of S-Boot's el2_earlymem.

Both addresses are the top of DRAM. Before changing the map again, this build
prints the map the kernel is actually given: efi=debug dumps every descriptor
with its type and range, so the next screen says whether the top of bank 2
arrives as Conventional Memory (and is then freed into the buddy allocator
from a range the cap already unmapped) or as something else entirely. panic=0
stays, so the dump and the fault both stay on screen.

v13.59 cut the tree down; v13.60 puts it back. __va(0x9FEC00298) is
el2_earlymem: the tree declares it <0x9 0xfec00000 0x1400000>, 20 MiB at
40 GiB, and no map before v13.60 published a byte above 4 GiB, so the linear
map had no PGD slot for it and the first touch there is a level 1 translation
fault with pgd=0 - which is what the screen shows. reserved-memory is
#address-cells 2, #size-cells 1, and five more children reach above 4 GiB the
same way: cp_rmem, cp_rmem1, mfc_fw_rmem, log_itmon_history and
sec_rdx_bootdev all sit between 34 and 35.5 GiB. v13.59 answered by cutting
all six subtrees out of the tree, byte for byte otherwise, the freed space
left as FDT_NOP so every offset stayed where it was - and the fault did not
move, because what a tree says about memory the map does not cover was never
the whole story. v13.60 publishes the bank, so the tree can name it: the
shipped blob is S-Boot's own again and the census it feeds reads RSV n=36
hi=6 end=40960M, where n counts the children, hi the ones whose reg leaves
[0x80000000,0x100000000), and end the highest end declared at all, in MiB.

v13.64 answers the question v13.63 could only ask. The firmware half of the
handoff is verified down to the readback of the property it writes - the copy
lands, the magic is checked twice, the config table points at the patched tree -
and the kernel still reaches prepare_namespace with an empty rootfs. That leaves
two possibilities and they print the same panic: either the range never left
/chosen, or the kernel received it and rejected the stream. Neither answer is on
any photo, because both are written in the first second of the log. So the panel
now carries KINITRD, a byte of bits read out of the previous boot's own log (the
unpack line, the rejection reason, the free, the command line, /init), and the
mark list keeps sixteen lines, including the opening of the boot, instead of the
twelve that only ever caught the tail. panic=10 replaces panic=0: ten seconds
after the panic the kernel asks PSCI for a reset, and the panel comes back on its
own instead of waiting for a power cycle nobody times. The initrd bound is the
Reserved row now, not FD + FD_TO_JOURNAL, because that one moved with a base
S-Boot chooses and a low base cleared /chosen without a word.

v13.65 takes the last unknown off the panel by removing it. v13.64's photo
carries the whole chain at once: "RAMDISK: gzip image found at block 0" proves
/chosen delivered a range whose first bytes are the gzip header this image
shipped, "uncompression error" proves both of the kernel's readers rejected
the stream, and the panic in mount_root proves rootfs stayed empty. A stream
whose header is right and whose body is wrong is either a bad stream or a good
stream that was copied badly, and nothing in that log separates the two. So the
payload carries a plain newc archive instead of gzip - no decompressor between
the kernel and the bytes, and it still fits the 2 MiB slot - and the length
stamp page grows two words: a CRC-32 of the payload and a tag naming the format.
The firmware checksums the source against the build's word, checksums the copy,
and checksums the copy again as the last act before StartImage, with two
re-copies allowed if the range moved. INITRD CRC and INITRD GATE carry both
numbers to the photo: a STAT of 0x00 beside GATE 0x0101 is the claim that the
kernel read exactly the bytes the build wrote, and the boot after that one
settles which side of the handoff was lying.

v13.67 stops treating a checksum as a gate. v13.66's photo carries the token in
the kernel's own last line - "Cannot open root device \"A54X?100000\"" - and that
is STAT 0x10 beside GATE 0x0000: the source checksum did not match the build's
word, so v13.66 never allocated a slot, never copied, cleared /chosen and
started a kernel with no initramfs at all. A kernel with the wrong initramfs
can say why it failed; a kernel with none says nothing, and the screen cannot
show the 5.2 s where the decision was taken either way. So the copy and the
/chosen range now happen whenever the archive is plausible - size, newc magic
and stamp agree - and the source and copy checksums become two words in the
root= token instead of two ways to abort the handoff. The destination is
allocated rather than named: AllocateMaxAddress below 0xB0000000 as
EfiLoaderData, the one type arm64's efi_init() keeps as memory, while the old
constant 0x85100000 is both a /memreserve/ entry in the tree this image carries
and the row S-Boot's ramdisk occupies - memblock owns it before
reserve_initrd_mem() runs, and that function disables an initrd whose range it
calls reserved. The patcher also wrote its six digits one character late, which
is why v13.66's token reads A54X?100000 and not A54X100000.

v13.69 makes user space own the panel. v13.68's photo is the proof of the
handoff: "A54X INIT-0 pid 1 running" on the efifb boot console is PID 1
printing, so the archive unpacked, /init executed and DEFEX was disarmed by
androidboot.verifiedbootstate=orange. What the panel still shows is the kernel
console, because that is the only writer this port has: no DRM, no fbdev, no
VT, nothing binds the S5E8835 panel. The firmware is the last owner of the
pixels and ExitBootServices takes its GOP away, so this build carries the
geometry across on the command line (a54xfb=base,w,h,stride,format, appended
after a54xmap= in the same 640-character buffer) and ships a freestanding
aarch64 binary, /fbtext, in the initramfs. It reads /proc/cmdline, maps the
framebuffer through /dev/mem and paints a status screen from procfs: kernel,
model, cpu, memory, block devices, mounts, uptime and the user-land log. The
device nodes gain dev/mem (1:1), and /init silences printk (echo 1 >
/proc/sys/kernel/printk) before it starts /fbtext, so no console write can
paint over the frame the user space process drew.

v13.68 boots the kernel into user space. v13.67's photo carries the whole
handoff at last, and the last line before the panic is not a VFS panic: there
is no "Cannot open root device", so init_eaccess("/init") returned 0 and the
rootfs has an /init - the initramfs this firmware published was unpacked. What
stopped the boot was DEFEX. kernel_init_freeable() ends with
defex_load_rules(), and security/samsung/defex_lsm/core/defex_rules_proc.c
panics "[DEFEX] Signature mismatch." unless boot_state_unlocked is set. That
flag has exactly one writer, verifiedboot_state_setup() in defex_lsm.c, and
it is fed by "androidboot.verifiedbootstate=" out of the kernel command line
(or the same key in the Android bootconfig, which this handoff does not
carry). A stock boot passes androidboot.verifiedbootstate=orange and ours
passed no androidboot.* token at all, so DEFEX stayed armed and killed PID 1
inside kernel_init_freeable. This build passes it, plus
androidboot.warranty_bit=1 for the stock-like "Warranty bit setup" line; the
two __setup handlers print "Device is unlocked and DEFEX will be disabled"
early in the boot, which is the cheapest proof on the next photo that the
command line arrived intact.

The rootfs also gets the device nodes it never had. dev/console (5:1) is what
console_on_rootfs() opens, and without it kernel_init() runs /init with closed
stdin/stdout/stderr - v13.67's "Warning: unable to open an initial console."
is exactly that failure - while dev/null (1:3) and dev/kmsg (1:11) let /init
write to printk before devtmpfs exists. /init mounts devtmpfs first and picks
its log channel afterwards, so every "A54X INIT-<n>" record reaches the
efifb bootconsole keep_bootcon left registered: the first user-space text
this port can put on the panel.

v13.66 moves the archive out of the kernel's way and gives the next photo the
firmware's own answer. v13.65's claim holds on its side of the handoff - the
copy is checksummed against the build's word three times, the last of those
after every allocation the boot makes - and the kernel still finds no /init, so
the bytes the kernel reads are not the bytes that were copied. The destination
was the one thing left unpinned: 0x82300000 sits inside the span the stock
kernel image occupies on this board (code 0x800B0000-0x820EFFFF, data
0x82280000-0x825AFFFF), it is inside the row the 38.3 MiB decompression buffer
and LoadImage's 41 MiB image are placed from, and it is 0x1C000 bytes below the
journal page this driver writes at the end of every stage. The archive now
lands at 0x85100000, which /proc/iomem records as S-Boot's own 46 MiB ramdisk
and which the kernel image on this board has never been seen to touch, and the
slot is reserved as EfiReservedMemoryType before it is written, so no
contiguous allocation can be placed across it and the kernel's memblock cannot
take it either. The journal collision row goes with the destination it
described. Two channels come back. brd.rd_nr=1 drops fifteen ram devices and
the thirty partition lines they print, which puts the kernel's own "Initramfs
unpacking failed: <reason>" inside the twenty-four rows the ram console keeps.
root= is built as "root=A54X??????" and patched to <INITRD STAT><INITRD GATE>
just before StartImage, so mount_block_root() prints the firmware's verdict on
the last line of a boot that never shows the panel: GATE 0x0101 beside STAT
0x00 in that line means the kernel was handed this build's bytes and lost them
afterwards, and anything else names the stage that did.

v13.49 stops the storm so the first fault can be read. oops=panic goes (a
correctable Oops no longer becomes a restart), panic=0 stops the automatic
reboot entirely, and ignore_loglevel lets the early lines through regardless of
the console level. The panel work of v13.48 stays: lcdtype and mcd-panel.* are
still off the command line, because the photo proves our earlycon draws on the
DECON S-Boot configured and nothing else needs to touch it.

v13.48 takes the panel away from the kernel. v13.47 got past the fault: what
the screen shows after StartImage is no longer a readable Oops but the glitched
white lines the old debug builds used to end on, and the one thing the kernel
can do between the Oops and that screen is reprogram the display. lcdtype and
mcd-panel.* are what make the stock s3cfb and exynos-drm drivers claim DECON
with panel timings taken from a number typed here, and exynos-drm.no_display=0
is the switch that lets them. Both are gone from the command line; the firmware
framebuffer earlycon stays, so whatever the kernel prints still lands on the
panel this driver painted yellow. The DTB is untouched and still carries
S-Boot's own copy of those properties for the day we are ready to hand DECON
over. If the next screen keeps our text to the end, the glitch was the kernel
driver; if it glitches anyway, it is earlier than the display and this cap
changed something else.

v13.47 puts one GiB back into memblock's hands: mem=39G. The v13.46 Oops is
init_irq_stacks() -> __unmap_node_range() -> unmap_pages_pte_range() faulting
on x0 = ffffff897ec00298 with the PGD entry above that address reading zero.
The value is __va(0x9FEC00000) + 0x298, i.e. 8 * 83 past a page-table page at
the base of the el2_earlymem reservation, the topmost 20 MiB of DRAM bank 2.
A page there has to be free memory for the allocator to have handed it out, so
memblock.memory covers it; a covered range is mapped by map_mem(); and the
mapping the fault names is not there. Those three cannot all be true in this
kernel, and the cheapest way to find out which one is false is to take the
chunk away. With the limit at 39 GiB memblock_enforce_memory_limit() deletes
[0x9C0000000, 0xA00000000) from memblock.memory and from the linear map at
once, so nothing can be allocated there and nothing can be unmapped there. If
the Oops moves, the page was a symptom of a linear map with a hole in it; if
it disappears, the top GiB of DRAM is where the tree and this kernel disagree,
and the next step is a bank 2 that ends where the kernel thinks it ends.
loglevel=7 replaces 6 in the same build so the boot prints "Memory:" and says
out loud how much of the tree survived the limit.

 v13.46 removes the mem= cap v13.44 put on the kernel command line. That cap
ran in arm64_memblock_init(), after the bootloader had already placed data
above the new limit, and it deletes the tail of DRAM bank 2 from
memblock.memory - so map_mem() never builds a linear alias for it. The page
at 0x9FEC00000 that v13.45 faulted on (ffffff897ec00298, i.e.
__va(0x9FEC00298)) is the base of the el2_earlymem reservation in the tree,
the last 20 MiB of bank 2. The kernel now sees every byte the device tree
describes, so every page it can allocate has a linear alias.
ignore_loglevel is gone with it: during setup_arch the console level still
comes from parse_early_param(), and that flag forced every pr_debug() of the
boot onto the panel.

v13.45 is about time, not behaviour. The previous-boot screen held the panel
 for a hundred and twenty seconds before StartImage, and a bring-up boot that
 prints a thousand kernel lines was spending longer parked in the firmware
 than it spends booting. The hold is twenty seconds now; the screen, its
 content and every colour and marker above it are untouched.

  v13.11 answers the one question two flashes failed to: does a frame we
  write reach the panel at all? Every fill now reports the EFI_STATUS of the
  Blt that performed it, the first screen is painted black through the same
  call, and the log readback shows only its last fourteen lines, one blank
  row apart, because a dense wall of small white glyphs is unreadable in a
  photo.

  v13.10 adds a readback of Samsung's kernel log buffer
  (0x200000@0x91200000, the address S-Boot itself passes) as the first
  screen: this kernel has neither fbcon nor simple-framebuffer, so a DRAM
  region that survives a warm reset is the only route its log can take off
  the device. The dump prints before the first load from that region, so an
  S2MPU fault there names itself instead of hanging silently.

  v13.9: the panel is now a staged test, because one photo of the v13.8
  result (a uniform near-white field) could not be attributed: our blue
  fill, the UEFI console and something else all were candidates. The
  driver paints dark blue, prints the GOP mode and the step report, draws
  five colour bars along the bottom, waits 20 s, turns green for 8 s, then
  turns red and only then calls StartImage.

  Outcome map for the resulting photos:
    blue + bars + "linux:" lines -> our fill and the step report, with the
                                    bars proving the pixel format and line
                                    stride; the %r of the failing step is
                                    in the photo,
    the blue never appears       -> the display is not the frame the GOP
                                    describes (see the gop: line on a later
                                    screen) or the driver did not run,
    green after 20 s             -> UEFI survived the whole load path,
    red, then anything else      -> the kernel took DECON away from UEFI,
                                    which is the first proof it executed.

  v13.12 makes the driver a mode switch instead of an unconditional one-way
  trip: the 512-byte A54XESP! header at 0x80869000 has a reserved word that
  used to be zero, and the ESP builder can write "LNX1" into it. With that
  word the driver runs the staged test and StartImage's the kernel; without
  it the driver returns without touching the panel or the GOP, and BDS goes
  on to start the UEFI Shell exactly as v13.6 did. The reason for the
  switch: v13.6's shell renders normally on this panel, while every image
  that starts the kernel ends on an unreadable field of vertical stripes,
  and one image should be able to produce both screens without a rebuild.

  v13.24: two changes, both from the v13.22 photo (a plain shell, no
  orange, no blue).

  1. The EndOfDxe group GUID was a hand-typed literal whose last six bytes
     were wrong, so CreateEventEx registered on a group nothing signals and
     this driver was dispatched into silence at every boot since v13.18. It
     now uses gEfiEndOfDxeEventGroupGuid from MdePkg.

  2. The panel is the report, not the console. The platform signals EndOfDxe
     at the top of PlatformBootManagerBeforeConsole, before BDS connects the
     consoles, so gST->ConOut is still the dummy console and every Print
     below may go nowhere. Each step therefore paints the whole panel with a
     colour that survives whether or not a single character was rendered:

       black     callback entered, console and GOP reported
       blue      display works, five bars drawn
       purple    the DTB at base + 0x2110000 has the FDT magic
       cyan      Tiano header parsed: KernelSize / ScratchSize are known
       pink      the unpack buffer and the scratch pool were allocated
       green     the kernel unpacked: MZ, "ARMd" and a sane image_size
       navy      (v13.28) the FDT table is installed, LoadImage is next
       yellow    LoadImage returned, StartImage is next
       red       StartImage returned - the kernel did not keep the machine
       magenta   (v13.28) no A54XESP! signature anywhere in DRAM
       dark red  (v13.28) LoadImage refused the unpacked image

     A stall names itself: the colour on the panel is the last step that
     succeeded, and the step after it is the one to look at.

  v13.25 measured instead of guessing: the shell-mode branch scanned DRAM
  for "A54XESP!" and painted seven big white hex lines on a black band. The
  photo of that build read

    1  80869000            the scan found the signature here
    2  0000000080169000    BootShim's word at 0x80000008 = the FD it jumped to
    3  FFFFFFFFFFFFFFFF    0x807C1000 is FD padding, not the header
    4  FFFFFFFF            ... so its mode word was never LNX1
    5  0000000000000000    0x81140000 is zero padding, not the kernel
    6  46E6C17B541E82A3    0x821C0000 holds packed-kernel bytes
    7  000000008A000000    S-Boot's x0 FDT pointer, page survived

  Those three region reads match the packaged image byte for byte once it is
  shifted up by 0xA8000, and line 1 minus line 2 is exactly the FD size
  (0x700000), so that boot loaded the image at 0x80158000. The firmware had
  booted all along because PlatformGetFvBase() walks DOWN from its own PC
  looking for _FVH instead of trusting PcdFdBaseAddress: PrePi found its FV
  wherever it really was, and only the hand-typed constants in this file, in
  A54xEspDxe and in the memory map were 0xA8000 short of it.

  v13.26 derived the three addresses at run time - the signature scan as the
  primary evidence, BootShim's word at 0x80000008 as the cross-check - and
  refused to hand off unless the derived base equalled the one this file and
  the memory map were compiled for. Flashed, it measured 0x801B8000: same
  arithmetic (line 1 minus line 2 is still 0x700000, the header still reads
  "A54XESP!" / version 1 / block size 512 / mode LNX1, the packed kernel's
  first bytes are still 0x0248AA0001057960 and the DTB's still start
  0x3CC10600EDFE0DD0), 0x60000 higher. So the refusal did its job and the
  panel showed the readout instead of unpacking into memory the allocator
  could own. Two boots of images of identical size are 0x60000 apart: the
  address S-Boot chooses is NOT deterministic and no build may assume it.

  v13.27 stops asking "is this the base I was built for" and asks "is the
  payload inside the one Reserved row that does not move". That row is
  0x81000000..0x82600000 - 22 MiB holding the kernel at base + 0x1090000,
  the DTB at base + 0x2110000 and the image's own tail - and the DXE pool
  starts above it at 0x82600000. Inside the window the scanned addresses are
  used as found, and a shim word that disagrees is only printed; outside it
  the readout is painted and nothing is unpacked. A54xEspDxe scans for the
  same signature, so the FAT volume follows the image too. After the green
  field the derived addresses are painted for six seconds, so a hang at
  StartImage still leaves them in the photo.

  v13.28 splits the two ends that v13.27 left joined. On the panel, navy is
  now painted between the readout and LoadImage, yellow moved behind
  LoadImage, and LoadImage's refusal and a failed scan get colours of their
  own - so "stuck on the lines" becomes "stuck in the FDT install" or "stuck
  in LoadImage" without a single character of text being legible. In
  A54xEspDxe the volume is no longer published at all in linux mode: nothing
  mounts it, and at a moved base its tail covers the live UEFI stack that
  DiskIo/PartitionDxe/Fat would then bind to. That is also why a v13.27
  boot could sit on the seven lines with no shell: the driver had returned,
  and BDS was left with a block device straddling the stack.

  v13.32: the v13.28 flash answered with MAGENTA, i.e. the signature scan over
  0x80000000..0x82300000 found nothing at all - and that window was the bug,
  not the image. It had been sized for a base near 0x80158000, so an image
  S-Boot places higher was reported missing while it was executing. Two
  changes follow. First, the base is no longer searched for: BootShim.S
  (SHAPE_MODE) already stores the FV address it verified at 0x80000008, so
  re-reading "_FVH" there either confirms that word - and it IS this boot's
  base - or the fallback scan, now the whole 256 MiB, has to find the header.
  Second, the allocator owns every byte outside the one Reserved row, so the
  packed kernel and the DTB are copied INTO that row (16.8 MiB of 22 MiB)
  instead of refusing a moved base. From there on no address in this driver is
  a guess: everything is FD + a fixed RVA, and the window is a property of the
  copy, not of where S-Boot happened to put the image.

  v13.34 read the inherited initrd range too strictly: it demanded that
  linux,initrd-start/-end be #address-cells * 4 bytes wide, and the Samsung
  tree declares #address-cells = 2 on / while shipping both properties in four
  bytes - exactly what S-Boot writes and what the kernel reads with
  of_read_number (prop, len / 4). The handoff returned EFI_LOAD_ERROR with the
  stage-4 field on screen. v13.35 decodes the value from the property length
  instead, accepts the zeroed range it leaves behind (initrd_start == 0 is the
  kernel's "no initramfs"), paints teal between the two copies and the tree
  parse, and marks a failed exit with a block in the top-right corner.

  v13.36 answers the frame v13.35 flashed: pink stage 7 with that corner block.
  Stage 7 is the unpack, and the unpack called UefiDecompress() - the UEFI 2.0
  decoder, mPBit 4 - on a stream that tools/v1336-linux.sh packs with
  `TianoCompress -e`, which is the Tiano algorithm, mPBit 5. BaseTools proves
  the mismatch offline: `TianoCompress -d` turns the packed 0x1057968 bytes
  back into the stock kernel's exact md5 bf8c84be..., while `-d --uefi` emits
  nothing. The decoder now asks for version 2 (the version-2 entry point lives
  in the library object this driver already links), and the five checks that
  can fail between pink and green each count their failure out as red squares
  at the bottom left, so the next frame names the check and not just "error".
  v13.37 answers the four red squares v13.36 flashed. The count is a check
  number, and 4 is the optional-header test: it required the full 240-byte
  PE32+ struct, but an arm64 Image declares only the directories it has - this
  kernel's optional header is 160 bytes (112-byte fixed part + 6 entries) with
  NumberOfRvaAndSizes = 6, and BasePeCoff.c accepts exactly that relation:
  (SizeOfOptionalHeader - 112) == NumberOfRvaAndSizes * 8. So the driver
  rejected the very image LoadImage accepts, and the decoder was fine - the
  unpacked bytes really are the stock kernel. The test now mirrors the loader's
  rule instead of a struct size, and prints what it saw.
  v13.38 answers the yellow frame v13.37 flashed, and yellow is the answer
  that moves the investigation out of the firmware: stage 11 means the panel
  was painted, LoadImage accepted the kernel, StartImage was called, and the
  call never came back. The kernel is executing and the firmware will not
  print again. What the kernel said is now the only question, and this kernel
  cannot answer it through the display - it has neither fbcon nor
  simple-framebuffer - but it does answer through Samsung's ram console,
  because the cmdline carries console=ram and
  sec_debug_next=0x200000@0x91200000, and that window survives a power cycle.
  So every boot now begins by painting the tail of that window: boot N shows
  boot N-1's last 24 lines, written by the kernel this build just handed the
  machine to. Only then does the stage ladder run, unchanged, so yellow is
  still reachable behind the log. The read is gated on the memory map the
  driver already captured, and the marker is painted before the first byte of
  the region is touched, so a read that faults names itself in the photo
  instead of blanking the panel as v13.10 did.

  v13.39 answers the two things v13.38 could not: the kernel had nothing to run
  and the log screen was shown too early to be photographed. The image now
  carries an initramfs - tools/linux-init, a 2 KiB freestanding ARM64 init that
  mounts proc/sys/dev and writes heartbeat lines to the ram console - at
  INITRD_RVA inside its own PE tail; the tree the kernel parses gets
  /chosen linux,initrd-start/end pointing at it, and SetFdtInitrdRange proves
  the range by reading it back the way the kernel will. The log screen moved
  from the first step to the last step before StartImage and holds 45 seconds,
  so a photo taken after the ladder shows either the previous boot's kernel log
  or the yellow frame that follows it - never a stage that has already passed.
  v13.40 gives that /init somewhere to live. v13.39's initramfs held a 2 KiB
static program that could only print; the slot was 256 KiB because the PE was
sized for the kernel alone, so a real userland did not fit and 256 KiB is also
the smallest the page table is worth. This build carries a static BusyBox
(shell, mount, dmesg, cat, ls, tail, sleep) as /bin/busybox, the applet
symlinks it needs and a /init script instead of the C program, packed by
tools/linux-init/mkrootfs.py. To make room the PE grows from 0x21C0000 to
0x2380000 (33.0 -> 35.5 MiB; the v13.6 image that flashed was 40.9 MiB, so the
partition limit that rejected v13.8 is not in reach): kernel, DTB and the
0x217FF00 length stamp keep their RVAs, the initramfs slot becomes 2 MiB at
0x2180000, and everything the driver checks at run time - the Reserved
payload row 0x81000000..0x82600000 - still contains the tail (it ends at
0x824D8000). The boot then has a userspace: /init records what it finds,
including the tail of the kernel's own log, into the ram console, which is the
screen the next boot paints.
v13.41 makes that screen a boot logger. Every stage this driver paints is
also written to one page of DRAM past the PE (0x824D8000 at run time, inside
the same Reserved row), so the next boot can say how far the boot before got
even when the kernel said nothing at all: the screen leads with BOOT n /
PREV m STAGE k, classifies the log it found (USERLAND OK, USERLAND PART,
KERNEL PANIC, NO WORKING INIT, KERNEL ONLY, NO KERNEL LOG) and paints the
frame in that class's colour, then holds 120 seconds. The journal is memory,
not storage: no flash write and no variable store, and a cold boot that
loses the page reads as FIRST BOOT instead of inventing a stage.
Copyright (c) 2024, Galaxy A54 5G (SM-A546B) port contributors.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDecompressLib.h>
#include <Library/UefiLib.h>
#include <Chipset/AArch64.h>
#include <Library/ArmLib.h>
#include <Library/ArmSmcLib.h>
#include <Library/ArmHvcLib.h>
#include <Protocol/A54xLinuxBoot.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/LoadedImage.h>
#include <IndustryStandard/PeImage.h>
#include <Pi/PiFirmwareVolume.h>
#include <Guid/EventExitBootServiceFailed.h>
#include <libfdt.h>

// v13.27: physical = PAYLOAD_BASE + RVA, and PAYLOAD_BASE is a MEASURED
// value now - 0x80158000, from the v13.25 readout (see the file header).
//   ESP header         RVA 0x00711000 -> 0x80869000  (0x43EE00 bytes)
//   compressed kernel  RVA 0x01090000 -> 0x811E8000  (0x0EAE508 bytes)
//   device tree        RVA 0x02110000 -> 0x82268000  (0x6C13C bytes)
// The image ends at 0x82318000 and the memory map reserves
// 0x81000000..0x82600000 for the two payload copies (v13.69). The macros below are what
// this build EXPECTS; A54xLinuxStart derives the same three addresses from
// DRAM and holds the boot if they disagree with them.
//
// v13.8: the first v13.7 image put the kernel at 0x82240000, which forced
// SizeOfImage to 0x3400000 (52 MiB) - Odin aborted the write ("Complete
// (Write) operation failed") because the boot partition is smaller. The
// kernel now sits in the padding between the UEFI heap and the entry RVA
// 0x02100000 (where make-pe-wrap.py keeps the BootShim copy
// S-Boot jumps to), so the whole image was 0x21C0000 (33 MiB), below the
// 40.9 MiB of the v13.6 image that did flash.
#define PAYLOAD_BASE         ((UINT64)0x80158000)
#define ESP_RVA              (0x00711000U)
#define KERNEL_RVA           (0x01090000U)
#define DTB_RVA              (0x02110000U)
//
// v13.69: this is no longer the stock GKI blob. The stock kernel cannot hand
// the panel to user space at all - no /dev/mem, no /dev/fb0, no devtmpfs and
// no VT in its defconfig, and MODVERSIONS+CFI+LTO keep out-of-tree modules
// out - so the payload now carries a kernel built from the product tree
// (s5e8835-a54xnaxx_defconfig + DEVMEM, DEVTMPFS, VT, FB_SIMPLE, SYSFB_SIMPLEFB
// and FRAMEBUFFER_CONSOLE). 32,373,248 bytes of Image compress to 15,394,056
// (0xEAE508) with TianoCompress -e, 1.8 MiB inside the 0x1080000 gap the DTB
// destination leaves at 0x82200000.
//
#define KERNEL_PACKED_SIZE   (0x00EAE508U)
//
// v13.61: S-Boot's own total, 442684 bytes. v13.51 cut the packaged tree to
// the four banks below 4 GiB and this constant went with it (0x6C064); v13.60
// put the tree back but not this number, and ReadFdtInitrdRange rejects a tree
// whose fdt_totalsize exceeds the limit it is given (EFI_BAD_BUFFER_SIZE at
// A54xLinuxStart), so that build stopped before LoadImage. Copy length and
// parse limit are the same fact: the size of the blob make-pe-wrap.py packed at
// DTB_RVA, which scripts/verify1361.py now compares against the payload.
//
#define DTB_SIZE             (0x0006C13CU)

//
// v13.27: what actually has to be true at run time. The image moved 0x60000
// between two flashed builds (v13.25 readout 0x80158000, v13.26 readout
// 0x801B8000 - both times line 1 = base + 0x711000 and line 2 = base +
// 0x11000), so PAYLOAD_BASE above is only the value the memory map was drawn
// for. The kernel and the DTB must land inside the single Reserved row that
// does not move with it: 22 MiB from 0x81000000 to 0x82600000.
//
#define PAYLOAD_WINDOW_BASE  ((UINT64)0x81000000)
#define PAYLOAD_WINDOW_END   ((UINT64)0x82600000)
//
// v13.32: the two copies must not overlap. Until v13.31 the DTB destination was
// 0x82100000, which is *inside* the packed kernel's own extent: copying the
// kernel to 0x81000000 makes it run to 0x82157968 (0x1057968 bytes), and the
// DTB copy, which runs second, then overwrote the last 0x57968 bytes of the
// compressed stream before UefiDecompress ever saw them - on a build whose
// panel never got past the copies, so nobody had cause to look. The DTB ended
// at 0x8226C13C as well, i.e. past PAYLOAD_WINDOW_END. Putting it on the next
// 2 MiB boundary above the kernel leaves a 0xA8698-byte gap and keeps both
// copies inside the row, which is now a build-time requirement:
//
// v13.69: the rebuilt kernel is 0xEAE508 packed, so the extent is now
// 0x81000000..0x820EA508 and the gap above it is 0x115AF8.
//
#define PAYLOAD_WINDOW_DTB   ((UINT64)0x82200000)
STATIC_ASSERT (
  PAYLOAD_WINDOW_BASE + KERNEL_PACKED_SIZE <= PAYLOAD_WINDOW_DTB,
  "the packed kernel must end before the DTB destination"
  );
STATIC_ASSERT (
  PAYLOAD_WINDOW_DTB + DTB_SIZE <= PAYLOAD_WINDOW_END,
  "the DTB must fit inside the reserved payload row"
  );
#define SEC_LOG_BASE         ((UINT64)0x91200000)
#define SEC_LOG_SIZE         (0x00200000U)
// v13.38: the ram console is read back and painted, not printed. v13.8..v13.10
// collected these same lines and handed them to Print(), which on this build
// goes to a null console - so the reason two screens came back as "white lines
// and blocks" was never the log's shape, it was that nothing drew it. The
// driver now owns an 8x8 font (mAsciiFont) and paints SEC_LOG_LINES lines of
// SEC_LOG_WIDTH columns at 3x: 1056 x 768 pixels, the full width of the panel
// and a third of its height, sized so a phone photo resolves every glyph.
#define SEC_LOG_LINES        24
#define SEC_LOG_WIDTH        44
//
// v13.41: the boot journal. Every stage this driver paints is also written to
// one page of DRAM that nothing else in this boot touches: the first page past
// the PE, 0x824D8000 at run time, still inside the Reserved row the kernel is
// given (that row ends at 0x82600000). The next boot reads it back and prints
// how far the boot before got, so "yellow and it stays" stops being ambiguous:
// stage 11 with no kernel log is a kernel that took the machine, and stage 11
// with INIT lines is a kernel that ran a userland.
//
// It is memory, not storage: no flash write and no variable store are
// involved. A cold boot that loses the page reads as FIRST BOOT.
//
#define BOOT_JOURNAL_MAGIC 0x3130474CU
#define BOOT_JOURNAL_VERSION 1U
#define BOOT_JOURNAL_RVA 0x02380000U
#define FD_TO_JOURNAL (BOOT_JOURNAL_RVA - 0x00011000U)

// v13.12 mode switch. A54xEspDxe publishes the 512-byte A54XESP! header at
// 0x80869000, the first byte after the FD (0x80169000 + 0x700000); its last
// field was Reserved and ignored, and tools/mkesp.py writes "LNX1" into it
// for a Linux-autostart build. Any other value, including the zero every
// earlier build wrote, means the shell must own the panel: this driver then
// returns without a single Blt.
#define ESP_HEADER_BASE      (PAYLOAD_BASE + ESP_RVA)

//
// v13.32: everything in the payload is addressed as FD + a fixed offset, where
// FD is the firmware volume BootShim verified (its FV header starts at RVA
// 0x11000 inside the packaged image, so FD_TO_x = x_RVA - 0x11000). The values
// are written out because a subtraction of two UINT32 macros is not worth the
// reader's time; the arithmetic is in the comment.
//
#define FD_RVA               (0x00011000U)
#define FD_TO_ESP            (0x00700000U)   // ESP_RVA    (0x00711000) - FD_RVA
#define FD_TO_KERNEL         (0x0107F000U)   // KERNEL_RVA (0x01090000) - FD_RVA
#define FD_TO_DTB            (0x020FF000U)   // DTB_RVA    (0x02110000) - FD_RVA
#define FD_TO_INITRD_LEN     (0x0216EF00U)   // INITRD_LEN_RVA (0x0217FF00) - FD_RVA
#define FD_TO_INITRD         (0x0216F000U)   // INITRD_RVA     (0x02180000) - FD_RVA
#define INITRD_SLOT_SIZE      (0x00200000U)   // initramfs window, PE tail ends 0x2380000
//
// v13.65: the length stamp page carries three words instead of one - the byte
// count, a CRC-32 of those bytes, and a tag naming the archive format. The
// count alone said how much to copy and never whether the payload still held
// what the build put there, and v13.64's kernel rejected the stream at both of
// the readers it has: the initramfs unpacker fell back to the legacy path, the
// legacy path found the gzip header at block 0 and then failed to inflate it,
// and /chosen demonstrably carried the range. A copy that is not the source is
// the one explanation that fits all three of those at once, so the firmware now
// checksums the source against the build's own word, checksums the copy, and
// checksums the copy again as the last act before StartImage.
//
#define INITRD_STAMP_TAG      (0x4F495043U)   // "CPIO": an uncompressed newc archive
//
// v13.63: the initramfs gets a destination of its own, on a fixed address, the
// way the DTB already does. v13.62 reached PID 1 and then panicked in
// mount_block_root() with an empty rootfs, and the kernel said nothing about
// the initramfs - which is what this driver does when its four window tests
// fail: it clears /chosen and boots a kernel that cannot find /init. Three of
// those four tests were comparisons against mFdBase, i.e. against wherever
// S-Boot happened to load the image this boot, so the same source could hand
// the kernel a range on one flash and drop it on the next. The copy below
// makes the published range a build-time constant.
//
//
// v13.66: the slot has to be somewhere the kernel cannot be. Every build from
// v13.63 to v13.65 copied the archive to 0x82300000: inside the same 22 MiB
// row as the packed kernel source, inside the span the stock kernel image
// occupies on this board (/proc/iomem records code at 0x800B0000-0x820EFFFF
// and data at 0x82280000-0x825AFFFF), and 0x1C000 bytes below the
// boot journal page this driver writes at the end of every stage. The build's
// own walk of the archive - the kernel's state machine, replayed byte for byte
// - accepts the shipped bytes entry by entry, so the archive is not the
// variable; the landing site is. The same /proc/iomem puts S-Boot's own
// ramdisk at 0x85100000-0x87E7BFFF: 46 MiB that the image on this board has
// never been seen to touch. The copy goes there, and the slot is reserved in
// the EFI map before it is written, so the 38.3 MiB decompression buffer,
// LoadImage's 41 MiB image and the EFI stub's relocation buffer - each one a
// single contiguous run, and no run spans a Reserved row - cannot be placed
// across it.
//
// v13.67: the constant is kept because the row it names is still the row the
// board documents - S-Boot's ramdisk at 0x85100000-0x87E7BFFF in /proc/iomem -
// but it is no longer the destination. That row is also a /memreserve/ entry
// in the tree this image carries, so memblock owns it before the kernel reads
// /chosen, and reserve_initrd_mem() disables any initrd whose range memblock
// already calls reserved. The destination is now whatever the firmware hands
// out below INITRD_SLOT_CEILING as EfiLoaderData: ordinary System RAM for the
// kernel, above every fixed row on this board, and taken before it is written.
//
#define INITRD_SLOT_BASE      ((UINT64)0x85100000)
#define INITRD_SLOT_CEILING   ((UINT64)0xB0000000)
STATIC_ASSERT (
  PAYLOAD_WINDOW_DTB + DTB_SIZE <= PAYLOAD_WINDOW_END,
  "the DTB copy must end inside the payload row"
  );
STATIC_ASSERT (
  (PAYLOAD_WINDOW_END + (UINT64)INITRD_SLOT_SIZE) <= INITRD_SLOT_CEILING,
  "the initramfs slot must sit above the payload row"
  );
//
// DRAM_END is defined further down the file, so the last bound is spelled
// literally here: 0xB8000000 is the top of the second bank this board
// describes, and its own STATIC_ASSERT on DRAM_END keeps the two in step.
//
STATIC_ASSERT (
  INITRD_SLOT_CEILING <= (UINT64)0xB8000000,
  "the initramfs slot must sit inside DRAM"
  );

//
// The FV header starts with 16 bytes of ZeroVector, then the signature.
//
// exynos1380.fdf: BlockSize 0x00001000 x NumBlocks 0x700, and the FV's
// FvLength field is that product. Used to tell this image's volume from any
// other page of DRAM that starts with "_FVH".
#define FD_VOLUME_SIZE       (0x00700000U)

#define FVH_SIGNATURE_OFFSET (0x28U)
#define ESP_MODE_OFFSET      (0x14U)
#define ESP_MODE_LINUX       (0x314E584CU)   // "LNX1" little-endian

// v13.27: BootShim.S, SHAPE_MODE path, stores the FD address it verified and
// jumped to at 0x80000008 ("str x28, [x7, #8]"). It is not adr(_Payload).
#define SHIM_FD_WORD         ((UINT64)0x80000008)

// Filled in once per boot by A54xLinuxStart from the measured base;
// PaintReadout reads them so a mismatch photo describes what was probed.
STATIC UINT64  mFdBase;
STATIC UINT64  mEspBase;
STATIC UINT64  mKernelBase;
STATIC UINT64  mDtbBase;

//
// v13.56: the digest statics and this screen are unchanged. What changes is
// the platform map: the four DRAM banks the kernel's device tree describes
// are published as Conventional memory, so the kernel's direct map covers
// them, and the gaps between the banks stay Reserved. v13.55 (and v13.50 -
// v13.54) published 0x90000000-0xF1000000 as one Reserved span, and a
// Reserved descriptor that still carries EFI_MEMORY_WB becomes "memory" to
// the kernel's is_memory() but is then marked nomap by
// memblock_mark_nomap(), i.e. it is NOT in the direct map: the kernel
// faults with a level-1 translation fault on the first access into it
// ("Unable to handle kernel paging request at virtual address
// ffffffff897ec00298" = physical 0x97EC00298, inside the DT's
// secure_camera window at 0x96000000 + 64 MiB). The device tree reserves
// that window through a reserved-memory node, which means "not
// allocatable", not "not mapped" - so the firmware has to map it and let
// the kernel reserve it. See PlatformMemoryMapLib.c for the row list.
//
// v13.55 (superseded here): the two coarse HLOS Reserv rows dropped the
// TESTED attribute so the DXE GCD kept them Reserved and the EFI stub
// stopped reclaiming them - but a Reserved descriptor that still carries
// EFI_MEMORY_WB is "memory" to is_memory() and memblock_mark_nomap()
// strips it from the direct map all the same, which is the fault above.
// v13.56 replaces both spans with the DT's four banks.
//
// v13.54: the EFI memory-map digest the kernel command line carries as
// a54xmap=n.../b...M/a...M. Kept in statics so the pre-StartImage panel can
// show them: the printk flood at t=0.000000 scrolled the kernel's own
// "Kernel command line:" echo off the screen before a camera could catch it,
// and the ram console wraps on that flood, so the only reliable photograph of
// the map summary is the one the firmware paints.
//
STATIC UINTN   mA54xMapDescriptors;
STATIC UINT64  mA54xMapBelowBytes;
STATIC UINT64  mA54xMapAboveBytes;
STATIC BOOLEAN mA54xMapValid;

//
// v13.60: the census of /reserved-memory that the same panel prints. v13.59
// shipped a tree with the six high windows cut out, because the map published
// no DRAM above 4 GiB and a window whose base the linear map cannot reach is
// only address arithmetic - v13.46 and v13.58 both stopped at exactly
// __va(0x9FEC00298), el2_earlymem, a level 1 translation fault with pgd=0.
// v13.60 publishes the bank instead, so the tree keeps S-Boot's own copy of
// those windows - they are memory that exists now, and the kernel reserving
// them is what keeps the modem, the log and EL2 out of the allocator. These
// three numbers are how one photo shows which tree the kernel was handed:
// n counts the children, hi the ones whose reg leaves [0x80000000,
// 0x100000000), end the highest end declared at all, in MiB. S-Boot's tree
// reads RSV n=36 hi=6 end=40960M; anything else is not that tree.
//
STATIC UINTN   mA54xRsvNodes;
STATIC UINTN   mA54xRsvOutside;
STATIC UINT64  mA54xRsvTopMiB;

#define ARM64_IMAGE_MAGIC    0x644D5241U              // "ARMd" at 0x38

//
// v13.36: the packed stream the build produces with `TianoCompress -e` is a
// Tiano stream (the decoder reads it with mPBit = 5), while UefiDecompress() is
// the UEFI 2.0 decoder (mPBit = 4). Both algorithms live in the one library
// object this driver already links - BaseUefiDecompressLib.c:849 dispatches
// UefiDecompress -> UefiTianoDecompress (..., 1) - but the library class only
// re-exports the version-1 wrapper, so the version-2 entry point is declared
// here exactly as that file defines it (no EFIAPI on the definition either).
// v13.35 called the version-1 decoder on version-2 bytes and stopped at stage 7:
// `TianoCompress -d` reproduces the stock kernel byte for byte, `-d --uefi`
// produces nothing at all.
//
RETURN_STATUS
UefiTianoDecompress (
  IN CONST VOID  *Source,
  IN OUT VOID    *Destination,
  IN OUT VOID    *Scratch,
  IN UINT32      Version
  );

// v13.23: this used to be a hand-typed literal ending ...81 0b 5d 7a ba db, which
// is not the EndOfDxe group. CreateEventEx accepted it, nothing ever signalled
// that group, and the driver sat in the FV doing nothing at every boot: every
// handoff build so far reaches the shell because of this one line. The platform
// signals gEfiEndOfDxeEventGroupGuid (Platform/RenegadePkg PlatformBm.c:486),
// so use the symbol and let the library own the bytes.
STATIC EFI_GUID  mFdtTableGuid = {
  0xb1b621d5, 0xf19c, 0x41a5, { 0x83, 0x0b, 0xd9, 0x15, 0x2c, 0x69, 0xaa, 0xe0 }
};

//
// Bank 0 of the DRAM the stock device tree describes: 0x80000000 plus
// 0x38000000, which is the first /memory node of sboot-fdt-recovery.dtb.
//
// v13.32: this used to end at 0x90000000. That is not a boundary of anything
// on this platform - it is just above the base v13.25 happened to measure -
// and it was the second half of the v13.29 magenta dead end: a shim word
// pointing at a valid FV above it was rejected, and the scan that followed was
// bounded by the same constant. The map snapshot is what keeps reads safe;
// this pair only says which DRAM bank the payload can live in.
//
#define DRAM_BASE  ((UINT64)0x80000000)
#define DRAM_END   ((UINT64)0xB8000000)
#define MAX_DIAGNOSTIC_MAP_ENTRIES  48

STATIC volatile UINT32  mExitBootServicesFailureObserved;
STATIC EFI_MEMORY_DESCRIPTOR  mMemoryMapStorage[1024];
STATIC UINTN                  mMappedCount;
STATIC UINTN                  mMapDescriptorSize;

STATIC
VOID
EFIAPI
ExitBootServicesFailureNotify (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  (VOID)Event;
  (VOID)Context;
  mExitBootServicesFailureObserved = 1;
}

/**
  Decode a big-endian 32- or 64-bit cell value the way Linux's early initrd
  code does: of_read_number(prop, len / 4). The width comes from the property
  length, never from the node's #address-cells.

  v13.35: v13.34 required Length == Cells * 4, with Cells read from the root
  #address-cells. sboot-fdt-recovery.dtb declares #address-cells = 2 on / and
  still ships BOTH initrd properties as four bytes (0x85100000 / 0x87E7BDE4) -
  that is what the bootloader writes and what the stock kernel accepts, since
  the kernel sizes the value from len / 4. The strict form turned a readable
  tree into EFI_LOAD_ERROR, the handoff jumped to Cleanup, and the panel froze
  on the stage-4 fill: the blue frame with four squares and the five format
  bars that v13.34 flashed.
**/
STATIC
BOOLEAN
ReadFdtAddressByLength (
  IN  CONST fdt32_t  *Property,
  IN  INT32          Length,
  OUT UINT64         *Value
  )
{
  if ((Property == NULL) || (Value == NULL)) {
    return FALSE;
  }

  if (Length == (INT32)sizeof (fdt32_t)) {
    *Value = fdt32_to_cpu (Property[0]);
    return TRUE;
  }

  if (Length == (INT32)(2 * sizeof (fdt32_t))) {
    *Value = LShiftU64 (fdt32_to_cpu (Property[0]), 32) |
             fdt32_to_cpu (Property[1]);
    return TRUE;
  }

  return FALSE;
}

STATIC
EFI_STATUS
ReadFdtInitrdRange (
  IN  CONST VOID  *Fdt,
  IN  UINT64      FdtAddress,
  IN  UINT64      MaximumSize,
  OUT UINT64      *FdtSize,
  OUT UINT64      *InitrdStart,
  OUT UINT64      *InitrdEnd,
  OUT BOOLEAN     *HasInitrd
  )
{
  INT32     Chosen;
  INT32     StartLength;
  INT32     EndLength;
  CONST VOID *StartProperty;
  CONST VOID *EndProperty;

  if ((Fdt == NULL) || (FdtSize == NULL) || (InitrdStart == NULL) ||
      (InitrdEnd == NULL) || (HasInitrd == NULL) ||
      (FdtAddress < DRAM_BASE) || (FdtAddress > (DRAM_END - sizeof (struct fdt_header))) ||
      (MaximumSize < sizeof (struct fdt_header)) ||
      (MaximumSize > (DRAM_END - FdtAddress)))
  {
    return EFI_INVALID_PARAMETER;
  }

  *FdtSize   = 0;
  *InitrdStart = 0;
  *InitrdEnd   = 0;
  *HasInitrd   = FALSE;

  if (fdt_check_header (Fdt) != 0) {
    return EFI_LOAD_ERROR;
  }

  *FdtSize = fdt_totalsize (Fdt);
  if ((*FdtSize < sizeof (struct fdt_header)) || (*FdtSize > MaximumSize)) {
    return EFI_BAD_BUFFER_SIZE;
  }

  Chosen = fdt_path_offset (Fdt, "/chosen");
  if (Chosen < 0) {
    return EFI_SUCCESS;
  }

  StartProperty = fdt_getprop (Fdt, Chosen, "linux,initrd-start", &StartLength);
  EndProperty   = fdt_getprop (Fdt, Chosen, "linux,initrd-end", &EndLength);
  if ((StartProperty == NULL) && (EndProperty == NULL)) {
    return EFI_SUCCESS;
  }

  if ((StartProperty == NULL) || (EndProperty == NULL)) {
    return EFI_LOAD_ERROR;
  }

  if ((StartLength != EndLength) ||
      ((StartLength != (INT32)sizeof (fdt32_t)) &&
       (StartLength != (INT32)(2 * sizeof (fdt32_t)))))
  {
    return EFI_UNSUPPORTED;
  }

  if (!ReadFdtAddressByLength ((CONST fdt32_t *)StartProperty, StartLength, InitrdStart) ||
      !ReadFdtAddressByLength ((CONST fdt32_t *)EndProperty, EndLength, InitrdEnd))
  {
    return EFI_UNSUPPORTED;
  }

  //
  // A zero start is the kernel's own spelling of "there is no initramfs":
  // early_init_dt_check_for_initrd() records the range and
  // populate_rootfs()/unpack_to_rootfs only run when initrd_start is non-zero.
  // ClearFdtInitrdRange() leaves exactly this behind, so it must read back as
  // "no initrd" and not as a malformed tree.
  //
  if ((*InitrdStart == 0) && (*InitrdEnd == 0)) {
    return EFI_SUCCESS;
  }

  if ((*InitrdStart < DRAM_BASE) || (*InitrdStart >= *InitrdEnd) ||
      (*InitrdEnd > DRAM_END))
  {
    return EFI_LOAD_ERROR;
  }

  *HasInitrd = TRUE;
  return EFI_SUCCESS;
}

/**
  Remove the initrd range the packaged tree inherited from the bootloader.

  sboot-fdt-recovery.dtb carries /chosen linux,initrd-start/end pointing at
  [0x85100000,0x87E7BDE4) - the 46 MiB ramdisk S-Boot had loaded when that
  tree was captured. By the time this handoff runs that memory is ours, so a
  kernel handed the tree unchanged decompresses whatever the allocator left
  there as an initramfs before it reaches any console, and a fault in that
  path has no stage of its own on the panel. This image ships without an
  initramfs, so the range is cleared instead of inherited: a zero start is
  "no initrd" to the kernel, and the boot then proceeds to the root mount it
  is known to fail, which is a place a photo can describe.
**/
STATIC
EFI_STATUS
ClearFdtInitrdRange (
  IN VOID  *Fdt
  )
{
  EFI_STATUS  Status;
  INT32       Chosen;
  INT32       StartLength;
  INT32       EndLength;
  VOID        *StartValue;
  VOID        *EndValue;
  UINT64      FdtSize;
  UINT64      Start;
  UINT64      End;
  BOOLEAN     HasInitrd;

  Chosen = fdt_path_offset ((CONST VOID *)Fdt, "/chosen");
  if (Chosen < 0) {
    return EFI_NOT_FOUND;
  }

  StartValue = (VOID *)(UINTN)fdt_getprop ((CONST VOID *)Fdt, Chosen, "linux,initrd-start", &StartLength);
  EndValue   = (VOID *)(UINTN)fdt_getprop ((CONST VOID *)Fdt, Chosen, "linux,initrd-end", &EndLength);
  if ((StartValue == NULL) && (EndValue == NULL)) {
    return EFI_SUCCESS;
  }

  if ((StartValue == NULL) || (EndValue == NULL) ||
      (StartLength != EndLength) ||
      ((StartLength != (INT32)sizeof (fdt32_t)) &&
       (StartLength != (INT32)(2 * sizeof (fdt32_t)))))
  {
    return EFI_UNSUPPORTED;
  }

  //
  // Only the copy in the payload row is written: the value bytes belong to a
  // page this driver copied there, never to the bootloader's own tree.
  //
  SetMem (StartValue, (UINTN)StartLength, 0);
  SetMem (EndValue, (UINTN)EndLength, 0);

  //
  // Prove it from the tree the kernel will parse, not from the write above:
  // if the range still reads as an initrd, the handoff has not been fixed.
  //
  Status = ReadFdtInitrdRange (
             (CONST VOID *)Fdt,
             mDtbBase,
             (UINT64)DTB_SIZE,
             &FdtSize,
             &Start,
             &End,
             &HasInitrd
             );
  if (EFI_ERROR (Status) || HasInitrd) {
    return EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}

/**
  Point /chosen linux,initrd-start/end at the initramfs this image carries.

  v13.39: v13.34..v13.38 cleared the inherited range because the image shipped no
  initramfs, so the kernel that this handoff started had nothing to run /init
  from and stopped at the root mount - a place the panel cannot describe. The
  image now carries tools/linux-init/initramfs.cpio.gz inside its own PE tail,
  and the tree the kernel parses has to say so.

  The property width is whatever the tree already has (4 or 8 bytes).
  #address-cells is deliberately not consulted: see ReadFdtAddressByLength for
  why - sboot-fdt-recovery.dtb declares 2 cells on / and still ships 4-byte
  initrd properties, and the kernel sizes the value from the property length.
  The range is then read back through ReadFdtInitrdRange, the same decoder the
  audit uses, so success here means the kernel will see exactly these bytes.
**/
STATIC
EFI_STATUS
SetFdtInitrdRange (
  IN VOID    *Fdt,
  IN UINT64  InitrdStart,
  IN UINT64  InitrdEnd
  )
{
  EFI_STATUS  Status;
  INT32       Chosen;
  INT32       StartLength;
  INT32       EndLength;
  fdt32_t     *StartValue;
  fdt32_t     *EndValue;
  UINT64      FdtSize;
  UINT64      Start;
  UINT64      End;
  BOOLEAN     HasInitrd;

  if ((InitrdStart < DRAM_BASE) || (InitrdStart >= InitrdEnd) ||
      (InitrdEnd > DRAM_END))
  {
    return EFI_INVALID_PARAMETER;
  }

  Chosen = fdt_path_offset ((CONST VOID *)Fdt, "/chosen");
  if (Chosen < 0) {
    return EFI_NOT_FOUND;
  }

  StartValue = (fdt32_t *)(UINTN)fdt_getprop (
                                   (CONST VOID *)Fdt,
                                   Chosen,
                                   "linux,initrd-start",
                                   &StartLength
                                   );
  EndValue   = (fdt32_t *)(UINTN)fdt_getprop (
                                   (CONST VOID *)Fdt,
                                   Chosen,
                                   "linux,initrd-end",
                                   &EndLength
                                   );
  if ((StartValue == NULL) || (EndValue == NULL) ||
      (StartLength != EndLength) ||
      ((StartLength != (INT32)sizeof (fdt32_t)) &&
       (StartLength != (INT32)(2 * sizeof (fdt32_t)))))
  {
    return EFI_UNSUPPORTED;
  }

  //
  // Big-endian cells, same width as the property this tree shipped with.
  //
  if (StartLength == (INT32)sizeof (fdt32_t)) {
    StartValue[0] = (fdt32_t)SwapBytes32 ((UINT32)InitrdStart);
    EndValue[0]   = (fdt32_t)SwapBytes32 ((UINT32)InitrdEnd);
  } else {
    StartValue[0] = (fdt32_t)SwapBytes32 ((UINT32)RShiftU64 (InitrdStart, 32));
    StartValue[1] = (fdt32_t)SwapBytes32 ((UINT32)InitrdStart);
    EndValue[0]   = (fdt32_t)SwapBytes32 ((UINT32)RShiftU64 (InitrdEnd, 32));
    EndValue[1]   = (fdt32_t)SwapBytes32 ((UINT32)InitrdEnd);
  }

  Status = ReadFdtInitrdRange (
             (CONST VOID *)Fdt,
             mDtbBase,
             (UINT64)DTB_SIZE,
             &FdtSize,
             &Start,
             &End,
             &HasInitrd
             );
  if (EFI_ERROR (Status) || !HasInitrd ||
      (Start != InitrdStart) || (End != InitrdEnd))
  {
    return EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
CaptureAndReportMemoryMap (
  IN  BOOLEAN  PackageInitrdValid,
  IN  UINT64   PackageInitrdStart,
  IN  UINT64   PackageInitrdEnd,
  IN  BOOLEAN  LiveInitrdValid,
  IN  UINT64   LiveInitrdStart,
  IN  UINT64   LiveInitrdEnd,
  OUT BOOLEAN  *PackageOverlapOut,
  OUT BOOLEAN  *LiveOverlapOut
  )
{
  EFI_STATUS             Status;
  UINTN                  MapSize;
  UINTN                  MapKey;
  UINTN                  DescriptorSize;
  UINT32                 DescriptorVersion;
  UINTN                  EntryCount;
  UINTN                  Index;
  UINTN                  Printed;
  EFI_MEMORY_DESCRIPTOR  *Descriptor;
  UINT64                 DescriptorEnd;
  BOOLEAN                PackageOverlap;
  BOOLEAN                LiveOverlap;
  VOID                   *Buffer;

  if ((PackageOverlapOut == NULL) || (LiveOverlapOut == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  *PackageOverlapOut = FALSE;
  *LiveOverlapOut = FALSE;
  Buffer = mMemoryMapStorage;
  MapSize = sizeof (mMemoryMapStorage);
  DescriptorSize = sizeof (EFI_MEMORY_DESCRIPTOR);
  DescriptorVersion = 0;
  MapKey = 0;

  // Static, firmware-owned storage avoids allocating a pool from Conventional
  // memory before determining whether that memory still contains the initrd.
  Status = gBS->GetMemoryMap (
                  &MapSize,
                  (EFI_MEMORY_DESCRIPTOR *)Buffer,
                  &MapKey,
                  &DescriptorSize,
                  &DescriptorVersion
                  );
  if (EFI_ERROR (Status)) {
    Print (L"linux: preflight GetMemoryMap failed %r bytes-needed=0x%lx buffer=0x%lx\r\n",
           Status, (UINT64)MapSize, (UINT64)sizeof (mMemoryMapStorage));
    return Status;
  }

  if ((MapSize == 0) || (DescriptorSize < sizeof (EFI_MEMORY_DESCRIPTOR)) ||
      ((MapSize % DescriptorSize) != 0))
  {
    return EFI_COMPROMISED_DATA;
  }

  EntryCount = MapSize / DescriptorSize;
  Print (L"linux: preflight memory map status=%r bytes=0x%lx descriptors=%u size=0x%lx version=%u key=0x%lx\r\n",
         Status, (UINT64)MapSize, EntryCount, (UINT64)DescriptorSize,
         (UINTN)DescriptorVersion, (UINT64)MapKey);

  PackageOverlap = FALSE;
  LiveOverlap = FALSE;
  Printed = 0;
  for (Index = 0; Index < EntryCount; Index++) {
    Descriptor = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)Buffer + Index * DescriptorSize);
    DescriptorEnd = Descriptor->PhysicalStart + EFI_PAGES_TO_SIZE (Descriptor->NumberOfPages);
    if (DescriptorEnd < Descriptor->PhysicalStart) {
      DescriptorEnd = (UINT64)~0;
    }

    if (PackageInitrdValid && (Descriptor->PhysicalStart < PackageInitrdEnd) &&
        (PackageInitrdStart < DescriptorEnd) &&
        (Descriptor->Type == EfiConventionalMemory))
    {
      PackageOverlap = TRUE;
    }

    if (LiveInitrdValid && (Descriptor->PhysicalStart < LiveInitrdEnd) &&
        (LiveInitrdStart < DescriptorEnd) &&
        (Descriptor->Type == EfiConventionalMemory))
    {
      LiveOverlap = TRUE;
    }

    if ((Printed < MAX_DIAGNOSTIC_MAP_ENTRIES) ||
        (PackageInitrdValid && (Descriptor->PhysicalStart < PackageInitrdEnd) &&
         (PackageInitrdStart < DescriptorEnd)) ||
        (LiveInitrdValid && (Descriptor->PhysicalStart < LiveInitrdEnd) &&
         (LiveInitrdStart < DescriptorEnd)))
    {
      Print (L"linux: mmap[%u] type=%u [0x%lx,0x%lx) pages=0x%lx attr=0x%lx%s%s%s\r\n",
             Index, (UINTN)Descriptor->Type, Descriptor->PhysicalStart,
             DescriptorEnd, Descriptor->NumberOfPages, Descriptor->Attribute,
             (PackageInitrdValid && (Descriptor->PhysicalStart < PackageInitrdEnd) &&
              (PackageInitrdStart < DescriptorEnd)) ? L" package-initrd" : L"",
             (LiveInitrdValid && (Descriptor->PhysicalStart < LiveInitrdEnd) &&
              (LiveInitrdStart < DescriptorEnd)) ? L" live-initrd" : L"",
             (Descriptor->Type == EfiConventionalMemory) ? L" CONVENTIONAL" : L"");
      if (Printed < MAX_DIAGNOSTIC_MAP_ENTRIES) {
        Printed++;
      }
    }
  }

  if (Printed < EntryCount) {
    Print (L"linux: mmap omitted %u descriptors from console detail\r\n", EntryCount - Printed);
  }

  Print (L"linux: initrd overlap with EfiConventionalMemory: package=%u live=%u\r\n",
         (UINTN)PackageOverlap, (UINTN)LiveOverlap);
  *PackageOverlapOut = PackageOverlap;
  *LiveOverlapOut = LiveOverlap;
  return EFI_SUCCESS;
}

/**
  Fill the panel with one colour, so the photo tells whether UEFI still
  owns the display. A missing GOP is not fatal - the report still prints.
**/
STATIC
EFI_STATUS
PaintScreen (
  IN UINT8  Red,
  IN UINT8  Green,
  IN UINT8  Blue
  )
{
  EFI_STATUS                     Status;
  EFI_GRAPHICS_OUTPUT_PROTOCOL   *Gop;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Fill;

  Gop = NULL;
  Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop);
  if (EFI_ERROR (Status) || (Gop == NULL) || (Gop->Mode == NULL) || (Gop->Mode->Info == NULL)) {
    if (!EFI_ERROR (Status)) {
      Status = EFI_NOT_FOUND;
    }

    return Status;
  }

  Fill.Blue     = Blue;
  Fill.Green    = Green;
  Fill.Red      = Red;
  Fill.Reserved = 0;

  // The return value is the whole point: FrameBufferBltLib rejects a
  // DestinationX + Width that is one pixel too wide, and v13.8/v13.10 could
  // not tell a rejected fill from a frame the panel never scanned.
  return Gop->Blt (
                Gop,
                &Fill,
                EfiBltVideoFill,
                0,
                0,
                0,
                0,
                Gop->Mode->Info->HorizontalResolution,
                Gop->Mode->Info->VerticalResolution,
                0
                );
}

/**
  Read one pixel back out of the framebuffer through the GOP.

  This is the difference between "our fill never landed in memory" and "our
  fill landed but the panel is not scanning that memory": the printed value
  is what a VideoToBltBuffer read returns for the coordinate, not what we
  meant to write.
**/
STATIC
UINT32
SamplePixel (
  IN UINTN  X,
  IN UINTN  Y
  )
{
  EFI_STATUS                     Status;
  EFI_GRAPHICS_OUTPUT_PROTOCOL   *Gop;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Pixel;

  Gop = NULL;
  Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop);
  if (EFI_ERROR (Status) || (Gop == NULL) || (Gop->Mode == NULL) || (Gop->Mode->Info == NULL)) {
    return 0xDEAD0001;
  }

  Pixel.Blue     = 0xAA;
  Pixel.Green    = 0xAA;
  Pixel.Red      = 0xAA;
  Pixel.Reserved = 0xAA;

  Status = Gop->Blt (
                  Gop,
                  &Pixel,
                  EfiBltVideoToBltBuffer,
                  X,
                  Y,
                  0,
                  0,
                  1,
                  1,
                  0
                  );
  if (EFI_ERROR (Status)) {
    return 0xDEAD0002;
  }

  return *(UINT32 *)(VOID *)&Pixel;
}


/**
  Five equal bars across the bottom: white, red, green, blue, black. Their
  order and positions are a direct test of the pixel format and the line
  stride, which a solid fill cannot show.
**/
STATIC
VOID
PaintBars (
  VOID
  )
{
  EFI_STATUS                     Status;
  EFI_GRAPHICS_OUTPUT_PROTOCOL   *Gop;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Bar[5];
  UINTN                          Index;
  UINTN                          Width;
  UINTN                          BarWidth;
  UINTN                          Height;

  Gop = NULL;
  Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop);
  if (EFI_ERROR (Status) || (Gop == NULL) || (Gop->Mode == NULL) || (Gop->Mode->Info == NULL)) {
    return;
  }

  SetMem (Bar, sizeof (Bar), 0);
  Bar[0].Red = 0xFF; Bar[0].Green = 0xFF; Bar[0].Blue = 0xFF;   // white
  Bar[1].Red = 0xFF;                                            // red
  Bar[2].Green = 0xFF;                                          // green
  Bar[3].Blue = 0xFF;                                           // blue
                                                                // black = all 0

  Width    = Gop->Mode->Info->HorizontalResolution;
  Height   = Gop->Mode->Info->VerticalResolution;
  BarWidth = Width / 5;

  for (Index = 0; Index < 5; Index++) {
    Gop->Blt (
           Gop,
           &Bar[Index],
           EfiBltVideoFill,
           0,
           0,
           Index * BarWidth,
           Height - 140,
           BarWidth,
           120,
           0
           );
  }
}

/**
  A text output protocol that draws nothing.

  v13.33: every field the driver used to print costs the panel more than it
  gives. At 1080x2340 the console fits ~135x123 characters, so a stage that
  prints forty lines fills the panel with white text that no photo resolves -
  the v13.32 build reported "glitched white bars", which is exactly what
  that looks like and says nothing about how far the boot got. The console is
  swapped for this one at the entry of the linux path, so Print() keeps
  compiling and keeps working the day a serial console exists, while the
  panel carries colour and geometry only.
**/
STATIC
EFI_STATUS
EFIAPI
NullTextReset (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN BOOLEAN                          ExtendedVerification
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
NullTextOutputString (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN CHAR16                           *String
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
NullTextTestString (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN CHAR16                           *String
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
NullTextQueryMode (
  IN  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN  UINTN                            ModeNumber,
  OUT UINTN                            *Columns,
  OUT UINTN                            *Rows
  )
{
  if ((Columns != NULL) && (Rows != NULL)) {
    *Columns = 80;
    *Rows    = 25;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
NullTextSetMode (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN UINTN                            ModeNumber
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
NullTextSetAttribute (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN UINTN                            Attribute
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
NullTextClearScreen (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
NullTextSetCursorPosition (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN UINTN                            Column,
  IN UINTN                            Row
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
NullTextEnableCursor (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN BOOLEAN                          Visible
  )
{
  return EFI_SUCCESS;
}

STATIC EFI_SIMPLE_TEXT_OUTPUT_MODE  mNullTextMode = {
  1, 0, 0x07, 0, 0, FALSE
};

STATIC EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  mNullTextOut = {
  NullTextReset,
  NullTextOutputString,
  NullTextTestString,
  NullTextQueryMode,
  NullTextSetMode,
  NullTextSetAttribute,
  NullTextClearScreen,
  NullTextSetCursorPosition,
  NullTextEnableCursor,
  &mNullTextMode
};

STATIC EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *mSavedConOut = NULL;

/**
  Stop drawing text on the panel, remembering the console that was in use.
**/
STATIC
VOID
SilencePanel (
  VOID
  )
{
  if (mSavedConOut == NULL) {
    mSavedConOut = gST->ConOut;
    gST->ConOut  = &mNullTextOut;
  }
}

/**
  Give the console back, so whatever BDS runs after a failed handoff can use
  it. The panel itself is never repainted here: the last colour is evidence.
**/
STATIC
VOID
RestorePanel (
  VOID
  )
{
  if (mSavedConOut != NULL) {
    gST->ConOut   = mSavedConOut;
    mSavedConOut  = NULL;
  }
}

/**
  Hold the last stage on the panel forever.

  v13.33: returning to BDS after a failed handoff hands the panel to
  BootLogoEnableLogo(), a 1080x1920 4bpp HII image painted over whatever this
  driver drew, so the photo would show BDS's logo instead of the stage that
  failed - the second half of what "glitched white bars" was. A test image has
  no reason to reach BDS once the handoff has started: it stops here, on the
  colour that names the stage, and the phone is power cycled.
**/
STATIC
VOID
Freeze (
  VOID
  )
{
  for (;;) {
    gBS->Stall (1000000);
  }
}


/**
  Draw `Count` white squares in two rows at the top left, so the stage number
  survives a photo that gets the colour wrong. Two rows of six.
**/
STATIC
VOID
PaintSquares (
  IN UINTN  Count
  )
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL   *Gop;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  White;
  UINTN                          Index;
  UINTN                          Size;
  UINTN                          Step;

  Gop = NULL;
  if (EFI_ERROR (gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop)) ||
      (Gop == NULL) || (Gop->Mode == NULL) || (Gop->Mode->Info == NULL))
  {
    return;
  }

  if (Count > 12) {
    Count = 12;
  }

  Size = 120;
  Step = 160;
  SetMem (&White, sizeof (White), 0);
  White.Red   = 0xFF;
  White.Green = 0xFF;
  White.Blue  = 0xFF;

  for (Index = 0; Index < Count; Index++) {
    Gop->Blt (
           Gop,
           &White,
           EfiBltVideoFill,
           0,
           0,
           40 + (Index % 6) * Step,
           40 + (Index / 6) * Step,
           Size,
           Size,
           0
           );
  }
}

STATIC
VOID
PaintBand (
  IN UINT8  Red,
  IN UINT8  Green,
  IN UINT8  Blue,
  IN UINTN  Top,
  IN UINTN  Height
  );

STATIC
VOID
JournalBegin (
  IN UINT64 FdBase
  );

STATIC
VOID
JournalStage (
  IN UINTN Stage
  );

/**
  Paint one stage of the handoff: a full-panel colour, a block in the middle
  if the fill did not land, and the stage number as white squares.

  The colour alone was enough until v13.32, where a panel full of console
  text could not be read at all. The squares are drawn after the fill and are
  counted, not read: the photo needs no text and no colour discrimination.
**/
STATIC
EFI_STATUS
PaintStage (
  IN UINT8  Red,
  IN UINT8  Green,
  IN UINT8  Blue,
  IN UINTN  Stage
  )
{
  EFI_STATUS  Status;
  UINT32      Expected;
  UINT32      Actual;

    JournalStage ((UINTN)Stage);

Status = PaintScreen (Red, Green, Blue);

  //
  // A read returns the BLT pixel layout the fill wrote: Blue | Green << 8 |
  // Red << 16. A mismatch means the fill did not reach the memory the panel
  // scans, which a colour cannot express - so a red block sits in the middle
  // of the frame instead.
  //
  Expected = ((UINT32)Blue) | ((UINT32)Green << 8) | ((UINT32)Red << 16);
  Actual   = SamplePixel (540, 1170) & 0x00FFFFFF;
  if (EFI_ERROR (Status) || (Actual != Expected)) {
    PaintBand (0xFF, 0x00, 0x00, 1050, 240);
  }

  PaintSquares (Stage);
  return Status;
}

/**
  Paint one horizontal band across the panel, over whatever is there.
**/
STATIC
VOID
PaintBand (
  IN UINT8  Red,
  IN UINT8  Green,
  IN UINT8  Blue,
  IN UINTN  Top,
  IN UINTN  Height
  )
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL   *Gop;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Fill;

  Gop = NULL;
  if (EFI_ERROR (gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop)) ||
      (Gop == NULL) || (Gop->Mode == NULL) || (Gop->Mode->Info == NULL))
  {
    return;
  }

  Fill.Blue     = Blue;
  Fill.Green    = Green;
  Fill.Red      = Red;
  Fill.Reserved = 0;
  Gop->Blt (
         Gop,
         &Fill,
         EfiBltVideoFill,
         0,
         0,
         0,
         Top,
         Gop->Mode->Info->HorizontalResolution,
         Height,
         0
         );
}

/**
  Mark an error exit without erasing the stage the boot actually reached.

  A stage colour on its own cannot say whether the machine is stuck inside that
  stage or returned an error from it - v13.34's blue frame left exactly that
  ambiguity, because every failed status between the copies and the audit
  jumped to Cleanup and froze there. This corner block is painted only on the
  way out of a failed handoff, so the field keeps its stage and the photo gains
  one bit: "the handoff returned here" instead of "it stopped here".
**/
STATIC
VOID
PaintFaultMark (
  VOID
  )
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL   *Gop;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Fill;
  UINTN                          Left;

  Gop = NULL;
  if (EFI_ERROR (gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop)) ||
      (Gop == NULL) || (Gop->Mode == NULL) || (Gop->Mode->Info == NULL) ||
      (Gop->Mode->Info->HorizontalResolution < 480))
  {
    return;
  }

  Fill.Blue     = 0x00;
  Fill.Green    = 0x00;
  Fill.Red      = 0xF0;
  Fill.Reserved = 0;

  Left = Gop->Mode->Info->HorizontalResolution - 240;
  Gop->Blt (
         Gop,
         &Fill,
         EfiBltVideoFill,
         0,
         0,
         Left,
         0,
         240,
         240,
         0
         );
}

/**
  Count the failure out on the panel when the unpack block refuses the stream.

  v13.36: five checks sit between the pink stage and the green one, and every one
  of them jumps straight to Cleanup, where the photo can only show the corner
  block painted by PaintFaultMark - which says "an error happened" but not
  where. These red squares are drawn at the bottom left, away from the white
  stage squares at the top and from the corner block, and their count is the
  check that failed: 1 the decompressor, 2 the MZ signature, 3 the PE offset,
  4 the PE header, 5 the arm64 magic at +0x38. Nothing is painted on success.
**/
STATIC
VOID
PaintFaultIndex (
  IN UINTN  Index
  )
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL   *Gop;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Red;
  UINTN                          Size;
  UINTN                          Step;
  UINTN                          Top;

  Gop = NULL;
  if ((Index == 0) ||
      EFI_ERROR (gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop)) ||
      (Gop == NULL) || (Gop->Mode == NULL) || (Gop->Mode->Info == NULL) ||
      (Gop->Mode->Info->VerticalResolution < 400) ||
      (Gop->Mode->Info->HorizontalResolution < 480))
  {
    return;
  }

  if (Index > 5) {
    Index = 5;
  }

  Size = 120;
  Step = 160;
  Top  = (UINTN)Gop->Mode->Info->VerticalResolution - Size - 40;
  SetMem (&Red, sizeof (Red), 0);
  Red.Red = 0xF0;

  while (Index > 0) {
    Gop->Blt (
           Gop,
           &Red,
           EfiBltVideoFill,
           0,
           0,
           40 + (Index - 1) * Step,
           Top,
           Size,
           Size,
           0
           );
    Index--;
  }
}

/**
  True for the memory types that are RAM this firmware may read.

  EfiMemoryMappedIO, EfiMemoryMappedIOPortSpace, EfiUnusableMemory and
  EfiPalCode are deliberately absent: a read of the first two can fault, and no
  payload byte is ever placed in any of them. Everything listed here was
  written by the firmware or by the bootloader and is ordinary cacheable DRAM.
**/
STATIC
BOOLEAN
IsReadableRamType (
  IN EFI_MEMORY_TYPE  Type
  )
{
  switch (Type) {
    case EfiReservedMemoryType:
    case EfiLoaderCode:
    case EfiLoaderData:
    case EfiBootServicesCode:
    case EfiBootServicesData:
    case EfiRuntimeServicesCode:
    case EfiRuntimeServicesData:
    case EfiConventionalMemory:
    case EfiACPIReclaimMemory:
    case EfiACPIMemoryNVS:
      return TRUE;
    default:
      return FALSE;
  }
}

/**
  Take one snapshot of the memory map into mMemoryMapStorage and remember how
  many descriptors it holds.

  Searching the map and validating a candidate address against it have to
  agree, so both use this snapshot: it is taken once, before anything is
  relocated, and the panel is the only way to observe a fault.
**/
STATIC
BOOLEAN
CaptureMemoryMapSnapshot (
  VOID
  )
{
  EFI_STATUS  Status;
  UINTN       MapSize;
  UINTN       MapKey;
  UINTN       DescriptorSize;
  UINT32      DescriptorVersion;

  MapSize           = sizeof (mMemoryMapStorage);
  DescriptorSize    = sizeof (EFI_MEMORY_DESCRIPTOR);
  DescriptorVersion = 0;
  MapKey            = 0;
  Status            = gBS->GetMemoryMap (
                             &MapSize,
                             (EFI_MEMORY_DESCRIPTOR *)mMemoryMapStorage,
                             &MapKey,
                             &DescriptorSize,
                             &DescriptorVersion
                             );
  if (EFI_ERROR (Status)) {
    Print (L"linux: GetMemoryMap snapshot failed %r needed=0x%lx\r\n",
           Status, (UINT64)MapSize);
    mMappedCount       = 0;
    mMapDescriptorSize = sizeof (EFI_MEMORY_DESCRIPTOR);
    return FALSE;
  }

  mMapDescriptorSize = DescriptorSize;
  mMappedCount       = MapSize / DescriptorSize;
  Print (L"linux: map snapshot descriptors=%u descriptor-size=0x%lx\r\n",
         mMappedCount, (UINT64)DescriptorSize);
  return TRUE;
}

/**
  TRUE when [Address, Address + Length) lies entirely inside one readable RAM
  descriptor of the snapshot taken by CaptureMemoryMapSnapshot().
**/
STATIC
BOOLEAN
IsMappedRam (
  IN UINT64  Address,
  IN UINTN   Length
  )
{
  UINTN                  Index;
  EFI_MEMORY_DESCRIPTOR  *Entry;
  UINT64                 End;

  if ((mMappedCount == 0) || (Length == 0) ||
      (Address > (0xFFFFFFFFFFFFFFFFULL - (UINT64)Length)))
  {
    return FALSE;
  }

  End = Address + (UINT64)Length;
  for (Index = 0; Index < mMappedCount; Index++) {
    Entry = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)mMemoryMapStorage +
                                      Index * mMapDescriptorSize);
    if (!IsReadableRamType (Entry->Type)) {
      continue;
    }

    if ((Address >= Entry->PhysicalStart) &&
        (End <= (Entry->PhysicalStart + EFI_PAGES_TO_SIZE (Entry->NumberOfPages))))
    {
      return TRUE;
    }
  }

  return FALSE;
}

/**
  True when the 4 KiB-aligned page at Address parses as the firmware volume
  this image was packaged as.

  A bare "_FVH" compare is what v13.27/v13.28 used and it is not a test: any
  page in DRAM that happens to hold those four bytes becomes an FD base, and
  every payload offset derived from it is then read out of unrelated memory.
  The length comes from the packaging (exynos1380.fdf: BlockSize 0x1000 x
  NumBlocks 0x700), so a page has to agree with the signature, the volume
  length and the PI header bounds at once to be accepted - and it has to be a
  page the memory map says is RAM, so a stale word cannot become a read of an
  unmapped hole.
**/
STATIC
BOOLEAN
IsA54xFirmwareVolume (
  IN UINT64  Address
  )
{
  EFI_FIRMWARE_VOLUME_HEADER  Header;

  // No DRAM window here: the memory map already answers "may this be read",
  // and answering it twice is how the old 0x90000000 ceiling came to reject a
  // page it had just been handed by the shim.
  if (((Address & 0xFFFULL) != 0) ||
      !IsMappedRam (Address, (UINTN)sizeof (Header)))
  {
    return FALSE;
  }

  CopyMem (&Header, (VOID *)(UINTN)Address, sizeof (Header));
  return (BOOLEAN)((Header.Signature == EFI_FVH_SIGNATURE) &&
                   (Header.FvLength == (UINT64)FD_VOLUME_SIZE) &&
                   (Header.HeaderLength >= (UINT16)sizeof (EFI_FIRMWARE_VOLUME_HEADER)) &&
                   (Header.HeaderLength <= 0x1000));
}

/**
  Find this boot's firmware volume by walking the UEFI memory map.

  v13.24 scanned a hard-coded 0x80000000..0x82300000 because that span was
  covered by the map this platform happened to publish; v13.28 measured the
  cost of that constant (an image placed above it was reported missing while
  it was executing the scan). v13.32 replaces the window with the map itself,
  and with nothing else: every descriptor whose pages this firmware may read,
  page by page, each page checked as an FV header. That is the same set of
  pages PrePi built the GCD from, so a page the map calls RAM can be read, a
  page outside it is never touched, and no bound above or below a descriptor is
  guessed.
**/
STATIC
UINT64
FindFirmwareVolume (
  VOID
  )
{
  EFI_MEMORY_DESCRIPTOR  *Entry;
  UINTN                  Index;
  UINT64                 Address;
  UINT64                 End;

  for (Index = 0; Index < mMappedCount; Index++) {
    Entry = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)mMemoryMapStorage +
                                      Index * mMapDescriptorSize);
    if (!IsReadableRamType (Entry->Type)) {
      continue;
    }

    Address = (Entry->PhysicalStart + 0xFFFULL) & ~0xFFFULL;
    End     = Entry->PhysicalStart + EFI_PAGES_TO_SIZE (Entry->NumberOfPages);
    if (End <= Address) {
      continue;
    }

    for ( ; Address < End; Address += 0x1000ULL) {
      if (IsA54xFirmwareVolume (Address)) {
        Print (L"linux: FV found at 0x%lx (mmap[%u] type=%u)\r\n",
               Address, Index, (UINTN)Entry->Type);
        return Address;
      }
    }
  }

  return 0;
}

/**
  Copy Length bytes the way memmove would: BaseMemoryLib's CopyMem() does not
  promise anything about overlapping buffers, and the relocation in
  A54xLinuxStart() does overlap whenever S-Boot puts the image at the low end
  of the range it actually uses.
**/
STATIC
VOID
CopyOverlapSafe (
  IN VOID        *Destination,
  IN CONST VOID  *Source,
  IN UINTN       Length
  )
{
  UINT8        *Dst;
  CONST UINT8  *Src;
  UINTN        Index;

  Dst = (UINT8 *)Destination;
  Src = (CONST UINT8 *)Source;

  if ((Src < Dst) && ((Src + Length) > Dst)) {
    for (Index = Length; Index != 0; Index--) {
      Dst[Index - 1] = Src[Index - 1];
    }
  } else {
    for (Index = 0; Index < Length; Index++) {
      Dst[Index] = Src[Index];
    }
  }
}

//
// v13.27 readout. The panel is the only channel that reaches a photo, and
// v13.24's band carried one bit. These are 5x7 hex digits, drawn Scale pixels
// per cell so a phone photo resolves them without a UART.
//
STATIC CONST UINT8  mHexFont[16][7] = {
  { 0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E },   // 0
  { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E },   // 1
  { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F },   // 2
  { 0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E },   // 3
  { 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 },   // 4
  { 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E },   // 5
  { 0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E },   // 6
  { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 },   // 7
  { 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E },   // 8
  { 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C },   // 9
  { 0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 },   // A
  { 0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E },   // B
  { 0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E },   // C
  { 0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C },   // D
  { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F },   // E
  { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 }    // F
};

/**
  Paint Digits hex digits of Value, most significant first, white, each font
  cell Scale pixels square, starting at (X, Y).
**/
STATIC
VOID
PaintHex (
  IN UINTN   X,
  IN UINTN   Y,
  IN UINTN   Scale,
  IN UINT64  Value,
  IN UINTN   Digits
  )
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL   *Gop;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Ink;
  UINTN                          Digit;
  UINTN                          Row;
  UINTN                          Col;
  UINTN                          Shift;
  UINTN                          Index;
  UINT8                          Bits;

  Gop = NULL;
  if (EFI_ERROR (gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop)) ||
      (Gop == NULL) || (Gop->Mode == NULL) || (Gop->Mode->Info == NULL))
  {
    return;
  }

  Ink.Red      = 0xFF;
  Ink.Green    = 0xFF;
  Ink.Blue     = 0xFF;
  Ink.Reserved = 0;

  for (Digit = 0; Digit < Digits; Digit++) {
    Shift = (Digits - 1 - Digit) * 4;
    Index = (UINTN)((Value >> Shift) & 0xF);
    for (Row = 0; Row < 7; Row++) {
      Bits = mHexFont[Index][Row];
      for (Col = 0; Col < 5; Col++) {
        if ((Bits & (0x10U >> Col)) == 0) {
          continue;
        }

        Gop->Blt (
               Gop,
               &Ink,
               EfiBltVideoFill,
               0,
               0,
               X + (Digit * 6 + Col) * Scale,
               Y + Row * Scale,
               Scale,
               Scale,
               0
               );
      }
    }
  }
}

//
// v13.38: printable ASCII 0x20..0x7E as 8x8 bitmaps, one byte per row, bit 0
// in the leftmost column. font8x8_basic (Daniel Hepper, public domain, after
// the public-domain IBM VGA glyphs). The driver owns this table because the
// handoff path has no console to borrow a glyph from: gST->ConOut is still the
// null console here, and GraphicsConsoleDxe is not connected until BDS runs -
// which this driver never lets happen.
//
STATIC CONST UINT8  mAsciiFont[95][8] = {
  { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },   // U+0020
  { 0x18, 0x3C, 0x3C, 0x18, 0x18, 0x00, 0x18, 0x00 },   // U+0021
  { 0x36, 0x36, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },   // U+0022
  { 0x36, 0x36, 0x7F, 0x36, 0x7F, 0x36, 0x36, 0x00 },   // U+0023
  { 0x0C, 0x3E, 0x03, 0x1E, 0x30, 0x1F, 0x0C, 0x00 },   // U+0024
  { 0x00, 0x63, 0x33, 0x18, 0x0C, 0x66, 0x63, 0x00 },   // U+0025
  { 0x1C, 0x36, 0x1C, 0x6E, 0x3B, 0x33, 0x6E, 0x00 },   // U+0026
  { 0x06, 0x06, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00 },   // U+0027
  { 0x18, 0x0C, 0x06, 0x06, 0x06, 0x0C, 0x18, 0x00 },   // U+0028
  { 0x06, 0x0C, 0x18, 0x18, 0x18, 0x0C, 0x06, 0x00 },   // U+0029
  { 0x00, 0x66, 0x3C, 0xFF, 0x3C, 0x66, 0x00, 0x00 },   // U+002A
  { 0x00, 0x0C, 0x0C, 0x3F, 0x0C, 0x0C, 0x00, 0x00 },   // U+002B
  { 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C, 0x06 },   // U+002C
  { 0x00, 0x00, 0x00, 0x3F, 0x00, 0x00, 0x00, 0x00 },   // U+002D
  { 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C, 0x00 },   // U+002E
  { 0x60, 0x30, 0x18, 0x0C, 0x06, 0x03, 0x01, 0x00 },   // U+002F
  { 0x3E, 0x63, 0x73, 0x7B, 0x6F, 0x67, 0x3E, 0x00 },   // U+0030
  { 0x0C, 0x0E, 0x0C, 0x0C, 0x0C, 0x0C, 0x3F, 0x00 },   // U+0031
  { 0x1E, 0x33, 0x30, 0x1C, 0x06, 0x33, 0x3F, 0x00 },   // U+0032
  { 0x1E, 0x33, 0x30, 0x1C, 0x30, 0x33, 0x1E, 0x00 },   // U+0033
  { 0x38, 0x3C, 0x36, 0x33, 0x7F, 0x30, 0x78, 0x00 },   // U+0034
  { 0x3F, 0x03, 0x1F, 0x30, 0x30, 0x33, 0x1E, 0x00 },   // U+0035
  { 0x1C, 0x06, 0x03, 0x1F, 0x33, 0x33, 0x1E, 0x00 },   // U+0036
  { 0x3F, 0x33, 0x30, 0x18, 0x0C, 0x0C, 0x0C, 0x00 },   // U+0037
  { 0x1E, 0x33, 0x33, 0x1E, 0x33, 0x33, 0x1E, 0x00 },   // U+0038
  { 0x1E, 0x33, 0x33, 0x3E, 0x30, 0x18, 0x0E, 0x00 },   // U+0039
  { 0x00, 0x0C, 0x0C, 0x00, 0x00, 0x0C, 0x0C, 0x00 },   // U+003A
  { 0x00, 0x0C, 0x0C, 0x00, 0x00, 0x0C, 0x0C, 0x06 },   // U+003B
  { 0x18, 0x0C, 0x06, 0x03, 0x06, 0x0C, 0x18, 0x00 },   // U+003C
  { 0x00, 0x00, 0x3F, 0x00, 0x00, 0x3F, 0x00, 0x00 },   // U+003D
  { 0x06, 0x0C, 0x18, 0x30, 0x18, 0x0C, 0x06, 0x00 },   // U+003E
  { 0x1E, 0x33, 0x30, 0x18, 0x0C, 0x00, 0x0C, 0x00 },   // U+003F
  { 0x3E, 0x63, 0x7B, 0x7B, 0x7B, 0x03, 0x1E, 0x00 },   // U+0040
  { 0x0C, 0x1E, 0x33, 0x33, 0x3F, 0x33, 0x33, 0x00 },   // U+0041
  { 0x3F, 0x66, 0x66, 0x3E, 0x66, 0x66, 0x3F, 0x00 },   // U+0042
  { 0x3C, 0x66, 0x03, 0x03, 0x03, 0x66, 0x3C, 0x00 },   // U+0043
  { 0x1F, 0x36, 0x66, 0x66, 0x66, 0x36, 0x1F, 0x00 },   // U+0044
  { 0x7F, 0x46, 0x16, 0x1E, 0x16, 0x46, 0x7F, 0x00 },   // U+0045
  { 0x7F, 0x46, 0x16, 0x1E, 0x16, 0x06, 0x0F, 0x00 },   // U+0046
  { 0x3C, 0x66, 0x03, 0x03, 0x73, 0x66, 0x7C, 0x00 },   // U+0047
  { 0x33, 0x33, 0x33, 0x3F, 0x33, 0x33, 0x33, 0x00 },   // U+0048
  { 0x1E, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x1E, 0x00 },   // U+0049
  { 0x78, 0x30, 0x30, 0x30, 0x33, 0x33, 0x1E, 0x00 },   // U+004A
  { 0x67, 0x66, 0x36, 0x1E, 0x36, 0x66, 0x67, 0x00 },   // U+004B
  { 0x0F, 0x06, 0x06, 0x06, 0x46, 0x66, 0x7F, 0x00 },   // U+004C
  { 0x63, 0x77, 0x7F, 0x7F, 0x6B, 0x63, 0x63, 0x00 },   // U+004D
  { 0x63, 0x67, 0x6F, 0x7B, 0x73, 0x63, 0x63, 0x00 },   // U+004E
  { 0x1C, 0x36, 0x63, 0x63, 0x63, 0x36, 0x1C, 0x00 },   // U+004F
  { 0x3F, 0x66, 0x66, 0x3E, 0x06, 0x06, 0x0F, 0x00 },   // U+0050
  { 0x1E, 0x33, 0x33, 0x33, 0x3B, 0x1E, 0x38, 0x00 },   // U+0051
  { 0x3F, 0x66, 0x66, 0x3E, 0x36, 0x66, 0x67, 0x00 },   // U+0052
  { 0x1E, 0x33, 0x07, 0x0E, 0x38, 0x33, 0x1E, 0x00 },   // U+0053
  { 0x3F, 0x2D, 0x0C, 0x0C, 0x0C, 0x0C, 0x1E, 0x00 },   // U+0054
  { 0x33, 0x33, 0x33, 0x33, 0x33, 0x33, 0x3F, 0x00 },   // U+0055
  { 0x33, 0x33, 0x33, 0x33, 0x33, 0x1E, 0x0C, 0x00 },   // U+0056
  { 0x63, 0x63, 0x63, 0x6B, 0x7F, 0x77, 0x63, 0x00 },   // U+0057
  { 0x63, 0x63, 0x36, 0x1C, 0x1C, 0x36, 0x63, 0x00 },   // U+0058
  { 0x33, 0x33, 0x33, 0x1E, 0x0C, 0x0C, 0x1E, 0x00 },   // U+0059
  { 0x7F, 0x63, 0x31, 0x18, 0x4C, 0x66, 0x7F, 0x00 },   // U+005A
  { 0x1E, 0x06, 0x06, 0x06, 0x06, 0x06, 0x1E, 0x00 },   // U+005B
  { 0x03, 0x06, 0x0C, 0x18, 0x30, 0x60, 0x40, 0x00 },   // U+005C
  { 0x1E, 0x18, 0x18, 0x18, 0x18, 0x18, 0x1E, 0x00 },   // U+005D
  { 0x08, 0x1C, 0x36, 0x63, 0x00, 0x00, 0x00, 0x00 },   // U+005E
  { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF },   // U+005F
  { 0x0C, 0x0C, 0x18, 0x00, 0x00, 0x00, 0x00, 0x00 },   // U+0060
  { 0x00, 0x00, 0x1E, 0x30, 0x3E, 0x33, 0x6E, 0x00 },   // U+0061
  { 0x07, 0x06, 0x06, 0x3E, 0x66, 0x66, 0x3B, 0x00 },   // U+0062
  { 0x00, 0x00, 0x1E, 0x33, 0x03, 0x33, 0x1E, 0x00 },   // U+0063
  { 0x38, 0x30, 0x30, 0x3E, 0x33, 0x33, 0x6E, 0x00 },   // U+0064
  { 0x00, 0x00, 0x1E, 0x33, 0x3F, 0x03, 0x1E, 0x00 },   // U+0065
  { 0x1C, 0x36, 0x06, 0x0F, 0x06, 0x06, 0x0F, 0x00 },   // U+0066
  { 0x00, 0x00, 0x6E, 0x33, 0x33, 0x3E, 0x30, 0x1F },   // U+0067
  { 0x07, 0x06, 0x36, 0x6E, 0x66, 0x66, 0x67, 0x00 },   // U+0068
  { 0x0C, 0x00, 0x0E, 0x0C, 0x0C, 0x0C, 0x1E, 0x00 },   // U+0069
  { 0x30, 0x00, 0x30, 0x30, 0x30, 0x33, 0x33, 0x1E },   // U+006A
  { 0x07, 0x06, 0x66, 0x36, 0x1E, 0x36, 0x67, 0x00 },   // U+006B
  { 0x0E, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x1E, 0x00 },   // U+006C
  { 0x00, 0x00, 0x33, 0x7F, 0x7F, 0x6B, 0x63, 0x00 },   // U+006D
  { 0x00, 0x00, 0x1F, 0x33, 0x33, 0x33, 0x33, 0x00 },   // U+006E
  { 0x00, 0x00, 0x1E, 0x33, 0x33, 0x33, 0x1E, 0x00 },   // U+006F
  { 0x00, 0x00, 0x3B, 0x66, 0x66, 0x3E, 0x06, 0x0F },   // U+0070
  { 0x00, 0x00, 0x6E, 0x33, 0x33, 0x3E, 0x30, 0x78 },   // U+0071
  { 0x00, 0x00, 0x3B, 0x6E, 0x66, 0x06, 0x0F, 0x00 },   // U+0072
  { 0x00, 0x00, 0x3E, 0x03, 0x1E, 0x30, 0x1F, 0x00 },   // U+0073
  { 0x08, 0x0C, 0x3E, 0x0C, 0x0C, 0x2C, 0x18, 0x00 },   // U+0074
  { 0x00, 0x00, 0x33, 0x33, 0x33, 0x33, 0x6E, 0x00 },   // U+0075
  { 0x00, 0x00, 0x33, 0x33, 0x33, 0x1E, 0x0C, 0x00 },   // U+0076
  { 0x00, 0x00, 0x63, 0x6B, 0x7F, 0x7F, 0x36, 0x00 },   // U+0077
  { 0x00, 0x00, 0x63, 0x36, 0x1C, 0x36, 0x63, 0x00 },   // U+0078
  { 0x00, 0x00, 0x33, 0x33, 0x33, 0x3E, 0x30, 0x1F },   // U+0079
  { 0x00, 0x00, 0x3F, 0x19, 0x0C, 0x26, 0x3F, 0x00 },   // U+007A
  { 0x38, 0x0C, 0x0C, 0x07, 0x0C, 0x0C, 0x38, 0x00 },   // U+007B
  { 0x18, 0x18, 0x18, 0x00, 0x18, 0x18, 0x18, 0x00 },   // U+007C
  { 0x07, 0x0C, 0x0C, 0x38, 0x0C, 0x0C, 0x07, 0x00 },   // U+007D
  { 0x6E, 0x3B, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },   // U+007E
};

/**
  Paint one 8x8 glyph at (X, Y) on Gop, each font pixel a Scale x Scale
  block, white. Anything outside printable ASCII becomes '?'.
**/
STATIC
VOID
PaintGlyph (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop,
  IN UINTN                         X,
  IN UINTN                         Y,
  IN UINTN                         Scale,
  IN CHAR8                         Char
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Ink;
  UINTN                          Row;
  UINTN                          Col;
  UINTN                          Index;
  UINT8                          Bits;

  if ((Char < 0x20) || (Char > 0x7E)) {
    Char = '?';
  }

  Index = (UINTN)Char - 0x20;
  SetMem (&Ink, sizeof (Ink), 0);
  Ink.Red   = 0xFF;
  Ink.Green = 0xFF;
  Ink.Blue  = 0xFF;

  for (Row = 0; Row < 8; Row++) {
    Bits = mAsciiFont[Index][Row];
    for (Col = 0; Col < 8; Col++) {
      if ((Bits & (BIT0 << Col)) == 0) {
        continue;
      }

      Gop->Blt (
             Gop,
             &Ink,
             EfiBltVideoFill,
             0,
             0,
             X + Col * Scale,
             Y + Row * Scale,
             Scale,
             Scale,
             0
             );
    }
  }
}

/**
  Paint Text at (X, Y), white, each font pixel Scale pixels square. A glyph
  that would reach past the right edge is not drawn, so a line is truncated
  at the panel edge instead of wrapping into the next row.
**/
STATIC
VOID
PaintString (
  IN UINTN        X,
  IN UINTN        Y,
  IN UINTN        Scale,
  IN CONST CHAR8  *Text
  )
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop;
  UINTN                         InkX;
  UINTN                         Width;
  UINTN                         Advance;

  Gop = NULL;
  if (EFI_ERROR (gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop)) ||
      (Gop == NULL) || (Gop->Mode == NULL) || (Gop->Mode->Info == NULL) || (Text == NULL))
  {
    return;
  }

  Width   = (UINTN)Gop->Mode->Info->HorizontalResolution;
  Advance = 8 * Scale;
  InkX    = X;

  while (*Text != 0) {
    if ((InkX + Advance) > Width) {
      break;
    }

    PaintGlyph (Gop, InkX, Y, Scale, *Text);
    InkX += Advance;
    Text++;
  }
}

STATIC
VOID
HoldFor (
  IN UINT32  Seconds
  );

//
// The ring the ram-console dump keeps: static, because the read happens
// before any pool allocation and a fault during it must not depend on how much
// stack is left.
//
STATIC CHAR8  mSecLogLines[SEC_LOG_LINES][SEC_LOG_WIDTH];
//
// v13.63: the lines that name the initramfs, kept beside the ring above, plus
// the numbers the install block published. The ring shows the tail of the
// previous boot - the panic - and these lines show the decision it came from,
// which no photo had ever reached. One photo of PREV BOOT LOG now says both
// whether this firmware handed a range over and what the kernel did with it.
//
#define SEC_LOG_MARK_LINES   16
STATIC CHAR8  mSecLogMark[SEC_LOG_MARK_LINES][SEC_LOG_WIDTH];
STATIC UINTN  mSecLogMarkCount;
//
// v13.64: what the previous boot's own log says about the initramfs, as bits.
// The lines above are the evidence; this byte is the verdict, and it is the one
// thing no photo has carried. 0x01 the kernel reached the unpacker, 0x02 it
// rejected the stream, 0x04 it dropped the range as unreachable, 0x08 /init
// became PID 1, 0x10 the initrd was freed, 0x20 the command line arrived, 0x40
// the kernel started at all, 0x80 this image's own /init ran and spoke.
//
STATIC UINT8  mInitrdVerdict;
STATIC UINT64 mInitrdSrc;
STATIC UINT64 mInitrdStart;
STATIC UINT64 mInitrdEnd;
STATIC UINT64 mInitrdSize;
STATIC UINT64 mInitrdStatus;
//
// v13.65: the checksum the handoff was decided on, and the verdict of the last
// check before StartImage. mInitrdGate is checks<<8 | flags, flags 0x01 the
// published range matched the build's word, 0x02 at least one copy had to be
// put back, 0x04 it still did not match and the kernel was started anyway:
// zero is a boot that never published a range, and 0x0101 is the only value
// that says the kernel read the bytes the build wrote.
//
STATIC UINT64 mInitrdCrc;
//
// v13.67: the two words the root token carries. mInitrdSrcCrc is the checksum
// of the bytes at mFdBase + FD_TO_INITRD as this boot read them, mInitrdCopyCrc
// the checksum of the copy that was published. The build's stamp is a third
// number, so one photo of the kernel's last line now separates three things
// that used to look identical: the payload changed before it was read, the copy
// changed after it was written, and the published range was never the source.
//
STATIC UINT64 mInitrdSrcCrc;
STATIC UINT64 mInitrdCopyCrc;
STATIC UINT64 mInitrdGate;

//
// The journal page and the values read from it. Static for the same reason the
// log lines are: the read happens before pool allocation, and the write has to
// stay valid if a later stage fails.
//
typedef struct {
  UINT32 Magic;
  UINT32 Version;
  UINT32 BootSeq;
  UINT32 LastStage;
  UINT32 Check;
  UINT32 Pad[3];
} A54X_BOOT_JOURNAL;

STATIC A54X_BOOT_JOURNAL mJournal;
STATIC A54X_BOOT_JOURNAL *mJournalPage;
STATIC BOOLEAN mJournalValid;
STATIC UINT32 mBootSeq;
STATIC UINT32 mPrevBootSeq;
STATIC UINT32 mPrevStage;

STATIC
UINT32
JournalCheck (
  IN CONST A54X_BOOT_JOURNAL *Journal
  )
{
  return Journal->Magic ^ Journal->Version ^
         (Journal->BootSeq * 0x9E3779B1U) ^
         (Journal->LastStage * 0x85EBCA6BU) ^
         0xA54CDE41U;
}

STATIC
VOID
JournalWrite (
  VOID
  )
{
  if (!mJournalValid || (mJournalPage == NULL)) {
    return;
  }

  mJournal.Check = JournalCheck (&mJournal);
  CopyMem (mJournalPage, &mJournal, sizeof (mJournal));
}

STATIC
VOID
JournalBegin (
  IN UINT64 FdBase
  )
{
  A54X_BOOT_JOURNAL Previous;

  ZeroMem (&Previous, sizeof (Previous));
  mJournalPage = (A54X_BOOT_JOURNAL *)(UINTN)(FdBase + (UINT64)FD_TO_JOURNAL);
  CopyMem (&Previous, mJournalPage, sizeof (Previous));

  mJournalValid = TRUE;
  if ((Previous.Magic == BOOT_JOURNAL_MAGIC) &&
      (Previous.Version == BOOT_JOURNAL_VERSION) &&
      (Previous.BootSeq != 0) &&
      (Previous.Check == JournalCheck (&Previous)))
  {
    mPrevBootSeq = Previous.BootSeq;
    mPrevStage = Previous.LastStage;
    mBootSeq = Previous.BootSeq + 1;
  } else {
    mPrevBootSeq = 0;
    mPrevStage = 0;
    mBootSeq = 1;
  }

  ZeroMem (&mJournal, sizeof (mJournal));
  mJournal.Magic = BOOT_JOURNAL_MAGIC;
  mJournal.Version = BOOT_JOURNAL_VERSION;
  mJournal.BootSeq = mBootSeq;
  mJournal.LastStage = 0;
  JournalWrite ();
}

STATIC
VOID
JournalStage (
  IN UINTN Stage
  )
{
  if (!mJournalValid) {
    return;
  }

  mJournal.LastStage = (UINT32)Stage;
  JournalWrite ();
}

/**
  Write the initramfs verdict into the command line's root= token.

  mount_block_root() echoes root_device_name verbatim on the last line before
  it panics - "VFS: Cannot open root device \"%s\" or %s: error %d" - and that
  line is inside the twenty-four rows the ram console keeps, so the number it
  carries outlives the boot in a photograph of the kernel's own last screen.
  CmdLine is built with "root=A54X??????-????????-????????"; this replaces
  the six characters after the tag with <INITRD STAT><INITRD GATE> and the two
  eight-digit groups after it with the source and copy checksums, in the
  spelling the panel uses,
  so a boot that never reaches the firmware's verdict panel still reports what
  the firmware decided. name_to_dev_t() recognises none of it, which is what
  makes the token safe to place there: it resolves to no device, the boot ends
  in the same panic, and the digits say whether the kernel was handed this
  build's bytes (STAT 00, GATE 0101) or something else.

  @param[in,out]  CmdLine  The NUL-terminated command line, patched in place.
**/
STATIC
VOID
PatchRootMark (
  IN OUT CHAR16  *CmdLine
  )
{
  CONST CHAR16  Tag[] = L"root=A54X";
  UINTN         TagLength;
  UINTN         Index;
  UINTN         Offset;
  UINT64        Mark;
  UINTN         Nibble;
  BOOLEAN       Match;

  if (CmdLine == NULL) {
    return;
  }

  TagLength = sizeof (Tag) / sizeof (Tag[0]) - 1;
  for (Index = 0; CmdLine[Index] != 0; Index++) {
    Match = TRUE;
    for (Offset = 0; Offset < TagLength; Offset++) {
      if (CmdLine[Index + Offset] != Tag[Offset]) {
        Match = FALSE;
        break;
      }
    }

    if (!Match) {
      continue;
    }

    //
    // v13.67: TagLength counts the terminator, so the last character of the
    // tag itself is at Index + TagLength - 2 and the first patchable character
    // at Index + TagLength - 1. v13.66 wrote from Index + TagLength and left the
    // first '?' of its own placeholder in the token, which is why its screen
    // reads A54X?100000 rather than A54X100000 - the verdict was right, one
    // character to the left of where the format said. The token below has two
    // separators that are literal text, so the alignment has to be exact now.
    //
    Mark = ((mInitrdStatus & 0xFFU) << 16) | (mInitrdGate & 0xFFFFU);

    for (Offset = 0; Offset < 6; Offset++) {
      Nibble = (UINTN)((Mark >> (20 - (Offset * 4))) & 0xFU);
      CmdLine[Index + TagLength - 1 + Offset] =
        (CHAR16)((Nibble < 10) ? (L'0' + Nibble) : (L'A' + (Nibble - 10)));
    }

    //
    // v13.67: the firmware's two checksums follow the verdict, eight hex
    // digits each, at the offsets the command line reserves for them
    // (tag 0-9, verdict 10-15, dash 16, source 17-24, dash 25, copy 26-33).
    // A boot that dies in mount_block_root() now leaves the numbers on the
    // screen it dies on, so the next build does not have to guess what the
    // firmware read.
    //
    for (Offset = 0; Offset < 8; Offset++) {
      Nibble = (UINTN)((mInitrdSrcCrc >> (28 - (Offset * 4))) & 0xFU);
      CmdLine[Index + TagLength - 1 + 7 + Offset] =
        (CHAR16)((Nibble < 10) ? (L'0' + Nibble) : (L'A' + (Nibble - 10)));
      Nibble = (UINTN)((mInitrdCopyCrc >> (28 - (Offset * 4))) & 0xFU);
      CmdLine[Index + TagLength - 1 + 16 + Offset] =
        (CHAR16)((Nibble < 10) ? (L'0' + Nibble) : (L'A' + (Nibble - 10)));
    }

    return;
  }
}

STATIC
VOID
AppendTag (
  IN OUT CHAR16 *Buffer,
  IN OUT UINTN *Used,
  IN CONST CHAR16 *Text
  )
{
  while (*Text != 0) {
    Buffer[(*Used)++] = *Text++;
  }
}

STATIC
UINTN
AppendText (
  OUT CHAR8 *Buffer,
  IN UINTN Size,
  IN CONST CHAR8 *Text
  )
{
  UINTN Index;

  Index = 0;
  while ((Text[Index] != 0) && ((Index + 1) < Size)) {
    Buffer[Index] = Text[Index];
    Index++;
  }

  if (Size != 0) {
    Buffer[Index] = 0;
  }

  return Index;
}

STATIC
UINTN
AppendNumber (
  OUT CHAR8 *Buffer,
  IN UINTN Size,
  IN UINTN Value
  )
{
  CHAR8 Digits[16];
  UINTN Count;
  UINTN Index;

  Count = 0;
  if (Value == 0) {
    Digits[Count++] = '0';
  } else {
    while ((Value != 0) && (Count < sizeof (Digits))) {
      Digits[Count++] = (CHAR8)('0' + (Value % 10));
      Value /= 10;
    }
  }

  Index = 0;
  while ((Index < Count) && ((Index + 1) < Size)) {
    Buffer[Index] = Digits[Count - 1 - Index];
    Index++;
  }

  if (Size != 0) {
    Buffer[Index] = 0;
  }

  return Index;
}

STATIC
BOOLEAN
LineContains (
  IN CONST CHAR8 *Line,
  IN CONST CHAR8 *Needle
  )
{
  UINTN Index;
  UINTN Scan;

  for (Index = 0; Line[Index] != 0; Index++) {
    for (Scan = 0; (Needle[Scan] != 0) && (Line[Index + Scan] == Needle[Scan]); Scan++) {
    }

    if (Needle[Scan] == 0) {
      return TRUE;
    }
  }

  return FALSE;
}

//
// v13.42: the window is not always a table of 44-column lines. The v13.41
// photo showed a window full of short printable runs that the fixed decoder
// painted as noise, so the dump also extracts the literal strings the window
// holds - ASCII and UTF-16LE - with their offsets. A kernel banner is then
// found wherever it actually sits, and a photo can be read as text even when
// the producer is not the kernel console.
//
#define SEC_LOG_STRINGS 12
#define SEC_LOG_STRING_MAX 32

STATIC CHAR8 mSecLogStrings[SEC_LOG_STRINGS][SEC_LOG_STRING_MAX + 16];
STATIC UINTN mSecLogStringCount;
STATIC BOOLEAN mLogInitOk;
STATIC BOOLEAN mLogInit;
STATIC BOOLEAN mLogPanic;
STATIC BOOLEAN mLogNoInit;
STATIC BOOLEAN mLogKernel;

STATIC
VOID
AppendHexFixed (
  IN OUT CHAR8 *Buffer,
  IN UINTN Digits,
  IN UINTN Value
  )
{
  UINTN Index;

  for (Index = 0; Index < Digits; Index++) {
    Buffer[Index] = "0123456789ABCDEF"[(Value >> ((Digits - 1 - Index) * 4)) & 0xF];
  }

  Buffer[Digits] = 0;
}

STATIC
VOID
NoteMarkers (
  IN CONST CHAR8 *Text,
  IN UINTN Length
  )
{
  CHAR8 Temp[SEC_LOG_STRING_MAX + 1];
  UINTN Index;

  for (Index = 0; (Index < Length) && (Index < SEC_LOG_STRING_MAX); Index++) {
    Temp[Index] = Text[Index];
  }

  Temp[Index] = 0;
  if (LineContains (Temp, "A54X INIT-OK")) {
    mLogInitOk = TRUE;
  }

  if (LineContains (Temp, "A54X INIT-")) {
    mLogInit = TRUE;
  }

  if (LineContains (Temp, "Kernel panic")) {
    mLogPanic = TRUE;
  }

  if (LineContains (Temp, "No working init")) {
    mLogNoInit = TRUE;
  }

  if (LineContains (Temp, "Booting Linux")) {
    mLogKernel = TRUE;
  }
}

STATIC
VOID
RecordLogString (
  IN CHAR8 Kind,
  IN UINTN Offset,
  IN CONST CHAR8 *Text,
  IN UINTN Length
  )
{
  UINTN Slot;
  UINTN Index;
  CHAR8 *Line;

  Slot = mSecLogStringCount % SEC_LOG_STRINGS;
  Line = mSecLogStrings[Slot];
  Line[0] = Kind;
  Line[1] = '@';
  AppendHexFixed (Line + 2, 6, Offset);
  Line[8] = ' ';
  for (Index = 0; (Index < Length) && (Index < SEC_LOG_STRING_MAX); Index++) {
    Line[9 + Index] = Text[Index];
  }

  Line[9 + Index] = 0;
  mSecLogStringCount++;
}

STATIC
VOID
CollectStrings (
  VOID
  )
{
  UINTN Base;
  UINTN Size;
  UINTN Index;
  UINTN Run;
  UINTN Scan;
  UINT16 Unit;
  CHAR8 Temp[SEC_LOG_STRING_MAX + 1];

  Base = (UINTN)SEC_LOG_BASE;
  Size = (UINTN)SEC_LOG_SIZE;
  mSecLogStringCount = 0;
  mLogInitOk = FALSE;
  mLogInit = FALSE;
  mLogPanic = FALSE;
  mLogNoInit = FALSE;
  mLogKernel = FALSE;

  Index = 0;
  while (Index < Size) {
    if ((*(UINT8 *)(Base + Index) >= 0x20) && (*(UINT8 *)(Base + Index) <= 0x7E)) {
      Run = 0;
      while (((Index + Run) < Size) && (Run < SEC_LOG_STRING_MAX) &&
             (*(UINT8 *)(Base + Index + Run) >= 0x20) &&
             (*(UINT8 *)(Base + Index + Run) <= 0x7E)) {
        Temp[Run] = (CHAR8)*(UINT8 *)(Base + Index + Run);
        Run++;
      }

      if (Run >= 8) {
        RecordLogString ('A', Index, Temp, Run);
        NoteMarkers (Temp, Run);
      }

      Index += (Run == 0) ? 1 : Run;
    } else {
      Index++;
    }
  }

  for (Scan = 0; Scan < 2; Scan++) {
    Index = Scan;
    while ((Index + 1) < Size) {
      Unit = *(UINT16 *)(Base + Index);
      if ((Unit >= 0x20) && (Unit <= 0x7E)) {
        Run = 0;
        while (((Index + 2 * Run + 1) < Size) && (Run < SEC_LOG_STRING_MAX)) {
          Unit = *(UINT16 *)(Base + Index + 2 * Run);
          if ((Unit < 0x20) || (Unit > 0x7E)) {
            break;
          }

          Temp[Run] = (CHAR8)Unit;
          Run++;
        }

        if (Run >= 8) {
          RecordLogString ('U', Index, Temp, Run);
          NoteMarkers (Temp, Run);
        }

        Index += (Run == 0) ? 2 : 2 * Run;
      } else {
        Index += 2;
      }
    }
  }
}

/**
  Paint the tail of the previous boot's kernel log.

  v13.37 ended on yellow: stage 11 means StartImage was called and never
  returned, so the kernel took the machine and the firmware will not print
  again. This kernel cannot show its own panic - it has neither fbcon nor
  simple-framebuffer, which v13.10 measured by handing it both and getting a
  silent frame - but it does write every printk into Samsung's ram console,
  because the cmdline this driver installs carries console=ram and
  sec_debug_next=0x200000@0x91200000. That window survives the power cycle, so
  the boot after a handoff can read what the kernel said while it died.

  The read is gated on the memory map this driver already captured: a page
  the map does not call readable RAM is never touched, and the screen says so
  instead of faulting. The header is painted before the first byte of the
  region is read, so an S2MPU fault at 0x91200000 photographs as the blue
  marker with PREV BOOT LOG on it rather than as a blank or stale frame.

  Lines are collected by shape, not by Samsung's header layout: a run of
  printable bytes ending in a newline or a NUL is a line, a line needs at
  least eight real characters to count, and only the last SEC_LOG_LINES
  survive. That keeps whatever the kernel's own format is - and keeps stale
  zeroed DRAM from filling the screen with dots.

v13.42 keeps the table but also walks the whole window for literal runs, so
a producer that writes UTF-16, or thirty-two-column fragments, is still read
back as text.
**/
STATIC
VOID
DumpSecLog (
  VOID
  )
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop;
  UINT8                         *Base;
  UINTN                         Index;
  UINTN                         Column;
  UINTN                         LineCount;
  UINTN                         Real;
  UINTN                         NonZero;
  UINTN                         Shown;
  UINTN                         LineNo;
  UINTN                         Slot;
  UINTN                         Scale;
  UINTN                         Y;
  UINT64                        HeadA;
  UINT64                        HeadB;
  UINT64                        Word;
  UINT8                         Char;
  CHAR8                         *Line;
  UINTN Length;
  UINT8 Red;
  UINT8 Green;
  UINT8 Blue;
  BOOLEAN HasInitOk;
  BOOLEAN HasInit;
  BOOLEAN HasPanic;
  BOOLEAN HasNoInit;
  BOOLEAN HasKernel;
  CHAR8 *ClassText;
  CHAR8 BootLine[48];
  UINTN                         Bottom;
  UINTN                         VerdictTop;

  Gop = NULL;
  if (EFI_ERROR (gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop)) ||
      (Gop == NULL) || (Gop->Mode == NULL) || (Gop->Mode->Info == NULL))
  {
    return;
  }

  //
  // The marker goes down before the region is touched at all, so a fault on
  // the read still leaves a frame that says which read it was.
  //
  PaintScreen (0x00, 0x40, 0xC0);
  PaintString (24, 60, 3, "PREV BOOT LOG");

  Base      = (UINT8 *)(UINTN)SEC_LOG_BASE;
  NonZero   = 0;
  LineCount = 0;
  Column    = 0;
  Real      = 0;
  HeadA     = 0;
  HeadB     = 0;
  ZeroMem (mSecLogLines, sizeof (mSecLogLines));
  mSecLogMarkCount = 0;
  mInitrdVerdict   = 0;

  if (!IsMappedRam (SEC_LOG_BASE, SEC_LOG_SIZE)) {
    PaintScreen (0x00, 0x00, 0x00);
    PaintString (24, 60, 3, "PREV BOOT LOG");
    PaintString (24, 200, 3, "NOT RAM PER MAP");
    HoldFor (20);
    return;
  }

  CopyMem (&HeadA, Base, sizeof (HeadA));
  CopyMem (&HeadB, Base + sizeof (HeadA), sizeof (HeadB));

  for (Index = 0; Index < (SEC_LOG_SIZE / sizeof (UINT64)); Index++) {
    CopyMem (&Word, Base + Index * sizeof (UINT64), sizeof (Word));
    if (Word != 0) {
      NonZero++;
    }
  }

  for (Index = 0; Index < SEC_LOG_SIZE; Index++) {
    Char = Base[Index];
    if ((Char == 0) || (Char == '\n') || (Char == '\r')) {
      if ((Column != 0) && (Real >= 8)) {
        while ((Column != 0) && (mSecLogLines[LineCount % SEC_LOG_LINES][Column - 1] == ' ')) {
          Column--;
        }

        mSecLogLines[LineCount % SEC_LOG_LINES][Column] = 0;
        //
        // v13.63: overwrite, never stop. v13.44 broke out of the scan once the
        // first thirty lines were in hand, which put the opening of the boot on
        // the panel and left the panic - the only part that says why it ended -
        // off it. A ring buffer that stops filling is not a ring.
        //
        //
        // v13.64: one pass, one verdict. Every string below is printed once,
        // and only on one of the two paths the arm64 init code can take, so the
        // byte this sets says whether the range reached the kernel and what the
        // kernel did with it - the question the panic screen alone cannot
        // answer.
        //
        Line = mSecLogLines[LineCount % SEC_LOG_LINES];
        if (LineContains (Line, "Trying to unpack rootfs image as initramfs")) {
          mInitrdVerdict |= 0x01;
        }

        if (LineContains (Line, "rootfs image is not initramfs")) {
          mInitrdVerdict |= 0x02;
        }

        if (LineContains (Line, "initrd not fully accessible")) {
          mInitrdVerdict |= 0x04;
        }

        if (LineContains (Line, "Run /init as init process")) {
          mInitrdVerdict |= 0x08;
        }

        if (LineContains (Line, "Freeing initrd memory")) {
          mInitrdVerdict |= 0x10;
        }

        if (LineContains (Line, "Kernel command line")) {
          mInitrdVerdict |= 0x20;
        }

        if (LineContains (Line, "Booting Linux")) {
          mInitrdVerdict |= 0x40;
        }

        if (LineContains (Line, "A54X INIT-")) {
          mInitrdVerdict |= 0x80;
        }

        if (mSecLogMarkCount < (UINTN)SEC_LOG_MARK_LINES) {
          //
          // v13.64: the opening of the boot joins the list. The range the
          // firmware published appears in the kernel's own "Kernel command
          // line" and, if the kernel took it, in the unpack and free lines -
          // and those are printed in the first second, which is exactly the
          // part of the window no photo has ever covered.
          //
          if (LineContains (Line, "initrd") ||
              LineContains (Line, "initramfs") ||
              LineContains (Line, "rootfs") ||
              LineContains (Line, "unpack") ||
              LineContains (Line, "Unpack") ||
              LineContains (Line, "VFS") ||
              LineContains (Line, "panic") ||
              LineContains (Line, "Freeing") ||
              LineContains (Line, "ramdisk") ||
              LineContains (Line, "Machine model") ||
              LineContains (Line, "Kernel command") ||
              LineContains (Line, "Memory:") ||
              LineContains (Line, "Booting Linux") ||
              LineContains (Line, "A54X"))
          {
            CopyMem (
              mSecLogMark[mSecLogMarkCount],
              mSecLogLines[LineCount % SEC_LOG_LINES],
              (UINTN)SEC_LOG_WIDTH
              );
            mSecLogMarkCount++;
          }
        }

        LineCount++;
      }

      Column = 0;
      Real   = 0;
      continue;
    }

    if ((Char < 0x20) || (Char >= 0x7F)) {
      Char = '.';
    } else {
      Real++;
    }

    if (Column < (SEC_LOG_WIDTH - 1)) {
      mSecLogLines[LineCount % SEC_LOG_LINES][Column++] = (CHAR8)Char;
    }
  }

  if ((Column != 0) && (Real >= 8)) {
    mSecLogLines[LineCount % SEC_LOG_LINES][Column] = 0;
    LineCount++;
  }

  //
  CollectStrings ();

//
// v13.41: classify what the previous boot left behind, then paint it. The
  // journal says how far this firmware got; the log says what the kernel did
  // with the machine afterwards. Each class owns a frame colour, so a photo
  // answers before any glyph has to be read.
  //
  HasInitOk = FALSE;
  HasInit = FALSE;
  HasPanic = FALSE;
  HasNoInit = FALSE;
  HasKernel = FALSE;
  Shown = MIN (LineCount, (UINTN)SEC_LOG_LINES);
  for (LineNo = 0; LineNo < Shown; LineNo++) {
    Slot = ((LineCount - Shown) + LineNo) % SEC_LOG_LINES; // v13.63: the ring keeps the tail
    HasInitOk = (BOOLEAN)(HasInitOk || LineContains (mSecLogLines[Slot], "A54X INIT-OK"));
    HasInit = (BOOLEAN)(HasInit || LineContains (mSecLogLines[Slot], "A54X INIT-"));
    HasPanic = (BOOLEAN)(HasPanic || LineContains (mSecLogLines[Slot], "Kernel panic"));
    HasNoInit = (BOOLEAN)(HasNoInit || LineContains (mSecLogLines[Slot], "No working init"));
    HasKernel = (BOOLEAN)(HasKernel || LineContains (mSecLogLines[Slot], "Booting Linux"));

 //
 // v13.42: a marker anywhere in the window counts, not only inside the
 // last 24 lines the table kept.
 //
 HasInitOk = (BOOLEAN)(HasInitOk || mLogInitOk);
 HasInit = (BOOLEAN)(HasInit || mLogInit);
 HasPanic = (BOOLEAN)(HasPanic || mLogPanic);
 HasNoInit = (BOOLEAN)(HasNoInit || mLogNoInit);
 HasKernel = (BOOLEAN)(HasKernel || mLogKernel);
  }

  Red = 0x00;
  Green = 0x18;
  Blue = 0x60;
  ClassText = "NO KERNEL LOG";
  if (HasInitOk) {
    Red = 0x00;
    Green = 0x50;
    Blue = 0x00;
    ClassText = "USERLAND OK";
  } else if (HasInit) {
    Red = 0x50;
    Green = 0x38;
    Blue = 0x00;
    ClassText = "USERLAND PART";
  } else if (HasPanic || HasNoInit) {
    Red = 0x50;
    Green = 0x00;
    Blue = 0x00;
    ClassText = (CHAR8 *)(HasPanic ? "KERNEL PANIC" : "NO WORKING INIT");
  } else if (HasKernel) {
    Red = 0x50;
    Green = 0x44;
    Blue = 0x00;
    ClassText = "KERNEL ONLY";
  }

  PaintScreen (Red, Green, Blue);
  PaintString (24, 40, 3, "PREV BOOT LOG HEAD 1365");

  //
  // The firmware-side half: which boot this is, which boot the page came
  // from, and the last stage that boot painted. A cold boot that lost the
  // page says FIRST BOOT rather than inventing a stage.
  //
  Length = AppendText (BootLine, sizeof (BootLine), "BOOT ");
  Length += AppendNumber (BootLine + Length, sizeof (BootLine) - Length, mBootSeq);
  if (mPrevBootSeq == 0) {
    Length += AppendText (BootLine + Length, sizeof (BootLine) - Length, " FIRST BOOT");
  } else {
    Length += AppendText (BootLine + Length, sizeof (BootLine) - Length, " PREV ");
    Length += AppendNumber (BootLine + Length, sizeof (BootLine) - Length, mPrevBootSeq);
    Length += AppendText (BootLine + Length, sizeof (BootLine) - Length, " STAGE ");
    Length += AppendNumber (BootLine + Length, sizeof (BootLine) - Length, mPrevStage);
  }

  PaintString (24, 100, 3, BootLine);
  PaintString (24, 160, 3, ClassText);
  if (HasInitOk) {
    PaintString (24, 210, 2, "the kernel ran /init on the initramfs");
  }

  //
  // Head: the first two words of the window and the two counts, so a photo
  // also says whether the region holds anything at all and how much text the
  // scan could see in it.
  //
  PaintHex (24, 280, 2, HeadA, 16);
  PaintHex (24 + 17 * 12, 280, 2, HeadB, 16);
  PaintHex (24, 320, 2, (UINT64)NonZero, 8);
  PaintHex (24 + 9 * 12, 320, 2, (UINT64)LineCount, 4);

  Scale = 3;
  Y = 370;
  Bottom = (UINTN)Gop->Mode->Info->VerticalResolution;
  Bottom = (Bottom > 400) ? (Bottom - 60) : 380;
  //
  // v13.65: the initrd block is painted last but its space is reserved first.
  // A window with more than thirteen lines pushed it past Bottom, so the row
  // that carries the handoff verdict could reach no photo at all - which is the
  // one thing that row exists to prevent. The log above it gets what is left.
  //
  VerdictTop = (Bottom > 200) ? (Bottom - 194) : 0;
  if (VerdictTop < Y) {
    VerdictTop = Y;
  }

  Shown = MIN (LineCount, (UINTN)SEC_LOG_LINES);
  for (LineNo = 0; LineNo < Shown; LineNo++) {
    if ((Y + 26) > VerdictTop) {
      break;
    }

    Slot = ((LineCount - Shown) + LineNo) % SEC_LOG_LINES;
    PaintString (24, Y, Scale, mSecLogLines[Slot]);
    Y += (8 * Scale) + 8;
  }

  //
  // v13.63: the lines that name the initramfs, wherever in the window they
  // are. Above is the tail of the previous boot; the decision that tail came
  // from is a hundred lines earlier and has never reached a photo.
  //
  Y += 8;
  for (LineNo = 0; LineNo < mSecLogMarkCount; LineNo++) {
    if ((Y + 26) > VerdictTop) {
      break;
    }

    PaintString (24, Y, Scale, mSecLogMark[LineNo]);
    Y += (8 * Scale) + 8;
  }

  //
  // The firmware half of the same question: which address this boot published
  // for the initramfs, how many bytes, and which guard failed if one did. Zero
  // is the only value of INITRD STAT that can boot a rootfs.
  //
  //
  // v13.65: two more rows than v13.64. INITRD CRC is the checksum the handoff
  // was decided on and the gate left behind, and INITRD GATE is the gate's own
  // verdict, checks<<8 | 0x01 matched, 0x02 a copy was put back, 0x04 still
  // wrong. 0x0101 is the only pair that says the kernel read the bytes the
  // build wrote; a CRC that disagrees with the build log, beside STAT 0x10 or
  // 0x40, says which end of the copy was wrong.
  //
  Y = VerdictTop;
  if ((Y + 194) <= Bottom) {
    PaintString (24, Y, 2, "INITRD SRC");
    PaintHex (24 + 13 * 16, Y, 2, mInitrdSrc, 9);
    PaintString (24, Y + 22, 2, "INITRD PUB");
    PaintHex (24 + 13 * 16, Y + 22, 2, mInitrdStart, 9);
    PaintString (24, Y + 44, 2, "INITRD END");
    PaintHex (24 + 13 * 16, Y + 44, 2, mInitrdEnd, 9);
    PaintString (24, Y + 66, 2, "INITRD N");
    PaintHex (24 + 13 * 16, Y + 66, 2, mInitrdSize, 6);
    PaintString (24, Y + 88, 2, "INITRD STAT");
    PaintHex (24 + 13 * 16, Y + 88, 2, mInitrdStatus, 2);
    //
    // v13.64: the previous boot's own answer to the same question, one bit per
    // line the arm64 init path can print only once. 0x00 is a boot that never
    // wrote a log; 0x40 alone is a kernel that started and said nothing about
    // an initramfs, which is what a cleared range looks like from this side.
    //
    PaintString (24, Y + 110, 2, "INITRD CRC");
    PaintHex (24 + 13 * 16, Y + 110, 2, mInitrdCrc, 8);
    PaintString (24, Y + 132, 2, "INITRD GATE");
    PaintHex (24 + 13 * 16, Y + 132, 2, mInitrdGate, 4);
    PaintString (24, Y + 154, 2, "KINITRD BIT");
    PaintHex (24 + 13 * 16, Y + 154, 2, (UINT64)mInitrdVerdict, 2);
    Y += 178;
  }

  //
  // v13.42: what the window literally holds, so a photo of a window that is
  // not 44-column text still reads as content instead of noise.
  //
  PaintString (24, Y + 8, 2, "STRINGS A=ascii U=utf16 @offset");
  Shown = MIN (mSecLogStringCount, (UINTN)SEC_LOG_STRINGS);
  Y += 44;
  for (LineNo = 0; LineNo < Shown; LineNo++) {
    if ((Y + 20) > Bottom) {
      break;
    }

    Slot = ((mSecLogStringCount - Shown) + LineNo) % SEC_LOG_STRINGS;
    PaintString (24, Y, 2, mSecLogStrings[Slot]);
    Y += 22;
  }

  //
 // v13.45: twenty seconds, not two minutes. Nothing on this screen changes
 // while it sits there, so the photograph is just as good after twenty
 // seconds, and a bring-up boot no longer spends two minutes parked on a
 // static panel before the kernel is even started.
 //
 HoldFor (20);
  

}


/**
  v13.27: the seven numbers the base check reads, on black so one photo shows
  them; the caller has already painted the field black.

    line 1  the FD base this boot uses: v13.32 takes BootShim's word, so this
            is the same value as line 2 unless the word failed its _FVH check
            and the signature scan had to find the header instead.
    line 2  BootShim's word at 0x80000008. The SHAPE_MODE path stores the FD
            address it verified and jumped to, so base = line 2 - 0x11000.
            (v13.27's header claimed adr(_Payload); the readout disproved it:
            line 2 is exactly line 1 - 0x700000, the FD size.)
    line 3  the first 8 bytes at mEspBase - "A54XESP!" when the base is right,
            painted as the little-endian u64 0x215045534B583441
    line 4  the mode word at mEspBase + ESP_MODE_OFFSET - 4C584E31 = LNX1
    line 5  the first 8 bytes at mKernelBase (Tiano header when right)
    line 6  the first 8 bytes at mDtbBase (D0 0D FE ED = FDT magic)
    line 7  the handoff word at 0x80000000 - the FDT pointer S-Boot passed in
            x0 (PlatformPrePiLib stores it there)

  With a correct FD base line 3 reads 415634 4B53504521 ... i.e. A54XESP!,
  line 4 reads 4C584E31, line 5 the compressed-kernel magic, line 6 the FDT
  magic and line 7 a plausible 0x8... DRAM pointer. The readout is painted
  before the payload is relocated, so line 5 is the packed kernel where S-Boot
  put it and the old addresses of the image, not the copies in the window.
**/
STATIC
VOID
PaintReadout (
  IN UINT64  Found
  )
{
  UINT64  ShimHandoff;
  UINT64  AblFdt;
  UINT64  EspRaw;
  UINT64  KernelRaw;
  UINT64  DtbRaw;
  UINT32  Mode;

  PaintBand (0x00, 0x00, 0x00, 120, 1060);

  PaintHex (40, 140, 10, Found, 8);

  // BootShim.S, SHAPE_MODE path: "str x28, [x7, #8]" with x7 = 0x80000000 and
  // x28 the FD address derived from the shim's own PC and verified against
  // _FVH. The v13.27 photo settled it: 0x80169000 = the ESP - 0x700000.
  ShimHandoff = *(volatile UINT64 *)(UINTN)0x80000008ULL;
  PaintHex (40, 280, 10, ShimHandoff, 16);

  CopyMem (&EspRaw, (VOID *)(UINTN)mEspBase, sizeof (EspRaw));
  PaintHex (40, 420, 10, EspRaw, 16);

  Mode = *(volatile UINT32 *)(UINTN)(mEspBase + ESP_MODE_OFFSET);
  PaintHex (40, 560, 10, (UINT64)Mode, 8);

  CopyMem (&KernelRaw, (VOID *)(UINTN)mKernelBase, sizeof (KernelRaw));
  PaintHex (40, 700, 10, KernelRaw, 16);

  CopyMem (&DtbRaw, (VOID *)(UINTN)mDtbBase, sizeof (DtbRaw));
  PaintHex (40, 840, 10, DtbRaw, 16);

  AblFdt = *(volatile UINT64 *)(UINTN)0x80000000ULL;
  PaintHex (40, 980, 10, AblFdt, 16);
}


/**
  Wait `Seconds` seconds without touching the display, so a photo can be
  taken of whatever is on the panel at that moment.
**/
STATIC
VOID
HoldFor (
  IN UINT32  Seconds
  )
{
  while (Seconds-- != 0) {
    gBS->Stall (1000000);
  }
}

/**
Append the decimal form of `Value` at `*Used`, keeping the buffer terminated.
**/
STATIC
VOID
AppendUint (
 IN OUT CHAR16 *Buffer,
 IN OUT UINTN *Used,
 IN UINT64 Value
 )
{
 CHAR16 Local[24];
 UINTN Count;

 Count = 0;
 do {
 Local[Count++] = (CHAR16)(L'0' + (Value % 10));
 Value = Value / 10;
 } while (Value != 0);
 while (Count != 0) {
 Buffer[(*Used)++] = Local[--Count];
 }
 Buffer[*Used] = 0;
}

//
// v13.58: the eight cores, the MHz each cluster offers, and the PSCI answer
// for every one of them.
//
// Nothing until now asked the firmware's own view of the CPUs a question. The
// kernel brings the secondaries up through PSCI by itself, and when that fails
// the boot continues on the boot core and no screen says so. The device tree
// this driver already hands the kernel is the platform's declaration of them,
// and it is readable here: /cpus carries eight nodes (four ananke, four
// hercules, enable-method psci, the MPIDR in reg) and /exynos-acme carries one
// domain per cluster with the whole frequency ladder - sibling-cpus, min-freq,
// max-freq and freq-table - which is the table the stock kernel's exynos_acme
// driver turns into a cpufreq policy. Reading it costs nothing and needs no
// driver of its own.
//
// The MHz figures are therefore the tree's, per cluster: cpus 0-3 have
// 533-2210 MHz over nine steps and cpus 4-7 have 533-2704 MHz over twelve. The
// runtime tables are shorter - the stock kernel's own log builds sixteen and
// twenty entries after ECT clamps them - so both are true, and the panel says
// which is which: DT is what this driver read, never a measured value.
//
// PSCI is asked twice per core. PSCI_VERSION confirms the conduit (the tree
// names hvc, which is the path the kernel itself will take), and
// AFFINITY_INFO for the core's own MPIDR returns ON, OFF or ON_PENDING for a
// core the monitor knows and INVALID_PARAMETERS for one it does not. Eight
// answers of the first kind is the smallest statement that the platform can
// address all eight cores - the precondition CPU_ON needs, and exactly what
// "registered" means before there is a kernel to register them in.
//
// The probe runs after the table is painted, so a monitor that faults on the
// call leaves the inventory on the panel instead of a blank screen, and the
// conduit the tree names is tried before the other one, so a tree that is
// right costs no extra call.
//
#define A54X_MAX_CPUS           8
#define A54X_MAX_CLUSTERS       4
#define A54X_CPU_PANEL_TOP      520
#define A54X_CPU_PANEL_HEIGHT   380
#define A54X_CPU_UNKNOWN        (-1000)

#define A54X_PSCI_VERSION       0x84000000U
#define A54X_PSCI_FEATURES      0x8400000AU
#define A54X_PSCI_AFFINITY_INFO 0xC4000004U
#define A54X_PSCI_CPU_ON        0xC4000003U

#define A54X_CONDUIT_NONE  0
#define A54X_CONDUIT_HVC   1
#define A54X_CONDUIT_SMC   2

typedef struct {
  UINT32    MpIdr;
  UINT32    Capacity;
  UINT32    DynPower;
  UINT32    MinKhz;
  UINT32    MaxKhz;
  UINT32    Levels;
  UINT32    Big;
  CHAR8     Name[6];
  INT32     State;
  INT32     StateAlt;
} A54X_CPU_ENTRY;

typedef struct {
  UINT32    First;
  UINT32    Last;
  UINT32    MinKhz;
  UINT32    MaxKhz;
  UINT32    Levels;
  UINT32    Big;
} A54X_CLUSTER_ENTRY;

STATIC A54X_CPU_ENTRY      mA54xCpus[A54X_MAX_CPUS];
STATIC A54X_CLUSTER_ENTRY  mA54xClusters[A54X_MAX_CLUSTERS];
STATIC UINTN               mA54xCpuCount;
STATIC UINTN               mA54xCpuLittle;
STATIC UINTN               mA54xCpuBig;
STATIC UINTN               mA54xClusterCount;
STATIC BOOLEAN             mA54xCpuTableValid;

STATIC UINTN   mA54xCpuEl;
STATIC UINT32  mA54xCpuBootMpidr;
STATIC UINT32  mA54xCpuBootMidr;
STATIC UINT32  mA54xCpuCntFrq;
STATIC UINT32  mA54xPsciVersion;
STATIC UINTN   mA54xPsciDtMethod;
STATIC INT32   mA54xPsciConduit;
STATIC INT32   mA54xPsciCpuOn;
STATIC UINTN   mA54xPsciAffinityOk;
STATIC UINTN   mA54xPsciAffinityAltOk;
STATIC BOOLEAN mA54xPsciProbed;
STATIC BOOLEAN mA54xPsciMethodPatched;

STATIC
UINT32
A54xCpuBe32 (
  IN CONST UINT8  *Bytes,
  IN UINTN        Length
  )
{
  if ((Bytes == NULL) || (Length < 4)) {
    return 0;
  }

  return ((UINT32)Bytes[0] << 24) | ((UINT32)Bytes[1] << 16) |
         ((UINT32)Bytes[2] << 8) | (UINT32)Bytes[3];
}

/**
  Parse the first cpu number of a /exynos-acme sibling-cpus list, and the
  second when the list is a range. The lists on this SoC are "0-3" and
  "4-7"; a single number is kept as a one-core domain rather than rejected.
**/
STATIC
VOID
A54xCpuParseRange (
  IN  CONST CHAR8  *Text,
  OUT UINTN        *First,
  OUT UINTN        *Last
  )
{
  UINTN    Index;
  UINTN    Value;
  BOOLEAN  Seen;

  Index  = 0;
  Value  = 0;
  Seen   = FALSE;
  *First = 0;
  *Last  = 0;

  if (Text == NULL) {
    return;
  }

  while ((Text[Index] >= '0') && (Text[Index] <= '9')) {
    Value = Value * 10 + (UINTN)(Text[Index] - '0');
    Index++;
    Seen = TRUE;
  }

  if (!Seen) {
    return;
  }

  *First = Value;
  *Last  = Value;
  if (Text[Index] != '-') {
    return;
  }

  Index++;
  Value = 0;
  Seen  = FALSE;
  while ((Text[Index] >= '0') && (Text[Index] <= '9')) {
    Value = Value * 10 + (UINTN)(Text[Index] - '0');
    Index++;
    Seen = TRUE;
  }

  if (Seen) {
    *Last = Value;
  }
}

STATIC
BOOLEAN
A54xPsciVersionSane (
  IN UINT32  Version
  )
{
  //
  // A monitor that implements PSCI_VERSION answers 1 (PSCI 0.2), 0x00010000
  // or 0x00010001 (1.0 and 1.1). Anything outside that shape is a stub
  // answering through the same register, and 0xFFFFFFFF is what comes back
  // when the conduit is not connected at all.
  //
  return (BOOLEAN)((Version >= 1U) && ((Version >> 16) <= 3U) &&
                   ((Version & 0xFFFFU) <= 99U));
}

/**
  One PSCI call through the given conduit. Only the first return register is
  kept: PSCI_VERSION, PSCI_FEATURES and AFFINITY_INFO all answer there.
**/
STATIC
UINT32
A54xCpuPsciCall (
  IN BOOLEAN  Hvc,
  IN UINTN    Function,
  IN UINTN    Arg1,
  IN UINTN    Arg2,
  IN UINTN    Arg3
  )
{
  if (Hvc) {
    ARM_HVC_ARGS  Args;

    ZeroMem (&Args, sizeof (Args));
    Args.Arg0 = Function;
    Args.Arg1 = Arg1;
    Args.Arg2 = Arg2;
    Args.Arg3 = Arg3;
    ArmCallHvc (&Args);
    return (UINT32)Args.Arg0;
  } else {
    ARM_SMC_ARGS  Args;

    ZeroMem (&Args, sizeof (Args));
    Args.Arg0 = Function;
    Args.Arg1 = Arg1;
    Args.Arg2 = Arg2;
    Args.Arg3 = Arg3;
    ArmCallSmc (&Args);
    return (UINT32)Args.Arg0;
  }
}

/**
  Read the CPU declaration out of the device tree: one entry per /cpus node
  (MPIDR, part, capacity) and, from /exynos-acme, the cluster ladder that
  entry belongs to. The boot core's own registers are read here as well, so
  the first paint can show them before PSCI is touched.
**/
STATIC
VOID
A54xCpuScan (
  IN CONST VOID  *Fdt
  )
{
  INT32               Cpus;
  INT32               Node;
  INT32               Acme;
  INT32               Domain;
  CONST UINT8         *Prop;
  INT32               Length;
  UINTN               Index;
  UINTN               First;
  UINTN               Last;
  A54X_CPU_ENTRY      *Cpu;
  A54X_CLUSTER_ENTRY  *Cluster;

  mA54xCpuCount          = 0;
  mA54xCpuLittle         = 0;
  mA54xCpuBig            = 0;
  mA54xClusterCount      = 0;
  mA54xCpuTableValid     = FALSE;
  mA54xPsciConduit       = A54X_CONDUIT_NONE;
  mA54xPsciDtMethod      = A54X_CONDUIT_NONE;
  mA54xPsciVersion       = 0;
  mA54xPsciCpuOn         = -1;
  mA54xPsciAffinityOk    = 0;
  mA54xPsciAffinityAltOk = 0;
  mA54xPsciProbed        = FALSE;
  mA54xPsciMethodPatched = FALSE;
  ZeroMem (mA54xCpus, sizeof (mA54xCpus));
  ZeroMem (mA54xClusters, sizeof (mA54xClusters));

  mA54xCpuEl        = (ArmReadCurrentEL () >> 2) & 0x3;
  mA54xCpuBootMpidr = (UINT32)ArmReadMpidr ();
  mA54xCpuBootMidr  = (UINT32)ArmReadMidr ();
  mA54xCpuCntFrq    = (UINT32)ArmReadCntFrq ();

  if ((Fdt == NULL) || (fdt_check_header (Fdt) != 0)) {
    return;
  }

  Cpus = fdt_path_offset (Fdt, "/cpus");
  if (Cpus < 0) {
    return;
  }

  fdt_for_each_subnode (Node, Fdt, Cpus) {
    Prop = fdt_getprop (Fdt, Node, "device_type", &Length);
    if ((Prop == NULL) || (Length < 4) ||
        (AsciiStrCmp ((CHAR8 *)Prop, "cpu") != 0) ||
        (mA54xCpuCount >= A54X_MAX_CPUS))
    {
      continue;
    }

    Cpu           = &mA54xCpus[mA54xCpuCount];
    Cpu->State    = A54X_CPU_UNKNOWN;
    Cpu->StateAlt = A54X_CPU_UNKNOWN;

    Prop = fdt_getprop (Fdt, Node, "reg", &Length);
    if ((Prop != NULL) && (Length >= 4)) {
      for (Index = 0; (Index < (UINTN)Length) && (Index < 8); Index++) {
        Cpu->MpIdr = (Cpu->MpIdr << 8) | Prop[Index];
      }
    }

    Prop = fdt_getprop (Fdt, Node, "compatible", &Length);
    if (Prop != NULL) {
      if (LineContains ((CHAR8 *)Prop, "hercules")) {
        Cpu->Big = 1;
        AppendText (Cpu->Name, sizeof (Cpu->Name), "A78");
      } else if (LineContains ((CHAR8 *)Prop, "ananke")) {
        Cpu->Big = 0;
        AppendText (Cpu->Name, sizeof (Cpu->Name), "A55");
      } else {
        Cpu->Big = 0;
        AppendText (Cpu->Name, sizeof (Cpu->Name), "ARM");
      }
    }

    Prop = fdt_getprop (Fdt, Node, "capacity-dmips-mhz", &Length);
    if (Prop != NULL) {
      Cpu->Capacity = A54xCpuBe32 (Prop, (UINTN)Length);
    }

    Prop = fdt_getprop (Fdt, Node, "dynamic-power-coefficient", &Length);
    if (Prop != NULL) {
      Cpu->DynPower = A54xCpuBe32 (Prop, (UINTN)Length);
    }

    if (Cpu->Big != 0) {
      mA54xCpuBig++;
    } else {
      mA54xCpuLittle++;
    }

    mA54xCpuCount++;
  }

  if (mA54xCpuCount == 0) {
    return;
  }

  mA54xCpuTableValid = TRUE;

  //
  // The ladder. One /exynos-acme domain per cluster; the domain lists its
  // cores as "0-3", and min-freq, max-freq and freq-table are the whole
  // range of that cluster. A cpu the tree forgot keeps a zero ladder, and
  // the panel then shows 0-0MHz rather than a number this driver invented.
  //
  Acme = fdt_path_offset (Fdt, "/exynos-acme");
  if (Acme < 0) {
    return;
  }

  fdt_for_each_subnode (Domain, Fdt, Acme) {
    Prop = fdt_getprop (Fdt, Domain, "sibling-cpus", &Length);
    if ((Prop == NULL) || (Length < 2) ||
        (mA54xClusterCount >= A54X_MAX_CLUSTERS))
    {
      continue;
    }

    A54xCpuParseRange ((CHAR8 *)Prop, &First, &Last);
    if ((First >= mA54xCpuCount) || (First > Last)) {
      continue;
    }

    if (Last >= mA54xCpuCount) {
      Last = mA54xCpuCount - 1;
    }

    Cluster        = &mA54xClusters[mA54xClusterCount];
    Cluster->First = (UINT32)First;
    Cluster->Last  = (UINT32)Last;
    Cluster->Big   = mA54xCpus[First].Big;

    Prop = fdt_getprop (Fdt, Domain, "min-freq", &Length);
    if (Prop != NULL) {
      Cluster->MinKhz = A54xCpuBe32 (Prop, (UINTN)Length);
    }

    Prop = fdt_getprop (Fdt, Domain, "max-freq", &Length);
    if (Prop != NULL) {
      Cluster->MaxKhz = A54xCpuBe32 (Prop, (UINTN)Length);
    }

    //
    // freq-table is pairs of (frequency kHz, voltage uV), so the number of
    // steps the cluster can run at is the byte length over two cells.
    //
    Prop = fdt_getprop (Fdt, Domain, "freq-table", &Length);
    if (Prop != NULL) {
      Cluster->Levels = (UINT32)((UINTN)Length / 8);
    }

    for (Index = First; Index <= Last; Index++) {
      mA54xCpus[Index].MinKhz = Cluster->MinKhz;
      mA54xCpus[Index].MaxKhz = Cluster->MaxKhz;
      mA54xCpus[Index].Levels = Cluster->Levels;
    }

    mA54xClusterCount++;
  }
}

/**
  Ask the monitor about the cores. Nothing here brings one up:
  AFFINITY_INFO is the read-only question that says whether the monitor
  knows the MPIDR at all, which is what a later CPU_ON needs.
**/
STATIC
VOID
A54xPsciProbe (
  IN CONST VOID  *Fdt
  )
{
  INT32        PsciOff;
  CONST UINT8  *Prop;
  INT32        Length;
  UINT32       Version;
  UINT32       Result;
  UINTN        Index;
  UINTN        Target;
  CONST CHAR8  *Name;
  BOOLEAN      Hvc;

  PsciOff = -1;
  if ((Fdt != NULL) && (fdt_check_header (Fdt) == 0)) {
    PsciOff = fdt_path_offset (Fdt, "/psci");
    if (PsciOff >= 0) {
      Prop = fdt_getprop (Fdt, PsciOff, "method", &Length);
      if ((Prop != NULL) && (Length >= 3)) {
        if (LineContains ((CHAR8 *)Prop, "hvc")) {
          mA54xPsciDtMethod = A54X_CONDUIT_HVC;
        } else if (LineContains ((CHAR8 *)Prop, "smc")) {
          mA54xPsciDtMethod = A54X_CONDUIT_SMC;
        }
      }
    }
  }

  //
  // The conduit the tree names, first. hvc is only legal from EL1: executed
  // at EL2 it is undefined, so a firmware that took the machine above the
  // monitor must not reach for it, and the panel says which EL this is.
  //
  if ((mA54xPsciDtMethod == A54X_CONDUIT_HVC) && (mA54xCpuEl == 1)) {
    Version = A54xCpuPsciCall (TRUE, A54X_PSCI_VERSION, 0, 0, 0);
    if (A54xPsciVersionSane (Version)) {
      mA54xPsciConduit = A54X_CONDUIT_HVC;
      mA54xPsciVersion = Version;
    }
  } else if (mA54xPsciDtMethod == A54X_CONDUIT_SMC) {
    Version = A54xCpuPsciCall (FALSE, A54X_PSCI_VERSION, 0, 0, 0);
    if (A54xPsciVersionSane (Version)) {
      mA54xPsciConduit = A54X_CONDUIT_SMC;
      mA54xPsciVersion = Version;
    }
  }

  //
  // The tree did not answer, or named nothing: try what this EL can take.
  //
  if (mA54xPsciConduit == A54X_CONDUIT_NONE) {
    if (mA54xCpuEl == 1) {
      Version = A54xCpuPsciCall (TRUE, A54X_PSCI_VERSION, 0, 0, 0);
      if (A54xPsciVersionSane (Version)) {
        mA54xPsciConduit = A54X_CONDUIT_HVC;
        mA54xPsciVersion = Version;
      }
    }

    if ((mA54xPsciConduit == A54X_CONDUIT_NONE) && (mA54xCpuEl <= 2)) {
      Version = A54xCpuPsciCall (FALSE, A54X_PSCI_VERSION, 0, 0, 0);
      if (A54xPsciVersionSane (Version)) {
        mA54xPsciConduit = A54X_CONDUIT_SMC;
        mA54xPsciVersion = Version;
      }
    }
  }

  if (mA54xPsciConduit == A54X_CONDUIT_NONE) {
    mA54xPsciProbed = TRUE;
    return;
  }

  //
  // The tree and the monitor disagree: correct the tree to the conduit that
  // answered, in place, so the kernel's own CPU_ON takes the path that exists
  // on this firmware. "hvc" and "smc" are the same three bytes plus NUL, so
  // the property is rewritten without moving anything in the blob.
  //
  if ((PsciOff >= 0) && (mA54xPsciDtMethod != A54X_CONDUIT_NONE) &&
      (mA54xPsciDtMethod != (UINTN)mA54xPsciConduit))
  {
    Name = (mA54xPsciConduit == A54X_CONDUIT_HVC) ? "hvc" : "smc";
    Prop = fdt_getprop (Fdt, PsciOff, "method", &Length);
    if ((Prop != NULL) && (Length == 4) &&
        (fdt_setprop_inplace ((VOID *)Fdt, PsciOff, "method", Name, 4) == 0))
    {
      mA54xPsciMethodPatched = TRUE;
      mA54xPsciDtMethod      = (UINTN)mA54xPsciConduit;
    }
  }

  Hvc = (BOOLEAN)(mA54xPsciConduit == A54X_CONDUIT_HVC);

  mA54xPsciCpuOn = (INT32)A54xCpuPsciCall (
                            Hvc,
                            A54X_PSCI_FEATURES,
                            A54X_PSCI_CPU_ON,
                            0,
                            0
                            );

  for (Index = 0; Index < mA54xCpuCount; Index++) {
    Result = A54xCpuPsciCall (
               Hvc,
               A54X_PSCI_AFFINITY_INFO,
               mA54xCpus[Index].MpIdr,
               0,
               0
               );
    mA54xCpus[Index].State = (INT32)Result;
    if (Result <= 2) {
      mA54xPsciAffinityOk++;
    }

    //
    // The other way this SoC could lay its clusters out - two clusters of
    // four, Aff1 for the cluster - is asked as well. It costs one call per
    // core and tells a tree whose reg values do not match the monitor apart
    // from a monitor that has no second cluster at all.
    //
    Target = (Index < 4) ? Index : ((Index - 4) | 0x100);
    Result = A54xCpuPsciCall (
               Hvc,
               A54X_PSCI_AFFINITY_INFO,
               Target,
               0,
               0
               );
    mA54xCpus[Index].StateAlt = (INT32)Result;
    if (Result <= 2) {
      mA54xPsciAffinityAltOk++;
    }
  }

  mA54xPsciProbed = TRUE;
}

/**
  Count the /reserved-memory children the kernel is about to be handed, and
  the ones whose reg reaches outside the DRAM this platform publishes.

  The kernel reserves every child before it probes anything, and a driver that
  matches one of them dereferences the base it declared. A base above the top
  of DRAM has no linear-map entry, and that is what v13.58's screen shows:
  __va(0x9FEC00298) - el2_earlymem, declared <0x9 0xfec00000 0x1400000>, 20
  MiB at 40 GiB - as a level 1 translation fault with pgd=0 at PGD index 37.
  v13.60 publishes the bank that window sits in, so the shipped tree is
  S-Boot's own, windows and all, and the census has to show it: n=36, hi=6,
  end=40960M. A photo of the panel proves which tree the kernel received.
**/
STATIC
VOID
A54xRsvCensus (
  IN CONST VOID  *Fdt
  )
{
  INT32        Rsv;
  INT32        Node;
  CONST UINT8  *Prop;
  INT32        Length;
  UINT64       Base;
  UINT64       Size;
  UINT64       End;
  UINT64       Highest;

  mA54xRsvNodes   = 0;
  mA54xRsvOutside = 0;
  mA54xRsvTopMiB  = 0;

  if ((Fdt == NULL) || (fdt_check_header (Fdt) != 0)) {
    return;
  }

  Rsv = fdt_path_offset (Fdt, "/reserved-memory");
  if (Rsv < 0) {
    return;
  }

  //
  // reserved-memory declares #address-cells 2 and #size-cells 1, so reg is
  // <cell0 cell1 size>: cell0 is the part of the address above 4 GiB. A node
  // with a shorter reg still counts as a node and contributes no range.
  //
  Highest = 0;
  fdt_for_each_subnode (Node, Fdt, Rsv) {
    mA54xRsvNodes++;

    Prop = fdt_getprop (Fdt, Node, "reg", &Length);
    if ((Prop == NULL) || (Length < 12)) {
      continue;
    }

    Base = ((UINT64)A54xCpuBe32 (Prop, 4) << 32) |
           (UINT64)A54xCpuBe32 (Prop + 4, 4);
    Size = (UINT64)A54xCpuBe32 (Prop + 8, 4);
    if (Size == 0) {
      continue;
    }

    End = Base + Size;
    if ((Base < 0x80000000ULL) || (End > 0x100000000ULL)) {
      mA54xRsvOutside++;
    }

    if (End > Highest) {
      Highest = End;
    }
  }

  mA54xRsvTopMiB = Highest >> 20;
}

STATIC
UINTN
AppendSigned (
  OUT CHAR8 *Buffer,
  IN UINTN Size,
  IN INT32 Value
  )
{
  UINTN Len;

  if (Value < 0) {
    Len = AppendText (Buffer, Size, "-");
    return Len + AppendNumber (Buffer + Len, Size - Len, (UINTN)(-Value));
  }

  return AppendNumber (Buffer, Size, (UINTN)Value);
}

/**
  The PSCI answer as three letters. ON is what a core that is already running
  returns; off is a core the monitor knows and has parked, which is just as
  good a registration answer; E<n> is the monitor's own error code.
**/
STATIC
UINTN
AppendCpuState (
  OUT CHAR8 *Buffer,
  IN UINTN Size,
  IN INT32 State
  )
{
  if (State == A54X_CPU_UNKNOWN) {
    return AppendText (Buffer, Size, "--");
  }

  if (State == 0) {
    return AppendText (Buffer, Size, "ON");
  }

  if (State == 1) {
    return AppendText (Buffer, Size, "off");
  }

  if (State == 2) {
    return AppendText (Buffer, Size, "pend");
  }

  return AppendSigned (Buffer, Size, State);
}

/**
  Paint the CPU table. It is painted twice: once from the device tree alone,
  before PSCI is called, and once after, so a fault in the probe is
  photographed as the inventory rather than as a blank panel.
**/
STATIC
VOID
A54xCpuPaint (
  VOID
  )
{
  CHAR8  Line[96];
  UINTN  Len;
  UINTN  Index;
  UINTN  Cluster;

  if (!mA54xCpuTableValid) {
    return;
  }

  PaintBand (0x00, 0x20, 0x40, A54X_CPU_PANEL_TOP, A54X_CPU_PANEL_HEIGHT);

  Len  = AppendText (Line, sizeof (Line), "CPU MHZ v13.69 DT ");
  Len += AppendNumber (Line + Len, sizeof (Line) - Len, mA54xCpuCount);
  Len += AppendText (Line + Len, sizeof (Line) - Len, " A55 ");
  Len += AppendNumber (Line + Len, sizeof (Line) - Len, mA54xCpuLittle);
  Len += AppendText (Line + Len, sizeof (Line) - Len, " A78 ");
  Len += AppendNumber (Line + Len, sizeof (Line) - Len, mA54xCpuBig);
  PaintString (24, A54X_CPU_PANEL_TOP, 2, Line);

  Len = AppendText (Line, sizeof (Line), "PSCI ");
  if (!mA54xPsciProbed) {
    Len += AppendText (Line + Len, sizeof (Line) - Len, "probe pending EL");
    Len += AppendNumber (Line + Len, sizeof (Line) - Len, mA54xCpuEl);
  } else if (mA54xPsciConduit == A54X_CONDUIT_NONE) {
    Len += AppendText (Line + Len, sizeof (Line) - Len, "none EL");
    Len += AppendNumber (Line + Len, sizeof (Line) - Len, mA54xCpuEl);
    Len += AppendText (Line + Len, sizeof (Line) - Len, " dt ");
    if (mA54xPsciDtMethod == A54X_CONDUIT_HVC) {
      Len += AppendText (Line + Len, sizeof (Line) - Len, "hvc");
    } else if (mA54xPsciDtMethod == A54X_CONDUIT_SMC) {
      Len += AppendText (Line + Len, sizeof (Line) - Len, "smc");
    } else {
      Len += AppendText (Line + Len, sizeof (Line) - Len, "no node");
    }
  } else {
    Len += AppendText (Line + Len, sizeof (Line) - Len,
                       (mA54xPsciConduit == A54X_CONDUIT_HVC) ? "hvc" : "smc");
    Len += AppendText (Line + Len, sizeof (Line) - Len, " v");
    Len += AppendNumber (Line + Len, sizeof (Line) - Len, mA54xPsciVersion >> 16);
    Len += AppendText (Line + Len, sizeof (Line) - Len, ".");
    Len += AppendNumber (Line + Len, sizeof (Line) - Len, mA54xPsciVersion & 0xFFFFU);
    Len += AppendText (Line + Len, sizeof (Line) - Len, " EL");
    Len += AppendNumber (Line + Len, sizeof (Line) - Len, mA54xCpuEl);
    Len += AppendText (Line + Len, sizeof (Line) - Len, " on");
    Len += AppendSigned (Line + Len, sizeof (Line) - Len, mA54xPsciCpuOn);
    Len += AppendText (Line + Len, sizeof (Line) - Len, " ");
    Len += AppendNumber (Line + Len, sizeof (Line) - Len, mA54xPsciAffinityOk);
    Len += AppendText (Line + Len, sizeof (Line) - Len, "/");
    Len += AppendNumber (Line + Len, sizeof (Line) - Len, mA54xCpuCount);
    Len += AppendText (Line + Len, sizeof (Line) - Len, " alt");
    Len += AppendNumber (Line + Len, sizeof (Line) - Len, mA54xPsciAffinityAltOk);
    Len += AppendText (Line + Len, sizeof (Line) - Len, "/");
    Len += AppendNumber (Line + Len, sizeof (Line) - Len, mA54xCpuCount);
  }

  PaintString (24, A54X_CPU_PANEL_TOP + 30, 2, Line);

  Len = AppendText (Line, sizeof (Line), "MIDR ");
  AppendHexFixed (Line + Len, 8, mA54xCpuBootMidr);
  Len += 8;
  Len += AppendText (Line + Len, sizeof (Line) - Len, " MPIDR ");
  AppendHexFixed (Line + Len, 8, mA54xCpuBootMpidr);
  Len += 8;
  Len += AppendText (Line + Len, sizeof (Line) - Len, " CNTFRQ ");
  Len += AppendNumber (Line + Len, sizeof (Line) - Len, mA54xCpuCntFrq);
  PaintString (24, A54X_CPU_PANEL_TOP + 60, 2, Line);

  Len = AppendText (Line, sizeof (Line), "DT ");
  if (mA54xClusterCount == 0) {
    Len += AppendText (Line + Len, sizeof (Line) - Len, "no /exynos-acme ladder");
  }

  for (Cluster = 0; Cluster < mA54xClusterCount; Cluster++) {
    if (Cluster != 0) {
      Len += AppendText (Line + Len, sizeof (Line) - Len, " | ");
    }

    Len += AppendText (Line + Len, sizeof (Line) - Len,
                       (mA54xClusters[Cluster].Big != 0) ? "A78 " : "A55 ");
    Len += AppendNumber (Line + Len, sizeof (Line) - Len,
                         mA54xClusters[Cluster].MinKhz / 1000);
    Len += AppendText (Line + Len, sizeof (Line) - Len, "-");
    Len += AppendNumber (Line + Len, sizeof (Line) - Len,
                         mA54xClusters[Cluster].MaxKhz / 1000);
    Len += AppendText (Line + Len, sizeof (Line) - Len, "MHz ");
    Len += AppendNumber (Line + Len, sizeof (Line) - Len,
                         mA54xClusters[Cluster].Levels);
    Len += AppendText (Line + Len, sizeof (Line) - Len, "lv");
  }

  if (mA54xPsciMethodPatched) {
    Len += AppendText (Line + Len, sizeof (Line) - Len, " FIX ");
    Len += AppendText (Line + Len, sizeof (Line) - Len,
                       (mA54xPsciConduit == A54X_CONDUIT_HVC) ? "hvc" : "smc");
  }

  PaintString (24, A54X_CPU_PANEL_TOP + 90, 2, Line);

  for (Index = 0; Index < mA54xCpuCount; Index++) {
    Len  = AppendText (Line, sizeof (Line), "CPU");
    Len += AppendNumber (Line + Len, sizeof (Line) - Len, Index);
    Len += AppendText (Line + Len, sizeof (Line) - Len, " ");
    AppendHexFixed (Line + Len, 8, mA54xCpus[Index].MpIdr);
    Len += 8;
    Len += AppendText (Line + Len, sizeof (Line) - Len, " ");
    Len += AppendText (Line + Len, sizeof (Line) - Len, mA54xCpus[Index].Name);
    Len += AppendText (Line + Len, sizeof (Line) - Len, " ");
    Len += AppendNumber (Line + Len, sizeof (Line) - Len,
                         mA54xCpus[Index].MinKhz / 1000);
    Len += AppendText (Line + Len, sizeof (Line) - Len, "-");
    Len += AppendNumber (Line + Len, sizeof (Line) - Len,
                         mA54xCpus[Index].MaxKhz / 1000);
    Len += AppendText (Line + Len, sizeof (Line) - Len, "MHz ");
    Len += AppendNumber (Line + Len, sizeof (Line) - Len, mA54xCpus[Index].Levels);
    Len += AppendText (Line + Len, sizeof (Line) - Len, "lv ");
    Len += AppendCpuState (Line + Len, sizeof (Line) - Len, mA54xCpus[Index].State);
    PaintString (24, A54X_CPU_PANEL_TOP + 126 + Index * 28, 2, Line);

    Print (L"linux: cpu%u mpidr=0x%x %a capacity=%u khz=%u-%u levels=%u psci=%d alt=%d\r\n",
           Index,
           mA54xCpus[Index].MpIdr,
           mA54xCpus[Index].Name,
           mA54xCpus[Index].Capacity,
           mA54xCpus[Index].MinKhz,
           mA54xCpus[Index].MaxKhz,
           mA54xCpus[Index].Levels,
           mA54xCpus[Index].State,
           mA54xCpus[Index].StateAlt);
  }
}

STATIC
EFI_STATUS
A54xLinuxStart (
  VOID
  )
{
  EFI_STATUS                  Status;
  EFI_STATUS                  SubStatus;
  EFI_HANDLE                  KernelHandle;
  EFI_LOADED_IMAGE_PROTOCOL  *LoadedImage;
  VOID                        *Kernel;
  VOID                        *Scratch;
  UINT32                      KernelSize;
  UINT32                      ScratchSize;
  UINT32                      ImageSize;
  UINTN                       Pages;
  UINT32                      PeOffset;
  UINT32                      OptionalWithoutDirs;
  EFI_IMAGE_NT_HEADERS64     *PeHeaders;
  UINT64                      KernelEntry;
  UINT64                      FdtSize;
  UINT64                      InitrdStart;
  UINT64                      InitrdEnd;
  UINT32                      InitrdSize;
  UINT64                      InitrdSrc;
  EFI_PHYSICAL_ADDRESS        InitrdSlot;
  UINT32                      InitrdStatus;
  UINT32                      InitrdCrcStamp;
  UINT32                      InitrdTag;
  UINT32                      InitrdCrc;
  UINT32                      Crc;
  UINTN                       Attempt;
  EFI_STATUS                  FdtStatus;
  UINT64                      LiveFdtAddress;
  UINT64                      LiveFdtSize;
  UINT64                      LiveInitrdStart;
  UINT64                      LiveInitrdEnd;
  BOOLEAN                     LiveInitrdRangeValid;
  EFI_TPL                     CurrentTpl;
  UINTN                       CurrentEL;
  UINT32                      EspMode;
  UINT64                      Found;
  UINT64                      FdWord;
  UINTN                       TableIndex;
  BOOLEAN                     InitrdRangeValid;
  BOOLEAN                     PackageInitrdOverlapsConventional;
  BOOLEAN                     LiveInitrdOverlapsConventional;
  BOOLEAN                     KernelHandleLoaded;
  BOOLEAN                     FdtTableInstalled;
  EFI_EVENT                   ExitBootServicesFailedEvent;
  VOID                       *PreviousFdtTable;
  BOOLEAN                     PreviousFdtTablePresent;
  // v13.60: the map publishes the phone's second bank, so the cap goes.
  // Every build from v13.45 to v13.59 stopped at __va(0x9FEC00298): the top
  // of DRAM free memory - 39.98 GiB, the base of el2_earlymem - read through
  // a linear map that ends at 4 GiB, so the read is a level 1 translation
  // fault with pgd=0. v13.47 answered it with mem=39G, which removes the top
  // GiB from memblock and from the linear map together: the invariant held on
  // paper ("nothing can be allocated there and nothing can be unmapped
  // there"), and the fault kept happening anyway, at the same address, which
  // says the page did not come from the region the cap deletes. Guessing at
  // the cap has cost fifteen builds. The bank itself is the thing that was
  // wrong: it is real memory that this map never published, and a kernel
  // whose allocator has pages there must be able to reach them through the
  // direct map. This build publishes all 6 GiB as Conventional write-back
  // memory (PlatformMemoryMapLib), so map_mem() maps the whole bank and every
  // page the kernel can be handed has an alias. mem= is no longer a lever for
  // this: it only truncates a mapping that is now correct, and any value
  // below 40 GiB cuts into the bank.
  //
  // v13.57: the memblock dump has done its job and leaves the command line.
  // v13.56's boot is on the panel past efi_init(): the recording shows
  // paging_init() walking the linear map, early_pgtable_alloc() calling
  // memblock_phys_alloc_range(4096, 4096, 0, MEMBLOCK_ALLOC_NOLEAKTRACE)
  // page after page - the "max_addr=0x1" on the screen is NOLEAKTRACE - and
  // memblock_dbg announcing each one in three lines. Nothing loops: the
  // memsize counter advances exactly +4096 per page and the page addresses
  // walk down from the top of DRAM (0xFFC4xxxx). The screen scrolls only as
  // fast as one line is drained, but a boot that reserve_regions() used to
  // kill at 0x97EC00298 is now minutes old and still in setup_arch: every
  // page of the map costs three panel lines, so the one fact this build must
  // measure - what happens after paging_init - cannot appear. The map the
  // dump was added to audit (v13.52) is proven by where this boot stands, so
  // memblock=debug goes. Every other token stays, including the sec_debug
  // window that still has to outlive the boot.
  // EFI_LOADED_IMAGE_PROTOCOL.LoadOptions is a UTF-16 string. The arm64
  // EFI stub reads it as u16 and converts it to the Linux command line; a
  // CHAR8 buffer is interpreted as pairs of bytes and produces garbage.
  CHAR16                      CmdLine[640] =
    //
    // v13.64: panic=10, not panic=0. panic=0 halts for ever, so the PREV BOOT
    // LOG panel - the only screen that carries the firmware's verdict and the
    // kernel's answer at once - was never in a photo: it is painted before the
    // kernel starts and nobody photographs the first twenty seconds. Ten
    // seconds after the panic the kernel asks PSCI for SYSTEM_RESET, the phone
    // boots again, and the panel comes back without anyone timing anything. A
    // boot that halts instead still leaves the panic on screen exactly as it
    // did in v13.63, so nothing is lost if the reset is refused.
    //
    L"console=ram loglevel=7 ignore_loglevel panic=10 nokaslr "
 L"arm64.nomte arm64.nopauth kasan=off swiotlb=noforce "
    L"clocksource=arch_sys_counter consoleblank=0 exynos-drm.no_display=1 earlycon=efifb keep_bootcon "
    // v13.62: keep the kernel out of EFI runtime services. The runtime code
    // the firmware publishes carries EFI_MEMORY_XP (every Conventional row is
    // WRITE_BACK_XN), so efi_mm maps virt_addr 0x200f3e10 PXN and the first
    // call aborts as an IABT permission fault. noruntime never installs the
    // wrappers, so efi_queue_work() refuses instead of queueing on efi_rts_wq.
    L"efi=noruntime "
    // Without these S-Boot's own log-buffer hint never reaches the kernel, so
    // the next boot would have nothing of ours to read back.
    L"sec_debug_next=0x200000@0x91200000 sec_debug.level=0 sec_debug.bin=C "
    //
    // v13.66: two diagnostic tokens.
    //
    // brd.rd_nr=1 removes fifteen of the sixteen ram devices and with them
    // thirty of the forty lines the partition dump prints at 6.4 s - the dump
    // that pushed "Initramfs unpacking failed: <reason>" out of the twenty-four
    // rows the ram console keeps. That reason string is the one fact that names
    // which way the archive was wrong, and this costs nothing: ram0 survives
    // and initrd_load() only ever names Root_RAM0.
    //
    // root= is the late channel. mount_block_root() echoes root_device_name
    // verbatim on the last line before the panic, so the six characters after
    // "A54X" are overwritten with <INITRD STAT><INITRD GATE> just before
    // StartImage and the firmware's own verdict survives into a photograph of
    // the kernel's last screen. name_to_dev_t() recognises none of it, which is
    // the point: it returns 0, and the message is printed either way.
    //
    // v13.67: two checksum words follow, so the same screen also carries the
    // number the firmware computed over the source it read and the number it
    // computed over the copy it published. saved_root_name is 64 bytes, the
    // token is 34, and the dashes are literal here because PatchRootMark only
    // rewrites the hex digits.
    //
    //
    // Split so the source never contains a '?' pair followed by '-': that is
    // a trigraph, and -Werror=trigraphs refuses it before the literal is even
    // formed. Only the six-digit verdict group is followed by a quote, so the
    // token needs three literals; they concatenate at compile time.
    //
    L"brd.rd_nr=1 root=A54X??????" L"-????????" L"-???????? "
    //
    // v13.69: DEFEX reads exactly one switch, and it is not a flag this
    // firmware can set any other way. security/samsung/defex_lsm/core/
    // defex_lsm.c registers __setup("androidboot.verifiedbootstate=",
    // verifiedboot_state_setup), and that function is the only writer of
    // boot_state_unlocked. defex_rules_proc.c then panics
    // "[DEFEX] Signature mismatch." from defex_load_rules(), which
    // kernel_init_freeable() calls as its last statement, unless that flag is
    // set - the v13.67 photo is that panic, on PID 1, after /init was found.
    // The stock S-Boot command line carries the token; this template carried
    // no androidboot.* at all, so DEFEX stayed armed. The value has to be
    // exactly "orange": the handler strncmp()s sizeof("orange") bytes.
    // warranty_bit is not consulted by that gate, but it makes the boot say
    // "Warranty bit setup" the way stock does, and both handler messages are
    // the proof that this line reached unknown_bootoption().
    //
    L"androidboot.verifiedbootstate=orange androidboot.warranty_bit=1 "
  //

// v13.54: carry the EFI memory map's shape in the command line. v13.52 asks
// memblock for its dump, but that dump scrolls off the one screenful a fault
// leaves behind. The kernel echoes the command line a few lines above the
// fault, so "a54xmap=n<descriptors>/b<MiB below 4 GiB>/a<MiB above 4 GiB>"
// is the fact that survives any crash: whether firmware itself offers the
// high memory the kernel's allocator walked into.
//
// v13.52: measure the memory the kernel actually sees. The v13.51 tree lists
// only the four banks below 4 GiB, yet the panel still faults at
// 0xFFFFFF897EC00298 in unmap_pages_pte_range, while the memory accounting
// moved (free 1739360K -> 42860K). So the story above is still a guess.
// memblock=debug dumps memory[] and reserved[] during setup_arch, before the
// crash: its last dump is what the panel shows, and it says whether this tree
// is the one being read and which region the table page came from.
//
// v13.51: the tree stops offering memory the kernel cannot keep. v13.50's
// screen is the measurement: the kernel ran with 1.92 GiB - Total pages
// 516096, Memory: 1739360K/2019208K - while the packaged tree still listed
// three /memory nodes at 34, 36 and 38 GiB. Between that tree scan and
// efi_init() those nodes put memblock's top at 0xA0000000, and the page
// tables built in that window came from the top: 0x9FEC00000 is the base of
// the el2_earlymem reservation, which is exactly where a top-down allocation
// stops once that region is reserved. The map the kernel finally keeps ends
// at 4 GiB, so a table page there has no linear alias and init_irq_stacks()
// faults on it. This tree carries only the four banks below 4 GiB, so every
// page the kernel can allocate is inside the map it ends up using. efi=debug
// is gone again - it prints earlier than the window and scrolled away.

// v13.50: show the map before changing it. The v13.49 stop is a page-table
// page above the 39G cap read through a linear map that stops at the cap, and
// the fix depends on where that page came from - Conventional memory the cap
// removed, or EFI boot services freed after the fact. efi=debug prints every
// descriptor the kernel was handed, in order, before init_IRQ runs.
// v13.49: let the fault be read. v13.48 kept the kernel off the display and
// the result was a readable console in a loop: panic -> _printk -> uprintk ->
// machine_restart, over and over, because this kernel turns an Oops into a
// panic and reboots on it. With panic=0 and no oops=panic the kernel halts at
// the first fault with its backtrace intact, and ignore_loglevel keeps the
// early lines that say how much memory survived mem=39G.
// v13.48: the panel stays ours. v13.47 changed the screen from a readable
// Oops to glitched white lines, and the only new actor in that window is the
// kernel display stack: lcdtype plus mcd-panel.* ask s3cfb to program DECON
// from a panel-id number, and no_display=0 tells exynos-drm it may too. Both
// are off. earlycon=efifb is untouched, so the console keeps drawing into the
// same memory the DECON is already scanning and our text survives to the end.
 // v13.54: mem=39G. The cap is not there to make the kernel smaller; it is
 // there to remove the one GiB the v13.45 Oops faulted in. That was
 // init_irq_stacks() -> __unmap_node_range() -> unmap_pages_pte_range() on
 // x0 = ffffff897ec00298, which is __va(0x9FEC00000) + 8 * 83: a page-table
 // page at the base of the DTB's el2_earlymem reservation, the last 20 MiB of
 // DRAM bank 2, with the PGD entry above it reading zero. A page there can
 // only reach the allocator if memblock.memory covers it, and a covered range
 // is mapped by map_mem(), so the mapping the fault names cannot be missing -
 // unless the top GiB is exactly what this kernel and the tree disagree about.
 // memblock_enforce_memory_limit() deletes [0x9C0000000, 0xA00000000) from
 // memblock.memory and from the linear map at once: nothing can be allocated
 // there and nothing can be unmapped there. Every byte memblock can still
 // hand out has a linear alias, which is the invariant init_irq_stacks()
 // relies on when it walks init_mm.pgd for the first vmalloc of the boot.
 //
 // v13.43: this kernel has no VT and no DRM driver, so the panel can only
 // carry the firmware frame buffer. earlycon=efifb writes the kernel log into
 // that buffer as pixels from the first setup_arch printk on, and keep_bootcon
 // leaves the console registered after console_init and after the console
 // handover that would otherwise unplug it. A photo of a boot that stops
 // becomes the kernel's own last words instead of a blank yellow field.
 //
 L"earlycon=efifb keep_bootcon";

  KernelHandle                = NULL;
  Kernel                      = NULL;
  Scratch                     = NULL;
  KernelSize                  = 0;
  ScratchSize                 = 0;
  ImageSize                   = 0;
  KernelEntry                 = 0;
  InitrdStart                 = 0;
  InitrdEnd                   = 0;
  LiveFdtAddress              = 0;
  LiveFdtSize                 = 0;
  LiveInitrdStart             = 0;
  LiveInitrdEnd               = 0;
  InitrdRangeValid            = FALSE;
  LiveInitrdRangeValid        = FALSE;
  PackageInitrdOverlapsConventional = FALSE;
  LiveInitrdOverlapsConventional = FALSE;
  KernelHandleLoaded          = FALSE;
  FdtTableInstalled           = FALSE;
  ExitBootServicesFailedEvent = NULL;
  PreviousFdtTable = NULL;
  PreviousFdtTablePresent = FALSE;
  mExitBootServicesFailureObserved = 0;
  mMappedCount                     = 0;
  mMapDescriptorSize               = sizeof (EFI_MEMORY_DESCRIPTOR);

  //
  // v13.33: claim the panel before the first Print, and then never print again.
  // Grey with no squares means one thing only - this driver was dispatched and
  // Start() ran - which is the answer "glitched white bars" could not give: a
  // driver that never ran leaves BDS's logo on the panel, and a driver that
  // returned early left that logo up too, because PlatformBm draws it after
  // this call.
  //
  SilencePanel ();
  PaintStage (0x40, 0x40, 0x40, 0);

  CurrentTpl = EfiGetCurrentTpl ();
  CurrentEL  = ArmReadCurrentEL ();
  Print (L"linux: launch context TPL=%u CurrentEL=0x%lx\r\n",
         (UINTN)CurrentTpl, (UINT64)CurrentEL);
  if (CurrentTpl != TPL_APPLICATION) {
    Print (L"linux: refusing handoff outside TPL_APPLICATION\r\n");
    //
    // v13.34: hold the grey stage long enough for a photo. Returning at once
    // hands the panel back to BDS, which paints its own logo over the only
    // evidence that this module ran outside the TPL it expects - the failure
    // then looks the same as a module that never ran.
    //
    HoldFor (30);
    RestorePanel ();
    return EFI_UNSUPPORTED;
  }

  // v13.24 (branch linux-payload): the handoff. v13.19 and v13.20 cleared the
  // payload and this module as suspects, v13.21 cleared the minimal carve, so
  // the boot is finally allowed to run past the point the panel could never
  // describe:
  //
  //   0x81000000  kernel Image, Tiano-compressed  (0x0EAE508 B, Reserved row)
  //   0x82200000  sboot device tree               (0x0006C13C B, Reserved row)
  //   heap B      decompressed Image (38316544 B) and LoadImage's own
  //               40894464-byte copy of it
  //
  // The A54XESP! mode word decides. LNX1 = this routine owns the panel from
  // here on; anything else and the shell keeps it, exactly as in every build
  // up to v13.21.
  //
  // v13.33 stage ladder, because the photo is the only telemetry there is.
  // Every stage is a full-panel colour plus that number of white squares in
  // the top left (two rows of six), and no text at all: at 1080x2340 the
  // console holds about 135x123 characters, so a stage that printed filled the
  // panel with white text no photo resolves - the v13.32 panel came back as
  // "glitched white bars", and BDS's own logo looks the same when this driver
  // returns and lets PlatformBm paint it. So nothing is printed here, and a
  // failed handoff freezes on its stage instead of returning to BDS.
  //
  //   0  grey      Start() ran: the module is dispatched
  //   1  magenta   no firmware volume in mapped DRAM
  //   2  orange    shell mode: the mode word is not LNX1
  //   3  black     FD resolved, nothing copied or unpacked yet
  //   4  blue+bars the panel is ours, the copies and the unpack follow
  //   5  purple    FDT parsed, memory-map/initrd audit passed
  //   6  cyan      UefiDecompressGetInfo: output and scratch sizes known
  //   7  pink      unpack buffer and scratch allocated
  //   8  green+hex unpacked kernel is an arm64 Image, hex readout held 6 s
  //   9  navy      FDT configuration table installed, LoadImage next
  //  10  dark red  LoadImage refused the unpacked image
  //  11  yellow    LoadImage succeeded, StartImage next
  //  12  red       StartImage RETURNED: the kernel did not take the machine
  //
  // Anything that is not on this ladder is not this driver: from yellow on the
  // panel belongs to the kernel. A red block in the middle of a stage means the
  // fill did not land where the panel scans.
  // v13.12: the mode word decides who owns the panel. Reading it is a plain
  // load from the image's own zero padding - no storage, no protocol, and
  // nothing to undo if the header is missing.
  //
  // v13.32: locate this boot's FD, and never by a window. BootShim.S
  // (SHAPE_MODE) stores the address of the FV header it verified at
  // 0x80000008, so re-reading that page either confirms the word - and it is
  // then the base of this boot, whatever S-Boot chose - or the word is stale.
  //
  // v13.28 and v13.29 both ended on magenta because the fallback was a fixed
  // window: 0x80000000..0x82300000 in the scan, and a 0x90000000 ceiling on
  // the shim word. Both are guesses about where S-Boot puts a 35 MiB image,
  // and both are wrong for an image placed above them. The fallback is now the
  // UEFI memory map: every page the firmware already owns, checked for this
  // image's FV header (signature + FvLength), so there is no address to guess.
  //
  //
  // v13.32: one map snapshot, taken before anything is copied. Both the search
  // below and every address it accepts are checked against this snapshot, so
  // no candidate word from bootloader memory can turn into a read of a hole.
  //
  CaptureMemoryMapSnapshot ();

  FdWord = *(volatile UINT64 *)(UINTN)SHIM_FD_WORD;
  Found  = 0;
  if (IsA54xFirmwareVolume (FdWord)) {
    Found = FdWord;
    Print (L"A54xLinuxDxe v13.69: shim word 0x%lx verifies signature+length\r\n",
           (UINTN)Found);
  } else {
    //
    // The word is either stale (the shim's store was overwritten after it
    // ran) or the shim path that writes it did not run at all. v13.29 gave up
    // here on anything at or above 0x90000000, a bound that has nothing to do
    // with where S-Boot actually places a 35 MiB image; the map walk below has
    // no such bound and reads only pages the firmware already owns.
    //
    Print (
           L"A54xLinuxDxe v13.69: shim word 0x%lx rejected - walking the memory map\r\n",
           (UINTN)FdWord
           );
    Found = FindFirmwareVolume ();
    if (Found == 0) {
      //
      // No FV header anywhere this firmware may read. Unpacking from a
      // compiled base would read whatever happens to live there and end in a
      // silent "no MZ" return, which looks the same as a build that never
      // ran. Stop, and say so in the only channel that reaches the panel.
      //
      Print (L"A54xLinuxDxe v13.69: MAGENTA - no firmware volume in mapped DRAM\r\n");
      PaintStage (0xFF, 0x00, 0xFF, 1);
      HoldFor (15);
      Freeze ();
      return EFI_NOT_FOUND;
    }
  }

  mFdBase     = Found;
  mEspBase    = mFdBase + (UINT64)FD_TO_ESP;
  mKernelBase = mFdBase + (UINT64)FD_TO_KERNEL;
  mDtbBase    = mFdBase + (UINT64)FD_TO_DTB;
  JournalBegin (mFdBase);
  Print (
         L"A54xLinuxDxe v13.69: fd 0x%lx esp 0x%lx\r\n",
         (UINTN)mFdBase,
         (UINTN)mEspBase
         );

  //
  // v13.32: the mode word says something only if the header is where the FD
  // says it should be. When the 512-byte header is gone, the payload bytes it
  // describes are suspect too - but BootShim has just verified the FV, so this
  // is a linux image being handed a choice it cannot make: take the linux path
  // and say so, rather than reading a mode word out of garbage.
  //
  if (CompareMem ((VOID *)(UINTN)mEspBase, "A54XESP!", 8) == 0) {
    EspMode = *(volatile UINT32 *)(UINTN)(mEspBase + ESP_MODE_OFFSET);
  } else {
    Print (
           L"A54xLinuxDxe v13.69: no A54XESP! at 0x%lx - assuming linux\r\n",
           (UINTN)mEspBase
           );
    EspMode = ESP_MODE_LINUX;
  }

  if (EspMode != ESP_MODE_LINUX) {
    Print (
           L"A54xLinuxDxe v13.69: shell mode (mode word 0x%x) - panel left to BDS\r\n",
           (UINTN)EspMode
           );

    // v13.24 insurance: the mode-word gate has never been exercised on this
    // device, so leave a mark on this path too. Ten seconds of dark orange and
    // the word that was read means the module IS dispatched and the word is not
    // LNX1; a boot that goes straight from the logo to the shell means the
    // module never ran at all. Without this the two failures look identical.
    PaintStage (0xC0, 0x50, 0x00, 2);

    // v13.27: the base check above has already passed on this path, so the
    // only thing this branch can mean now is "the header is where it belongs
    // and its mode word is not LNX1" - a shell-mode image. The seven lines
    // are still worth a photo: they are the proof that scan, shim word and
    // header agree.
    PaintReadout (Found);
    Print (L"A54xLinuxDxe v13.69: readout - scan found 0x%lx", (UINTN)Found);
    if (gST->ConOut != NULL) {
      gST->ConOut->SetCursorPosition (gST->ConOut, 0, 0);
    }

    Print (
           L"A54xLinuxDxe v13.69: ORANGE - shell mode, word 0x%x\r\n",
           (UINTN)EspMode
           );
    PaintSquares (2);
    HoldFor (30);
    RestorePanel ();
    return EFI_SUCCESS;
  }

  //
  // v13.39: the ram-console screen moved to the last step before StartImage
  // (above PaintStage(..., 11)), where a photo taken seconds after boot can
  // actually reach it. The read and the paint are unchanged - see DumpSecLog.
  //
  Print (L"A54xLinuxDxe v13.69: linux mode - staged test, then StartImage\r\n");

  //
  // v13.33: black is stage 3 - the FD is resolved and nothing has been copied
  // or unpacked yet. v13.32 printed the fill status, the GOP mode and a pixel
  // readback here, and the photo came back as "glitched white bars": a stage
  // that prints is a stage whose result cannot be read. PaintStage still
  // verifies the fill - it samples the frame it just filled and puts a red
  // block in the middle when the fill did not land - and draws nothing else.
  //
  Status = PaintStage (0x00, 0x00, 0x00, 3);
  HoldFor (4);

  // v13.33: blue is stage 4 - the panel is ours and the copies are next. The
  // five bars at the bottom stay: they test the pixel format and the scanline
  // stride, which a solid fill cannot show.
  Status = PaintStage (0x10, 0x10, 0x90, 4);
  PaintBars ();

  //
  // v13.32: the copies run with the blue field up, not before it. Under
  // v13.29-v13.32 a fault in here was indistinguishable from a driver that
  // never started, because the first paint happened after the copy loop. The
  // panel now carries the last stage that was reached by construction: black
  // means the bytes were read, blue means the relocation below is what the
  // machine was doing when it stopped.
  //
  // Why the copy exists: the allocator owns every byte outside the one
  // Reserved row, so the packed kernel and the DTB are copied INTO it instead
  // of refusing a base that moved. Kernel [0x81000000,0x82157968), DTB
  // [0x82200000,0x8226C13C): both inside the row's 0x1600000 and 0xA8698
  // apart, which the two STATIC_ASSERTs at the top of the file now enforce.
  // From here on the unpack source and the FDT the kernel receives are memory
  // no driver can be handed.
  //
  Print (
         L"A54xLinuxDxe v13.69: relocate 0x%lx -> 0x%lx, 0x%lx -> 0x%lx\r\n",
         (UINT64)(UINTN)mKernelBase,
         (UINT64)PAYLOAD_WINDOW_BASE,
         (UINT64)(UINTN)mDtbBase,
         (UINT64)PAYLOAD_WINDOW_DTB
         );
  CopyOverlapSafe (
    (VOID *)(UINTN)PAYLOAD_WINDOW_BASE,
    (VOID *)(UINTN)mKernelBase,
    (UINTN)KERNEL_PACKED_SIZE
    );
  CopyOverlapSafe (
    (VOID *)(UINTN)PAYLOAD_WINDOW_DTB,
    (VOID *)(UINTN)mDtbBase,
    (UINTN)DTB_SIZE
    );
  mKernelBase = PAYLOAD_WINDOW_BASE;
  mDtbBase    = PAYLOAD_WINDOW_DTB;
  Print (L"A54xLinuxDxe v13.69: relocation complete\r\n");

  //
  // v13.35: teal is stage 4b - both copies returned and the tree parse is
  // next. v13.34's frame stopped here on plain blue, and a solid field cannot
  // say whether a copy never came back or the parse below returned an error
  // that jumped to Cleanup: this colour separates the two and keeps the stage
  // number as the same four squares.
  //
  PaintStage (0x00, 0x80, 0x80, 4);

  // v13.27: the FDT magic is big-endian in the blob (D0 0D FE ED), so a
  // native 32-bit load yields 0xEDFE0DD0 and this compare never matched -
  // the linux branch returned here on every build that reached it.
  Status = ReadFdtInitrdRange (
             (CONST VOID *)(UINTN)mDtbBase,
             mDtbBase,
             (UINT64)DTB_SIZE,
             &FdtSize,
             &InitrdStart,
             &InitrdEnd,
             &InitrdRangeValid
             );
  if (EFI_ERROR (Status)) {
    Print (L"linux: packaged FDT rejected at 0x%lx size-limit=0x%x status=%r\r\n",
           mDtbBase, (UINTN)DTB_SIZE, Status);
    goto Cleanup;
  }

  Print (L"linux: packaged FDT address=0x%lx size=0x%lx status=%r\r\n",
         mDtbBase, FdtSize, Status);
  if (InitrdRangeValid) {
    Print (L"linux: packaged initrd [0x%lx,0x%lx) size=0x%lx\r\n",
           InitrdStart, InitrdEnd, InitrdEnd - InitrdStart);
  } else {
    Print (L"linux: packaged FDT has no /chosen initrd range\r\n");
  }

  // Also inspect the original x0 FDT address saved by BootShim/PrePi.
  // This is diagnostic only: the packaged recovery FDT remains the handoff
  // table until the live tree and its lifetime are established on hardware.
  LiveFdtAddress = *(volatile UINT64 *)(UINTN)FixedPcdGet64 (PcdDeviceTreeStore);
  if ((LiveFdtAddress >= DRAM_BASE) && (LiveFdtAddress < DRAM_END)) {
    FdtStatus = ReadFdtInitrdRange (
                  (CONST VOID *)(UINTN)LiveFdtAddress,
                  LiveFdtAddress,
                  DRAM_END - LiveFdtAddress,
                  &LiveFdtSize,
                  &LiveInitrdStart,
                  &LiveInitrdEnd,
                  &LiveInitrdRangeValid
                  );
    Print (L"linux: saved live-x0 FDT candidate=0x%lx size=0x%lx status=%r\r\n",
           LiveFdtAddress, LiveFdtSize, FdtStatus);
    if (!EFI_ERROR (FdtStatus) && LiveInitrdRangeValid) {
      Print (L"linux: live-x0 initrd candidate [0x%lx,0x%lx) size=0x%lx\r\n",
             LiveInitrdStart, LiveInitrdEnd, LiveInitrdEnd - LiveInitrdStart);
    } else if (!EFI_ERROR (FdtStatus)) {
      Print (L"linux: live-x0 FDT candidate has no /chosen initrd range\r\n");
    }
  } else {
    Print (L"linux: saved x0 FDT pointer 0x%lx outside DRAM; not dereferenced\r\n",
           LiveFdtAddress);
  }

  Status = CaptureAndReportMemoryMap (
             InitrdRangeValid,
             InitrdStart,
             InitrdEnd,
             LiveInitrdRangeValid,
             LiveInitrdStart,
             LiveInitrdEnd,
             &PackageInitrdOverlapsConventional,
             &LiveInitrdOverlapsConventional
             );
  Print (L"linux: memory-map/initrd audit %r package-overlap=%u live-overlap=%u\r\n",
         Status, (UINTN)PackageInitrdOverlapsConventional,
         (UINTN)LiveInitrdOverlapsConventional);
  if (EFI_ERROR (Status)) {
    goto Cleanup;
  }

  //
  // v13.40: the image carries its initramfs inside its own PE tail at
  // INITRD_RVA, with a 4-byte little-endian length stamp one page below the
  // first byte of the slot (written by tools/linux-init/mkrootfs.py), so the
  // length travels with the payload instead of being a build-time constant
  // that can go stale. 2 MiB, because v13.40 packs a BusyBox userland, not the
  // 2 KiB reporter of v13.39. v13.63 keeps all of that and moves only the
  // address the kernel is told about: the copy below is what ends up in
  // /chosen, and it sits above the DTB destination and inside the Reserved
  // payload row.
  //
  // v13.63: hand the kernel a copy at a fixed address instead of a range
  // derived from mFdBase. The source cannot move - it is inside the PE tail,
  // so it sits wherever S-Boot loaded the image - but nothing the kernel is
  // told now depends on that. v13.62's four tests were all comparisons against
  // mFdBase, and the else-branch below is silent by construction: it clears
  // /chosen and starts the kernel anyway, which then reports nothing but
  // "Cannot open root device (null)". That is the shape of the v13.62 screen,
  // so this build removes the dependence and, if a test still fails, says
  // which one: the flags are painted on the PREV BOOT LOG screen and the boot
  // holds eight white squares for fifteen seconds before carrying on.
  //
  // The length stamp one page below the slot (tools/linux-init/mkrootfs.py)
  // is still read first, and the stamp page itself is still cleared afterwards
  // - the kernel reads its initrd from /chosen, never from the stamp.
  //
  InitrdSize     = *(UINT32 *)(UINTN)(mFdBase + (UINT64)FD_TO_INITRD_LEN);
  InitrdCrcStamp = *(UINT32 *)(UINTN)(mFdBase + (UINT64)FD_TO_INITRD_LEN + 4);
  InitrdTag      = *(UINT32 *)(UINTN)(mFdBase + (UINT64)FD_TO_INITRD_LEN + 8);
  InitrdSrc      = mFdBase + (UINT64)FD_TO_INITRD;
  InitrdStart    = 0;
  InitrdEnd      = 0;
  InitrdStatus   = 0;
  InitrdCrc      = 0;
  InitrdSlot     = 0;
  mInitrdSrc     = InitrdSrc;
  mInitrdStart   = 0;
  mInitrdEnd     = 0;
  mInitrdSize    = (UINT64)InitrdSize;
  mInitrdStatus  = 0;
  mInitrdCrc     = (UINT64)InitrdCrcStamp;
  mInitrdSrcCrc  = 0;
  mInitrdCopyCrc = 0;
  mInitrdGate    = 0;
  if (InitrdSize <= 0x100) {
    InitrdStatus |= 0x01;            // no length stamp in the payload tail
  }

  if (InitrdSize > (UINT32)INITRD_SLOT_SIZE) {
    InitrdStatus |= 0x02;            // larger than the slot the image carries
  }

  //
  // v13.65: the slot carries a plain newc archive, so the magic is the
  // archive's own - "070701" - and no decompressor stands between the kernel
  // and the bytes. v13.64 shipped gzip and the kernel refused the stream with
  // the header intact at both of its readers, which cannot tell a bad stream
  // from a good stream that was copied badly. A plain archive removes the
  // first possibility and the checksum below names the second.
  //
  if ((*(UINT32 *)(UINTN)InitrdSrc != 0x37303730U) ||
      (*(UINT16 *)(UINTN)(InitrdSrc + 4) != 0x3130U))
  {
    InitrdStatus |= 0x04;            // no newc magic where the slot starts
  }

  if (InitrdTag != INITRD_STAMP_TAG) {
    InitrdStatus |= 0x80;            // the stamp is not this build's format
  }

  //
  // v13.64 tested the copy against FD + FD_TO_JOURNAL, a bound derived from
  // mFdBase - the one address in this block that S-Boot chooses. v13.67 has no
  // bound to test here any more: the destination is whatever the allocator
  // hands out, and 0x08 now means that the firmware had no slot to give (see
  // the allocation below) rather than that a constant was too close.
  //

  //
  // v13.65: checksum the source against the build's own word.
  // CalculateCrc32 is the boot services CRC-32 - the same reflected 0x04C11DB7
  // arithmetic zlib calls crc32() - so the build computes the word the
  // firmware will and the two cannot drift apart in a table of their own.
  //
  // v13.67: this word is recorded, not obeyed. v13.66 made it the condition
  // for copying at all, so one unexplained mismatch removed the initramfs from
  // the boot - the one outcome that cannot succeed and cannot say why. The
  // bytes are copied and published whatever it says; 0x10 only reports that
  // the source was not the build's, and the token carries the value so the
  // kernel's own panic screen names it.
  //
  if (InitrdStatus == 0) {
    Status = gBS->CalculateCrc32 (
                    (VOID *)(UINTN)InitrdSrc,
                    (UINTN)InitrdSize,
                    &InitrdCrc
                    );
    mInitrdSrcCrc = (UINT64)InitrdCrc;
    if (EFI_ERROR (Status) || (InitrdCrc != InitrdCrcStamp)) {
      InitrdStatus |= 0x10;          // the payload is not what the build wrote
    }
  }

  //
  // v13.67: the destination is allocated, not named, and it is LoaderData.
  //
  // Two things were wrong with the constant. The row it named is S-Boot's own
  // ramdisk (0x85100000-0x87E7BFFF) and the same row is a /memreserve/ entry
  // in the tree this image carries, so memblock already owns it before
  // reserve_initrd_mem() runs - and that function disables any initrd whose
  // range memblock calls reserved, prints one line at 5 s and leaves the boot
  // with no root. And EfiReservedMemoryType is the one type that guarantees the
  // kernel will never treat the pages as memory: arm64's efi_init() only
  // reserves ACPI-reclaim under that map, but a Reserved descriptor is not
  // added to memblock at all, so the range fails the is-region-memory test
  // first. EfiLoaderData is ordinary System RAM to the kernel, which is what an
  // initrd has to be.
  //
  // AllocateMaxAddress keeps the copy high: above the 22 MiB payload row, above
  // the 38.3 MiB decompression destination and above every fixed row this
  // board documents, but still below DRAM_END and inside the 32-bit range the
  // /chosen cells can carry. The allocation also pins the pages, so the
  // decompression buffer, LoadImage's 41 MiB image and the EFI stub's
  // relocation buffer cannot be placed across them.
  //
  if ((InitrdStatus & 0xCFU) == 0) {
    InitrdSlot = (EFI_PHYSICAL_ADDRESS)INITRD_SLOT_CEILING;
    Status     = gBS->AllocatePages (
                             AllocateMaxAddress,
                             EfiLoaderData,
                             EFI_SIZE_TO_PAGES ((UINTN)INITRD_SLOT_SIZE),
                             &InitrdSlot
                             );
    if (EFI_ERROR (Status)) {
      InitrdSlot = 0;
      Status     = gBS->AllocatePages (
                               AllocateAnyPages,
                               EfiLoaderData,
                               EFI_SIZE_TO_PAGES ((UINTN)INITRD_SLOT_SIZE),
                               &InitrdSlot
                               );
    }

    if (EFI_ERROR (Status) ||
        (InitrdSlot == 0) ||
        (InitrdSlot < PAYLOAD_WINDOW_END) ||
        ((InitrdSlot + (UINT64)INITRD_SLOT_SIZE) > (UINT64)DRAM_END))
    {
      mInitrdGate |= 0x08;           // no slot the firmware could give
      InitrdSlot   = 0;
    }

    Print (
           L"linux: initrd slot 0x%lx allocated %r\r\n",
           (UINTN)InitrdSlot,
           Status
           );
  }

  //
  // The copy, and then the same checksum on the copy. A destination that is
  // wrong in a way nobody predicted looks exactly like a source that was never
  // valid, and 0x40 is the bit that tells the two apart. The gate before
  // StartImage checks the copy once more, after every allocation this boot is
  // going to make has been made.
  //
  if ((InitrdStatus & 0x87U) == 0) {
    if (InitrdSlot != 0) {
      CopyOverlapSafe (
        (VOID *)(UINTN)InitrdSlot,
        (VOID *)(UINTN)InitrdSrc,
        (UINTN)InitrdSize
        );
      Crc    = 0;
      Status = gBS->CalculateCrc32 (
                      (VOID *)(UINTN)InitrdSlot,
                      (UINTN)InitrdSize,
                      &Crc
                      );
      mInitrdCopyCrc = (UINT64)Crc;
      if (EFI_ERROR (Status) || (Crc != InitrdCrcStamp)) {
        InitrdStatus |= 0x40;        // the copy is not the source
      }

      InitrdCrc   = Crc;
      InitrdStart = (UINT64)InitrdSlot;
      InitrdEnd   = InitrdStart + (UINT64)InitrdSize;
    } else {
      //
      // No slot: publish the source. Its bytes are the build's until the
      // kernel's own decompression runs, and the kernel reads the initramfs
      // after that - so this is a last resort, not a destination. It is still
      // better than a cleared /chosen, which is certainly empty.
      //
      InitrdStart = InitrdSrc;
      InitrdEnd   = InitrdSrc + (UINT64)InitrdSize;
    }

    Status = SetFdtInitrdRange ((VOID *)(UINTN)mDtbBase, InitrdStart, InitrdEnd);
    Print (
           L"linux: initramfs src=0x%lx src-crc=0x%x want=0x%x copy=[0x%lx,0x%lx) copy-crc=0x%x flags=0x%x installed %r\r\n",
           InitrdSrc,
           (UINTN)mInitrdSrcCrc,
           (UINTN)InitrdCrcStamp,
           InitrdStart,
           InitrdEnd,
           (UINTN)mInitrdCopyCrc,
           (UINTN)InitrdStatus,
           Status
           );
    if (EFI_ERROR (Status)) {
      //
      // Six squares: the tree the kernel parses could not be pointed at the
      // initramfs this image shipped, so do not start the kernel with a tree
      // that disagrees with the payload.
      //
      PaintSquares (6);
      HoldFor (15);
      goto Cleanup;
    }

    mInitrdStart     = InitrdStart;
    mInitrdEnd       = InitrdEnd;
    //
    // v13.67: the journal-collision row is gone with the constant it
    // described. The journal page is mFdBase + 0x236F000 and the slot is handed
    // out below 0xB0000000, above the whole payload row, so the two cannot meet
    // on any flash that can load this payload.
    //
    InitrdRangeValid = TRUE;
  } else {
    Print (
           L"linux: initramfs unusable src=0x%lx bytes=0x%x crc=0x%x want=0x%x flags=0x%x - clearing\r\n",
           InitrdSrc,
           (UINTN)InitrdSize,
           (UINTN)InitrdCrc,
           (UINTN)InitrdCrcStamp,
           (UINTN)InitrdStatus
           );
    //
    // Eight squares for fifteen seconds. The kernel is still started, because
    // a kernel panic is itself evidence for the next boot's log, but the boot
    // no longer opens with a silent clear.
    //
    PaintSquares (8);
    HoldFor (15);
    InitrdStart = 0;
    InitrdEnd   = 0;
    Status      = ClearFdtInitrdRange ((VOID *)(UINTN)mDtbBase);
    if (EFI_ERROR (Status)) {
      Print (L"linux: inherited initrd range not cleared %r\r\n", Status);
    }

    InitrdRangeValid = FALSE;
  }

  //
  // v13.67: the verdict travels whatever the branch above took. v13.66 recorded
  // it only on the failing path, so a boot that published a range said 000000 -
  // the same token a boot that never looked would have said.
  //
  mInitrdStatus = (UINT64)InitrdStatus;

  // The colour ladder from the header comment: each fill is the status the
  // photo carries, because the console at EndOfDxe is the dummy console.
  PaintStage (0x70, 0x00, 0xB0, 5);   // purple: FDT and memory-map audit complete

  KernelSize  = 0;
  ScratchSize = 0;
  Status      = UefiDecompressGetInfo (
                  (VOID *)(UINTN)mKernelBase,
                  KERNEL_PACKED_SIZE,
                  &KernelSize,
                  &ScratchSize
                  );
  Print (
         L"linux: packed source=0x%lx size=0x%x output=0x%x scratch=0x%x %r\r\n",
         mKernelBase,
         (UINTN)KERNEL_PACKED_SIZE,
         (UINTN)KernelSize,
         (UINTN)ScratchSize,
         Status
         );
  if (EFI_ERROR (Status) || (KernelSize == 0)) {
    goto Cleanup;
  }

  PaintStage (0x00, 0xA0, 0xC0, 6);   // cyan: KernelSize and ScratchSize known

  // v13.24: AllocatePages instead of the fixed 0x8C000000 that the 17-row
  // carve used to reserve. This buffer only has to hold the Image until
  // LoadImage has copied it into its own 0x2700000-byte allocation, so 4 KiB
  // alignment is enough: the arm64 stub relocates itself when it is not 2 MiB
  // aligned (flags bit 3, relocatable, is set in this kernel).
  Pages  = EFI_SIZE_TO_PAGES ((UINTN)KernelSize);
  Kernel = NULL;
  Status = gBS->AllocatePages (
                  AllocateAnyPages,
                  EfiLoaderData,
                  Pages,
                  (EFI_PHYSICAL_ADDRESS *)(VOID *)&Kernel
                  );
  Print (
         L"linux: unpack buffer=0x%lx bytes=0x%x pages=0x%lx status=%r\r\n",
         (UINT64)(UINTN)Kernel,
         (UINTN)KernelSize,
         (UINT64)Pages,
         Status
         );
  if (EFI_ERROR (Status) || (Kernel == NULL)) {
    Print (L"linux: no room for the image\r\n");
    goto Cleanup;
  }
  if (ScratchSize != 0) {
    Scratch = AllocatePool (ScratchSize);
    if (Scratch == NULL) {
      Print (L"linux: no room for scratch bytes=0x%x\r\n", (UINTN)ScratchSize);
      goto Cleanup;
    }
  }

  PaintStage (0xC0, 0x00, 0x80, 7);   // pink: unpack buffer and scratch allocated

  // 3 arguments: source, destination, scratch. There is no size argument at
  // all - Tiano's header carries the uncompressed size, GetInfo() already
  // handed it to us, and the destination below is at least that big.
  //
  // v13.36: Version 2, the Tiano algorithm. Version 1 is UEFI 2.0 and is what
  // UefiDecompress() hard-codes; on the stream this build packs it returns
  // EFI_INVALID_PARAMETER without writing a byte, which is the pink stage-7
  // frame with the corner fault mark that v13.35 flashed. GetInfo is
  // version-agnostic (it only reads the two sizes), so the destination and
  // scratch sizes below are already the ones this decoder needs.
  //
  Status = UefiTianoDecompress (
             (VOID *)(UINTN)mKernelBase,
             Kernel,
             Scratch,
             2
             );
  Print (L"linux: unpack status=%r\r\n", Status);
  if (EFI_ERROR (Status)) {
    PaintFaultIndex (1);
    goto Cleanup;
  }

  if (*(UINT16 *)Kernel != EFI_IMAGE_DOS_SIGNATURE) {
    Print (L"linux: decompressed image missing MZ signature\r\n");
    Status = EFI_LOAD_ERROR;
    PaintFaultIndex (2);
    goto Cleanup;
  }

  PeOffset = *(UINT32 *)((UINT8 *)Kernel + OFFSET_OF (EFI_IMAGE_DOS_HEADER, e_lfanew));
  if ((KernelSize < sizeof (EFI_IMAGE_DOS_HEADER)) ||
      (PeOffset > (KernelSize - sizeof (EFI_IMAGE_NT_HEADERS64))) ||
      (*(UINT32 *)((UINT8 *)Kernel + PeOffset) != EFI_IMAGE_NT_SIGNATURE))
  {
    Print (L"linux: PE header offset/signature invalid offset=0x%x\r\n", (UINTN)PeOffset);
    Status = EFI_LOAD_ERROR;
    PaintFaultIndex (3);
    goto Cleanup;
  }

  PeHeaders = (EFI_IMAGE_NT_HEADERS64 *)((UINT8 *)Kernel + PeOffset);
  //
  // v13.37: an arm64 Image declares only the data directories it has. This
  // kernel's optional header is 160 bytes - the 112-byte fixed part plus six
  // entries - with NumberOfRvaAndSizes = 6, and BasePeCoff.c accepts exactly
  // that relation: (SizeOfOptionalHeader - 112) == NumberOfRvaAndSizes * 8.
  // Requiring the full 240-byte struct rejected the kernel the loader was
  // about to accept; that mismatch is the four red squares v13.36 printed.
  //
  OptionalWithoutDirs = (UINT32)(OFFSET_OF (EFI_IMAGE_OPTIONAL_HEADER64, NumberOfRvaAndSizes) +
                                 sizeof (UINT32));
  if ((PeHeaders->FileHeader.Machine != EFI_IMAGE_MACHINE_AARCH64) ||
      ((UINT32)PeHeaders->FileHeader.SizeOfOptionalHeader < OptionalWithoutDirs) ||
      (PeHeaders->OptionalHeader.NumberOfRvaAndSizes > EFI_IMAGE_NUMBER_OF_DIRECTORY_ENTRIES) ||
      (((UINT32)PeHeaders->FileHeader.SizeOfOptionalHeader - OptionalWithoutDirs) !=
       PeHeaders->OptionalHeader.NumberOfRvaAndSizes * sizeof (EFI_IMAGE_DATA_DIRECTORY)) ||
      (PeHeaders->OptionalHeader.Magic != EFI_IMAGE_NT_OPTIONAL_HDR64_MAGIC) ||
      (PeHeaders->OptionalHeader.SizeOfImage == 0) ||
      (PeHeaders->OptionalHeader.AddressOfEntryPoint >= PeHeaders->OptionalHeader.SizeOfImage))
  {
    Print (
           L"linux: PE invalid machine=0x%x magic=0x%x opt-header=0x%x dirs=%u entry-rva=0x%x image-size=0x%x buffer=0x%x\r\n",
           (UINTN)PeHeaders->FileHeader.Machine,
           (UINTN)PeHeaders->OptionalHeader.Magic,
           (UINTN)PeHeaders->FileHeader.SizeOfOptionalHeader,
           (UINTN)PeHeaders->OptionalHeader.NumberOfRvaAndSizes,
           (UINTN)PeHeaders->OptionalHeader.AddressOfEntryPoint,
           (UINTN)PeHeaders->OptionalHeader.SizeOfImage,
           (UINTN)KernelSize
           );
    Status = EFI_LOAD_ERROR;
    PaintFaultIndex (4);
    goto Cleanup;
  }
  Print (
         L"linux: PE accepted machine=AARCH64 opt-header=0x%x dirs=%u entry-rva=0x%x image-size=0x%x\r\n",
         (UINTN)PeHeaders->FileHeader.SizeOfOptionalHeader,
         (UINTN)PeHeaders->OptionalHeader.NumberOfRvaAndSizes,
         (UINTN)PeHeaders->OptionalHeader.AddressOfEntryPoint,
         (UINTN)PeHeaders->OptionalHeader.SizeOfImage
         );

  KernelEntry = (UINT64)(UINTN)Kernel + PeHeaders->OptionalHeader.AddressOfEntryPoint;
  Print (L"linux: EFI PE machine=AARCH64 entry-rva=0x%x file-buffer-entry=0x%lx SizeOfImage=0x%x\r\n",
         (UINTN)PeHeaders->OptionalHeader.AddressOfEntryPoint,
         KernelEntry,
         (UINTN)PeHeaders->OptionalHeader.SizeOfImage);

  if (*(UINT32 *)((UINT8 *)Kernel + 0x38) != ARM64_IMAGE_MAGIC) {
    Print (L"linux: no arm64 Image magic at +0x38\r\n");
    Status = EFI_LOAD_ERROR;
    PaintFaultIndex (5);
    goto Cleanup;
  }

  // 0x2700000 for this kernel. Anything else means the stream unpacked short
  // (Tiano has no size check of its own), so say so instead of guessing.
  ImageSize = *(UINT32 *)((UINTN)Kernel + 0x10);
  Print (L"linux: arm64 image_size 0x%x\r\n", (UINTN)ImageSize);
  if (ImageSize != 0x2700000) {
    Print (L"linux: image_size 0x%x, expected 0x2700000\r\n", (UINTN)ImageSize);
  }

  PaintStage (0x00, 0xC0, 0x00, 8);   // green: unpacked kernel looks like an arm64 Image

  //
  // v13.27: the addresses this boot really used, on the green field for six
  // seconds. If StartImage never returns, the photo still carries the base,
  // the kernel and the DTB that were handed over. The stage squares are drawn
  // again afterwards, because the readout paints a black band over the top of
  // the frame where they sit.
  //
  PaintReadout (Found);
  PaintSquares (8);
  HoldFor (6);

  //
  // v13.32: this search was written twice, and the second copy reset the two
  // variables before looking - so a table installed by an earlier pass was
  // recorded as absent and Cleanup restored NULL over it. The reset above is
  // repeated here, next to the search it belongs to, and the search runs once.
  //
  PreviousFdtTable        = NULL;
  PreviousFdtTablePresent = FALSE;
  for (TableIndex = 0; TableIndex < gST->NumberOfTableEntries; TableIndex++) {
    if (CompareGuid (&gST->ConfigurationTable[TableIndex].VendorGuid, &mFdtTableGuid)) {
      PreviousFdtTable = gST->ConfigurationTable[TableIndex].VendorTable;
      PreviousFdtTablePresent = TRUE;
      break;
    }
  }

  Status = gBS->InstallConfigurationTable (&mFdtTableGuid, (VOID *)(UINTN)mDtbBase);
  Print (L"linux: install FDT configuration table address=0x%lx bytes=0x%lx status=%r\r\n",
         mDtbBase, FdtSize, Status);
  if (EFI_ERROR (Status)) {
    goto Cleanup;
  }
  FdtTableInstalled = TRUE;

  Status = gBS->CreateEventEx (
                  EVT_NOTIFY_SIGNAL,
                  TPL_NOTIFY,
                  ExitBootServicesFailureNotify,
                  NULL,
                  &gEventExitBootServicesFailedGuid,
                  &ExitBootServicesFailedEvent
                  );
  if (EFI_ERROR (Status)) {
    Print (L"linux: could not install ExitBootServices-failed observer %r\r\n", Status);
    ExitBootServicesFailedEvent = NULL;
  }

  //
  // v13.28: navy = the FDT table is installed and LoadImage is next. Nothing
  // has exercised LoadImage on this device before, so if the panel stops here
  // the loader is where it stopped, not the kernel.
  //
  PaintStage (0x00, 0x20, 0xA0, 9);
  HoldFor (3);

  KernelHandle = NULL;
  Status = gBS->LoadImage (
                  FALSE,
                  gImageHandle,
                  NULL,
                  Kernel,
                  KernelSize,
                  &KernelHandle
                  );
  Print (L"linux: LoadImage source=0x%lx source-size=0x%x handle=0x%lx status=%r\r\n",
         (UINT64)(UINTN)Kernel, (UINTN)KernelSize, (UINT64)(UINTN)KernelHandle, Status);
  if (EFI_ERROR (Status)) {
    // dark red: LoadImage refused the unpacked image - the kernel never ran
    Print (L"linux: DARK RED - LoadImage refused the AArch64 EFI image\r\n");
    PaintStage (0x60, 0x00, 0x00, 10);
    HoldFor (20);
    goto Cleanup;
  }
  KernelHandleLoaded = TRUE;

  LoadedImage = NULL;
  SubStatus = gBS->HandleProtocol (
                    KernelHandle,
                    &gEfiLoadedImageProtocolGuid,
                    (VOID **)&LoadedImage
                    );
  Print (L"linux: HandleProtocol(LoadedImage) %r interface=0x%lx\r\n",
         SubStatus, (UINT64)(UINTN)LoadedImage);
  if (EFI_ERROR (SubStatus) || (LoadedImage == NULL)) {
    Status = EFI_ERROR (SubStatus) ? SubStatus : EFI_NOT_FOUND;
    goto Cleanup;
  }

  LoadedImage->LoadOptionsSize = (UINT32)sizeof (CmdLine);
  LoadedImage->LoadOptions     = CmdLine;
   //
 // v13.54: the fault screen keeps one screenful and the EFI map is the fact
 // the memory question needs, so its summary rides in the command line: the
 // kernel prints that line a few lines above the fault. n = descriptors,
 // b = conventional MiB below 4 GiB, a = conventional MiB above 4 GiB.
 //
 {
  EFI_MEMORY_DESCRIPTOR *DigestEntry;
  UINTN DigestSize;
  UINTN DigestDescriptorSize;
  UINT32 DigestDescriptorVersion;
  UINTN DigestKey;
  UINTN DigestCount;
  UINTN DigestIndex;
  UINT64 DigestBelow;
  UINT64 DigestAbove;
  UINTN CmdLength;
  CONST CHAR16 *DigestTag;

  DigestSize = sizeof (mMemoryMapStorage);
  DigestDescriptorSize = sizeof (EFI_MEMORY_DESCRIPTOR);
  DigestDescriptorVersion = 0;
  DigestKey = 0;
  DigestCount = 0;
  DigestBelow = 0;
  DigestAbove = 0;
  if (!EFI_ERROR (gBS->GetMemoryMap (
                    &DigestSize,
                    (EFI_MEMORY_DESCRIPTOR *)mMemoryMapStorage,
                    &DigestKey,
                    &DigestDescriptorSize,
                    &DigestDescriptorVersion
                    )))
  {
   DigestCount = DigestSize / DigestDescriptorSize;
   for (DigestIndex = 0; DigestIndex < DigestCount; DigestIndex++) {
    DigestEntry = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)mMemoryMapStorage + DigestIndex * DigestDescriptorSize);
    if (DigestEntry->Type != EfiConventionalMemory) {
     continue;
    }
    if (DigestEntry->PhysicalStart < 0x100000000ULL) {
     DigestBelow += EFI_PAGES_TO_SIZE (DigestEntry->NumberOfPages);
    } else {
     DigestAbove += EFI_PAGES_TO_SIZE (DigestEntry->NumberOfPages);
    }
   }
  }
  for (CmdLength = 0; CmdLine[CmdLength] != 0; CmdLength++) {
  }
  CmdLine[CmdLength++] = L' ';
  DigestTag = L"a54xmap=n";
  while (*DigestTag != 0) {
   CmdLine[CmdLength++] = *DigestTag++;
  }
  AppendUint (CmdLine, &CmdLength, (UINT64)DigestCount);
  DigestTag = L"/b";
  while (*DigestTag != 0) {
   CmdLine[CmdLength++] = *DigestTag++;
  }
  AppendUint (CmdLine, &CmdLength, DigestBelow >> 20);
  DigestTag = L"M/a";
  while (*DigestTag != 0) {
   CmdLine[CmdLength++] = *DigestTag++;
  }
  AppendUint (CmdLine, &CmdLength, DigestAbove >> 20);
  DigestTag = L"M";
  while (*DigestTag != 0) {
   CmdLine[CmdLength++] = *DigestTag++;
  }

  //
  // v13.69: publish the framebuffer geometry beside the map digest. This
  // panel has no DRM, no fbdev and no VT, so the only description of the
  // pixels user space may write is the GOP this driver has been painting
  // through since v13.00 - and it dies with ExitBootServices. One command
  // line token carries it across: base, width, height, stride and pixel
  // order. fbtext reads /proc/cmdline, maps base & ~0xFFF through /dev/mem
  // and draws the first frame this port owns.
  //
  {
   EFI_GRAPHICS_OUTPUT_PROTOCOL *FbGop;
   UINT64 FbBase;
   UINTN FbShift;
   UINTN FbNib;
   UINTN FbLen;
   CHAR16 FbDigits[17];

   FbGop = NULL;
   if (!EFI_ERROR (gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&FbGop)) &&
       (FbGop != NULL) && (FbGop->Mode != NULL) && (FbGop->Mode->Info != NULL))
   {
    FbBase = (UINT64)FbGop->Mode->FrameBufferBase;
    FbLen = 0;
    for (FbShift = 60; ; FbShift -= 4) {
     FbNib = (UINTN)((FbBase >> FbShift) & 0xFULL);
     FbDigits[FbLen++] = (CHAR16)((FbNib < 10) ? (L'0' + FbNib) : (L'A' + (FbNib - 10)));
     if (FbShift == 0) {
      break;
     }
    }
    FbDigits[FbLen] = 0;

    CmdLine[CmdLength++] = L' ';
    AppendTag (CmdLine, &CmdLength, L"a54xfb=0x");
    AppendTag (CmdLine, &CmdLength, FbDigits);
    AppendTag (CmdLine, &CmdLength, L",");
    AppendUint (CmdLine, &CmdLength, (UINT64)FbGop->Mode->Info->HorizontalResolution);
    AppendTag (CmdLine, &CmdLength, L",");
    AppendUint (CmdLine, &CmdLength, (UINT64)FbGop->Mode->Info->VerticalResolution);
    AppendTag (CmdLine, &CmdLength, L",");
    AppendUint (CmdLine, &CmdLength, (UINT64)FbGop->Mode->Info->PixelsPerScanLine);
    AppendTag (CmdLine, &CmdLength, L",");
    AppendUint (CmdLine, &CmdLength, (UINT64)FbGop->Mode->Info->PixelFormat);
   }
  }

  LoadedImage->LoadOptionsSize = (UINT32)((CmdLength + 1) * sizeof (CHAR16));
  LoadedImage->LoadOptions = CmdLine;

  mA54xMapDescriptors = DigestCount;
  mA54xMapBelowBytes = DigestBelow;
  mA54xMapAboveBytes = DigestAbove;
  mA54xMapValid = TRUE;

  //
  // v13.54: the kernel printk flood at t=0.000000 scrolled the "Kernel command
  // line:" echo (which carries this digest) off the panel before it could be
  // photographed, and the 2 MiB ram console wrapped on the flood. Paint the
  // digest here, on the firmware-owned panel, so one photo answers the map
  // question regardless of what the kernel does next.
  //
  {
    CHAR8 Line[64];
    UINTN LineLen;

    PaintScreen (0x00, 0x20, 0x40);
    PaintString (24, 60, 4, "A54XMAP v13.69");

    LineLen = AppendText (Line, sizeof (Line), "n=");
    LineLen += AppendNumber (Line + LineLen, sizeof (Line) - LineLen, (UINTN)DigestCount);
    LineLen += AppendText (Line + LineLen, sizeof (Line) - LineLen, " b=");
    LineLen += AppendNumber (Line + LineLen, sizeof (Line) - LineLen, (UINTN)(DigestBelow >> 20));
    LineLen += AppendText (Line + LineLen, sizeof (Line) - LineLen, "M a=");
    LineLen += AppendNumber (Line + LineLen, sizeof (Line) - LineLen, (UINTN)(DigestAbove >> 20));
    LineLen += AppendText (Line + LineLen, sizeof (Line) - LineLen, "M");
    PaintString (24, 180, 3, Line);

    PaintString (24, 260, 2, "KERNEL CMDLINE CARRIES a54xmap=...");

    LineLen = AppendText (Line, sizeof (Line), "BELOW 0x");
    {
      UINT64 V = DigestBelow;
      UINTN Nib;
      UINTN Shift;
      for (Shift = 60; ; Shift -= 4) {
        Nib = (UINTN)((V >> Shift) & 0xFULL);
        Line[LineLen++] = (Nib < 10) ? (CHAR8)('0' + Nib) : (CHAR8)('A' + (Nib - 10));
        if (Shift == 0) break;
      }
      Line[LineLen] = 0;
    }
    PaintString (24, 340, 2, Line);

    LineLen = AppendText (Line, sizeof (Line), "ABOVE 0x");
    {
      UINT64 V = DigestAbove;
      UINTN Nib;
      UINTN Shift;
      for (Shift = 60; ; Shift -= 4) {
        Nib = (UINTN)((V >> Shift) & 0xFULL);
        Line[LineLen++] = (Nib < 10) ? (CHAR8)('0' + Nib) : (CHAR8)('A' + (Nib - 10));
        if (Shift == 0) break;
      }
      Line[LineLen] = 0;
    }
    PaintString (24, 390, 2, Line);

    //
    // v13.60: the reserved-memory census, in the gap the map block leaves
    // above the CPU table. hi=6 and end=40960M are the claim that this boot
    // hands the kernel S-Boot's own tree, whose six high windows sit in the
    // bank this build just published; v13.59's cut-down tree read hi=0 and
    // end=4096M. n counts the children, hi the ones outside the low 4 GiB.
    //
    A54xRsvCensus ((CONST VOID *)(UINTN)mDtbBase);
    LineLen  = AppendText (Line, sizeof (Line), "RSV n=");
    LineLen += AppendNumber (Line + LineLen, sizeof (Line) - LineLen, mA54xRsvNodes);
    LineLen += AppendText (Line + LineLen, sizeof (Line) - LineLen, " hi=");
    LineLen += AppendNumber (Line + LineLen, sizeof (Line) - LineLen, mA54xRsvOutside);
    LineLen += AppendText (Line + LineLen, sizeof (Line) - LineLen, " end=");
    LineLen += AppendNumber (Line + LineLen, sizeof (Line) - LineLen, (UINTN)mA54xRsvTopMiB);
    LineLen += AppendText (Line + LineLen, sizeof (Line) - LineLen, "M");
    PaintString (24, 470, 2, Line);

    //
    // v13.58: the CPU table. The device tree is read and painted first, so the
    // inventory is on the panel before PSCI is called: a monitor that faults on
    // the probe leaves eight photographed cores behind instead of nothing. The
    // second paint adds the answers.
    //
    A54xCpuScan ((CONST VOID *)(UINTN)mDtbBase);
    if (mA54xCpuTableValid) {
      A54xCpuPaint ();
      A54xPsciProbe ((CONST VOID *)(UINTN)mDtbBase);
      A54xCpuPaint ();
    } else {
      PaintString (24, A54X_CPU_PANEL_TOP, 2, "CPU DT: no /cpus node");
    }

    PaintString (24, 872, 2, "PHOTO THIS THEN WAIT FOR PREV LOG");
    HoldFor (15);
  }
 }
Print (L"linux: command line UTF-16 bytes=0x%x: %s\r\n",
         (UINTN)LoadedImage->LoadOptionsSize, CmdLine);
  Print (L"linux: LoadedImage imagebase=0x%lx size=0x%lx entry=0x%lx code-type=%u data-type=%u\r\n",
         (UINT64)(UINTN)LoadedImage->ImageBase,
         (UINT64)LoadedImage->ImageSize,
         (UINT64)(UINTN)LoadedImage->ImageBase + PeHeaders->OptionalHeader.AddressOfEntryPoint,
         (UINTN)LoadedImage->ImageCodeType,
         (UINTN)LoadedImage->ImageDataType);

  //
  // v13.39: the last moment at which the firmware still owns the panel, so the
  // only moment at which the previous boot's kernel log can be shown.
  // DumpSecLog paints it for 45 seconds; the yellow stage is repainted after
  // the hold, so a late photo still reads "StartImage was called" and an early
  // one reads the kernel's own last words.
  //
  //
  // v13.65: the last word on the initramfs, taken here because every allocation
  // this boot was going to make has been made - the 38 MiB kernel decompression,
  // LoadImage's own 41 MiB image, the map audit, the reserved-memory census -
  // and nothing between this point and StartImage asks the firmware for memory.
  // A checksum of the published range at this moment is a checksum of what the
  // kernel is about to read, and that is the one claim no v13.64 photo could
  // make. If the range has moved, put the copy back and look again: three
  // checks, two repairs, and then the panel carries the answer. The kernel is
  // started either way, because a kernel panic is itself evidence for the next
  // boot's log.
  //
  if (InitrdRangeValid) {
    for (Attempt = 0; Attempt < 3; Attempt++) {
      Crc    = 0;
      Status = gBS->CalculateCrc32 (
                      (VOID *)(UINTN)InitrdStart,
                      (UINTN)InitrdSize,
                      &Crc
                      );
      mInitrdGate += 0x0100;               // one check, counted in the high byte
      mInitrdCrc   = (UINT64)Crc;
      if (!EFI_ERROR (Status) && (Crc == InitrdCrcStamp)) {
        mInitrdGate |= 0x01;               // the kernel reads the build's bytes
        break;
      }

      mInitrdGate |= 0x02;                 // a copy had to be put back
      CopyOverlapSafe (
        (VOID *)(UINTN)InitrdStart,
        (VOID *)(UINTN)InitrdSrc,
        (UINTN)InitrdSize
        );
    }

    if ((mInitrdGate & 0x01) == 0) {
      mInitrdGate |= 0x04;                 // still wrong, booted anyway
      Print (
             L"linux: initramfs gate failed after 0x%x checks, last crc 0x%x\r\n",
             (UINTN)(mInitrdGate >> 8),
             (UINTN)mInitrdCrc
             );
    } else {
      Print (
             L"linux: initramfs gate ok after 0x%x checks, crc 0x%x\r\n",
             (UINTN)(mInitrdGate >> 8),
             (UINTN)mInitrdCrc
             );
    }
  }

  //
  // v13.66: the verdict leaves the firmware behind. Everything above is only
  // readable on a photo of the firmware's own panel, which the kernel's last
  // screen replaces; the command line is the one place the answer travels to
  // that screen, and mount_block_root() prints it verbatim.
  //
  PatchRootMark (CmdLine);

  DumpSecLog ();
  Print (L"linux: YELLOW, then StartImage\r\n");
  Status = PaintStage (0xE0, 0xD0, 0x00, 11);
  if (gST->ConOut != NULL) {
    gST->ConOut->SetCursorPosition (gST->ConOut, 0, 0);
  }

  //
 // v13.43: hand ConOut back before the leap. Since v13.33 the null console
 // swallowed every string the EFI stub wrote, so a stub that stopped with an
 // error and a stub that never ran both ended on the same yellow field. The
 // marker below travels the same path the stub uses: if it is on the photo,
 // ConOut reaches the panel, and so will "EFI stub: Booting Linux Kernel...".
 //
 RestorePanel ();
 if (gST->ConOut != NULL) {
   gST->ConOut->SetCursorPosition (gST->ConOut, 0, 0);
 }

 Print (L"linux: v13.69 conout live - fill(Y) %r, invoking StartImage\r\n", Status);
  Status = gBS->StartImage (KernelHandle, NULL, NULL);
  Print (L"linux: StartImage returned %r; ExitBootServices-failed-event=%u\r\n",
         Status, (UINTN)mExitBootServicesFailureObserved);
  if (mExitBootServicesFailureObserved != 0) {
    Print (L"linux: EFI emitted ExitBootServices-failed event; kernel stub returned to firmware\r\n");
  } else {
    Print (L"linux: no observed ExitBootServices-failed event; return may precede EBS or observer may be unavailable\r\n");
  }

  //
  // Red is stage 12 and the end of the ladder: the EFI stub returned, so the
  // kernel never took the machine. Nothing is repainted after this and BDS
  // never runs, so the red field - not the logo - is what the next photo
  // shows.
  //
  PaintStage (0xE0, 0x10, 0x10, 12);
  Print (L"linux: RED - EFI stub returned from StartImage: %r\r\n", Status);
  Freeze ();

Cleanup:
  if (KernelHandleLoaded && (KernelHandle != NULL)) {
    SubStatus = gBS->UnloadImage (KernelHandle);
    Print (L"linux: UnloadImage handle=0x%lx status=%r\r\n",
           (UINT64)(UINTN)KernelHandle, SubStatus);
    KernelHandleLoaded = FALSE;
  }

  if (FdtTableInstalled) {
    SubStatus = gBS->InstallConfigurationTable (
                  &mFdtTableGuid,
                  PreviousFdtTablePresent ? PreviousFdtTable : NULL
                  );
    Print (L"linux: restore prior FDT configuration table present=%u address=0x%lx status=%r\r\n",
           (UINTN)PreviousFdtTablePresent, (UINT64)(UINTN)PreviousFdtTable, SubStatus);
  }

  if (ExitBootServicesFailedEvent != NULL) {
    gBS->CloseEvent (ExitBootServicesFailedEvent);
  }

  if (Scratch != NULL) {
    FreePool (Scratch);
  }

  if (Kernel != NULL) {
    gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)Kernel, Pages);
  }

  Print (L"linux: handoff stopped before kernel launch: %r\r\n", Status);
  Print (L"linux: handoff cleanup complete; final-status=%r\r\n", Status);

  //
  // v13.33: no repaint on the way out. Every stage is a colour plus its square
  // count, and painting dark red here overwrote the last stage the boot
  // actually reached. The panel keeps that stage, the console is handed back,
  // and a failed handoff stops on the colour instead of letting BDS paint the
  // logo over it.
  //
  RestorePanel ();
  if (EFI_ERROR (Status)) {
    //
    // v13.35: the stage colour stays and the corner block says the handoff
    // returned an error from that stage instead of stopping inside it.
    //
    PaintFaultMark ();
    Freeze ();
  }

  return Status;
}

/**
  Publish the handoff protocol for the BDS application-context launcher.
**/
STATIC
EFI_STATUS
EFIAPI
A54xLinuxProtocolStart (
  IN RENEGADE_A54X_LINUX_BOOT_PROTOCOL  *This
  )
{
  (VOID)This;
  return A54xLinuxStart ();
}

STATIC RENEGADE_A54X_LINUX_BOOT_PROTOCOL  mA54xLinuxBootProtocol = {
  A54xLinuxProtocolStart
};

EFI_STATUS
EFIAPI
A54xLinuxDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;

  Status = gBS->InstallProtocolInterface (
                  &ImageHandle,
                  &gRenegadeA54xLinuxBootProtocolGuid,
                  EFI_NATIVE_INTERFACE,
                  &mA54xLinuxBootProtocol
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "A54xLinuxDxe: InstallProtocolInterface - %r\n", Status));
  }

  return EFI_SUCCESS;
}