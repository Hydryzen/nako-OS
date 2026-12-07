# Nako OS

A hyper-optimized, 64-bit bare-metal operating system written from scratch in C and x86_64 Assembly.
![Nako OS Screenshot](screenshot.png)

## Features
- **64-bit Long Mode:** Bootloader transitions from 16-bit real mode to 64-bit long mode.
- **Custom Page Tables:** Identity maps the first 2MB of memory.
- **VGA Terminal:** Custom text-mode driver with scrolling and hardware cursor support.
- **PS/2 Keyboard Driver:** Direct hardware polling via I/O ports.
- **Serial Output:** COM1 driver for debugging.
- **Interactive Shell:** Commands for `help`, `clear`, `about`, `cpu`, `mem`, and `echo`.
- **Hardware Introspection:** Reads CPU registers (`CR0`, `CR3`, `CR4`), CPUID, and page tables directly from the hardware.
- **Hyper-Optimized:** Uses the `hlt` instruction when idle to consume 0% CPU.

## Build Instructions
Requires `gcc`, `ld`, `nasm`, and `qemu-system-x86_64`.

```bash
make clean
make
make run
