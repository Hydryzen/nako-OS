
#define VGA_MEMORY ((volatile unsigned char*)0xB8000)
#define VGA_COLOR  0x0A

#define VGA_WIDTH  80
#define VGA_HEIGHT 25
#define INPUT_SIZE 128

struct idt_entry {
    unsigned short offset_low;
    unsigned short selector;
    unsigned char ist;
    unsigned char type_attr;
    unsigned short offset_mid;
    unsigned int offset_high;
    unsigned int zero;
} __attribute__((packed));

struct idtr {
    unsigned short limit;
    unsigned long long base;
} __attribute__((packed));

static struct idt_entry idt[256];

static int cursor_row = 0;
static int cursor_col = 0;
static void terminal_update_cursor(void);
static void serial_init(void);
static void serial_write_char(char c);
extern void load_idt(struct idtr *idtr);
extern void isr_divide_error(void);

void exception_handler(void);

/* ---------- TERMINAL ---------- */

static void vga_clear(void) {
    for (int i = 0; i < VGA_WIDTH * VGA_HEIGHT; i++) {
        VGA_MEMORY[i * 2] = ' ';
        VGA_MEMORY[i * 2 + 1] = VGA_COLOR;
    }

    cursor_row = 0;
    cursor_col = 0;
    terminal_update_cursor();
}

static void terminal_scroll(void) {
    for (int row = 1; row < VGA_HEIGHT; row++) {
        for (int col = 0; col < VGA_WIDTH; col++) {
            int dst = ((row - 1) * VGA_WIDTH + col) * 2;
            int src = (row * VGA_WIDTH + col) * 2;

            VGA_MEMORY[dst] = VGA_MEMORY[src];
            VGA_MEMORY[dst + 1] = VGA_MEMORY[src + 1];
        }
    }

    int start = (VGA_HEIGHT - 1) * VGA_WIDTH * 2;

    for (int i = 0; i < VGA_WIDTH; i++) {
        VGA_MEMORY[start + i * 2] = ' ';
        VGA_MEMORY[start + i * 2 + 1] = VGA_COLOR;
    }

    cursor_row = VGA_HEIGHT - 1;
}



static void terminal_putc(char c) {

    // COM1: serial output
    if (c == '\n') {
        serial_write_char('\r');
        serial_write_char('\n');
    }
    else if (c == '\b') {
        serial_write_char('\b');
        serial_write_char(' ');
        serial_write_char('\b');
    }
    else {
        serial_write_char(c);
    }

    // VGA: terminal output
    if (c == '\n') {
        cursor_row++;
        cursor_col = 0;
    }
    else if (c == '\b') {
        if (cursor_col > 0) {
            cursor_col--;
        }
        else if (cursor_row > 0) {
            cursor_row--;
            cursor_col = VGA_WIDTH - 1;
        }
        else {
            return;
        }

        int pos = (cursor_row * VGA_WIDTH + cursor_col) * 2;
        VGA_MEMORY[pos] = ' ';
        VGA_MEMORY[pos + 1] = VGA_COLOR;
        return;
    }
    else {
        int pos = (cursor_row * VGA_WIDTH + cursor_col) * 2;

        VGA_MEMORY[pos] = c;
        VGA_MEMORY[pos + 1] = VGA_COLOR;

        cursor_col++;
    }

    if (cursor_col >= VGA_WIDTH) {
        cursor_col = 0;
        cursor_row++;
    }

    if (cursor_row >= VGA_HEIGHT)
        terminal_scroll();

    terminal_update_cursor();
}


static void terminal_print(const char *text) {
    while (*text)
        terminal_putc(*text++);
}


/* ---------- CPU UTILITIES ---------- */

static void terminal_print_hex64(unsigned long long value) {
    const char hex[] = "0123456789ABCDEF";

    terminal_print("0x");

    for (int i = 60; i >= 0; i -= 4) {
        terminal_putc(hex[(value >> i) & 0xF]);
    }
}

static void cpu_get_vendor(char *vendor) {
    unsigned int eax, ebx, ecx, edx;

    __asm__ volatile (
        "cpuid"
        : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
        : "a"(0), "c"(0)
    );

    vendor[0] = ebx;
    vendor[1] = ebx >> 8;
    vendor[2] = ebx >> 16;
    vendor[3] = ebx >> 24;

    vendor[4] = edx;
    vendor[5] = edx >> 8;
    vendor[6] = edx >> 16;
    vendor[7] = edx >> 24;

    vendor[8] = ecx;
    vendor[9] = ecx >> 8;
    vendor[10] = ecx >> 16;
    vendor[11] = ecx >> 24;

    vendor[12] = '\0';
}

static unsigned long long cpu_read_cr0(void) {
    unsigned long long value;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(value));
    return value;
}

static unsigned long long cpu_read_cr3(void) {
    unsigned long long value;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(value));
    return value;
}

static unsigned long long cpu_read_cr4(void) {
    unsigned long long value;
    __asm__ volatile ("mov %%cr4, %0" : "=r"(value));
    return value;
}


/* ---------- KEYBOARD ---------- */

