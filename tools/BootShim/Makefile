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
FB_PIXELS         ?= 0

all: BootShim.elf BootShim.bin BootShim.Dualboot.elf BootShim.Dualboot.bin

BootShim.bin: BootShim.elf
	$(OBJCOPY) -O binary $< $@

BootShim.elf: BootShim.S
	$(CC) -c $< -o $@ -DUEFI_BASE=$(UEFI_BASE) -DUEFI_SIZE=$(UEFI_SIZE) -DFB_BASE=$(FB_BASE) -DFB_PIXELS=$(FB_PIXELS)

BootShim.Dualboot.bin: BootShim.Dualboot.elf
	$(OBJCOPY) -O binary $< $@

BootShim.Dualboot.elf: BootShim.Dualboot.S
	$(CC) -c $< -o $@ -DUEFI_BASE=$(UEFI_BASE) -DUEFI_SIZE=$(UEFI_SIZE)

BootShim.S:

BootShim.Dualboot.S: