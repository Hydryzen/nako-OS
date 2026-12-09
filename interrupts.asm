
bits 64
section .text

global load_idt
global isr_divide_error
global isr_page_fault
global irq0_stub
global irq1_stub

extern page_fault_handler
extern exception_handler
extern irq0_handler
extern irq1_handler

load_idt:
    lidt [rdi]
    ret

isr_divide_error:
    cld
    and rsp, -16
    call exception_handler

.divide_hang:
    cli
    hlt
    jmp .divide_hang

isr_page_fault:
    cld

    mov rdi, cr2
    mov rsi, [rsp]
    add rsp, 8
    and rsp, -16

    call page_fault_handler

.page_fault_hang:
    cli
    hlt
    jmp .page_fault_hang

%macro IRQ_STUB 2
%1:
    cld

    push rax
    push rbx
    push rcx
    push rdx
    push rbp
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15

    mov r12, rsp
    and rsp, -16
    call %2
    mov rsp, r12

    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbp
    pop rdx
    pop rcx
    pop rbx
    pop rax

    iretq
%endmacro

IRQ_STUB irq0_stub, irq0_handler
IRQ_STUB irq1_stub, irq1_handler
