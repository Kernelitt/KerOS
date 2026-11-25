format binary
use16
org 0x7C00
include 'boot/boot.inc'

start:
    jmp 0x0000:.init          

.init:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, STAGE1_ADDR        
    sti
    cld
    mov [BOOTDRV_ADDR], dl    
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

    mov si, dap               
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

puts:                          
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
    db 0x10, 0                
    dw STAGE2_SECTORS
    dw STAGE2_ADDR, 0x0000      
    dq 1                       
end if

if defined CD_BOOT
    rb 510-($-start)
else
    rb 446-($-start)

    db 0x80             ; active
    db 0x00, 0x02, 0x00 ; CHS start: head 0, sector 2, cyl 0
    db 0x83             ; type: Linux
    db 0xFE, 0xFF, 0xFF ; CHS end: max
    dd 1                ; LBA start
    dd DISK_SECTORS-1   ; sectors

    rb 48               
end if

dw 0xAA55