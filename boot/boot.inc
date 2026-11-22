; Общие константы. Менять только синхронно с docs/memory-map.md
BOOT_MAGIC      equ 0x3233534F          ; "OS32"
STAGE1_ADDR     equ 0x7C00
STAGE2_ADDR     equ 0x7E00
STAGE2_SECTORS  equ 32
STAGE2_BYTES    equ STAGE2_SECTORS*512
KERNEL_LBA      equ 1+STAGE2_SECTORS
STAGE_SEG       equ 0x1000              ; staging = 0x10000
KERNEL_PHYS     equ 0x00100000
BOOTINFO_ADDR   equ 0x1000
E820_ADDR       equ 0x2000
BOOTDRV_ADDR    equ 0x0500
PM_STACK        equ 0x7C00
CD_KERNEL_ADDR  equ STAGE1_ADDR+512+STAGE2_BYTES
DISK_SECTORS    equ 64512

; Ранний отладочный вывод: 0x402 — QEMU debugcon, 0xE9 — Bochs console.
; Работает ДО инициализации UART и вообще везде.
macro DBG c {
    mov al, c
    mov dx, 0x402
    out dx, al
    mov dx, 0xE9
    out dx, al
}