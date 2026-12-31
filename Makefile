# ---------------- инструменты ----------------
CC      := clang
LD      := /usr/bin/ld.lld
OBJCOPY := /usr/bin/objcopy
FASM    ?= fasm
PYTHON  ?= python3
QEMU    ?= qemu-system-i386

BUILD   := build

CFLAGS := --target=i686-elf -march=i686 -std=c11 -ffreestanding -fno-builtin \
          -fno-stack-protector -fno-pic -fno-pie -fno-asynchronous-unwind-tables \
          -mno-sse -mno-mmx -msoft-float -fno-omit-frame-pointer \
          -Wall -Wextra -Werror -O2 -g -Ikernel/include -DKERFS_START_LBA=2048

# linker script ядра — ищем автоматически
KERNEL_LD := $(firstword $(wildcard kernel/kernel.ld kernel.ld \
                             boot/kernel.ld kernel/arch/i386/kernel.ld))
ifeq ($(KERNEL_LD),)
$(error kernel linker script not found — задайте KERNEL_LD вручную)
endif

# ---------------- исходники ----------------
K_ASM   := $(wildcard kernel/arch/i386/*.asm)
K_C     := $(shell find kernel -name '*.c')

O_ASM   := $(patsubst %.asm,$(BUILD)/%.asm.o,$(K_ASM))
O_C     := $(patsubst %.c,$(BUILD)/%.o,$(K_C))

O_ENTRY := $(BUILD)/kernel/arch/i386/entry.asm.o
OBJS    := $(O_ENTRY) $(filter-out $(O_ENTRY),$(O_ASM) $(O_C))

USER_SRC := $(shell find user -name '*.c' -o -name '*.asm' 2>/dev/null)
DRV_SRC  := $(shell find drivers -name '*.c' -o -name '*.asm' 2>/dev/null)
FS_SRC   := $(shell find fsroot -type f 2>/dev/null)

.PHONY: all clean check run-sdl run-gtk run-vga fs-reset

all: $(BUILD)/os.img

# ---------------- загрузчик ----------------
$(BUILD)/stage1.bin: boot/stage1.asm
	@mkdir -p $(dir $@)
	$(FASM) $< $@

# stage2 зависит от kernel.bin: размер ядра в секторах считается на месте
$(BUILD)/stage2.bin: boot/stage2.asm $(BUILD)/kernel.bin
	@mkdir -p $(dir $@)
	$(FASM) -d KERNEL_SECTORS=$$(( ( $$(stat -c%s $(BUILD)/kernel.bin) + 511 ) / 512 )) \
	        -d KERFS_START_LBA=2048 \
	        $< $@

# ---------------- ядро ----------------
$(BUILD)/%.asm.o: %.asm
	@mkdir -p $(dir $@)
	$(FASM) $< $@

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/kernel.elf: $(OBJS) $(KERNEL_LD)
	$(LD) -m elf_i386 -nostdlib -static --build-id=none \
	      -T $(KERNEL_LD) -o $@ $(OBJS)

$(BUILD)/kernel.bin: $(BUILD)/kernel.elf
	$(OBJCOPY) -O binary $< $@

# ---------------- пользовательские программы ----------------
$(BUILD)/user.stamp: tools/build_user.py user/prog.ld.in \
                     kernel/include/kernel/prog.h $(USER_SRC)
	@rm -rf $(BUILD)/user-bin
	@mkdir -p $(BUILD)/user-bin
	$(PYTHON) tools/build_user.py \
	    --cc "$(CC)" --ld "$(LD)" --objcopy "$(OBJCOPY)" \
	    --fasm "$(FASM)" --cflags "$(CFLAGS)" \
	    --build "$(BUILD)" --out "$(BUILD)/user-bin"
	@touch $@

# ---------------- ДРАЙВЕРЫ ----------------
$(BUILD)/drv.stamp: tools/build_drv.py drivers/drv.ld.in \
                    kernel/include/kernel/drv.h $(DRV_SRC)
	@rm -rf $(BUILD)/drv-bin
	@mkdir -p $(BUILD)/drv-bin
	$(PYTHON) tools/build_drv.py \
	    --cc "$(CC)" --ld "$(LD)" --objcopy "$(OBJCOPY)" \
	    --fasm "$(FASM)" --cflags "$(CFLAGS)" \
	    --build "$(BUILD)" --out "$(BUILD)/drv-bin"
	@touch $@

# ---------------- корень ФС ----------------
$(BUILD)/fsroot.stamp: $(BUILD)/user.stamp $(BUILD)/drv.stamp $(FS_SRC)
	@rm -rf $(BUILD)/fsroot
	@mkdir -p $(BUILD)/fsroot
	@if [ -d fsroot ]; then cp -a fsroot/. $(BUILD)/fsroot/; fi
	@mkdir -p $(BUILD)/fsroot/system/drivers
	@mkdir -p $(BUILD)/fsroot/system/scripts
	@mkdir -p $(BUILD)/fsroot/system/fonts
	@mkdir -p $(BUILD)/fsroot/apps
	@mkdir -p $(BUILD)/fsroot/data
	@for f in $(BUILD)/user-bin/*.kex; do \
	    n=$$(basename $$f); \
	    if [ "$$n" = "shell.kex" ]; then \
	        cp $$f $(BUILD)/fsroot/system/shell.kex; \
	    else \
	        cp $$f $(BUILD)/fsroot/apps/$$n; \
	    fi; \
	done
	cp $(BUILD)/drv-bin/*.drv $(BUILD)/fsroot/system/drivers/
	printf '/system/shell.kex\n' > $(BUILD)/fsroot/system/autostart
	@touch $@
$(BUILD)/fs.img: $(BUILD)/fsroot.stamp tools/mkfs.py
	$(PYTHON) tools/mkfs.py $(BUILD)/fsroot $@ --sectors 32768

# ---------------- образ диска ----------------
$(BUILD)/os.img: $(BUILD)/stage1.bin $(BUILD)/stage2.bin \
                 $(BUILD)/kernel.bin $(BUILD)/fs.img
	dd if=/dev/zero of=$@ bs=512 count=64512 status=none
	dd if=$(BUILD)/stage1.bin of=$@ bs=512 seek=0    conv=notrunc status=none
	dd if=$(BUILD)/stage2.bin of=$@ bs=512 seek=1    conv=notrunc status=none
	dd if=$(BUILD)/kernel.bin of=$@ bs=512 seek=33   conv=notrunc status=none
	dd if=$(BUILD)/fs.img     of=$@ bs=512 seek=2048 conv=notrunc status=none

# ---------------- проверка окружения ----------------
check:
	@echo "KERNEL_LD  = $(KERNEL_LD)"
	@echo "--- tools ---"
	@ls -l tools/build_user.py tools/build_drv.py tools/mkfs.py 2>&1
	@echo "--- templates ---"
	@ls -l user/prog.ld.in drivers/drv.ld.in 2>&1
	@echo "--- drivers ---"
	@find drivers -name '*.c' -o -name '*.asm' 2>/dev/null
	@echo "--- built ---"
	@ls -l $(BUILD)/user-bin $(BUILD)/drv-bin 2>&1

# ---------------- запуск ----------------

$(BUILD)/usbtest.img: $(BUILD)/fs.img
	dd if=/dev/zero of=$@ bs=512 count=65536 status=none
	dd if=$(BUILD)/fs.img of=$@ bs=512 seek=2048 conv=notrunc status=none


run-sdl: $(BUILD)/os.img
	$(QEMU) -m 64 \
	  -debugcon file:$(BUILD)/debugcon.log -global isa-debugcon.iobase=0x402 \
	  -drive file=$<,format=raw -display sdl

run-gtk: $(BUILD)/os.img
	$(QEMU) -m 64 \
	  -debugcon file:$(BUILD)/debugcon.log -global isa-debugcon.iobase=0x402 \
	  -drive file=$<,format=raw -display gtk

run-vga: $(BUILD)/os.img
	$(QEMU) -m 64 \
	  -debugcon file:$(BUILD)/debugcon.log -global isa-debugcon.iobase=0x402 \
	  -drive file=$<,format=raw -display curses


run-usb: $(BUILD)/os.img $(BUILD)/usbtest.img
	$(QEMU) -nodefaults -m 256 -vga std \
	  -debugcon file:$(BUILD)/debugcon.log -global isa-debugcon.iobase=0x402 \
	  -drive file=$(BUILD)/os.img,format=raw,if=ide \
	  -device qemu-xhci,id=xhci \
	  -device usb-kbd,bus=xhci.0 \
	  -device usb-mouse,bus=xhci.0 \
	  -device usb-storage,bus=xhci.0,drive=ud \
	  -drive file=$(BUILD)/usbtest.img,format=raw,if=none,id=ud \
	  -display sdl
	
fs-reset: clean all

clean:
	rm -rf $(BUILD)