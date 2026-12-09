# Nako OS

A minimal, experimental 64-bit bare-metal operating system written from scratch in C and x86-64 Assembly.

![Nako OS Screenshot](nako%20OS.png)

## Features

- **64-bit Long Mode:** Bootloader transitions from 16-bit real mode to 64-bit long mode.
- **Memory Management:** Custom page tables identity-map the first 128 MiB of physical memory using 2 MiB pages.
- **VGA Terminal:** Custom text-mode driver with scrolling and hardware cursor support.
- **PS/2 Keyboard Driver:** Interrupt-driven keyboard input using IRQ1 and a keyboard ring buffer.
- **Interrupt Handling:** Custom IDT, remapped PIC, and assembly interrupt handlers.
- **PIT Timer:** Programmable Interval Timer configured to generate periodic IRQ0 interrupts.
- **CPU Introspection:** Reads processor information through CPUID and inspects control registers (`CR0`, `CR3`, `CR4`).
- **Serial Output:** COM1 serial driver for debugging.
- **Interactive Shell:** Commands including `help`, `clear`, `about`, `cpu`, `mem`, `memmap`, `pmmt`, `vmmt`, `disk`, `ls`, and `echo`.
- **ATA PIO Driver:** Reads sectors from an IDE-compatible disk.
- **exFAT Support:** Reads directory and filesystem information from an exFAT volume.

## Build Requirements

The following tools are required:

- GCC
- GNU binutils (`ld`)
- NASM
- QEMU (`qemu-system-x86_64`)
- exFAT utilities (`mkfs.exfat`, provided by `exfatprogs`)
- `make`

On Ubuntu or Debian, install them with:

```bash
sudo apt update
sudo apt install build-essential nasm qemu-system-x86 exfatprogs
```

## Build and Run

Clone the repository:

```bash
git clone https://github.com/Hydryzen/nako-OS.git
cd nako-OS
```

Build the operating system:

```bash
make
```

Run it in QEMU:

```bash
make run
```

QEMU runs `os.img` as a raw IDE hard disk image.

## Project Status

Nako OS is an experimental operating system under active development. Some hardware and filesystem functionality is still limited; exFAT support is currently read-only.
