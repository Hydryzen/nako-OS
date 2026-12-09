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

extern char __kernel_end;

#define MEMMAP_COUNT_ADDRESS  0x4FF0
#define MEMMAP_BUFFER_ADDRESS 0x5000
#define MEMMAP_MAX_ENTRIES    32

struct memory_map_entry {
    unsigned long long base;
    unsigned long long length;
    unsigned int type;
    unsigned int attributes;
} __attribute__((packed));

/* ---------- PHYSICAL MEMORY MANAGER ---------- */
#define PMM_PAGE_SIZE       4096ULL
#define PMM_MAX_ADDRESS     0x08000000ULL
#define PMM_MAX_PAGES       32768
#define PMM_MAX_ORDER       15
#define PMM_NONE            0xFFFF

enum pmm_page_state {
    PMM_PAGE_UNMANAGED = 0,
    PMM_PAGE_FREE_HEAD,
    PMM_PAGE_FREE_TAIL,
    PMM_PAGE_ALLOC_HEAD,
    PMM_PAGE_ALLOC_TAIL,
    PMM_PAGE_RESERVED
};

struct pmm_page {
    unsigned short next;
    unsigned short prev;
    unsigned char order;
    unsigned char state;
};

static struct pmm_page pmm_pages[PMM_MAX_PAGES];
static unsigned short pmm_free_list[PMM_MAX_ORDER + 1];

static unsigned int pmm_free_pages = 0;
static unsigned int pmm_managed_pages = 0;


/* ---------- PMM INTERNAL FUNCTIONS ---------- */

static void pmm_mark_block(
    unsigned int page_index,
    unsigned int order,
    int allocated
) {
    unsigned int count = 1U << order;

    unsigned char head = allocated
        ? PMM_PAGE_ALLOC_HEAD : PMM_PAGE_FREE_HEAD;
    unsigned char tail = allocated
        ? PMM_PAGE_ALLOC_TAIL : PMM_PAGE_FREE_TAIL;

    pmm_pages[page_index].state = head;
    pmm_pages[page_index].order = order;
    pmm_pages[page_index].next = PMM_NONE;
    pmm_pages[page_index].prev = PMM_NONE;

    for (unsigned int i = 1; i < count; i++) {
        pmm_pages[page_index + i].state = tail;
        pmm_pages[page_index + i].order = 0;
        pmm_pages[page_index + i].next = PMM_NONE;
        pmm_pages[page_index + i].prev = PMM_NONE;
    }
}


static void pmm_insert_free_block(
    unsigned int page_index,
    unsigned int order
) {
    unsigned short old_head = pmm_free_list[order];

    pmm_pages[page_index].prev = PMM_NONE;
    pmm_pages[page_index].next = old_head;

    if (old_head != PMM_NONE)
        pmm_pages[old_head].prev = page_index;

    pmm_free_list[order] = page_index;
}


static void pmm_remove_free_block(
    unsigned int page_index,
    unsigned int order
) {
    unsigned short prev = pmm_pages[page_index].prev;
    unsigned short next = pmm_pages[page_index].next;

    if (prev != PMM_NONE)
        pmm_pages[prev].next = next;
    else
        pmm_free_list[order] = next;

    if (next != PMM_NONE)
        pmm_pages[next].prev = prev;

    pmm_pages[page_index].next = PMM_NONE;
    pmm_pages[page_index].prev = PMM_NONE;
}


static void pmm_add_block(
    unsigned int page_index,
    unsigned int order
) {
    unsigned int count = 1U << order;

    pmm_mark_block(page_index, order, 0);
    pmm_insert_free_block(page_index, order);

    pmm_free_pages += count;
    pmm_managed_pages += count;
}


static unsigned long long pmm_alloc(unsigned int requested_order) {
    if (requested_order > PMM_MAX_ORDER)
        return 0;

    unsigned int found_order = requested_order;

    while (found_order <= PMM_MAX_ORDER &&
           pmm_free_list[found_order] == PMM_NONE)
        found_order++;

    if (found_order > PMM_MAX_ORDER)
        return 0;

    unsigned int page_index = pmm_free_list[found_order];

    pmm_remove_free_block(page_index, found_order);

    while (found_order > requested_order) {
        found_order--;

        unsigned int buddy_index =
            page_index + (1U << found_order);

        pmm_mark_block(buddy_index, found_order, 0);
        pmm_insert_free_block(buddy_index, found_order);
    }

    pmm_mark_block(page_index, requested_order, 1);
    pmm_free_pages -= 1U << requested_order;

    return (unsigned long long)page_index * PMM_PAGE_SIZE;
}


static int pmm_free(unsigned long long address) {
    if (address & (PMM_PAGE_SIZE - 1))
        return 0;

    if (address >= PMM_MAX_ADDRESS)
        return 0;

    unsigned int page_index = address / PMM_PAGE_SIZE;

    if (pmm_pages[page_index].state != PMM_PAGE_ALLOC_HEAD)
        return 0;

    unsigned int order = pmm_pages[page_index].order;

    if (order > PMM_MAX_ORDER)
        return 0;

    unsigned int released_pages = 1U << order;

    if (released_pages > PMM_MAX_PAGES - page_index ||
        (page_index & (released_pages - 1)))
        return 0;

    for (unsigned int i = 1; i < released_pages; i++) {
        if (pmm_pages[page_index + i].state != PMM_PAGE_ALLOC_TAIL)
            return 0;
    }

    pmm_mark_block(page_index, order, 0);
    pmm_free_pages += released_pages;

    while (order < PMM_MAX_ORDER) {
        unsigned int buddy_index =
            page_index ^ (1U << order);

        if (buddy_index >= PMM_MAX_PAGES)
            break;

        struct pmm_page *buddy = &pmm_pages[buddy_index];

        if (buddy->state != PMM_PAGE_FREE_HEAD ||
            buddy->order != order)
            break;

        pmm_remove_free_block(buddy_index, order);

        if (buddy_index < page_index)
            page_index = buddy_index;

        order++;
        pmm_mark_block(page_index, order, 0);
    }

    pmm_insert_free_block(page_index, order);
    return 1;
}


static int pmm_validate(void) {
    unsigned int listed_pages = 0;
    unsigned int listed_blocks = 0;

    for (unsigned int order = 0;
         order <= PMM_MAX_ORDER;
         order++) {

        unsigned short previous = PMM_NONE;
        unsigned short current = pmm_free_list[order];
        unsigned int traversed = 0;

        while (current != PMM_NONE) {
            if (current >= PMM_MAX_PAGES ||
                ++traversed > PMM_MAX_PAGES)
                return 0;

            struct pmm_page *page = &pmm_pages[current];
            unsigned int block_pages = 1U << order;

            if (page->state != PMM_PAGE_FREE_HEAD ||
                page->order != order ||
                page->prev != previous ||
                (current & (block_pages - 1)) ||
                block_pages > PMM_MAX_PAGES - current)
                return 0;

            for (unsigned int i = 1; i < block_pages; i++) {
                if (pmm_pages[current + i].state != PMM_PAGE_FREE_TAIL)
                    return 0;
            }

            listed_pages += block_pages;
            listed_blocks++;

            previous = current;
            current = page->next;
        }
    }

    unsigned int free_heads = 0;
    unsigned int free_tails = 0;
    unsigned int managed_pages = 0;

    for (unsigned int i = 0; i < PMM_MAX_PAGES; i++) {
        switch (pmm_pages[i].state) {
            case PMM_PAGE_FREE_HEAD:
                free_heads++;
                managed_pages++;
                break;

            case PMM_PAGE_FREE_TAIL:
                free_tails++;
                managed_pages++;
                break;

            case PMM_PAGE_ALLOC_HEAD:
            case PMM_PAGE_ALLOC_TAIL:
                managed_pages++;
                break;
        }
    }

    if (listed_blocks != free_heads ||
        listed_pages != pmm_free_pages ||
        listed_pages < listed_blocks ||
        listed_pages - listed_blocks != free_tails ||
        managed_pages != pmm_managed_pages)
        return 0;

    return 1;
}
/* ---------- PMM TEST ---------- */

static void terminal_print(const char *text);

