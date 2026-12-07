all: os.img

kernel.o: kernel.c
	gcc -m64 -ffreestanding -O3 -fno-pie -fno-pic -fno-stack-protector -mno-sse -mno-sse2 -mno-red-zone -fno-builtin -nostdlib -fcf-protection=none -c kernel.c -o kernel.o
interrupts.o: interrupts.asm
	nasm -f elf64 interrupts.asm -o interrupts.o

kernel.bin: kernel.o interrupts.o linker.ld
	ld -m elf_x86_64 -T linker.ld --oformat binary -nostdlib kernel.o interrupts.o -o kernel.bin

boot.bin: boot.asm kernel.bin
	SECTORS=$$(stat -c%s kernel.bin | awk '{print int(($$1 + 511) / 512)}'); \
	echo "Kernel is $$SECTORS sectors."; \
	nasm -f bin -dKERNEL_SECTORS=$$SECTORS boot.asm -o boot.bin

os.img: boot.bin kernel.bin
	cat boot.bin kernel.bin > os.img

run: os.img
	qemu-system-x86_64 -fda os.img -no-reboot -no-shutdown

clean:
	rm -f *.o *.bin *.img

.PHONY: all run clean