static inline unsigned char inb(unsigned short port) {
    unsigned char value;

    __asm__ volatile (
        "inb %1, %0"
        : "=a"(value)
        : "Nd"(port)
    );

    return value;
}

static inline void outb(unsigned short port, unsigned char value) {
    __asm__ volatile (
        "outb %0, %1"
        :
        : "a"(value), "Nd"(port)
    );
}


/* ---------- SERIAL PORT ---------- */

#define COM1 0x3F8

static void serial_init(void) {
    outb(COM1 + 1, 0x00); // Disable UART interrupts
    outb(COM1 + 3, 0x80); // Enable DLAB
    outb(COM1 + 0, 0x01); // Baud rate divisor: 1
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03); // 8 data bits, no parity, 1 stop bit
    outb(COM1 + 2, 0xC7); // Enable and clear FIFO
    outb(COM1 + 4, 0x0B); // Enable transmitter
}

static void serial_write_char(char c) {
    while (!(inb(COM1 + 5) & 0x20))
        ;

    outb(COM1, (unsigned char)c);
}


static void terminal_update_cursor(void) {
    unsigned short pos = cursor_row * VGA_WIDTH + cursor_col;

    outb(0x3D4, 0x0F);
    outb(0x3D5, (unsigned char)(pos & 0xFF));

    outb(0x3D4, 0x0E);
    outb(0x3D5, (unsigned char)(pos >> 8));
}

static const unsigned char keymap[128] = {
    [0x02]='1', [0x03]='2', [0x04]='3',
    [0x05]='4', [0x06]='5', [0x07]='6',
    [0x08]='7', [0x09]='8', [0x0A]='9',
    [0x0B]='0', [0x0E]='\b',

    [0x10]='q', [0x11]='w', [0x12]='e',
    [0x13]='r', [0x14]='t', [0x15]='y',
    [0x16]='u', [0x17]='i', [0x18]='o',
    [0x19]='p',

    [0x1C]='\n',

    [0x1E]='a', [0x1F]='s', [0x20]='d',
    [0x21]='f', [0x22]='g', [0x23]='h',
    [0x24]='j', [0x25]='k', [0x26]='l',

    [0x2C]='z', [0x2D]='x', [0x2E]='c',
    [0x2F]='v', [0x30]='b', [0x31]='n',
    [0x32]='m',

    [0x39]=' '
};

static char keyboard_getchar(void) {
    for (;;) {
        if (!(inb(0x64) & 1))
            continue;

        unsigned char scancode = inb(0x60);

        if (scancode & 0x80)
            continue;

        char c = keymap[scancode];

        if (c)
            return c;
    }
}

/* ---------- INPUT ---------- */

static void shell_readline(char *buffer, unsigned int size) {
    unsigned int i = 0;

    while (i < size - 1) {
        char c = keyboard_getchar();

        if (c == '\n') {
            buffer[i] = '\0';
            terminal_putc('\n');
            return;
        }

        if (c == '\b') {
            if (i > 0) {
                i--;
                terminal_putc('\b');
            }
            continue;
        }

        buffer[i++] = c;
        terminal_putc(c);
    }

    buffer[i] = '\0';
    terminal_putc('\n');
}

/* ---------- STRING UTILITIES ---------- */

static int str_equal(const char *a, const char *b) {
    while (*a && *b) {
        if (*a != *b)
            return 0;

        a++;
        b++;
    }

    return *a == *b;
}

/* ---------- SHELL ---------- */

static void shell_help(void) {
    terminal_print("Available commands:\n");
    terminal_print("  help  (h) - Show commands\n");
    terminal_print("  clear (c) - Clear terminal\n");
    terminal_print("  echo  (e) - Print text\n");
    terminal_print("  about     - System information\n");
    terminal_print("  cpu       - CPU information\n");
    terminal_print("  mem       - Memory information\n");
}

static void shell_about(void) {
    terminal_print("NAKO OS\n");
    terminal_print("Architecture: x86_64\n");
    terminal_print("Kernel: Nako Kernel\n");
    terminal_print("Terminal: VGA text mode\n");
}


static void shell_cpu(void) {
    char vendor[13];

    unsigned long long cr0 = cpu_read_cr0();
    unsigned long long cr3 = cpu_read_cr3();
    unsigned long long cr4 = cpu_read_cr4();

    cpu_get_vendor(vendor);

    terminal_print("CPU INFORMATION\n\n");

    terminal_print("Architecture: x86_64\n");

    terminal_print("Vendor: ");
    terminal_print(vendor);
    terminal_putc('\n');

    terminal_print("CR0: ");
    terminal_print_hex64(cr0);
    terminal_putc('\n');

    terminal_print("CR3: ");
    terminal_print_hex64(cr3);
    terminal_putc('\n');

    terminal_print("CR4: ");
    terminal_print_hex64(cr4);
    terminal_putc('\n');

    terminal_print("Paging: ");
    terminal_print((cr0 & (1ULL << 31)) ? "Enabled\n" : "Disabled\n");
}