static void shell_pmmt(void) {
    const unsigned int orders[5] = {0, 0, 1, 2, 3};

    unsigned long long blocks[5] = {0};
    unsigned int initial_free = pmm_free_pages;

    terminal_print("PMM ALLOCATOR TEST\n\n");

    if (!pmm_validate()) {
        terminal_print("[ FAIL ] Initial PMM validation\n");
        return;
    }

    /* Allocate blocks of different orders. */

    for (unsigned int i = 0; i < 5; i++) {
        blocks[i] = pmm_alloc(orders[i]);

        if (blocks[i] == 0) {
            terminal_print("[ FAIL ] Allocation failed\n");
            goto cleanup;
        }

        unsigned long long alignment =
            PMM_PAGE_SIZE << orders[i];

        if (blocks[i] & (alignment - 1)) {
            terminal_print("[ FAIL ] Incorrect alignment\n");
            goto cleanup;
        }
    }

    terminal_print("[ OK ] Allocations and alignment\n");

    /* Check that allocations do not overlap. */

    for (unsigned int i = 0; i < 5; i++) {
        unsigned long long size_i =
            PMM_PAGE_SIZE << orders[i];

        for (unsigned int j = i + 1; j < 5; j++) {
            unsigned long long size_j =
                PMM_PAGE_SIZE << orders[j];

            if (blocks[i] < blocks[j] + size_j &&
                blocks[j] < blocks[i] + size_i) {
                terminal_print("[ FAIL ] Overlapping allocations\n");
                goto cleanup;
            }
        }
    }

    terminal_print("[ OK ] No overlapping allocations\n");

    /* Verify free-page accounting. */

    if (pmm_free_pages != initial_free - 16) {
        terminal_print("[ FAIL ] Incorrect free-page count\n");
        goto cleanup;
    }

    terminal_print("[ OK ] Free-page accounting\n");

    /* Invalid allocation order must fail. */

    if (pmm_alloc(PMM_MAX_ORDER + 1) != 0) {
        terminal_print("[ FAIL ] Invalid allocation order accepted\n");
        goto cleanup;
    }

    /* Unaligned addresses must be rejected. */

    if (pmm_free(blocks[0] + 1) != 0) {
        terminal_print("[ FAIL ] Unaligned free accepted\n");
        goto cleanup;
    }

    /* Check the free lists after allocation. */

    if (!pmm_validate()) {
        terminal_print("[ FAIL ] Free-list validation after allocation\n");
        goto cleanup;
    }

    terminal_print("[ OK ] Free-list validation after allocation\n");

    /* Release the first block. */

    unsigned long long first_address = blocks[0];

    if (!pmm_free(first_address)) {
        terminal_print("[ FAIL ] First free operation\n");
        goto cleanup;
    }

    blocks[0] = 0;

    /* A second free of the same block must fail. */

    if (pmm_free(first_address) != 0) {
        terminal_print("[ FAIL ] Duplicate free accepted\n");
        goto cleanup;
    }

    terminal_print("[ OK ] Invalid and duplicate frees rejected\n");

    /* Release the remaining blocks. */

    for (unsigned int i = 1; i < 5; i++) {
        if (!pmm_free(blocks[i])) {
            terminal_print("[ FAIL ] Free operation\n");
            goto cleanup;
        }

        blocks[i] = 0;
    }

    /* All pages must have been restored. */

    if (pmm_free_pages != initial_free) {
        terminal_print("[ FAIL ] Free-page count not restored\n");
        return;
    }

    if (!pmm_validate()) {
        terminal_print("[ FAIL ] Final free-list validation\n");
        return;
    }

    terminal_print("[ OK ] Buddy coalescing and final validation\n");
    terminal_print("\nAll PMM tests passed.\n");
    return;

cleanup:
    for (unsigned int i = 0; i < 5; i++) {
        if (blocks[i] != 0)
            pmm_free(blocks[i]);
    }
}


/* ---------- PMM INITIALIZATION ---------- */

static int pmm_init(void) {
    volatile unsigned short *count_ptr =
        (volatile unsigned short *)MEMMAP_COUNT_ADDRESS;

    volatile struct memory_map_entry *entries =
        (volatile struct memory_map_entry *)MEMMAP_BUFFER_ADDRESS;

    unsigned int count = *count_ptr;

    if (count == 0 || count > MEMMAP_MAX_ENTRIES)
        return 0;

    /* Initialize every page descriptor. */

    for (unsigned int i = 0; i < PMM_MAX_PAGES; i++) {
        pmm_pages[i].next = PMM_NONE;
        pmm_pages[i].prev = PMM_NONE;
        pmm_pages[i].order = 0;
        pmm_pages[i].state = PMM_PAGE_RESERVED;
    }

    /* Initialize all buddy free lists. */

    for (unsigned int i = 0; i <= PMM_MAX_ORDER; i++)
        pmm_free_list[i] = PMM_NONE;

    pmm_free_pages = 0;
    pmm_managed_pages = 0;

    /*
     * Reserve low memory and everything occupied by the kernel.
     * __kernel_end is page-aligned by linker.ld.
     */

    unsigned long long kernel_end =
        (unsigned long long)&__kernel_end;

    unsigned long long reserved_limit = 0x200000ULL;

    if (kernel_end > reserved_limit)
        reserved_limit = kernel_end;

    /* Process each E820 memory region. */

    for (unsigned int i = 0; i < count; i++) {
        unsigned long long base = entries[i].base;
        unsigned long long length = entries[i].length;
        unsigned int type = entries[i].type;
        unsigned int attributes = entries[i].attributes;

        /* Only enabled, usable RAM is eligible. */

        if (type != 1 || !(attributes & 1U))
            continue;

        if (length == 0)
            continue;

        /* Reject overflowing address ranges. */

        unsigned long long end = base + length;

        if (end < base)
            continue;

        /* Clip the region to our supported address range. */

        if (base >= PMM_MAX_ADDRESS)
            continue;

        if (end > PMM_MAX_ADDRESS)
            end = PMM_MAX_ADDRESS;

        /* Exclude reserved low memory and the kernel. */

        if (base < reserved_limit)
            base = reserved_limit;

        /* Align inward to complete 4 KiB pages. */

        base = (base + PMM_PAGE_SIZE - 1) & ~(PMM_PAGE_SIZE - 1);
        end &= ~(PMM_PAGE_SIZE - 1);

        if (base >= end)
            continue;

        unsigned int first_page =
            (unsigned int)(base / PMM_PAGE_SIZE);

        unsigned int remaining_pages =
            (unsigned int)((end - base) / PMM_PAGE_SIZE);

        /* Divide the region into aligned power-of-two blocks. */

        while (remaining_pages > 0) {
            unsigned int order = PMM_MAX_ORDER;

            while (order > 0) {
                unsigned int block_pages = 1U << order;

                if (block_pages <= remaining_pages &&
                    (first_page & (block_pages - 1)) == 0)
                    break;

                order--;
            }

            pmm_add_block(first_page, order);

            unsigned int added_pages = 1U << order;

            first_page += added_pages;
            remaining_pages -= added_pages;
        }
    }

    return pmm_free_pages > 0;
}

static struct idt_entry idt[256];
static int cursor_row = 0;
static int cursor_col = 0;
static void terminal_update_cursor(void);
static void serial_init(void);
static void serial_write_char(char c);
extern void load_idt(struct idtr *idtr);
extern void isr_divide_error(void);
void exception_handler(void);
extern void isr_page_fault(void);

/* ---------- TERMINAL ---------- */

#define TERMINAL_HISTORY_LINES 100

static char terminal_history[TERMINAL_HISTORY_LINES][VGA_WIDTH];
static unsigned long long terminal_line = 0;
static unsigned int terminal_view_offset = 0;
static int terminal_column = 0;

static void terminal_clear_line(unsigned long long line) {
    unsigned int index = line % TERMINAL_HISTORY_LINES;

    for (int col = 0; col < VGA_WIDTH; col++)
        terminal_history[index][col] = ' ';
}

static void terminal_render(void) {
    unsigned long long oldest =
        terminal_line >= TERMINAL_HISTORY_LINES
        ? terminal_line - TERMINAL_HISTORY_LINES + 1
        : 0;

    unsigned long long bottom =
        terminal_line >= VGA_HEIGHT - 1
        ? terminal_line - (VGA_HEIGHT - 1)
        : 0;

    unsigned int max_offset = (unsigned int)(bottom - oldest);

    if (terminal_view_offset > max_offset)
        terminal_view_offset = max_offset;

    unsigned long long top = bottom - terminal_view_offset;

    for (int row = 0; row < VGA_HEIGHT; row++) {
        unsigned long long line = top + row;
        unsigned int dst = row * VGA_WIDTH * 2;

        for (int col = 0; col < VGA_WIDTH; col++) {
            char c = ' ';

            if (line >= oldest && line <= terminal_line)
                c = terminal_history[line % TERMINAL_HISTORY_LINES][col];

            VGA_MEMORY[dst + col * 2] = c;
            VGA_MEMORY[dst + col * 2 + 1] = VGA_COLOR;
        }
    }

    cursor_row = terminal_line - top;
    cursor_col = terminal_column;

    if (cursor_row >= VGA_HEIGHT)
        cursor_row = VGA_HEIGHT - 1;

    terminal_update_cursor();
}

