BUILD   := build
AS      := fasm
CC      := clang
LD      := ld.lld
OBJCOPY := llvm-objcopy
QEMU    := qemu-system-i386

IMG_SECTORS := 64512            # 64 cyl * 16 heads * 63 spt — совпадает с Bochs

CFLAGS := --target=i686-elf -march=i686 -std=c11 -ffreestanding -fno-builtin \
          -fno-stack-protector -fno-pic -fno-pie -fno-asynchronous-unwind-tables \
          -mno-sse -mno-mmx -msoft-float -fno-omit-frame-pointer \
          -Wall -Wextra -Werror -O2 -g -Ikernel/include
LDFLAGS := -m elf_i386 -nostdlib -static -z noexecstack --build-id=none \
           -T kernel/kernel.ld

C_OBJS := $(patsubst %.c,$(BUILD)/%.o,$(shell find kernel -name '*.c'))
A_OBJS := $(BUILD)/kernel/arch/i386/entry.o

QEMU_BASE := -m 64 -no-reboot -no-shutdown \
             -debugcon file:$(BUILD)/debugcon.log -global isa-debugcon.iobase=0x402

.PHONY: all run run-iso debug gdb bochs clean dump
all: $(BUILD)/os.img $(BUILD)/os.iso

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(A_OBJS): kernel/arch/i386/entry.asm
	@mkdir -p $(dir $@)
	$(AS) $< $@

$(BUILD)/kernel.elf: $(A_OBJS) $(C_OBJS) kernel/kernel.ld
	$(LD) $(LDFLAGS) -o $@ $(A_OBJS) $(C_OBJS) -Map $(BUILD)/kernel.map

$(BUILD)/kernel.bin: $(BUILD)/kernel.elf
	$(OBJCOPY) -O binary $< $@

$(BUILD)/stage1.bin: boot/stage1.asm boot/boot.inc
	@mkdir -p $(BUILD)
	$(AS) $< $@

$(BUILD)/stage2.bin: boot/stage2.asm boot/boot.inc $(BUILD)/kernel.bin
	@sz=$$(stat -c%s $(BUILD)/kernel.bin); sec=$$(( (sz + 511) / 512 )); \
	 if [ $$sec -gt 1024 ]; then echo "kernel.bin > 512K — расширь staging"; exit 1; fi; \
	 echo "kernel: $$sz bytes / $$sec sectors"; \
	 $(AS) -d KERNEL_SECTORS=$$sec $< $@

$(BUILD)/os.img: $(BUILD)/stage1.bin $(BUILD)/stage2.bin $(BUILD)/kernel.bin
	dd if=/dev/zero of=$@ bs=512 count=$(IMG_SECTORS) status=none
	dd if=$(BUILD)/stage1.bin of=$@ bs=512 seek=0  conv=notrunc status=none
	dd if=$(BUILD)/stage2.bin of=$@ bs=512 seek=1  conv=notrunc status=none
	dd if=$(BUILD)/kernel.bin of=$@ bs=512 seek=33 conv=notrunc status=none

# --- ISO: El Torito, no-emulation. BIOS грузит ВЕСЬ boot.img в 0x7C00 ---
$(BUILD)/stage1_cd.bin: boot/stage1.asm boot/boot.inc
	@mkdir -p $(BUILD)
	$(AS) -d CD_BOOT=1 $< $@

$(BUILD)/stage2_cd.bin: boot/stage2.asm boot/boot.inc $(BUILD)/kernel.bin
	@sz=$$(stat -c%s $(BUILD)/kernel.bin); sec=$$(( (sz + 511) / 512 )); \
	 $(AS) -d CD_BOOT=1 -d KERNEL_SECTORS=$$sec $< $@

$(BUILD)/boot.img: $(BUILD)/stage1_cd.bin $(BUILD)/stage2_cd.bin $(BUILD)/kernel.bin
	cat $^ > $@
	@sz=$$(stat -c%s $@); truncate -s $$(( (sz + 511) / 512 * 512 )) $@

$(BUILD)/os.iso: $(BUILD)/boot.img
	@mkdir -p $(BUILD)/iso
	cp $< $(BUILD)/iso/boot.img
	@sec=$$(( $$(stat -c%s $<) / 512 )); \
	 xorriso -as mkisofs -o $@ -V MYOS32 -b boot.img -c boot.cat \
	         -no-emul-boot -boot-load-size $$sec $(BUILD)/iso

run: $(BUILD)/os.img
	$(QEMU) $(QEMU_BASE) -drive file=$<,format=raw -display none -serial mon:stdio

run-iso: $(BUILD)/os.iso
	$(QEMU) $(QEMU_BASE) -cdrom $< -display none -serial mon:stdio

run-vga: $(BUILD)/os.img
	$(QEMU) $(QEMU_BASE) -drive file=$<,format=raw -display curses \
	        -serial file:$(BUILD)/serial.log

# --- отладка ---
gdb-server: $(BUILD)/os.img
	$(QEMU) $(QEMU_BASE) -drive file=$<,format=raw -display none \
	        -serial file:$(BUILD)/serial.log -d int,cpu_reset,guest_errors \
	        -D $(BUILD)/qemu.log -s -S

gdb:
	gdb -q -x debug/gdbinit

bochs: $(BUILD)/os.img
	bochs -q -f debug/bochsrc

dump: $(BUILD)/kernel.elf
	llvm-objdump -d -M intel $< | less

clean:
	rm -rf $(BUILD)