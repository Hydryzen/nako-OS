
bits 64
section .text

global load_idt
global isr_divide_error

extern exception_handler

load_idt:
    lidt [rdi]
    ret

isr_divide_error:
    cld

    ; Alinear la pila para la llamada a C
    and rsp, -16

    ; Ejecutar el manejador
    call exception_handler

.hang:
    cli
    hlt
    jmp .hang