static void terminal_page_up(void) {
    terminal_view_offset += VGA_HEIGHT - 1;
    terminal_render();
}

static void terminal_page_down(void) {
    if (terminal_view_offset > VGA_HEIGHT - 1)
        terminal_view_offset -= VGA_HEIGHT - 1;
    else
        terminal_view_offset = 0;

    terminal_render();
}

static void vga_clear(void) {
    for (int i = 0; i < TERMINAL_HISTORY_LINES; i++)
        terminal_clear_line(i);

    terminal_line = 0;
    terminal_view_offset = 0;
    terminal_column = 0;
    cursor_row = 0;

    terminal_render();
}


static void terminal_shift_screen_up(void) {
    for (int row = 0; row < VGA_HEIGHT - 1; row++) {
        for (int col = 0; col < VGA_WIDTH; col++) {
            unsigned int dst = (row * VGA_WIDTH + col) * 2;
            unsigned int src = ((row + 1) * VGA_WIDTH + col) * 2;

            VGA_MEMORY[dst] = VGA_MEMORY[src];
            VGA_MEMORY[dst + 1] = VGA_MEMORY[src + 1];
        }
    }

    unsigned int last = (VGA_HEIGHT - 1) * VGA_WIDTH * 2;

    for (int col = 0; col < VGA_WIDTH; col++) {
        VGA_MEMORY[last + col * 2] = ' ';
        VGA_MEMORY[last + col * 2 + 1] = VGA_COLOR;
    }
}



