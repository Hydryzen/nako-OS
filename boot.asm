bits 16
org 0x7c00

start:
    cli                     ; Disable interrupts
    
    ; --- SET UP A SAFE STACK ---
    mov ax, 0x0000
    mov ss, ax
    mov sp, 0x7000
    ; (Removed the sti here!)

    xor ax, ax
    mov ds, ax

    ; --- READ KERNEL ---
    mov ax, 0x1000
    mov es, ax              ; ES:BX = 0x1000:0x0000 = physical 0x10000
    xor bx, bx
    mov ah, 0x02
    mov al, KERNEL_SECTORS  ; Passed from Makefile
    mov ch, 0
    mov cl, 2
    mov dh, 0
    int 0x13
    jc disk_error

    ; Enable A20 line
    in al, 0x92
    or al, 2
    out 0x92, al

    cli                     ; Ensure interrupts stay off
    lgdt [gdt_descriptor]

    ; --- ENTER 32-BIT PROTECTED MODE ---
    mov eax, cr0
    or eax, 0x1
    mov cr0, eax
    jmp 0x08:protected_mode

disk_error:
    mov ah, 0x0E
    mov al, 'E'
    int 0x10
    jmp $

bits 32
protected_mode:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax

    ; Enable PAE
    mov eax, cr4
    or eax, 1 << 5
    mov cr4, eax

    ; Build Page Tables
    mov edi, 0x70000
    mov cr3, edi
    xor eax, eax
    mov ecx, 4096
    rep stosd

    mov dword [0x70000], 0x71003
    mov dword [0x71000], 0x72003
    mov dword [0x72000], 0x000083

    ; Enable Long Mode
    mov ecx, 0xC0000080
    rdmsr
    or eax, 1 << 8
    wrmsr

    ; Enable Paging
    mov eax, cr0
    or eax, 0x80000000
    mov cr0, eax

    ; --- JUMP TO 64-BIT LONG MODE ---
    jmp dword 0x18:long_mode

bits 64
long_mode:
    mov ax, 0x20            ; Load 64-bit Data segment
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax

    mov rsp, 0x90000
    and rsp, -16
    push 0

    mov rsi, 0x10000
    mov rdi, 0x100000
    mov rcx, KERNEL_SECTORS * 512 / 8
    rep movsq

    jmp 0x100000

; GDT
gdt_start:
    dq 0x0000000000000000 ; 0x00: Null
    dq 0x00CF9A000000FFFF ; 0x08: 32-bit Code
    dq 0x00CF92000000FFFF ; 0x10: 32-bit Data
    dq 0x00A99A000000FFFF ; 0x18: 64-bit Code
    dq 0x00CF92000000FFFF ; 0x20: 64-bit Data
gdt_end:

gdt_descriptor:
    dw gdt_end - gdt_start - 1
    dd gdt_start

times 510-($-$$) db 0
dw 0xAA55