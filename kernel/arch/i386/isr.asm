format ELF

section '.text' executable
extrn isr_handler

macro ISR_NOERR lbl, vec {
public lbl
lbl:
    push dword 0
    push dword vec
    jmp isr_common
}

macro ISR_ERR lbl, vec {
public lbl
lbl:
    push dword vec
    jmp isr_common
}

ISR_NOERR isr0,  0
ISR_NOERR isr1,  1
ISR_NOERR isr2,  2
ISR_NOERR isr3,  3
ISR_NOERR isr4,  4
ISR_NOERR isr5,  5
ISR_NOERR isr6,  6
ISR_NOERR isr7,  7
ISR_ERR   isr8,  8
ISR_NOERR isr9,  9
ISR_ERR   isr10, 10
ISR_ERR   isr11, 11
ISR_ERR   isr12, 12
ISR_ERR   isr13, 13
ISR_ERR   isr14, 14
ISR_NOERR isr15, 15
ISR_NOERR isr16, 16
ISR_ERR   isr17, 17
ISR_NOERR isr18, 18
ISR_NOERR isr19, 19
ISR_NOERR isr20, 20
ISR_ERR   isr21, 21
ISR_NOERR isr22, 22
ISR_NOERR isr23, 23
ISR_NOERR isr24, 24
ISR_NOERR isr25, 25
ISR_NOERR isr26, 26
ISR_NOERR isr27, 27
ISR_NOERR isr28, 28
ISR_ERR   isr29, 29
ISR_ERR   isr30, 30
ISR_NOERR isr31, 31

public irq1
irq1:
    push dword 0
    push dword 0x21
    jmp isr_common

public irq12
irq12:
    push dword 0
    push dword 0x2C
    jmp isr_common
    
isr_common:
    pusha

    xor eax, eax
    mov ax, ds
    push eax
    mov ax, es
    push eax
    mov ax, fs
    push eax
    mov ax, gs
    push eax

    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    mov eax, esp
    push eax
    call isr_handler
    add esp, 4

    pop eax
    mov gs, ax
    pop eax
    mov fs, ax
    pop eax
    mov es, ax
    pop eax
    mov ds, ax

    popa
    add esp, 8
    iret

public isr_table
isr_table:
    dd isr0,  isr1,  isr2,  isr3,  isr4,  isr5,  isr6,  isr7
    dd isr8,  isr9,  isr10, isr11, isr12, isr13, isr14, isr15
    dd isr16, isr17, isr18, isr19, isr20, isr21, isr22, isr23
    dd isr24, isr25, isr26, isr27, isr28, isr29, isr30, isr31