static void terminal_putc(char c) {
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

    int redraw = terminal_view_offset != 0;
    int needs_scroll = 0;

    terminal_view_offset = 0;

    unsigned long long old_line = terminal_line;
    int old_column = terminal_column;

    if (c == '\n') {
        terminal_line++;
        terminal_column = 0;
        terminal_clear_line(terminal_line);

        needs_scroll = terminal_line >= VGA_HEIGHT;
    }
    else if (c == '\b') {
        if (terminal_column > 0) {
            terminal_column--;
        }
        else if (terminal_line > 0) {
            terminal_line--;
            terminal_column = VGA_WIDTH - 1;
            redraw = 1;
        }
        else {
            return;
        }

        terminal_history[terminal_line % TERMINAL_HISTORY_LINES][terminal_column] = ' ';
    }
    else {
        terminal_history[old_line % TERMINAL_HISTORY_LINES][old_column] = c;

        terminal_column++;

        if (terminal_column >= VGA_WIDTH) {
            terminal_column = 0;
            terminal_line++;
            terminal_clear_line(terminal_line);

            needs_scroll = terminal_line >= VGA_HEIGHT;
        }
    }

    if (redraw) {
        terminal_render();
        return;
    }

    if (c == '\b') {
        unsigned long long top =
            terminal_line >= VGA_HEIGHT - 1
            ? terminal_line - (VGA_HEIGHT - 1)
            : 0;

        unsigned int pos =
            ((unsigned int)(terminal_line - top) * VGA_WIDTH
            + terminal_column) * 2;

        VGA_MEMORY[pos] = ' ';
        VGA_MEMORY[pos + 1] = VGA_COLOR;
    }
    else if (c != '\n') {
        unsigned long long top =
            old_line >= VGA_HEIGHT - 1
            ? old_line - (VGA_HEIGHT - 1)
            : 0;

        unsigned int pos =
            ((unsigned int)(old_line - top) * VGA_WIDTH
            + old_column) * 2;

        VGA_MEMORY[pos] = c;
        VGA_MEMORY[pos + 1] = VGA_COLOR;
    }

    if (needs_scroll)
        terminal_shift_screen_up();

    unsigned long long top =
        terminal_line >= VGA_HEIGHT - 1
        ? terminal_line - (VGA_HEIGHT - 1)
        : 0;

    cursor_row = terminal_line - top;
    cursor_col = terminal_column;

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


static void terminal_print_uint(unsigned int value) {
    char buffer[11];
    int i = 0;

    if (value == 0) {
        terminal_putc('0');
        return;
    }

    while (value > 0) {
        buffer[i++] = '0' + (value % 10);
        value /= 10;
    }

    while (i > 0)
        terminal_putc(buffer[--i]);
}

static const char *memory_map_type_name(unsigned int type) {
    switch (type) {
        case 1: return "Usable";
        case 2: return "Reserved";
        case 3: return "ACPI reclaimable";
        case 4: return "ACPI NVS";
        case 5: return "Bad memory";
        default: return "Unknown";
    }
}

static void shell_memmap(void) {
    volatile unsigned short *count_ptr =
        (volatile unsigned short *)MEMMAP_COUNT_ADDRESS;

    volatile struct memory_map_entry *entries =
        (volatile struct memory_map_entry *)MEMMAP_BUFFER_ADDRESS;

    unsigned int count = *count_ptr;

    terminal_print("PHYSICAL MEMORY MAP\n\n");

    terminal_print("Entries: ");
    terminal_print_uint(count);
    terminal_putc('\n');

    if (count == 0 || count > MEMMAP_MAX_ENTRIES) {
        terminal_print("\nInvalid or empty memory map.\n");
        return;
    }

    for (unsigned int i = 0; i < count; i++) {
        unsigned long long base = entries[i].base;
        unsigned long long length = entries[i].length;
        unsigned int type = entries[i].type;
        unsigned int attributes = entries[i].attributes;

        terminal_print("\nEntry ");
        terminal_print_uint(i);
        terminal_putc('\n');

        terminal_print("  Base: ");
        terminal_print_hex64(base);
        terminal_putc('\n');

        terminal_print("  Length: ");
        terminal_print_hex64(length);
        terminal_putc('\n');

        terminal_print("  Type: ");
        terminal_print(memory_map_type_name(type));
        terminal_putc('\n');

        terminal_print("  Attributes: ");
        terminal_print_hex64(attributes);
        terminal_putc('\n');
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


/* ---------- VIRTUAL MEMORY MANAGER ---------- */

#define VMM_PAGE_SIZE       4096ULL
#define VMM_PAGE_MASK       0x000FFFFFFFFFF000ULL
#define VMM_PAGE_PRESENT    (1ULL << 0)
#define VMM_PAGE_WRITABLE   (1ULL << 1)
#define VMM_PAGE_HUGE       (1ULL << 7)
#define VMM_ADDRESS_LIMIT   0x40000000ULL  /* 1 GiB */

static int vmm_map_page(
    unsigned long long virtual_address,
    unsigned long long physical_address
) {
    /* This initial implementation supports the first 1 GiB. */

    if (virtual_address >= VMM_ADDRESS_LIMIT)
        return 0;

    if (physical_address >= PMM_MAX_ADDRESS)
        return 0;

    if ((virtual_address & (VMM_PAGE_SIZE - 1)) ||
        (physical_address & (VMM_PAGE_SIZE - 1)))
        return 0;

    unsigned long long cr3 = cpu_read_cr3();

    unsigned long long *pml4 =
        (unsigned long long *)(cr3 & VMM_PAGE_MASK);

    unsigned int pml4_index =
        (unsigned int)((virtual_address >> 39) & 0x1FF);

    unsigned int pdpt_index =
        (unsigned int)((virtual_address >> 30) & 0x1FF);

    unsigned int pd_index =
        (unsigned int)((virtual_address >> 21) & 0x1FF);

    unsigned int pt_index =
        (unsigned int)((virtual_address >> 12) & 0x1FF);

    /*
     * Our bootloader currently establishes only PML4[0]
     * and PDPT[0]. Do not allocate upper-level tables yet.
     */

    if (pml4_index != 0 || pdpt_index != 0)
        return 0;

    unsigned long long pml4_entry = pml4[pml4_index];

    if (!(pml4_entry & VMM_PAGE_PRESENT))
        return 0;

    unsigned long long *pdpt =
        (unsigned long long *)(pml4_entry & VMM_PAGE_MASK);

    unsigned long long pdpt_entry = pdpt[pdpt_index];

    if (!(pdpt_entry & VMM_PAGE_PRESENT))
        return 0;

    unsigned long long *pd =
        (unsigned long long *)(pdpt_entry & VMM_PAGE_MASK);

    unsigned long long pd_entry = pd[pd_index];

    /* We will handle huge-page splitting separately. */

    if (pd_entry & VMM_PAGE_HUGE)
        return 0;

    unsigned long long *pt;

    if (!(pd_entry & VMM_PAGE_PRESENT)) {
        /* Allocate a new page table. */

        unsigned long long pt_physical = pmm_alloc(0);

        if (pt_physical == 0)
            return 0;

        pt = (unsigned long long *)pt_physical;

        for (unsigned int i = 0; i < 512; i++)
            pt[i] = 0;

        /* Install the new page table in the Page Directory. */

        pd[pd_index] =
            pt_physical | VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE;
    } else {
        pt = (unsigned long long *)(pd_entry & VMM_PAGE_MASK);
    }

    /* Never silently overwrite an existing mapping. */

    if (pt[pt_index] & VMM_PAGE_PRESENT)
        return 0;

    pt[pt_index] =
        physical_address | VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE;

    __asm__ volatile ("invlpg (%0)" : : "r"(virtual_address) : "memory");

    return 1;
}


static int vmm_translate(
    unsigned long long virtual_address,
    unsigned long long *physical_out
) {
    if (!physical_out || virtual_address >= VMM_ADDRESS_LIMIT)
        return 0;

    unsigned long long cr3 = cpu_read_cr3();

    unsigned long long *pml4 =
        (unsigned long long *)(cr3 & VMM_PAGE_MASK);

    unsigned int pml4_index =
        (unsigned int)((virtual_address >> 39) & 0x1FF);

    unsigned int pdpt_index =
        (unsigned int)((virtual_address >> 30) & 0x1FF);

    unsigned int pd_index =
        (unsigned int)((virtual_address >> 21) & 0x1FF);

    unsigned int pt_index =
        (unsigned int)((virtual_address >> 12) & 0x1FF);

    if (pml4_index != 0 || pdpt_index != 0)
        return 0;

    unsigned long long pml4_entry = pml4[pml4_index];

    if (!(pml4_entry & VMM_PAGE_PRESENT))
        return 0;

    unsigned long long *pdpt =
        (unsigned long long *)(pml4_entry & VMM_PAGE_MASK);

    unsigned long long pdpt_entry = pdpt[pdpt_index];

    if (!(pdpt_entry & VMM_PAGE_PRESENT))
        return 0;

    unsigned long long *pd =
        (unsigned long long *)(pdpt_entry & VMM_PAGE_MASK);

    unsigned long long pd_entry = pd[pd_index];

    if (!(pd_entry & VMM_PAGE_PRESENT))
        return 0;

    /* Support translation of existing 2 MiB mappings too. */

    if (pd_entry & VMM_PAGE_HUGE) {
        unsigned long long base =
            pd_entry & 0x000FFFFFFFE00000ULL;

        *physical_out =
            base | (virtual_address & 0x1FFFFFULL);

        return 1;
    }

    unsigned long long *pt =
        (unsigned long long *)(pd_entry & VMM_PAGE_MASK);

    unsigned long long pt_entry = pt[pt_index];

    if (!(pt_entry & VMM_PAGE_PRESENT))
        return 0;

    *physical_out =
        (pt_entry & VMM_PAGE_MASK) |
        (virtual_address & (VMM_PAGE_SIZE - 1));

    return 1;
}


static int vmm_unmap_page(unsigned long long virtual_address) {
    if (virtual_address >= VMM_ADDRESS_LIMIT)
        return 0;

    if (virtual_address & (VMM_PAGE_SIZE - 1))
        return 0;

    unsigned long long cr3 = cpu_read_cr3();

    unsigned long long *pml4 =
        (unsigned long long *)(cr3 & VMM_PAGE_MASK);

    unsigned int pml4_index =
        (unsigned int)((virtual_address >> 39) & 0x1FF);

    unsigned int pdpt_index =
        (unsigned int)((virtual_address >> 30) & 0x1FF);

    unsigned int pd_index =
        (unsigned int)((virtual_address >> 21) & 0x1FF);

    unsigned int pt_index =
        (unsigned int)((virtual_address >> 12) & 0x1FF);

    if (pml4_index != 0 || pdpt_index != 0)
        return 0;

    unsigned long long pml4_entry = pml4[pml4_index];

    if (!(pml4_entry & VMM_PAGE_PRESENT))
        return 0;

    unsigned long long *pdpt =
        (unsigned long long *)(pml4_entry & VMM_PAGE_MASK);

    unsigned long long pdpt_entry = pdpt[pdpt_index];

    if (!(pdpt_entry & VMM_PAGE_PRESENT))
        return 0;

    unsigned long long *pd =
        (unsigned long long *)(pdpt_entry & VMM_PAGE_MASK);

    unsigned long long pd_entry = pd[pd_index];

    if (!(pd_entry & VMM_PAGE_PRESENT) ||
        (pd_entry & VMM_PAGE_HUGE))
        return 0;

    unsigned long long *pt =
        (unsigned long long *)(pd_entry & VMM_PAGE_MASK);

    if (!(pt[pt_index] & VMM_PAGE_PRESENT))
        return 0;

    /* Remove the mapping, but do not free its physical page. */

    pt[pt_index] = 0;

    __asm__ volatile ("invlpg (%0)" : : "r"(virtual_address) : "memory");

    /*
     * Keep the page-table page allocated for reuse.
     * Reclaiming empty tables will be a separate improvement.
     */

    return 1;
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

static inline unsigned short inw(unsigned short port) {
    unsigned short value;

    __asm__ volatile (
        "inw %1, %0"
        : "=a"(value)
        : "Nd"(port)
    );

    return value;
}

static inline void outw(unsigned short port, unsigned short value) {
    __asm__ volatile (
        "outw %0, %1"
        :
        : "a"(value), "Nd"(port)
    );
}


/* ---------- ATA PIO DRIVER ---------- */

#define ATA_DATA          0x1F0
#define ATA_ERROR         0x1F1
#define ATA_SECTOR_COUNT  0x1F2
#define ATA_LBA_LOW       0x1F3
#define ATA_LBA_MID       0x1F4
#define ATA_LBA_HIGH      0x1F5
#define ATA_DRIVE         0x1F6
#define ATA_STATUS        0x1F7
#define ATA_COMMAND       0x1F7

#define ATA_ALT_STATUS    0x3F6

#define ATA_STATUS_BSY    0x80
#define ATA_STATUS_DRQ    0x08
#define ATA_STATUS_ERR    0x01
#define ATA_STATUS_DF     0x20

static void ata_delay_400ns(void) {
    inb(ATA_ALT_STATUS);
    inb(ATA_ALT_STATUS);
    inb(ATA_ALT_STATUS);
    inb(ATA_ALT_STATUS);
}

static int ata_wait_ready(void) {
    unsigned int timeout = 1000000;

    while (timeout--) {
        unsigned char status = inb(ATA_STATUS);

        if (status == 0x00 || status == 0xFF)
            return 0;

        if (!(status & ATA_STATUS_BSY)) {
            if (status & (ATA_STATUS_ERR | ATA_STATUS_DF))
                return 0;

            return 1;
        }
    }

    return 0;
}

static int ata_wait_data(void) {
    unsigned int timeout = 1000000;

    while (timeout--) {
        unsigned char status = inb(ATA_STATUS);

        if (status == 0x00 || status == 0xFF)
            return 0;

        if (status & ATA_STATUS_BSY)
            continue;

        if (status & (ATA_STATUS_ERR | ATA_STATUS_DF))
            return 0;

        if (status & ATA_STATUS_DRQ)
            return 1;
    }

    return 0;
}

static int ata_read_sectors(
    unsigned int lba,
    unsigned int count,
    unsigned char *buffer
) {
    if (!buffer || count == 0 || count > 255)
        return 0;

    if (lba > 0x0FFFFFFF ||
        count - 1 > 0x0FFFFFFF - lba)
        return 0;

    /* Select primary master, LBA mode. */
    outb(ATA_DRIVE, 0xE0 | ((lba >> 24) & 0x0F));

    ata_delay_400ns();

    if (!ata_wait_ready())
        return 0;

    /* Configure the multi-sector read. */
    outb(ATA_SECTOR_COUNT, (unsigned char)count);
    outb(ATA_LBA_LOW,  (unsigned char)lba);
    outb(ATA_LBA_MID,  (unsigned char)(lba >> 8));
    outb(ATA_LBA_HIGH, (unsigned char)(lba >> 16));

    /* READ SECTORS command. */
    outb(ATA_COMMAND, 0x20);

    ata_delay_400ns();

    for (unsigned int sector = 0; sector < count; sector++) {
        if (!ata_wait_data())
            return 0;

        unsigned char *destination = buffer + sector * 512;

        /* Read 512 bytes: 256 words. */
        for (unsigned int i = 0; i < 256; i++) {
            unsigned short word = inw(ATA_DATA);

            destination[i * 2]     = (unsigned char)word;
            destination[i * 2 + 1] = (unsigned char)(word >> 8);
        }
    }

    return 1;
}

static int ata_read_sector(
    unsigned int lba,
    unsigned char *buffer
) {
    return ata_read_sectors(lba, 1, buffer);
}

/* ---------- DISK TEST ---------- */

/* ---------- EXFAT BOOT SECTOR ---------- */

static void exfat_read_boot_sector(void) {
    unsigned char buffer[512];

    terminal_print("\nEXFAT TEST\n\n");

    /* Read the exFAT volume boot sector (LBA 2048). */
    if (!ata_read_sector(2048, buffer)) {
        terminal_print("[ FAIL ] Could not read exFAT boot sector\n");
        return;
    }

    terminal_print("[ OK ] exFAT sector read successfully\n");

    /* Check filesystem identifier. */
    const char signature[] = "EXFAT   ";
    int valid = 1;

    for (int i = 0; i < 8; i++) {
        if (buffer[3 + i] != signature[i]) {
            valid = 0;
            break;
        }
    }

    if (valid) {
        terminal_print("[ OK ] EXFAT identifier found\n");
    } else {
        terminal_print("[ FAIL ] Invalid EXFAT identifier\n");
        return;
    }

    /* Check boot signature. */
    if (buffer[510] == 0x55 && buffer[511] == 0xAA) {
        terminal_print("[ OK ] Boot signature: 0xAA55\n");
    } else {
        terminal_print("[ FAIL ] Invalid boot signature\n");
        return;
    }

    /* Read filesystem parameters (little-endian). */
    unsigned int bytes_per_sector =
        1U << buffer[108];

    unsigned int sectors_per_cluster =
        1U << buffer[109];

    unsigned int fat_offset =
        (unsigned int)buffer[80] |
        ((unsigned int)buffer[81] << 8) |
        ((unsigned int)buffer[82] << 16) |
        ((unsigned int)buffer[83] << 24);

    unsigned int fat_length =
        (unsigned int)buffer[84] |
        ((unsigned int)buffer[85] << 8) |
        ((unsigned int)buffer[86] << 16) |
        ((unsigned int)buffer[87] << 24);

    unsigned int cluster_heap =
        (unsigned int)buffer[88] |
        ((unsigned int)buffer[89] << 8) |
        ((unsigned int)buffer[90] << 16) |
        ((unsigned int)buffer[91] << 24);

    unsigned int cluster_count =
        (unsigned int)buffer[92] |
        ((unsigned int)buffer[93] << 8) |
        ((unsigned int)buffer[94] << 16) |
        ((unsigned int)buffer[95] << 24);

    unsigned int root_cluster =
        (unsigned int)buffer[96] |
        ((unsigned int)buffer[97] << 8) |
        ((unsigned int)buffer[98] << 16) |
        ((unsigned int)buffer[99] << 24);

    terminal_print("\nFilesystem parameters:\n");

    terminal_print("Bytes per sector: ");
    terminal_print_uint(bytes_per_sector);
    terminal_print("\n");

    terminal_print("Sectors per cluster: ");
    terminal_print_uint(sectors_per_cluster);
    terminal_print("\n");

    terminal_print("FAT offset: ");
    terminal_print_uint(fat_offset);
    terminal_print("\n");

    terminal_print("FAT length: ");
    terminal_print_uint(fat_length);
    terminal_print("\n");

    terminal_print("Cluster heap: ");
    terminal_print_uint(cluster_heap);
    terminal_print("\n");

    terminal_print("Cluster count: ");
    terminal_print_uint(cluster_count);
    terminal_print("\n");

    terminal_print("Root directory cluster: ");
    terminal_print_uint(root_cluster);
    terminal_print("\n");
}


/* ---------- EXFAT DIRECTORY READER ---------- */

#define EXFAT_VOLUME_LBA 2048U
#define EXFAT_SECTOR_SIZE 512U
#define EXFAT_MAX_CLUSTER_SIZE 4096U

static unsigned char exfat_cluster_buffer[EXFAT_MAX_CLUSTER_SIZE];

/* Read a little-endian 32-bit value. */
static unsigned int exfat_u32(const unsigned char *p) {
    return (unsigned int)p[0] |
           ((unsigned int)p[1] << 8) |
           ((unsigned int)p[2] << 16) |
           ((unsigned int)p[3] << 24);
}

/* Read a little-endian 16-bit value. */
static unsigned short exfat_u16(const unsigned char *p) {
    return (unsigned short)(
        p[0] | ((unsigned short)p[1] << 8)
    );
}

static void exfat_list_root(void) {
    unsigned char boot[512];

    /* Read filesystem boot sector. */
    if (!ata_read_sector(EXFAT_VOLUME_LBA, boot)) {
        terminal_print("[ ERROR ] Cannot read exFAT boot sector\n");
        return;
    }

    /* Validate filesystem identifier. */
    const char signature[] = "EXFAT   ";

    for (int i = 0; i < 8; i++) {
        if (boot[3 + i] != signature[i]) {
            terminal_print("[ ERROR ] Invalid exFAT filesystem\n");
            return;
        }
    }

    /* Read filesystem geometry. */
    unsigned int sectors_per_cluster =
        1U << boot[109];

    unsigned int cluster_count =
        exfat_u32(&boot[92]);

    unsigned int cluster_heap =
        exfat_u32(&boot[88]);

    unsigned int root_cluster =
        exfat_u32(&boot[96]);

    if (boot[108] != 9 ||
        boot[109] > 3 ||
        root_cluster < 2 ||
        root_cluster >= cluster_count + 2) {
        terminal_print("[ ERROR ] Unsupported exFAT geometry\n");
        return;
    }

    unsigned int cluster_size =
        EXFAT_SECTOR_SIZE * sectors_per_cluster;

    /* Calculate absolute disk sector of root directory. */
    unsigned int root_lba =
        EXFAT_VOLUME_LBA +
        cluster_heap +
        (root_cluster - 2) * sectors_per_cluster;

    terminal_print("Directory: /\n\n");

    /* Read the root directory cluster. */
    for (unsigned int s = 0; s < sectors_per_cluster; s++) {
        if (!ata_read_sector(
                root_lba + s,
                &exfat_cluster_buffer[s * 512])) {
            terminal_print("[ ERROR ] Cannot read directory cluster\n");
            return;
        }
    }

    unsigned int entries = cluster_size / 32;
    unsigned int found = 0;

    for (unsigned int i = 0; i < entries; i++) {
        unsigned char *entry =
            &exfat_cluster_buffer[i * 32];

        unsigned char type = entry[0];

        /* End of directory entries. */
        if (type == 0x00)
            break;

        /* Skip inactive and non-file entries. */
        if (type != 0x85)
            continue;

        unsigned int secondary_count = entry[1];

        if (i + secondary_count >= entries)
            break;

        unsigned short attributes = exfat_u16(&entry[4]);

        unsigned int name_length = 0;
        unsigned int file_size = 0;

        int has_stream = 0;
        unsigned char filename[256];
        unsigned int filename_position = 0;

        for (unsigned int j = 1; j <= secondary_count; j++) {
            unsigned char *secondary =
                &exfat_cluster_buffer[(i + j) * 32];

            /* Stream extension. */
            if (secondary[0] == 0xC0) {
                name_length = secondary[3];
                file_size = exfat_u32(&secondary[24]);
                has_stream = 1;
            }

            /* Filename extension. */
            else if (secondary[0] == 0xC1 && has_stream) {
                for (unsigned int k = 0; k < 15; k++) {
                    if (filename_position >= name_length)
                        break;

                    unsigned char low = secondary[2 + k * 2];
                    unsigned char high = secondary[3 + k * 2];

                    filename[filename_position++] =
                        (high == 0 && low >= 0x20 && low < 0x7F)
                        ? low : '?';
                }
            }
        }

        filename[filename_position] = '\0';

        if (has_stream && filename_position > 0) {
            terminal_print(filename);

            if (attributes & 0x10) {
                terminal_print("  <DIR>");
            } else {
                terminal_print("  ");
                terminal_print_uint(file_size);
                terminal_print(" bytes");
            }

            terminal_print("\n");
            found++;
        }

        /* Skip the secondary entries belonging to this file. */
        i += secondary_count;
    }

    if (found == 0)
        terminal_print("(empty directory)\n");

    terminal_print("\n");
    terminal_print("Entries: ");
    terminal_print_uint(found);
    terminal_print("\n");
}


static void shell_disk(void) {
    unsigned char buffer[512];

    terminal_print("ATA PIO TEST\n\n");

    if (!ata_read_sector(0, buffer)) {
        terminal_print("[ FAIL ] Could not read sector 0\n");
        return;
    }
    terminal_print("[ OK ] Sector 0 read successfully\n");

    if (buffer[510] == 0x55 && buffer[511] == 0xAA) {
        terminal_print("[ OK ] Boot signature: 0xAA55\n");
    } else {
        terminal_print("[ FAIL ] Invalid boot signature\n");
        return;
    }

    exfat_read_boot_sector();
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

enum key_code {
    KEY_NONE = 0,
    KEY_ENTER,
    KEY_BACKSPACE,
    KEY_ESCAPE,
    KEY_LEFT,
    KEY_RIGHT,
    KEY_UP,
    KEY_DOWN,
    KEY_DELETE,
    KEY_HOME,
    KEY_END,
    KEY_PAGE_UP,
    KEY_PAGE_DOWN
};

struct key_event {
    char ascii;
    enum key_code key;
    unsigned char ctrl;
    unsigned char shift;
};

static const unsigned char keymap[128] = {
    [0x02]='1', [0x03]='2', [0x04]='3',
    [0x05]='4', [0x06]='5', [0x07]='6',
    [0x08]='7', [0x09]='8', [0x0A]='9',
    [0x0B]='0', [0x0C]='-', [0x0D]='=',
    [0x0E]='\b',

    [0x10]='q', [0x11]='w', [0x12]='e',
    [0x13]='r', [0x14]='t', [0x15]='y',
    [0x16]='u', [0x17]='i', [0x18]='o',
    [0x19]='p', [0x1A]='[', [0x1B]=']',
    [0x1C]='\n',

    [0x1E]='a', [0x1F]='s', [0x20]='d',
    [0x21]='f', [0x22]='g', [0x23]='h',
    [0x24]='j', [0x25]='k', [0x26]='l',
    [0x27]=';', [0x28]='\'', [0x29]='`',

    [0x2B]='\\',
    [0x2C]='z', [0x2D]='x', [0x2E]='c',
    [0x2F]='v', [0x30]='b', [0x31]='n',
    [0x32]='m', [0x33]=',', [0x34]='.',
    [0x35]='/', [0x39]=' '
};

static const unsigned char shift_keymap[128] = {
    [0x02]='!', [0x03]='@', [0x04]='#',
    [0x05]='$', [0x06]='%', [0x07]='^',
    [0x08]='&', [0x09]='*', [0x0A]='(',
    [0x0B]=')', [0x0C]='_', [0x0D]='+',

    [0x10]='Q', [0x11]='W', [0x12]='E',
    [0x13]='R', [0x14]='T', [0x15]='Y',
    [0x16]='U', [0x17]='I', [0x18]='O',
    [0x19]='P', [0x1A]='{', [0x1B]='}',

    [0x1E]='A', [0x1F]='S', [0x20]='D',
    [0x21]='F', [0x22]='G', [0x23]='H',
    [0x24]='J', [0x25]='K', [0x26]='L',
    [0x27]=':', [0x28]='"', [0x29]='~',

    [0x2B]='|',
    [0x2C]='Z', [0x2D]='X', [0x2E]='C',
    [0x2F]='V', [0x30]='B', [0x31]='N',
    [0x32]='M', [0x33]='<', [0x34]='>',
    [0x35]='?'
};

static unsigned char keyboard_shift = 0;
static unsigned char keyboard_ctrl = 0;
static unsigned char keyboard_extended = 0;


#define KEYBOARD_BUFFER_SIZE 128

static volatile unsigned char keyboard_buffer[KEYBOARD_BUFFER_SIZE];
static volatile unsigned int keyboard_head = 0;
static volatile unsigned int keyboard_tail = 0;

static volatile unsigned long long pit_ticks = 0;

void irq0_handler(void) {
    pit_ticks++;
    outb(0x20, 0x20);
}

void irq1_handler(void) {
    unsigned char scancode = inb(0x60);

    unsigned int next =
        (keyboard_head + 1) & (KEYBOARD_BUFFER_SIZE - 1);

    if (next != keyboard_tail) {
        keyboard_buffer[keyboard_head] = scancode;
        keyboard_head = next;
    }

    outb(0x20, 0x20);
}


static void pic_init(void) {
    /* Start PIC initialization. */
    outb(0x20, 0x11);
    outb(0xA0, 0x11);

    /* Remap IRQs to IDT vectors 32-47. */
    outb(0x21, 0x20);
    outb(0xA1, 0x28);

    /* Configure master/slave relationship. */
    outb(0x21, 0x04);
    outb(0xA1, 0x02);

    /* 8086 mode. */
    outb(0x21, 0x01);
    outb(0xA1, 0x01);

    /* Enable only PIT and keyboard IRQs. */
    outb(0x21, 0xFC);
    outb(0xA1, 0xFF);
}

static void pit_init(void) {
    unsigned short divisor = 11932; /* Approximately 100 Hz. */

    outb(0x43, 0x36);
    outb(0x40, (unsigned char)divisor);
    outb(0x40, (unsigned char)(divisor >> 8));
}



static struct key_event keyboard_getevent(void) {
    struct key_event event = {0};

    for (;;) {
        unsigned char scancode;

        __asm__ volatile ("cli" ::: "memory");

        if (keyboard_tail == keyboard_head) {
            __asm__ volatile ("sti; hlt" ::: "memory");
            continue;
        }

        scancode = keyboard_buffer[keyboard_tail];

        keyboard_tail =
            (keyboard_tail + 1) & (KEYBOARD_BUFFER_SIZE - 1);

        __asm__ volatile ("sti" ::: "memory");

        if (scancode == 0xE0) {
            keyboard_extended = 1;
            continue;
        }

        unsigned char extended = keyboard_extended;
        keyboard_extended = 0;

        unsigned char released = scancode & 0x80;
        unsigned char code = scancode & 0x7F;

        if (!extended && (code == 0x2A || code == 0x36)) {
            keyboard_shift = !released;
            continue;
        }

        if (code == 0x1D) {
            keyboard_ctrl = !released;
            continue;
        }

        if (released)
            continue;

        event.ctrl = keyboard_ctrl;
        event.shift = keyboard_shift;

        if (extended) {
            switch (code) {
                case 0x48: event.key = KEY_UP; return event;
                case 0x50: event.key = KEY_DOWN; return event;
                case 0x4B: event.key = KEY_LEFT; return event;
                case 0x4D: event.key = KEY_RIGHT; return event;
                case 0x53: event.key = KEY_DELETE; return event;
                case 0x47: event.key = KEY_HOME; return event;
                case 0x4F: event.key = KEY_END; return event;
                case 0x49: event.key = KEY_PAGE_UP; return event;
                case 0x51: event.key = KEY_PAGE_DOWN; return event;
                default: continue;
            }
        }

        switch (code) {
            case 0x01:
                event.key = KEY_ESCAPE;
                return event;

            case 0x0E:
                event.key = KEY_BACKSPACE;
                event.ascii = '\b';
                return event;

            case 0x1C:
                event.key = KEY_ENTER;
                event.ascii = '\n';
                return event;
        }

        if (code < 128) {
            event.ascii = keyboard_shift
                ? shift_keymap[code]
                : keymap[code];

            if (event.ascii)
                return event;
        }
    }
}

/* Compatibility wrapper for the existing shell */
static char keyboard_getchar(void) {
    for (;;) {
        struct key_event event = keyboard_getevent();

        if (event.ascii)
            return event.ascii;
    }
}

/* ---------- INPUT ---------- */



static void shell_readline(char *buffer, unsigned int size) {
    unsigned int i = 0;

    while (i < size - 1) {
        struct key_event event = keyboard_getevent();
        char c = event.ascii;

        if (event.shift && event.key == KEY_UP) {
            terminal_page_up();
            continue;
        }

        if (event.shift && event.key == KEY_DOWN) {
            terminal_page_down();
            continue;
        }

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

        if (c) {
            buffer[i++] = c;
            terminal_putc(c);
        }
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
    terminal_print("  memmap    - Physical memory map\n");
    terminal_print("  pmmt      - Test physical memory allocator\n");
    terminal_print("  vmmt      - Test virtual memory manager\n");
    terminal_print("  disk      - Test ATA disk reading\n");
    terminal_print("  ls        - List root directory\n");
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
static void shell_vmmt(void);

#define EDITOR_CAPACITY 4096
#define EDITOR_ROWS (VGA_HEIGHT - 1)
#define EDITOR_COLS VGA_WIDTH

static char editor_buffer[EDITOR_CAPACITY];
static unsigned int editor_length = 0;
static unsigned int editor_cursor = 0;
static int editor_selection_anchor = -1;
static char editor_clipboard[EDITOR_CAPACITY];
static unsigned int editor_clipboard_length = 0;

static unsigned int editor_line_start(unsigned int pos) {
    while (pos > 0 && editor_buffer[pos - 1] != '\n')
        pos--;

    return pos;
}

static unsigned int editor_line_end(unsigned int pos) {
    while (pos < editor_length && editor_buffer[pos] != '\n')
        pos++;

    return pos;
}

static unsigned int editor_column(unsigned int pos) {
    return pos - editor_line_start(pos);
}

static void editor_insert(char c) {
    if (editor_length >= EDITOR_CAPACITY - 1)
        return;

    for (unsigned int i = editor_length; i > editor_cursor; i--)
        editor_buffer[i] = editor_buffer[i - 1];

    editor_buffer[editor_cursor] = c;
    editor_cursor++;
    editor_length++;

    editor_buffer[editor_length] = '\0';
}

static void editor_backspace(void) {
    if (editor_cursor == 0)
        return;

    for (unsigned int i = editor_cursor - 1; i < editor_length - 1; i++)
        editor_buffer[i] = editor_buffer[i + 1];

    editor_cursor--;
    editor_length--;
    editor_buffer[editor_length] = '\0';
}

static void editor_delete(void) {
    if (editor_cursor >= editor_length)
        return;

    for (unsigned int i = editor_cursor; i < editor_length - 1; i++)
        editor_buffer[i] = editor_buffer[i + 1];

    editor_length--;
    editor_buffer[editor_length] = '\0';
}


static int editor_has_selection(void) {
    return editor_selection_anchor >= 0 &&
           (unsigned int)editor_selection_anchor != editor_cursor;
}

static unsigned int editor_selection_start(void) {
    unsigned int anchor = (unsigned int)editor_selection_anchor;

    return anchor < editor_cursor ? anchor : editor_cursor;
}

static unsigned int editor_selection_end(void) {
    unsigned int anchor = (unsigned int)editor_selection_anchor;

    return anchor > editor_cursor ? anchor : editor_cursor;
}

static void editor_delete_selection(void) {
    if (!editor_has_selection())
        return;

    unsigned int start = editor_selection_start();
    unsigned int end = editor_selection_end();
    unsigned int count = end - start;

    for (unsigned int i = start; i + count < editor_length; i++)
        editor_buffer[i] = editor_buffer[i + count];

    editor_length -= count;
    editor_cursor = start;
    editor_buffer[editor_length] = '\0';

    editor_selection_anchor = -1;
}

static void editor_copy(void) {
    if (!editor_has_selection())
        return;

    unsigned int start = editor_selection_start();
    unsigned int end = editor_selection_end();

    editor_clipboard_length = end - start;

    for (unsigned int i = 0; i < editor_clipboard_length; i++)
        editor_clipboard[i] = editor_buffer[start + i];

    editor_clipboard[editor_clipboard_length] = '\0';
}

static void editor_cut(void) {
    if (!editor_has_selection())
        return;

    editor_copy();
    editor_delete_selection();
}

static void editor_paste(void) {
    if (editor_clipboard_length == 0)
        return;

    editor_delete_selection();

    if (editor_length + editor_clipboard_length >= EDITOR_CAPACITY)
        return;

    for (unsigned int i = editor_length; i > editor_cursor; i--)
        editor_buffer[i + editor_clipboard_length - 1] =
            editor_buffer[i - 1];

    for (unsigned int i = 0; i < editor_clipboard_length; i++)
        editor_buffer[editor_cursor + i] = editor_clipboard[i];

    editor_cursor += editor_clipboard_length;
    editor_length += editor_clipboard_length;

    editor_buffer[editor_length] = '\0';
}


static void editor_move_up(void) {
    unsigned int column = editor_column(editor_cursor);
    unsigned int start = editor_line_start(editor_cursor);

    if (start == 0)
        return;

    unsigned int previous_end = start - 1;
    unsigned int previous_start = editor_line_start(previous_end);
    unsigned int previous_length = previous_end - previous_start;

    if (column > previous_length)
        column = previous_length;

    editor_cursor = previous_start + column;
}

static void editor_move_down(void) {
    unsigned int column = editor_column(editor_cursor);
    unsigned int end = editor_line_end(editor_cursor);

    if (end >= editor_length)
        return;

    unsigned int next_start = end + 1;
    unsigned int next_end = editor_line_end(next_start);
    unsigned int next_length = next_end - next_start;

    if (column > next_length)
        column = next_length;

    editor_cursor = next_start + column;
}

static char editor_screen[VGA_HEIGHT][VGA_WIDTH];
static unsigned char editor_attributes[VGA_HEIGHT][VGA_WIDTH];
static int editor_screen_valid = 0;


static void editor_render(void) {
    unsigned int visual_row = 0;
    unsigned int visual_col = 0;

    for (unsigned int i = 0; i < editor_cursor; i++) {
        if (editor_buffer[i] == '\n') {
            visual_row++;
            visual_col = 0;
        } else if (++visual_col >= EDITOR_COLS) {
            visual_row++;
            visual_col = 0;
        }
    }

    unsigned int cursor_visual_row = visual_row;
    unsigned int cursor_visual_col = visual_col;

    unsigned int scroll_row = 0;

    if (cursor_visual_row >= EDITOR_ROWS)
        scroll_row = cursor_visual_row - EDITOR_ROWS + 1;

    /* Prepare an empty screen in memory. */
    for (int row = 0; row < VGA_HEIGHT; row++) {
        for (int col = 0; col < VGA_WIDTH; col++) {
            editor_screen[row][col] = ' ';
            editor_attributes[row][col] = VGA_COLOR;
        }
    }

    unsigned int selection_start = 0;
    unsigned int selection_end = 0;

    if (editor_has_selection()) {
        selection_start = editor_selection_start();
        selection_end = editor_selection_end();
    }

    visual_row = 0;
    visual_col = 0;

    for (unsigned int i = 0; i < editor_length; i++) {
        unsigned char attr = VGA_COLOR;

        if (editor_has_selection() &&
            i >= selection_start && i < selection_end)
            attr = 0x70;

        if (visual_row >= scroll_row &&
            visual_row < scroll_row + EDITOR_ROWS) {

            unsigned int row = visual_row - scroll_row;

            if (editor_buffer[i] != '\n') {
                editor_screen[row][visual_col] = editor_buffer[i];
                editor_attributes[row][visual_col] = attr;
            } else if (attr == 0x70) {
                editor_attributes[row][visual_col] = attr;
            }
        }

        if (editor_buffer[i] == '\n') {
            visual_row++;
            visual_col = 0;
        } else if (++visual_col >= EDITOR_COLS) {
            visual_row++;
            visual_col = 0;
        }
    }

    /* Status bar. */
    const char *status =
        " Nako Edit | Shift+Arrows: select | Ctrl+C/X/V: clipboard ";

    for (unsigned int i = 0; status[i] && i < VGA_WIDTH; i++) {
        editor_screen[EDITOR_ROWS][i] = status[i];
        editor_attributes[EDITOR_ROWS][i] = 0x70;
    }

    /* Write only rows that changed. */
    for (int row = 0; row < VGA_HEIGHT; row++) {
        int changed = !editor_screen_valid;

        if (!changed) {
            for (int col = 0; col < VGA_WIDTH; col++) {
                if (editor_screen[row][col] != VGA_MEMORY[(row * VGA_WIDTH + col) * 2] ||
                    editor_attributes[row][col] != VGA_MEMORY[(row * VGA_WIDTH + col) * 2 + 1]) {
                    changed = 1;
                    break;
                }
            }
        }

        if (changed) {
            for (int col = 0; col < VGA_WIDTH; col++) {
                unsigned int pos = (row * VGA_WIDTH + col) * 2;

                VGA_MEMORY[pos] = editor_screen[row][col];
                VGA_MEMORY[pos + 1] = editor_attributes[row][col];
            }
        }
    }

    editor_screen_valid = 1;

    cursor_row = cursor_visual_row - scroll_row;
    cursor_col = cursor_visual_col;

    terminal_update_cursor();
}




static void editor_run(void) {
    editor_length = 0;
    editor_cursor = 0;
    editor_selection_anchor = -1;
    editor_buffer[0] = '\0';
    editor_screen_valid = 0;

    editor_render();

    for (;;) {
        struct key_event event = keyboard_getevent();

        if (event.key == KEY_ESCAPE)
            break;

        /* Clipboard shortcuts */
        if (event.ctrl) {
            if (event.ascii == 'a' || event.ascii == 'A') {
                editor_selection_anchor = 0;
                editor_cursor = editor_length;
            }
            else if (event.ascii == 'c' || event.ascii == 'C') {
                editor_copy();
            }
            else if (event.ascii == 'x' || event.ascii == 'X') {
                editor_cut();
            }
            else if (event.ascii == 'v' || event.ascii == 'V') {
                editor_paste();
            }

            editor_render();
            continue;
        }

        /* Cursor movement */
        int moving =
            event.key == KEY_LEFT ||
            event.key == KEY_RIGHT ||
            event.key == KEY_UP ||
            event.key == KEY_DOWN ||
            event.key == KEY_HOME ||
            event.key == KEY_END;

        if (moving) {
            if (event.shift) {
                if (editor_selection_anchor < 0)
                    editor_selection_anchor = editor_cursor;
            } else {
                editor_selection_anchor = -1;
            }
        }

        if (event.key == KEY_LEFT) {
            if (editor_cursor > 0)
                editor_cursor--;
        }
        else if (event.key == KEY_RIGHT) {
            if (editor_cursor < editor_length)
                editor_cursor++;
        }
        else if (event.key == KEY_UP) {
            editor_move_up();
        }
        else if (event.key == KEY_DOWN) {
            editor_move_down();
        }
        else if (event.key == KEY_HOME) {
            editor_cursor = editor_line_start(editor_cursor);
        }
        else if (event.key == KEY_END) {
            editor_cursor = editor_line_end(editor_cursor);
        }
        else if (event.key == KEY_BACKSPACE) {
            if (editor_has_selection())
                editor_delete_selection();
            else
                editor_backspace();
        }
        else if (event.key == KEY_DELETE) {
            if (editor_has_selection())
                editor_delete_selection();
            else
                editor_delete();
        }
        else if (event.key == KEY_ENTER) {
            editor_delete_selection();
            editor_insert('\n');
        }
        else if (event.ascii >= 32 && event.ascii <= 126) {
            editor_delete_selection();
            editor_insert(event.ascii);
        }

        editor_render();
    }

    editor_selection_anchor = -1;
    vga_clear();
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
    else if (str_equal(command, "edit")) {
    editor_run();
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
    else if (str_equal(command, "memmap")) {
    shell_memmap();
    }
    else if (str_equal(command, "pmmt")) {
    shell_pmmt();
    }
    else if (str_equal(command, "vmmt")) {
    shell_vmmt();
    }
    else if (str_equal(command, "disk")) {
    shell_disk();
    }
    else if (str_equal(command, "ls")) {
    exfat_list_root();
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


static void shell_vmmt(void) {
    const unsigned long long test_virtual = 0x08000000ULL;
    const unsigned long long marker = 0x4E414B4F564D4D31ULL;

    unsigned int initial_free = pmm_free_pages;

    terminal_print("VMM TEST\n\n");

    /* Allocate a physical data page. */

    unsigned long long physical = pmm_alloc(0);

    if (physical == 0) {
        terminal_print("[ FAIL ] Physical allocation\n");
        return;
    }

    terminal_print("[ OK ] Physical page allocated\n");

    /* Map it into the previously unused virtual region. */

    if (!vmm_map_page(test_virtual, physical)) {
        pmm_free(physical);
        terminal_print("[ FAIL ] 4 KiB mapping\n");
        return;
    }

    terminal_print("[ OK ] 4 KiB mapping created\n");

    /* Verify the page-table translation. */

    unsigned long long translated = 0;

    if (!vmm_translate(test_virtual, &translated) ||
        translated != physical) {
        vmm_unmap_page(test_virtual);
        pmm_free(physical);
        terminal_print("[ FAIL ] Address translation\n");
        return;
    }

    terminal_print("[ OK ] Address translation\n");

    /* Verify that the virtual mapping accesses the physical page. */

    volatile unsigned long long *virtual_ptr =
        (volatile unsigned long long *)test_virtual;

    volatile unsigned long long *physical_ptr =
        (volatile unsigned long long *)physical;

    *virtual_ptr = marker;

    if (*physical_ptr != marker) {
        vmm_unmap_page(test_virtual);
        pmm_free(physical);
        terminal_print("[ FAIL ] Physical memory access\n");
        return;
    }

    terminal_print("[ OK ] Physical memory access\n");

    /* Remove the mapping. */

    if (!vmm_unmap_page(test_virtual)) {
        terminal_print("[ FAIL ] Unmapping\n");
        return;
    }

    if (vmm_translate(test_virtual, &translated)) {
        terminal_print("[ FAIL ] Mapping still present\n");
        return;
    }

    terminal_print("[ OK ] Mapping removed\n");

    /* The data page is no longer mapped, so it can be released. */

    if (!pmm_free(physical)) {
        terminal_print("[ FAIL ] Physical page release\n");
        return;
    }

    terminal_print("[ OK ] Physical page released\n");

    if (!pmm_validate()) {
        terminal_print("[ FAIL ] PMM validation\n");
        return;
    }

    terminal_print("[ OK ] PMM validation\n");

    terminal_print("\nVMM test completed.\n");

    if (pmm_free_pages == initial_free - 1) {
        terminal_print("One page-table page retained for reuse.\n");
    } else if (pmm_free_pages == initial_free) {
        terminal_print("Allocator accounting restored.\n");
    } else {
        terminal_print("Unexpected allocator accounting.\n");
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
extern void irq0_stub(void);
extern void irq1_stub(void);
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
    idt_set_gate(14, (unsigned long long)isr_page_fault);

    idt_set_gate(32, (unsigned long long)irq0_stub);
    idt_set_gate(33, (unsigned long long)irq1_stub);
    struct idtr idtr;
    idtr.limit = sizeof(idt) - 1;
    idtr.base = (unsigned long long)idt;

    load_idt(&idtr);

    pic_init();
    pit_init();
    
    if (pmm_init()) {

    terminal_print("Nako OS [x86_64]\n");
    terminal_print("Kernel initialized successfully.\n\n");
    terminal_print("[ OK ] PMM initialized\n");

    terminal_print("  Free physical pages: ");
    terminal_print_uint(pmm_free_pages);
    terminal_putc('\n');

    terminal_print("  Managed physical pages: ");
    terminal_print_uint(pmm_managed_pages);
    terminal_putc('\n');
    }
    else {
        terminal_print("[ ERROR ] PMM initialization failed\n");
    }
    terminal_print("[ OK ] Kernel loaded\n");
    terminal_print("[ OK ] IDT installed\n\n");
    terminal_print("Type 'help' to see commands.\n\n");

        __asm__ volatile ("sti");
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

void page_fault_handler(
    unsigned long long address,
    unsigned long long error_code
) {
    __asm__ volatile ("cli");

    vga_clear();

    terminal_print("NAKO KERNEL\n\n");
    terminal_print("[ ERROR ] PAGE FAULT (#PF)\n\n");

    terminal_print("Faulting address (CR2): ");
    terminal_print_hex64(address);
    terminal_putc('\n');

    terminal_print("Error code: ");
    terminal_print_hex64(error_code);
    terminal_putc('\n');

    terminal_print("\nAccess type: ");
    terminal_print((error_code & 2) ? "Write\n" : "Read\n");

    terminal_print("Origin: ");
    terminal_print((error_code & 4) ? "User\n" : "Supervisor\n");

    terminal_print("Cause: ");
    terminal_print((error_code & 1) ? "Protection violation\n" : "Page not present\n");

    for (;;)
        __asm__ volatile ("hlt");
}