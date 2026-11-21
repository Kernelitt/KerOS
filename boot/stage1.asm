format binary
use16
org 0x7C00
include 'boot/boot.inc'

start:
    jmp 0x0000:.init            ; нормализуем CS: BIOS может дать 0x07C0:0x0000

.init:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, STAGE1_ADDR         ; стек растёт вниз, под нами свободная зона
    sti
    cld
    mov [BOOTDRV_ADDR], dl      ; BIOS передаёт номер загрузочного диска в DL
    DBG '1'
    mov si, msg
    call puts

if ~ defined CD_BOOT
    ; INT 13h extensions present?
    mov ah, 0x41
    mov bx, 0x55AA
    mov dl, [BOOTDRV_ADDR]
    int 0x13
    jc  .noedd
    cmp bx, 0xAA55
    jne .noedd

    mov si, dap                 ; читаем stage2 (LBA 1..32) в 0x7E00
    mov ah, 0x42
    mov dl, [BOOTDRV_ADDR]
    int 0x13
    jc  .diskerr
end if

    mov dl, [BOOTDRV_ADDR]
    jmp 0x0000:STAGE2_ADDR

.noedd:   mov si, msg_edd
          jmp .die
.diskerr: mov si, msg_disk
.die:     call puts
.hang:    cli
          hlt
          jmp .hang

puts:                            ; DS:SI -> экран через BIOS teletype
    lodsb
    test al, al
    jz .r
    mov ah, 0x0E
    mov bx, 0x0007
    int 0x10
    jmp puts
.r: ret

msg      db 'S1 ', 0
msg_edd  db 'no EDD', 0
msg_disk db 'disk err', 0

if ~ defined CD_BOOT
dap:
    db 0x10, 0                  ; размер пакета, reserved
    dw STAGE2_SECTORS
    dw STAGE2_ADDR, 0x0000      ; offset, segment
    dq 1                        ; стартовый LBA
end if

rb 510-($-start)
dw 0xAA55