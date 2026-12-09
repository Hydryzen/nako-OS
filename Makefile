
all: os.img

kernel.o: kernel.c
	gcc -m64 -ffreestanding -O3 -fno-pie -fno-pic -fno-stack-protector -mno-sse -mno-sse2 -mno-red-zone -fno-builtin -nostdlib -fcf-protection=none -c kernel.c -o kernel.o

interrupts.o: interrupts.asm
	nasm -f elf64 interrupts.asm -o interrupts.o

kernel.bin: kernel.o interrupts.o linker.ld
	ld -m elf_x86_64 -T linker.ld -Map=kernel.map --oformat binary -nostdlib kernel.o interrupts.o -o kernel.bin

boot.bin: boot.asm kernel.bin
	SECTORS=$$(stat -c%s kernel.bin | awk '{print int(($$1 + 511) / 512)}'); \
	echo "Kernel is $$SECTORS sectors."; \
	nasm -f bin -dKERNEL_SECTORS=$$SECTORS boot.asm -o boot.bin

# Create an empty exFAT volume only if it doesn't exist.
exfat-volume.img:
	truncate -s 63M $@
	mkfs.exfat -L NAKO $@

# Combine the kernel and persistent filesystem.
os.img: boot.bin kernel.bin exfat-volume.img
	cat boot.bin kernel.bin > os.img
	truncate -s $$((2048 * 512 + $$(stat -c%s exfat-volume.img))) os.img
	dd if=exfat-volume.img of=os.img bs=512 seek=2048 conv=notrunc status=none

run: os.img
	qemu-system-x86_64 -drive file=os.img,format=raw,if=ide -boot c -no-reboot -no-shutdown

clean:
	rm -f *.o *.bin

.PHONY: all run clean
