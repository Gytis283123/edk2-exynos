ARCH              = arm64
TARGET            = aarch64-linux-gnu
# build.sh exports CROSS_COMPILE (e.g. aarch64-none-linux-gnu- for the
# standalone ARM toolchain); the distro default stays the fallback.
CROSS_COMPILE     ?= $(TARGET)-
CC                = $(CROSS_COMPILE)gcc
OBJCOPY           = $(CROSS_COMPILE)objcopy

# Early framebuffer beacon (see BootShim.S _Start). Defaults target the
# Galaxy A54 (fb 0xFA200000, 1080x2340 pixels); override on the make
# command line. DISABLED by default: the beacon runs before exception
# vectors exist - on the A54 the protected splash buffer made its first
# write reset the phone instantly. PrePi paints with vectors armed.
FB_BASE           ?= 0xFA200000
# FB_PIXELS MUST default to 0 for full builds: build.sh does not pass it,
# and any nonzero value makes the shim paint the splash buffer BEFORE the
# monitor grants exist - proven by the v8a shim-only build (paint + park,
# nothing else) to clean-reset the phone instantly. Only explicit
# bisection builds (SHIM_ONLY=1) may set pixels on the command line.
FB_PIXELS         ?= 0
SHIM_ONLY         ?= 0
PARK_ONLY         ?= 0
SHAPE_MODE        ?= 0
SHIM_DISPLAY      ?= 0
SHIM_PING         ?= 0
SHIM_EL1          ?= 0
SHIM_EL1_MODE     ?= 3
SHIM_WTEST        ?= 0
SHIM_VEC          ?= 0
SHIM_DPUP         ?= 0
SHIM_DPUK         ?= 0
ENTRY_RVA         ?= 0x2100000

all: BootShim.elf BootShim.bin BootShim.Dualboot.elf BootShim.Dualboot.bin

BootShim.bin: BootShim.elf
	$(OBJCOPY) -O binary $< $@

BootShim.elf: BootShim.S
	$(CC) -c $< -o $@ -DUEFI_BASE=$(UEFI_BASE) -DUEFI_SIZE=$(UEFI_SIZE) -DFB_BASE=$(FB_BASE) -DFB_PIXELS=$(FB_PIXELS) $(if $(filter 1,$(SHIM_ONLY)),-DSHIM_ONLY,) $(if $(filter 1,$(PARK_ONLY)),-DPARK_ONLY,) $(if $(filter 1,$(SHAPE_MODE)),-DSHAPE_MODE -DENTRY_RVA=$(ENTRY_RVA),) $(if $(filter 1,$(SHIM_DISPLAY)),-DSHIM_DISPLAY,) $(if $(filter 1,$(SHIM_PING)),-DSHIM_PING,) $(if $(filter 1,$(SHIM_EL1)),-DSHIM_EL1 -DSHIM_EL1_MODE=$(SHIM_EL1_MODE),) $(if $(filter 1,$(SHIM_WTEST)),-DSHIM_WTEST,) $(if $(filter 1,$(SHIM_VEC)),-DSHIM_VEC,) $(if $(filter 1,$(SHIM_DPUP)),-DSHIM_DPUP,) $(if $(filter 1,$(SHIM_DPUK)),-DSHIM_DPUK,)

BootShim.Dualboot.bin: BootShim.Dualboot.elf
	$(OBJCOPY) -O binary $< $@

BootShim.Dualboot.elf: BootShim.Dualboot.S
	$(CC) -c $< -o $@ -DUEFI_BASE=$(UEFI_BASE) -DUEFI_SIZE=$(UEFI_SIZE)

BootShim.S:

BootShim.Dualboot.S: