format binary
use16
org 0x7E00
include 'boot/boot.inc'
; KERNEL_SECTORS приходит из Makefile: fasm -d KERNEL_SECTORS=N

start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, STAGE1_ADDR
    sti
    cld
    DBG '2'
    call a20_enable
    DBG 'A'
    call e820_scan
    DBG 'M'
if ~ defined CD_BOOT
    call load_kernel
end if
    DBG 'K'
    call build_bootinfo

    cli
    lgdt [gdtr]
    mov eax, cr0
    or  eax, 1
    mov cr0, eax
    db 0x66, 0xEA               ; jmp ptr16:32 -> 32-битный код
    dd pm_entry
    dw 0x08

; ------------------------- A20 -------------------------
a20_test:                        ; AX=1 если A20 включена
    push ds
    push es
    push si
    push di
    xor ax, ax
    mov ds, ax
    dec ax
    mov es, ax                  ; ES = 0xFFFF
    mov si, 0x0600
    mov di, 0x0610              ; физ. 0x100600 при включённой A20
    mov ah, [ds:si]
    mov al, [es:di]
    mov byte [ds:si], 0x00
    mov byte [es:di], 0xFF
    cmp byte [ds:si], 0xFF      ; совпало -> адрес завернулся -> A20 off
    pushf
    mov [ds:si], ah
    mov [es:di], al
    popf
    mov ax, 1
    jne .on
    xor ax, ax
.on:
    pop di
    pop si
    pop es
    pop ds
    ret

a20_enable:
    mov ax, 0x2401              ; способ 1: BIOS
    clc
    int 0x15
    call a20_test
    test ax, ax
    jnz .ok

    in  al, 0x92                ; способ 2: fast A20
    or  al, 2
    and al, 0xFE                ; бит 0 = reset, его не трогаем!
    out 0x92, al
    call a20_test
    test ax, ax
    jnz .ok

    call .kw                    ; способ 3: контроллер клавиатуры
    mov al, 0xAD
    out 0x64, al
    call .kw
    mov al, 0xD0
    out 0x64, al
    call .ko
    in  al, 0x60
    mov bl, al
    call .kw
    mov al, 0xD1
    out 0x64, al
    call .kw
    mov al, bl
    or  al, 2
    out 0x60, al
    call .kw
    mov al, 0xAE
    out 0x64, al
    call a20_test
    test ax, ax
    jnz .ok
    mov si, msg_a20
    jmp die
.ok: ret
.kw: xor cx, cx
.l1: in al, 0x64
     test al, 2
     jz .d1
     loop .l1
.d1: ret
.ko: xor cx, cx
.l2: in al, 0x64
     test al, 1
     jnz .d2
     loop .l2
.d2: ret

; ------------------------- E820 -------------------------
e820_scan:
    mov di, E820_ADDR+4
    xor ebx, ebx
    xor bp, bp
.loop:
    mov eax, 0xE820
    mov edx, 0x534D4150         ; 'SMAP'
    mov ecx, 24
    mov [es:di+20], dword 1     ; ACPI 3.0 extended attrs
    clc
    int 0x15
    jc  .done
    cmp eax, 0x534D4150
    jne .fail
    cmp ecx, 20
    jb  .skip
    inc bp
    add di, 24
    cmp bp, 128
    jae .done
.skip:
    test ebx, ebx
    jnz .loop
.done:
    movzx eax, bp
    mov [E820_ADDR], eax
    ret
.fail:
    mov dword [E820_ADDR], 0
    ret

; ------------------- загрузка ядра в staging -------------------
load_kernel:
    mov dword [dap_lba],   KERNEL_LBA
    mov dword [dap_lba+4], 0
    mov word  [dap_seg],   STAGE_SEG
    mov word  [dap_off],   0
    mov cx, KERNEL_SECTORS
.loop:
    mov ax, cx                  ; порциями по 64 сектора (32 КиБ),
    cmp ax, 64                  ; выровнено -> не пересекаем 64К DMA-границу
    jbe .n
    mov ax, 64
.n: mov [dap_cnt], ax
    push cx
    mov si, dap
    mov ah, 0x42
    mov dl, [BOOTDRV_ADDR]
    clc
    int 0x13
    pop cx
    jc  .err
    movzx eax, word [dap_cnt]
    sub cx, ax
    add dword [dap_lba], eax
    adc dword [dap_lba+4], 0
    shl eax, 5                  ; секторы * 32 = приращение сегмента
    add [dap_seg], ax
    test cx, cx
    jnz .loop
    ret
.err:
    mov si, msg_disk
    jmp die

build_bootinfo:
    mov di, BOOTINFO_ADDR
    mov eax, BOOT_MAGIC
    stosd
    mov eax, 1                  ; version
    stosd
    movzx eax, byte [BOOTDRV_ADDR]
    stosd
    mov eax, [E820_ADDR]        ; count
    stosd
    mov eax, E820_ADDR+4        ; entries phys
    stosd
    mov eax, KERNEL_PHYS
    stosd
    mov eax, KERNEL_SECTORS*512
    stosd
    ret

puts:
    lodsb
    test al, al
    jz .r
    mov ah, 0x0E
    mov bx, 7
    int 0x10
    jmp puts
.r: ret
die:
    call puts
.h: cli
    hlt
    jmp .h

dap:
    db 0x10, 0
dap_cnt: dw 0
dap_off: dw 0
dap_seg: dw 0
dap_lba: dq 0

msg_a20  db 'A20 fail', 0
msg_disk db 'kernel read fail', 0

align 8
gdt:
    dq 0                                ; null
    dw 0xFFFF, 0x0000                   ; 0x08: code, base 0, limit 4G
    db 0x00, 0x9A, 0xCF, 0x00
    dw 0xFFFF, 0x0000                   ; 0x10: data
    db 0x00, 0x92, 0xCF, 0x00
gdt_end:
gdtr:
    dw gdt_end-gdt-1
    dd gdt

; ------------------------- protected mode -------------------------
use32
pm_entry:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, PM_STACK
    DBG 'P'

if defined CD_BOOT
    mov esi, CD_KERNEL_ADDR             ; BIOS уже загрузил всё в 0x7C00..
else
    mov esi, STAGE_SEG*16
end if
    mov edi, KERNEL_PHYS
    mov ecx, (KERNEL_SECTORS*512)/4
    cld
    rep movsd

    mov eax, BOOT_MAGIC
    mov ebx, BOOTINFO_ADDR
    jmp KERNEL_PHYS

rb STAGE2_BYTES-($-start)