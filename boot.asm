
bits 16
org 0x7c00

MEMMAP_COUNT  equ 0x4FF0
MEMMAP_BUFFER equ 0x5000
MEMMAP_MAX    equ 32

start:
    cli

; --- SET UP A SAFE STACK AND SEGMENTS ---
    xor ax, ax

    mov ds, ax
    mov es, ax

    ; Preserve BIOS boot drive
    mov [boot_drive], dl

    mov ss, ax
    mov sp, 0x7000

    ; --- COLLECT BIOS MEMORY MAP ---
    call get_memory_map
    jc memory_map_error

    ; --- READ KERNEL USING BIOS LBA ---
    mov si, disk_packet
    mov ah, 0x42
    mov dl, [boot_drive]
    int 0x13
    jc disk_error
    ; --- ENABLE A20 ---
    in al, 0x92
    or al, 2
    out 0x92, al

    cli
    lgdt [gdt_descriptor]

    ; --- ENTER 32-BIT PROTECTED MODE ---
    mov eax, cr0
    or eax, 0x1
    mov cr0, eax
    jmp 0x08:protected_mode


; ==========================================
; BIOS E820 MEMORY MAP
; ==========================================

get_memory_map:
    xor ebx, ebx
    mov di, MEMMAP_BUFFER
    mov word [MEMMAP_COUNT], 0

.e820_next:

    ; Initialize extended attributes
    mov dword [es:di + 20], 1

    mov eax, 0xE820
    mov edx, 0x534D4150
    mov ecx, 24

    push es
    push di
    int 0x15
    pop di
    pop es

    jc .error

    cmp eax, 0x534D4150
    jne .error

    cmp ecx, 20
    jb .error

    inc word [MEMMAP_COUNT]
    add di, 24

    ; EBX = 0 means no more entries
    test ebx, ebx
    jz .success

    ; Prevent buffer overflow
    cmp word [MEMMAP_COUNT], MEMMAP_MAX
    jb .e820_next

.error:
    stc
    ret

.success:
    clc
    ret


; ==========================================
; ERRORS
; ==========================================

memory_map_error:
    mov ah, 0x0E
    mov al, 'M'
    int 0x10
    jmp $

disk_error:
    mov ah, 0x0E
    mov al, 'E'
    int 0x10
    jmp $


; ==========================================
; 32-BIT PROTECTED MODE
; ==========================================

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

    ; Identity-map the first 128 MiB using 2 MiB pages
    mov edi, 0x72000
    mov eax, 0x00000083
    mov ecx, 64

.map_pages:
    mov dword [edi], eax
    add eax, 0x00200000
    add edi, 8
    loop .map_pages
    ; Enable Long Mode
    mov ecx, 0xC0000080
    rdmsr
    or eax, 1 << 8
    wrmsr

    ; Enable Paging
    mov eax, cr0
    or eax, 0x80000000
    mov cr0, eax

    ; Enter Long Mode
    jmp dword 0x18:long_mode


; ==========================================
; 64-BIT LONG MODE
; ==========================================

bits 64

long_mode:
    mov ax, 0x20
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax

    mov rsp, 0x90000
    and rsp, -16
    push 0

    ; Copy kernel to 1 MiB
    mov rsi, 0x10000
    mov rdi, 0x100000
    mov rcx, KERNEL_SECTORS * 512 / 8
    rep movsq

    jmp 0x100000


; ==========================================
; GDT
; ==========================================

gdt_start:
    dq 0x0000000000000000
    dq 0x00CF9A000000FFFF
    dq 0x00CF92000000FFFF
    dq 0x00A99A000000FFFF
    dq 0x00CF92000000FFFF

gdt_end:

gdt_descriptor:
    dw gdt_end - gdt_start - 1
    dd gdt_start

disk_packet:
    db 0x10                 ; Packet size
    db 0                    ; Reserved
    dw KERNEL_SECTORS       ; Number of sectors
    dw 0x0000               ; Buffer offset
    dw 0x1000               ; Buffer segment (physical 0x10000)
    dq 1                    ; Starting LBA (sector after bootloader)
    
boot_drive db 0

times 510-($-$$) db 0
dw 0xAA55