static void shell_mem_entry(const char *name, unsigned long long entry) {
    terminal_print(name);
    terminal_print(": ");
    terminal_print_hex64(entry);
    terminal_putc('\n');

    terminal_print("  Present: ");
    terminal_print((entry & 1ULL) ? "Yes\n" : "No\n");

    terminal_print("  Writable: ");
    terminal_print((entry & (1ULL << 1)) ? "Yes\n" : "No\n");

    terminal_print("  User accessible: ");
    terminal_print((entry & (1ULL << 2)) ? "Yes\n" : "No\n");
}

static void shell_mem(void) {
    unsigned long long cr3 = cpu_read_cr3();

    unsigned long long *pml4 =
        (unsigned long long *)(cr3 & ~0xFFFULL);

    terminal_print("MEMORY INFORMATION\n\n");

    terminal_print("CR3: ");
    terminal_print_hex64(cr3);
    terminal_putc('\n');

    unsigned long long pml4_entry = pml4[0];

    shell_mem_entry("PML4[0]", pml4_entry);

    if (!(pml4_entry & 1ULL)) {
        terminal_print("\nNo PDPT mapped.\n");
        return;
    }

    unsigned long long pdpt_address =
        pml4_entry & 0x000FFFFFFFFFF000ULL;

    unsigned long long *pdpt =
        (unsigned long long *)pdpt_address;

    unsigned long long pdpt_entry = pdpt[0];

    shell_mem_entry("PDPT[0]", pdpt_entry);

    if (!(pdpt_entry & 1ULL)) {
        terminal_print("\nNo PD mapped.\n");
        return;
    }

    unsigned long long pd_address =
        pdpt_entry & 0x000FFFFFFFFFF000ULL;

    unsigned long long *pd =
        (unsigned long long *)pd_address;

    unsigned long long pd_entry = pd[0];

    shell_mem_entry("PD[0]", pd_entry);

    terminal_print("\nPage mapping: ");

    if (pd_entry & (1ULL << 7)) {
        terminal_print("2 MiB page\n");
    } else {
        terminal_print("Page table (PT) required\n");
    }
}

static void shell_execute(char *command) {
    while (*command == ' ')
        command++;

    if (*command == '\0')
        return;

    char *args = command;

    while (*args && *args != ' ')
        args++;

    if (*args) {
        *args++ = '\0';

        while (*args == ' ')
            args++;
    }

    if (str_equal(command, "help") || str_equal(command, "h")) {
        shell_help();
    }
    else if (str_equal(command, "clear") || str_equal(command, "c")) {
        vga_clear();
    }
    else if (str_equal(command, "about")) {
        shell_about();
    }
    else if (str_equal(command, "cpu")) {
        shell_cpu();
    }
    else if (str_equal(command, "mem")) {
    shell_mem();
    }
    else if (str_equal(command, "echo") || str_equal(command, "e")) {
        terminal_print(args);
        terminal_putc('\n');
    }
    else {
        terminal_print("Unknown command: ");
        terminal_print(command);
        terminal_putc('\n');
        terminal_print("Type 'help' for commands.\n");
    }
}


static void shell_run(void) {
    char command[INPUT_SIZE];

    for (;;) {
        terminal_print("nako> ");

        shell_readline(command, sizeof(command));

        shell_execute(command);
    }
}

/* ---------- IDT ---------- */

static void idt_set_gate(int vector, unsigned long long handler) {
    idt[vector].offset_low = handler & 0xFFFF;
    idt[vector].selector = 0x18;
    idt[vector].ist = 0;
    idt[vector].type_attr = 0x8E;
    idt[vector].offset_mid = (handler >> 16) & 0xFFFF;
    idt[vector].offset_high = (handler >> 32) & 0xFFFFFFFF;
    idt[vector].zero = 0;
}

/* ---------- KERNEL ---------- */

__attribute__((section(".text.entry"), used))
void kmain(void) {
    __asm__ volatile ("cli");

    serial_init();
    vga_clear();

    for (int i = 0; i < 256; i++) {
        idt[i].offset_low = 0;
        idt[i].selector = 0;
        idt[i].ist = 0;
        idt[i].type_attr = 0;
        idt[i].offset_mid = 0;
        idt[i].offset_high = 0;
        idt[i].zero = 0;
    }

    idt_set_gate(0, (unsigned long long)isr_divide_error);

    struct idtr idtr;
    idtr.limit = sizeof(idt) - 1;
    idtr.base = (unsigned long long)idt;

    load_idt(&idtr);

    terminal_print("Nako OS [x86_64]\n");
    terminal_print("Kernel initialized successfully.\n\n");
    terminal_print("[ OK ] Kernel loaded\n");
    terminal_print("[ OK ] IDT installed\n\n");
    terminal_print("Type 'help' to see commands.\n\n");

    shell_run();
}

/* ---------- EXCEPTIONS ---------- */

void exception_handler(void) {
    __asm__ volatile ("cli");

    vga_clear();

    terminal_print("NAKO KERNEL\n\n");
    terminal_print("[ ERROR ] CPU EXCEPTION\n");
    terminal_print("Divide Error (#DE)\n");

    for (;;)
        __asm__ volatile ("hlt");
}
