# Nako OS

A minimal, experimental 64-bit bare-metal operating system written from scratch in C and x86_64 Assembly.

![Nako OS Screenshot](nako%20OS.png)

## Features

- **64-bit Long Mode:** Bootloader transitions from 16-bit real mode to 64-bit long mode.
- **Custom Page Tables:** Identity maps the first 2 MiB of memory.
- **VGA Terminal:** Custom text-mode driver with scrolling and hardware cursor support.
- **PS/2 Keyboard Driver:** Basic keyboard input through direct hardware polling via I/O ports.
- **Serial Output:** COM1 driver for debugging.
- **Interactive Shell:** Commands for `help`, `clear`, `about`, `cpu`, `mem`, and `echo`.
- **Hardware Introspection:** Reads CPU information through CPUID, control registers (`CR0`, `CR3`, `CR4`), and the initial page-table hierarchy.

## Build Instructions

Requires `gcc`, `ld`, `nasm`, and `qemu-system-x86_64`.

```bash
make clean
make
make run
