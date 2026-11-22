format ELF

KERNEL_VBASE equ 0xC0000000

section '.text.boot' executable align 16
public _start
extrn kmain
extrn __bss_start
extrn __bss_end

_start:
    cli
    cld
    mov ebp, eax                        ; magic
    mov esi, ebx                        ; phys boot_info
    mov esp, boot_stack_top - KERNEL_VBASE

    ; ---- обнуляем .bss по ФИЗИЧЕСКИМ адресам ----
    mov edi, __bss_start
    sub edi, KERNEL_VBASE
    mov ecx, __bss_end
    sub ecx, __bss_start
    shr ecx, 2
    xor eax, eax
    rep stosd

    mov [boot_magic - KERNEL_VBASE], ebp
    mov [boot_info  - KERNEL_VBASE], esi

    ; ---- одна таблица страниц: первые 4 МиБ ----
    mov edi, boot_pt - KERNEL_VBASE
    mov eax, 3                          ; phys 0 | PRESENT | RW
    mov ecx, 1024
.pt:
    mov [edi], eax
    add eax, 0x1000
    add edi, 4
    loop .pt

    mov edi, boot_pd - KERNEL_VBASE
    xor eax, eax
    mov ecx, 1024
    rep stosd

    mov eax, boot_pt - KERNEL_VBASE
    or  eax, 3
    mov [boot_pd - KERNEL_VBASE],          eax   ; PDE[0]
    mov [boot_pd - KERNEL_VBASE + 768*4],  eax   ; PDE[768] = 0xC0000000

    ; temporary ACPI mapping window: 0xC0800000 .. 0xC0BFFFFF
    mov eax, acpi_pt - KERNEL_VBASE
    or  eax, 3
    mov [boot_pd - KERNEL_VBASE + 770*4],  eax   ; PDE[770]

    mov eax, boot_pd - KERNEL_VBASE
    mov cr3, eax
    mov eax, cr0
    or  eax, 0x80000000
    mov cr0, eax

    mov eax, .higher
    jmp eax                             ; прыжок в higher half

.higher:
    mov esp, boot_stack_top
    mov dword [boot_pd], 0              ; убираем identity-маппинг
    mov eax, cr3                        ; полный сброс TLB
    mov cr3, eax

    push dword [boot_info]
    push dword [boot_magic]
    call kmain
.hang:
    cli
    hlt
    jmp .hang

section '.bss.boot' writeable align 4096

align 4096
boot_pd:        rb 4096

align 4096
boot_pt:        rb 4096

align 4096
public acpi_pt
acpi_pt:        rb 4096

align 16
boot_stack:     rb 16384
boot_stack_top:
boot_magic:     rd 1
boot_info:      rd 1