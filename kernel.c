/* TinyOS: a small freestanding x86 kernel for learning in QEMU. */
#include "block.h"
#include "heap.h"
#include "gdt.h"
#include "elf.h"
#include "pci.h"
#include "rtl8139.h"
#include "net.h"
#include "power.h"
#include "audio.h"
#include "display.h"
#include "keyboard.h"
#include "timer.h"
#include "pic.h"
#include "serial.h"
#include "mouse.h"
#include "framebuffer.h"

#define PAGE_SIZE 4096U
#define MULTIBOOT_BOOTLOADER_MAGIC 0x2BADB002U
#define MULTIBOOT_INFO_MEMORY 0x00000001U
#define MULTIBOOT_INFO_MODULES 0x00000008U
#define MULTIBOOT_INFO_MEMORY_MAP 0x00000040U
#define MULTIBOOT_INFO_FRAMEBUFFER 0x00001000U
#define MAX_MEMORY_REGIONS 32U
#define MAX_TRACKED_PAGES 256U
#define PAGING_MAPPED_LIMIT 0x02000000U /* First 32 MiB identity-mapped. */
#define VM_DYNAMIC_TABLES 8U
#define FRAMEBUFFER_VIRTUAL_BASE 0xE0000000U
#define POWER_PHYSICAL_MAP_BASE 0x7F000000U
#define FRAMEBUFFER_MAX_PAGE_TABLES VM_DYNAMIC_TABLES
#define FRAMEBUFFER_VIRTUAL_SIZE \
    (FRAMEBUFFER_MAX_PAGE_TABLES * 0x400000U)
#define VM_TEST_VIRTUAL_ADDRESS 0x40000000U
#define USER_CODE_ADDRESS 0x40000000U
#define USER_STACK_ADDRESS (USER_CODE_ADDRESS + PAGE_SIZE)
#define USER_ADDRESS_SPACE_DIRECTORY (USER_CODE_ADDRESS >> 22)
#define SYSCALL_WRITE_MAX 128U
#define MAX_TASKS 4U
#define TASK_STACK_SIZE 4096U
#define TASK_NAME_MAX 15U
#define MAX_FILES 16U
#define FILENAME_MAX_LEN 15U
#define FILE_CONTENT_MAX 32768U
#define BOOT_APP_MAX_SIZE (FILE_CONTENT_MAX / 2U)
#define COMMAND_MAX (FILE_CONTENT_MAX + FILENAME_MAX_LEN + 9U)
#define FILESYSTEM_SUPER_LBA 0U
#define FILESYSTEM_DIRECTORY_LBA 1U
#define FILESYSTEM_DATA_LBA 2U
#define FILESYSTEM_EXTENSION_LBA (FILESYSTEM_DATA_LBA + MAX_FILES)
#define LEGACY_FILE_SECTORS_PER_SLOT 8U
#define LEGACY_FILE_EXTRA_SECTORS_PER_SLOT (LEGACY_FILE_SECTORS_PER_SLOT - 1U)
#define LEGACY_FILESYSTEM_END_LBA \
    (FILESYSTEM_EXTENSION_LBA + MAX_FILES * LEGACY_FILE_EXTRA_SECTORS_PER_SLOT)
#define FILESYSTEM_FAT_LBA LEGACY_FILESYSTEM_END_LBA
#define FILESYSTEM_FAT_SECTORS 16U
#define FILESYSTEM_FAT_ENTRIES (FILESYSTEM_FAT_SECTORS * DISK_SECTOR_SIZE / 2U)
#define FILESYSTEM_DATA_START_LBA (FILESYSTEM_FAT_LBA + FILESYSTEM_FAT_SECTORS)
#define FILESYSTEM_DATA_END_LBA (DISK_TEST_SECTOR - 1U)
#define FILESYSTEM_CLUSTER_COUNT \
    (FILESYSTEM_DATA_END_LBA - FILESYSTEM_DATA_START_LBA + 1U)
#define FILESYSTEM_CLUSTER_FREE 0xFFFFU
#define FILESYSTEM_CLUSTER_END 0xFFFEU
#define FILESYSTEM_MAX_FILE_SECTORS \
    ((FILE_CONTENT_MAX + DISK_SECTOR_SIZE - 1U) / DISK_SECTOR_SIZE)
#define FILESYSTEM_ENTRY_SIZE 32U
#define FILESYSTEM_VERSION 6U
#define AUTH_SUPERBLOCK_MAGIC_OFFSET 12U
#define AUTH_SUPERBLOCK_VERSION_OFFSET 16U
#define AUTH_SUPERBLOCK_COUNT_OFFSET 17U
#define AUTH_SUPERBLOCK_RECORDS_OFFSET 20U
#define AUTH_SALT_SIZE 16U
#define AUTH_DIGEST_SIZE 32U
#define AUTH_RECORD_SIZE 52U
#define AUTH_PASSWORD_MAX 31U
#define AUTH_PASSWORD_MIN 8U
#define AUTH_PBKDF2_ITERATIONS 4096U
#define AUTH_INPUT_MAX (AUTH_PASSWORD_MAX + 1U)
#define AUTH_FLOW_NONE 0U
#define AUTH_FLOW_LOGIN_NAME 1U
#define AUTH_FLOW_LOGIN_PASSWORD 2U
#define AUTH_FLOW_PASSWORD_NEW 3U
#define AUTH_FLOW_PASSWORD_CONFIRM 4U
#define AUTH_FLOW_LOCK_PASSWORD 5U
#define FILE_PARENT_ROOT 0xFFU
#define ENTRY_TYPE_FILE 0U
#define ENTRY_TYPE_DIRECTORY 1U
#define FILESYSTEM_FORMAT_ERROR (-100)
#define FILESYSTEM_CORRUPT_ERROR (-101)
#define FILESYSTEM_FULL_ERROR (-102)
#define ACCOUNT_UID_ROOT 0U
#define ACCOUNT_GID_ROOT 0U
#define ACCOUNT_UID_GUEST 1000U
#define ACCOUNT_GID_GUEST 1000U
#define ACCOUNT_COUNT 2U
#define FILE_MODE_DEFAULT_FILE 0644U
#define FILE_MODE_DEFAULT_DIRECTORY 0755U
#define FILE_MODE_VALID_MASK 0777U
#define FILE_ACCESS_EXECUTE 1U
#define FILE_ACCESS_WRITE 2U
#define FILE_ACCESS_READ 4U

struct multiboot_info {
    unsigned int flags;
    unsigned int mem_lower;
    unsigned int mem_upper;
    unsigned int boot_device;
    unsigned int cmdline;
    unsigned int mods_count;
    unsigned int mods_addr;
    unsigned int symbols[4];
    unsigned int mmap_length;
    unsigned int mmap_addr;
    unsigned int drives_length;
    unsigned int drives_addr;
    unsigned int config_table;
    unsigned int boot_loader_name;
    unsigned int apm_table;
    unsigned int vbe_control_info;
    unsigned int vbe_mode_info;
    unsigned short vbe_mode;
    unsigned short vbe_interface_segment;
    unsigned short vbe_interface_offset;
    unsigned short vbe_interface_length;
    unsigned int framebuffer_addr_low;
    unsigned int framebuffer_addr_high;
    unsigned int framebuffer_pitch;
    unsigned int framebuffer_width;
    unsigned int framebuffer_height;
    unsigned char framebuffer_bits_per_pixel;
    unsigned char framebuffer_type;
    unsigned short framebuffer_reserved;
    unsigned char framebuffer_red_position;
    unsigned char framebuffer_red_size;
    unsigned char framebuffer_green_position;
    unsigned char framebuffer_green_size;
    unsigned char framebuffer_blue_position;
    unsigned char framebuffer_blue_size;
};

_Static_assert(__builtin_offsetof(struct multiboot_info,
                                  framebuffer_addr_low) == 88U,
               "Multiboot framebuffer address offset must match the spec");
_Static_assert(__builtin_offsetof(struct multiboot_info,
                                  framebuffer_red_position) == 112U,
               "Multiboot RGB field offset must match the spec");

struct multiboot_module {
    unsigned int start;
    unsigned int end;
    unsigned int string;
    unsigned int reserved;
};

struct multiboot_mmap_entry {
    unsigned int size;
    unsigned int base_low;
    unsigned int base_high;
    unsigned int length_low;
    unsigned int length_high;
    unsigned int type;
} __attribute__((packed));

struct memory_region {
    unsigned int base_low;
    unsigned int base_high;
    unsigned int length_low;
    unsigned int length_high;
    unsigned int type;
};

struct page_range {
    unsigned int start;
    unsigned int end;
};

extern unsigned char __kernel_end;

struct idt_entry {
    unsigned short offset_low;
    unsigned short selector;
    unsigned char zero;
    unsigned char flags;
    unsigned short offset_high;
} __attribute__((packed));

struct idt_pointer {
    unsigned short limit;
    unsigned int base;
} __attribute__((packed));

#define DECLARE_ISR(vector) extern void isr##vector(void)
DECLARE_ISR(0);  DECLARE_ISR(1);  DECLARE_ISR(2);  DECLARE_ISR(3);
DECLARE_ISR(4);  DECLARE_ISR(5);  DECLARE_ISR(6);  DECLARE_ISR(7);
DECLARE_ISR(8);  DECLARE_ISR(9);  DECLARE_ISR(10); DECLARE_ISR(11);
DECLARE_ISR(12); DECLARE_ISR(13); DECLARE_ISR(14); DECLARE_ISR(15);
DECLARE_ISR(16); DECLARE_ISR(17); DECLARE_ISR(18); DECLARE_ISR(19);
DECLARE_ISR(20); DECLARE_ISR(21); DECLARE_ISR(22); DECLARE_ISR(23);
DECLARE_ISR(24); DECLARE_ISR(25); DECLARE_ISR(26); DECLARE_ISR(27);
DECLARE_ISR(28); DECLARE_ISR(29); DECLARE_ISR(30); DECLARE_ISR(31);
#undef DECLARE_ISR

/* IRQ handlers for hardware interrupts 32-47 */
#define DECLARE_IRQ(vector) extern void irq##vector(void)
DECLARE_IRQ(32);  DECLARE_IRQ(33);  DECLARE_IRQ(34);  DECLARE_IRQ(35);
DECLARE_IRQ(36);  DECLARE_IRQ(37);  DECLARE_IRQ(38);  DECLARE_IRQ(39);
DECLARE_IRQ(40);  DECLARE_IRQ(41);  DECLARE_IRQ(42);  DECLARE_IRQ(43);
DECLARE_IRQ(44);  DECLARE_IRQ(45);  DECLARE_IRQ(46);  DECLARE_IRQ(47);
#undef DECLARE_IRQ

extern void idt_load(const struct idt_pointer *pointer);
extern void enter_user_mode(unsigned int entry, unsigned int stack_top);
extern void ring3_demo_user(void);
extern void ring3_demo_return_trampoline(void);
extern void syscall128(void);
extern unsigned char user_blob_start[];
extern unsigned char user_blob_end[];
extern void ring3_syscall_demo_user(void);
extern void ring3_protection_demo_user(void);
extern unsigned char ring3_syscall_message[];
extern unsigned char ring3_syscall_message_end[];

static char command[COMMAND_MAX];
static unsigned int command_length = 0;
#define DESKTOP_TERMINAL_OUTPUT_MAX 1024U
#define DESKTOP_TERMINAL_INPUT_MAX 120U
#define DESKTOP_EDITOR_BUFFER_MAX 4096U
static int desktop_terminal_capture = 0;
static char desktop_terminal_output[DESKTOP_TERMINAL_OUTPUT_MAX];
static unsigned int desktop_terminal_output_length = 0U;
static char desktop_editor_buffer[DESKTOP_EDITOR_BUFFER_MAX];
static unsigned int desktop_editor_length = 0U;
static unsigned int desktop_editor_cursor = 0U;
static unsigned int desktop_editor_scroll = 0U;
static int desktop_editor_file = -1;
static int desktop_editor_dirty = 0;
static const char *desktop_editor_status = "";
static int command_is(const char *expected);
static int command_starts_with(const char *prefix);
static void put_char(char character);
static void copy_kernel_device_mappings(void);
static void run_command(void);
static void show_prompt(void);
static unsigned int entries_in_directory(unsigned char parent);
static unsigned int string_length(const char *s);
static int filesystem_has_magic(const unsigned char *sector);
static int file_store_ready;
static unsigned int mouse_pointer_x = 0U;
static unsigned int mouse_pointer_y = 0U;
static int last_mouse_relative_x = 0;
static int last_mouse_relative_y = 0;
static unsigned int memory_lower_kib = 0;
static unsigned int memory_upper_kib = 0;
static int memory_info_available = 0;
static struct memory_region memory_regions[MAX_MEMORY_REGIONS];
static unsigned int memory_region_count = 0;
static int memory_map_available = 0;
static int memory_map_truncated = 0;
static struct framebuffer_info boot_framebuffer;
static unsigned int framebuffer_virtual_address = 0U;
static struct page_range page_ranges[MAX_MEMORY_REGIONS];
static unsigned int page_range_count = 0;
static unsigned int current_range = 0;
static unsigned int next_page = 0;
static unsigned int active_page_count = 0;
static unsigned int active_pages[MAX_TRACKED_PAGES];
static unsigned int released_pages[MAX_TRACKED_PAGES];
static unsigned int released_page_count = 0;
static unsigned int kernel_end_address = 0;
static int page_allocator_available = 0;

/* Paging state.
   32 MiB = 8 page tables (each 4 MiB = 1024 * 4 KiB). */
#define PAGE_TABLES_FOR_LIMIT (PAGING_MAPPED_LIMIT / 0x400000U)
static unsigned int page_directory[1024] __attribute__((aligned(4096)));
static unsigned int page_tables[PAGE_TABLES_FOR_LIMIT][1024]
    __attribute__((aligned(4096)));
static unsigned int user_address_space_directory[1024]
    __attribute__((aligned(4096)));
static unsigned int user_address_space_table[1024]
    __attribute__((aligned(4096)));
static unsigned int dynamic_page_tables[VM_DYNAMIC_TABLES][1024]
    __attribute__((aligned(4096)));
static unsigned int framebuffer_page_tables[FRAMEBUFFER_MAX_PAGE_TABLES][1024]
    __attribute__((aligned(4096)));
static unsigned int dynamic_page_table_directory[VM_DYNAMIC_TABLES];
static int dynamic_page_table_used[VM_DYNAMIC_TABLES];
static unsigned int dynamic_mapped_pages = 0U;
static int paging_enabled = 0;

static volatile int ring3_demo_active = 0;
static volatile int ring3_demo_trap_seen = 0;
static volatile int syscall_demo_active = 0;
static volatile int syscall_demo_write_seen = 0;
static volatile int syscall_demo_yield_seen = 0;
static volatile int syscall_demo_exit_seen = 0;
static volatile int syscall_demo_bad_pointer_seen = 0;
static volatile int syscall_demo_large_buffer_seen = 0;
static volatile int syscall_demo_cross_page_seen = 0;
static volatile int syscall_demo_unknown_number_seen = 0;
static volatile unsigned int syscall_demo_exit_status = 0xFFFFFFFFU;
static volatile int user_protection_fault_seen = 0;
static volatile int user_demo_active = 0;
static volatile int embedded_app_active = 0;
static volatile int embedded_app_exit_seen = 0;
static volatile unsigned int embedded_app_exit_status = 0xFFFFFFFFU;
static unsigned int user_code_physical = 0U;
static unsigned int user_stack_physical = 0U;
static unsigned int address_space_code_physical = 0U;
static unsigned int address_space_stack_physical = 0U;
static unsigned int *active_user_address_space = 0;
static unsigned char boot_app_image[BOOT_APP_MAX_SIZE];
static unsigned int boot_app_image_size = 0U;
static unsigned char boot_filedemo_image[BOOT_APP_MAX_SIZE];
static unsigned int boot_filedemo_image_size = 0U;
static unsigned char app_image_buffer[BOOT_APP_MAX_SIZE];

#define MAX_APP_FILE_HANDLES 4U
#define APP_FILE_READ 1U
#define APP_FILE_WRITE 2U
#define APP_FILE_CREATE 4U
#define APP_FILE_TRUNCATE 8U

struct app_file_handle {
    unsigned int slot;
    unsigned int offset;
    unsigned int flags;
    unsigned short uid;
    unsigned short gid;
    int open;
};

static struct app_file_handle app_file_handles[MAX_APP_FILE_HANDLES];

/* Stage 2 task model. The bootstrap task continues on GRUB's stack while
   worker tasks use reserved stacks and saved cooperative/interrupt contexts. */
enum task_state {
    TASK_UNUSED = 0,
    TASK_READY,
    TASK_RUNNING,
    TASK_BLOCKED,
    TASK_EXITED
};

struct task_context {
    unsigned int edi;
    unsigned int esi;
    unsigned int ebp;
    unsigned int esp;
    unsigned int ebx;
    unsigned int edx;
    unsigned int ecx;
    unsigned int eax;
    unsigned int eip;
    unsigned int eflags;
};

struct task_control_block {
    unsigned int id;
    volatile enum task_state state;
    unsigned short uid;
    unsigned short gid;
    char name[TASK_NAME_MAX + 1U];
    struct task_context context;
    /* Interrupt frames are used by the timer scheduler, separately from the
       cooperative context above. */
    unsigned int interrupt_esp;
    /* Nonzero only while a task is blocked until a PIT tick deadline. */
    volatile unsigned int wake_tick;
    void (*entry)(void);
    unsigned char kernel_stack[TASK_STACK_SIZE] __attribute__((aligned(16)));
};

extern void task_switch(struct task_context *old_context,
                        const struct task_context *new_context);

static struct task_control_block tasks[MAX_TASKS];
static volatile unsigned int current_task_id = 0U;
static unsigned int task_count = 0U;
static unsigned int task_switch_count = 0U;
static volatile unsigned int timer_preemption_count = 0U;
static int task_model_ready = 0;
static int task_switching_enabled = 0;
static volatile int timer_preemption_enabled = 0;
/* IRQ0 sets this; deadline scans happen later in task context. */
static volatile int task_wakeup_pending = 0;

static unsigned int save_and_disable_interrupts(void);
static void restore_interrupts(unsigned int flags);
static void process_sleep_wakeups(void);

/* File metadata and contents are cached in RAM and backed by the QEMU disk. */
struct file_entry {
    char name[FILENAME_MAX_LEN + 1U]; /* NUL-terminated. */
    char content[FILE_CONTENT_MAX + 1U]; /* NUL-terminated. */
    int used;
    int is_directory;
    unsigned char parent;
    unsigned short first_cluster;
    unsigned short cluster_count;
    unsigned short owner_uid;
    unsigned short owner_gid;
    unsigned short mode;
};

struct user_account {
    unsigned short uid;
    unsigned short gid;
    const char *name;
    int administrator;
};

struct account_credential {
    unsigned short uid;
    unsigned char enabled;
    unsigned char salt[AUTH_SALT_SIZE];
    unsigned char digest[AUTH_DIGEST_SIZE];
};

static const struct user_account user_accounts[ACCOUNT_COUNT] = {
    {ACCOUNT_UID_ROOT, ACCOUNT_GID_ROOT, "root", 1},
    {ACCOUNT_UID_GUEST, ACCOUNT_GID_GUEST, "guest", 0}
};
static unsigned short session_uid = ACCOUNT_UID_ROOT;
static unsigned short session_gid = ACCOUNT_GID_ROOT;
static unsigned short process_uid = ACCOUNT_UID_ROOT;
static unsigned short process_gid = ACCOUNT_GID_ROOT;
static struct account_credential account_credentials[ACCOUNT_COUNT] = {
    {ACCOUNT_UID_ROOT, 0U, {0U}, {0U}},
    {ACCOUNT_UID_GUEST, 0U, {0U}, {0U}}
};
static unsigned int auth_flow = AUTH_FLOW_NONE;
static unsigned int auth_target_index = 0U;
static unsigned int auth_input_length = 0U;
static int auth_username_visible = 0;
static int login_required = 0;
static unsigned int auth_salt_counter = 0U;
static char auth_input[AUTH_INPUT_MAX];
static char auth_pending_password[AUTH_INPUT_MAX];
static int strings_equal(const char *a, const char *b);

static const struct user_account *account_by_uid(unsigned short uid)
{
    for (unsigned int i = 0U; i < ACCOUNT_COUNT; ++i) {
        if (user_accounts[i].uid == uid) return &user_accounts[i];
    }
    return 0;
}

static int account_group_exists(unsigned short gid)
{
    for (unsigned int i = 0U; i < ACCOUNT_COUNT; ++i) {
        if (user_accounts[i].gid == gid) return 1;
    }
    return 0;
}

struct sha256_context {
    unsigned int state[8];
    unsigned long long bit_length;
    unsigned char block[64];
    unsigned int block_length;
};

static void secure_zero(void *memory, unsigned int length)
{
    volatile unsigned char *bytes = (volatile unsigned char *)memory;
    for (unsigned int i = 0U; i < length; ++i) bytes[i] = 0U;
}

static const unsigned int sha256_round_constants[64] = {
    0x428A2F98U, 0x71374491U, 0xB5C0FBCFU, 0xE9B5DBA5U,
    0x3956C25BU, 0x59F111F1U, 0x923F82A4U, 0xAB1C5ED5U,
    0xD807AA98U, 0x12835B01U, 0x243185BEU, 0x550C7DC3U,
    0x72BE5D74U, 0x80DEB1FEU, 0x9BDC06A7U, 0xC19BF174U,
    0xE49B69C1U, 0xEFBE4786U, 0x0FC19DC6U, 0x240CA1CCU,
    0x2DE92C6FU, 0x4A7484AAU, 0x5CB0A9DCU, 0x76F988DAU,
    0x983E5152U, 0xA831C66DU, 0xB00327C8U, 0xBF597FC7U,
    0xC6E00BF3U, 0xD5A79147U, 0x06CA6351U, 0x14292967U,
    0x27B70A85U, 0x2E1B2138U, 0x4D2C6DFCU, 0x53380D13U,
    0x650A7354U, 0x766A0ABBU, 0x81C2C92EU, 0x92722C85U,
    0xA2BFE8A1U, 0xA81A664BU, 0xC24B8B70U, 0xC76C51A3U,
    0xD192E819U, 0xD6990624U, 0xF40E3585U, 0x106AA070U,
    0x19A4C116U, 0x1E376C08U, 0x2748774CU, 0x34B0BCB5U,
    0x391C0CB3U, 0x4ED8AA4AU, 0x5B9CCA4FU, 0x682E6FF3U,
    0x748F82EEU, 0x78A5636FU, 0x84C87814U, 0x8CC70208U,
    0x90BEFFFAU, 0xA4506CEBU, 0xBEF9A3F7U, 0xC67178F2U
};

static unsigned int sha256_rotate_right(unsigned int value,
                                        unsigned int amount)
{
    return (value >> amount) | (value << (32U - amount));
}

static void sha256_transform(struct sha256_context *context,
                             const unsigned char *block)
{
    unsigned int words[64];
    for (unsigned int i = 0U; i < 16U; ++i) {
        words[i] = ((unsigned int)block[i * 4U] << 24) |
                   ((unsigned int)block[i * 4U + 1U] << 16) |
                   ((unsigned int)block[i * 4U + 2U] << 8) |
                   (unsigned int)block[i * 4U + 3U];
    }
    for (unsigned int i = 16U; i < 64U; ++i) {
        unsigned int x = words[i - 15U];
        unsigned int y = words[i - 2U];
        unsigned int s0 = sha256_rotate_right(x, 7U) ^
                          sha256_rotate_right(x, 18U) ^ (x >> 3U);
        unsigned int s1 = sha256_rotate_right(y, 17U) ^
                          sha256_rotate_right(y, 19U) ^ (y >> 10U);
        words[i] = words[i - 16U] + s0 + words[i - 7U] + s1;
    }

    unsigned int a = context->state[0];
    unsigned int b = context->state[1];
    unsigned int c = context->state[2];
    unsigned int d = context->state[3];
    unsigned int e = context->state[4];
    unsigned int f = context->state[5];
    unsigned int g = context->state[6];
    unsigned int h = context->state[7];
    for (unsigned int i = 0U; i < 64U; ++i) {
        unsigned int s1 = sha256_rotate_right(e, 6U) ^
                          sha256_rotate_right(e, 11U) ^
                          sha256_rotate_right(e, 25U);
        unsigned int choose = (e & f) ^ (~e & g);
        unsigned int temp1 = h + s1 + choose +
                             sha256_round_constants[i] + words[i];
        unsigned int s0 = sha256_rotate_right(a, 2U) ^
                          sha256_rotate_right(a, 13U) ^
                          sha256_rotate_right(a, 22U);
        unsigned int majority = (a & b) ^ (a & c) ^ (b & c);
        unsigned int temp2 = s0 + majority;
        h = g; g = f; f = e; e = d + temp1;
        d = c; c = b; b = a; a = temp1 + temp2;
    }
    context->state[0] += a; context->state[1] += b;
    context->state[2] += c; context->state[3] += d;
    context->state[4] += e; context->state[5] += f;
    context->state[6] += g; context->state[7] += h;
}

static void sha256_initialize(struct sha256_context *context)
{
    static const unsigned int initial[8] = {
        0x6A09E667U, 0xBB67AE85U, 0x3C6EF372U, 0xA54FF53AU,
        0x510E527FU, 0x9B05688CU, 0x1F83D9ABU, 0x5BE0CD19U
    };
    for (unsigned int i = 0U; i < 8U; ++i) context->state[i] = initial[i];
    context->bit_length = 0ULL;
    context->block_length = 0U;
}

static void sha256_update(struct sha256_context *context,
                          const unsigned char *data, unsigned int length)
{
    for (unsigned int i = 0U; i < length; ++i) {
        context->block[context->block_length++] = data[i];
        if (context->block_length == 64U) {
            sha256_transform(context, context->block);
            context->bit_length += 512ULL;
            context->block_length = 0U;
        }
    }
}

static void sha256_finish(struct sha256_context *context,
                          unsigned char digest[AUTH_DIGEST_SIZE])
{
    context->bit_length += (unsigned long long)context->block_length * 8ULL;
    context->block[context->block_length++] = 0x80U;
    if (context->block_length > 56U) {
        while (context->block_length < 64U) {
            context->block[context->block_length++] = 0U;
        }
        sha256_transform(context, context->block);
        context->block_length = 0U;
    }
    while (context->block_length < 56U) {
        context->block[context->block_length++] = 0U;
    }
    for (unsigned int i = 0U; i < 8U; ++i) {
        context->block[63U - i] = (unsigned char)(context->bit_length >> (i * 8U));
    }
    sha256_transform(context, context->block);
    for (unsigned int i = 0U; i < 8U; ++i) {
        digest[i * 4U] = (unsigned char)(context->state[i] >> 24);
        digest[i * 4U + 1U] = (unsigned char)(context->state[i] >> 16);
        digest[i * 4U + 2U] = (unsigned char)(context->state[i] >> 8);
        digest[i * 4U + 3U] = (unsigned char)context->state[i];
    }
}

static void sha256_hash(const unsigned char *data, unsigned int length,
                        unsigned char digest[AUTH_DIGEST_SIZE])
{
    struct sha256_context context;
    sha256_initialize(&context);
    sha256_update(&context, data, length);
    sha256_finish(&context, digest);
    secure_zero(&context, sizeof(context));
}

static void hmac_sha256(const unsigned char *key, unsigned int key_length,
                        const unsigned char *data, unsigned int data_length,
                        unsigned char digest[AUTH_DIGEST_SIZE])
{
    unsigned char key_block[64];
    unsigned char inner[128];
    unsigned char inner_digest[AUTH_DIGEST_SIZE];
    unsigned char outer[96];
    for (unsigned int i = 0U; i < 64U; ++i) key_block[i] = 0U;
    if (key_length > 64U) {
        sha256_hash(key, key_length, inner_digest);
        key = inner_digest;
        key_length = AUTH_DIGEST_SIZE;
    }
    for (unsigned int i = 0U; i < key_length; ++i) key_block[i] = key[i];
    for (unsigned int i = 0U; i < 64U; ++i) inner[i] = key_block[i] ^ 0x36U;
    for (unsigned int i = 0U; i < data_length; ++i) inner[64U + i] = data[i];
    sha256_hash(inner, 64U + data_length, inner_digest);
    for (unsigned int i = 0U; i < 64U; ++i) outer[i] = key_block[i] ^ 0x5CU;
    for (unsigned int i = 0U; i < AUTH_DIGEST_SIZE; ++i) {
        outer[64U + i] = inner_digest[i];
    }
    sha256_hash(outer, sizeof(outer), digest);
    secure_zero(key_block, sizeof(key_block));
    secure_zero(inner, sizeof(inner));
    secure_zero(inner_digest, sizeof(inner_digest));
    secure_zero(outer, sizeof(outer));
}

static void password_hash(const char *password,
                          const unsigned char salt[AUTH_SALT_SIZE],
                          unsigned char digest[AUTH_DIGEST_SIZE])
{
    unsigned char input[AUTH_SALT_SIZE + 4U];
    unsigned char u[AUTH_DIGEST_SIZE];
    unsigned char accumulator[AUTH_DIGEST_SIZE];
    unsigned int password_length = string_length(password);
    for (unsigned int i = 0U; i < AUTH_SALT_SIZE; ++i) input[i] = salt[i];
    input[AUTH_SALT_SIZE] = 0U;
    input[AUTH_SALT_SIZE + 1U] = 0U;
    input[AUTH_SALT_SIZE + 2U] = 0U;
    input[AUTH_SALT_SIZE + 3U] = 1U;
    hmac_sha256((const unsigned char *)password, password_length,
                input, sizeof(input), u);
    for (unsigned int i = 0U; i < AUTH_DIGEST_SIZE; ++i) {
        accumulator[i] = u[i];
    }
    for (unsigned int iteration = 1U;
         iteration < AUTH_PBKDF2_ITERATIONS; ++iteration) {
        hmac_sha256((const unsigned char *)password, password_length,
                    u, AUTH_DIGEST_SIZE, u);
        for (unsigned int i = 0U; i < AUTH_DIGEST_SIZE; ++i) {
            accumulator[i] ^= u[i];
        }
    }
    for (unsigned int i = 0U; i < AUTH_DIGEST_SIZE; ++i) digest[i] = accumulator[i];
    secure_zero(input, sizeof(input));
    secure_zero(u, sizeof(u));
    secure_zero(accumulator, sizeof(accumulator));
}

static int bytes_equal_constant_time(const unsigned char *a,
                                     const unsigned char *b,
                                     unsigned int length)
{
    unsigned int difference = 0U;
    for (unsigned int i = 0U; i < length; ++i) difference |= a[i] ^ b[i];
    return difference == 0U;
}

static int account_index_by_uid(unsigned short uid)
{
    for (unsigned int i = 0U; i < ACCOUNT_COUNT; ++i) {
        if (user_accounts[i].uid == uid) return (int)i;
    }
    return -1;
}

static const struct user_account *account_by_name(const char *name)
{
    if (name == 0) return 0;
    for (unsigned int i = 0U; i < ACCOUNT_COUNT; ++i) {
        if (strings_equal(user_accounts[i].name, name)) return &user_accounts[i];
    }
    return 0;
}

static int account_password_is_set(unsigned int index)
{
    return index < ACCOUNT_COUNT && account_credentials[index].enabled != 0U;
}

static int any_account_password_is_set(void)
{
    for (unsigned int i = 0U; i < ACCOUNT_COUNT; ++i) {
        if (account_password_is_set(i)) return 1;
    }
    return 0;
}

static void auth_superblock_initialize(unsigned char *sector)
{
    static const unsigned char magic[4] = {'A', 'U', 'T', 'H'};
    for (unsigned int i = AUTH_SUPERBLOCK_MAGIC_OFFSET;
         i < DISK_SECTOR_SIZE; ++i) sector[i] = 0U;
    for (unsigned int i = 0U; i < 4U; ++i) {
        sector[AUTH_SUPERBLOCK_MAGIC_OFFSET + i] = magic[i];
    }
    sector[AUTH_SUPERBLOCK_VERSION_OFFSET] = 1U;
    sector[AUTH_SUPERBLOCK_COUNT_OFFSET] = ACCOUNT_COUNT;
    for (unsigned int i = 0U; i < ACCOUNT_COUNT; ++i) {
        unsigned int offset = AUTH_SUPERBLOCK_RECORDS_OFFSET +
                              i * AUTH_RECORD_SIZE;
        sector[offset] = (unsigned char)(user_accounts[i].uid & 0xFFU);
        sector[offset + 1U] = (unsigned char)(user_accounts[i].uid >> 8);
    }
}

static int auth_superblock_load(const unsigned char *sector,
                                unsigned int filesystem_version)
{
    static const unsigned char magic[4] = {'A', 'U', 'T', 'H'};
    for (unsigned int i = 0U; i < ACCOUNT_COUNT; ++i) {
        account_credentials[i].uid = user_accounts[i].uid;
        account_credentials[i].enabled = 0U;
        for (unsigned int j = 0U; j < AUTH_SALT_SIZE; ++j) {
            account_credentials[i].salt[j] = 0U;
        }
        for (unsigned int j = 0U; j < AUTH_DIGEST_SIZE; ++j) {
            account_credentials[i].digest[j] = 0U;
        }
    }
    if (filesystem_version < 6U) {
        for (unsigned int i = AUTH_SUPERBLOCK_MAGIC_OFFSET;
             i < DISK_SECTOR_SIZE; ++i) {
            if (sector[i] != 0U) return FILESYSTEM_FORMAT_ERROR;
        }
        return 0;
    }
    for (unsigned int i = 0U; i < 4U; ++i) {
        if (sector[AUTH_SUPERBLOCK_MAGIC_OFFSET + i] != magic[i]) {
            return FILESYSTEM_CORRUPT_ERROR;
        }
    }
    if (sector[AUTH_SUPERBLOCK_VERSION_OFFSET] != 1U ||
        sector[AUTH_SUPERBLOCK_COUNT_OFFSET] != ACCOUNT_COUNT ||
        sector[18U] != 0U || sector[19U] != 0U) {
        return FILESYSTEM_CORRUPT_ERROR;
    }
    for (unsigned int i = 0U; i < ACCOUNT_COUNT; ++i) {
        unsigned int offset = AUTH_SUPERBLOCK_RECORDS_OFFSET +
                              i * AUTH_RECORD_SIZE;
        unsigned short uid = (unsigned short)sector[offset] |
                             ((unsigned short)sector[offset + 1U] << 8);
        if (uid != user_accounts[i].uid || sector[offset + 2U] > 1U ||
            sector[offset + 3U] != 0U) {
            return FILESYSTEM_CORRUPT_ERROR;
        }
        account_credentials[i].enabled = sector[offset + 2U];
        for (unsigned int j = 0U; j < AUTH_SALT_SIZE; ++j) {
            account_credentials[i].salt[j] = sector[offset + 4U + j];
        }
        for (unsigned int j = 0U; j < AUTH_DIGEST_SIZE; ++j) {
            account_credentials[i].digest[j] = sector[offset + 20U + j];
        }
        if (account_credentials[i].enabled == 0U) {
            for (unsigned int j = 0U; j < AUTH_SALT_SIZE; ++j) {
                if (account_credentials[i].salt[j] != 0U) {
                    return FILESYSTEM_CORRUPT_ERROR;
                }
            }
            for (unsigned int j = 0U; j < AUTH_DIGEST_SIZE; ++j) {
                if (account_credentials[i].digest[j] != 0U) {
                    return FILESYSTEM_CORRUPT_ERROR;
                }
            }
        }
    }
    for (unsigned int i = AUTH_SUPERBLOCK_RECORDS_OFFSET +
                         ACCOUNT_COUNT * AUTH_RECORD_SIZE;
         i < DISK_SECTOR_SIZE; ++i) {
        if (sector[i] != 0U) return FILESYSTEM_CORRUPT_ERROR;
    }
    return 0;
}

static void auth_superblock_save(unsigned char *sector)
{
    auth_superblock_initialize(sector);
    for (unsigned int i = 0U; i < ACCOUNT_COUNT; ++i) {
        unsigned int offset = AUTH_SUPERBLOCK_RECORDS_OFFSET +
                              i * AUTH_RECORD_SIZE;
        sector[offset + 2U] = account_credentials[i].enabled;
        for (unsigned int j = 0U; j < AUTH_SALT_SIZE; ++j) {
            sector[offset + 4U + j] = account_credentials[i].salt[j];
        }
        for (unsigned int j = 0U; j < AUTH_DIGEST_SIZE; ++j) {
            sector[offset + 20U + j] = account_credentials[i].digest[j];
        }
    }
}

static void auth_generate_salt(unsigned short uid,
                               unsigned char salt[AUTH_SALT_SIZE])
{
    unsigned int low = 0U;
    unsigned int high = 0U;
    __asm__ volatile ("rdtsc" : "=a" (low), "=d" (high));
    unsigned int state = low ^ high ^ timer_ticks() ^
                         ((unsigned int)uid << 16) ^ ++auth_salt_counter;
    if (state == 0U) state = 0xA341316CU;
    for (unsigned int i = 0U; i < AUTH_SALT_SIZE; ++i) {
        state ^= state << 13U;
        state ^= state >> 17U;
        state ^= state << 5U;
        salt[i] = (unsigned char)(state >> ((i & 3U) * 8U));
    }
}

static int auth_superblock_write(void)
{
    unsigned char sector[DISK_SECTOR_SIZE];
    int result = block_read_sectors(FILESYSTEM_SUPER_LBA, 1U, sector);
    if (result < 0 || !filesystem_has_magic(sector) ||
        sector[8] != FILESYSTEM_VERSION) {
        return result < 0 ? result : FILESYSTEM_CORRUPT_ERROR;
    }
    auth_superblock_save(sector);
    result = block_write_sectors(FILESYSTEM_SUPER_LBA, 1U, sector);
    if (result < 0) file_store_ready = 0;
    return result;
}

static void put_file_mode(unsigned short mode)
{
    static const unsigned short bits[9] = {
        0400U, 0200U, 0100U, 0040U, 0020U, 0010U, 0004U, 0002U, 0001U
    };
    static const char labels[9] = {'r', 'w', 'x', 'r', 'w', 'x', 'r', 'w', 'x'};
    for (unsigned int i = 0U; i < 9U; ++i) {
        put_char((mode & bits[i]) != 0U ? labels[i] : '-');
    }
}

static unsigned short file_default_mode(int is_directory)
{
    return is_directory ? FILE_MODE_DEFAULT_DIRECTORY : FILE_MODE_DEFAULT_FILE;
}

static void file_set_default_permissions(struct file_entry *file,
                                         int is_directory)
{
    file->owner_uid = session_uid;
    file->owner_gid = session_gid;
    file->mode = file_default_mode(is_directory);
}

static int file_access_allowed(const struct file_entry *file,
                              unsigned short uid, unsigned short gid,
                              unsigned int requested)
{
    if (file == 0 || !file->used || (requested & ~7U) != 0U) return 0;
    if (uid == ACCOUNT_UID_ROOT) return 1;

    unsigned int shift = uid == file->owner_uid ? 6U :
        (gid == file->owner_gid ? 3U : 0U);
    unsigned int granted = (file->mode >> shift) & 7U;
    return (granted & requested) == requested;
}

static unsigned short current_process_uid(void)
{
    return current_task_id < MAX_TASKS ? tasks[current_task_id].uid : process_uid;
}

static unsigned short current_process_gid(void)
{
    return current_task_id < MAX_TASKS ? tasks[current_task_id].gid : process_gid;
}

static int file_parse_octal_mode(const char *text, unsigned short *mode)
{
    unsigned int value = 0U;
    unsigned int digits = 0U;
    if (text == 0 || mode == 0) return 0;
    while (text[digits] >= '0' && text[digits] <= '7') {
        if (digits >= 4U) return 0;
        value = value * 8U + (unsigned int)(text[digits] - '0');
        ++digits;
    }
    if (digits == 0U || text[digits] != '\0' ||
        value > FILE_MODE_VALID_MASK) return 0;
    *mode = (unsigned short)value;
    return 1;
}

/* Freestanding builds cannot rely on the compiler-provided libc memcpy. */
static void file_entry_copy(struct file_entry *destination,
                            const struct file_entry *source)
{
    unsigned int i;

    for (i = 0U; i < FILENAME_MAX_LEN + 1U; ++i) {
        destination->name[i] = source->name[i];
    }
    for (i = 0U; i < FILE_CONTENT_MAX + 1U; ++i) {
        destination->content[i] = source->content[i];
    }
    destination->used = source->used;
    destination->is_directory = source->is_directory;
    destination->parent = source->parent;
    destination->first_cluster = source->first_cluster;
    destination->cluster_count = source->cluster_count;
    destination->owner_uid = source->owner_uid;
    destination->owner_gid = source->owner_gid;
    destination->mode = source->mode;
}

static struct file_entry files[MAX_FILES];
static int file_parent_allows(unsigned char parent,
                              unsigned short uid, unsigned short gid,
                              unsigned int requested)
{
    unsigned char ancestor = parent;
    for (unsigned int depth = 0U; ancestor != FILE_PARENT_ROOT; ++depth) {
        if (depth >= MAX_FILES || ancestor >= MAX_FILES ||
            !files[ancestor].used || !files[ancestor].is_directory ||
            !file_access_allowed(&files[ancestor], uid, gid,
                                 FILE_ACCESS_EXECUTE)) {
            return 0;
        }
        ancestor = files[ancestor].parent;
    }
    if (uid == ACCOUNT_UID_ROOT) return 1;
    if (parent == FILE_PARENT_ROOT) {
        unsigned int granted = (FILE_MODE_DEFAULT_DIRECTORY >> 0U) & 7U;
        return (granted & requested) == requested;
    }
    return file_access_allowed(&files[parent], uid, gid, requested);
}

/* Shared transaction backup avoids large per-command stack allocations. */
static struct file_entry file_entry_backup;
static unsigned short filesystem_fat[FILESYSTEM_FAT_ENTRIES];
static unsigned short filesystem_fat_backup[FILESYSTEM_FAT_ENTRIES];
static unsigned char filesystem_fat_disk[FILESYSTEM_FAT_SECTORS * DISK_SECTOR_SIZE];
static unsigned char filesystem_scan_buffer[DISK_SECTOR_SIZE * 32U];
static char filesystem_write_buffer[FILE_CONTENT_MAX + 1U];
static unsigned char filesystem_cluster_seen[FILESYSTEM_CLUSTER_COUNT];
static int file_store_ready = 0;
static int file_store_error = 0;
static unsigned char current_directory = FILE_PARENT_ROOT;
static void report_file_store_unavailable(void);
static int filesystem_save_change(unsigned int slot,
                                 const struct file_entry *previous);

static void clear_screen(void)
{
    display_clear();
}

static void put_char(char character)
{
    if (desktop_terminal_capture) {
        if (desktop_terminal_output_length < DESKTOP_TERMINAL_OUTPUT_MAX - 1U) {
            desktop_terminal_output[desktop_terminal_output_length++] = character;
            desktop_terminal_output[desktop_terminal_output_length] = '\0';
        }
    } else {
        display_put_char(character);
    }
    serial_write_char(character);
}

static void put_string(const char *text)
{
    for (unsigned int i = 0; text[i] != '\0'; ++i) {
        put_char(text[i]);
    }
}

static void put_unsigned(unsigned int value)
{
    char digits[10];
    unsigned int count = 0;

    if (value == 0U) {
        put_char('0');
        return;
    }

    while (value > 0U && count < sizeof(digits)) {
        digits[count++] = (char)('0' + (value % 10U));
        value /= 10U;
    }

    while (count > 0U) {
        put_char(digits[--count]);
    }
}

static void put_signed(int value)
{
    if (value < 0) {
        put_char('-');
        put_unsigned((unsigned int)(-value));
    } else {
        put_unsigned((unsigned int)value);
    }
}

static void put_hex32(unsigned int value)
{
    static const char hex[] = "0123456789ABCDEF";
    for (int shift = 28; shift >= 0; shift -= 4) {
        put_char(hex[(value >> (unsigned int)shift) & 0x0FU]);
    }
}

static void put_hex8(unsigned char value)
{
    static const char hex[] = "0123456789ABCDEF";
    put_char(hex[(value >> 4) & 0x0FU]);
    put_char(hex[value & 0x0FU]);
}

static void put_hex16(unsigned short value)
{
    static const char hex[] = "0123456789ABCDEF";
    for (int shift = 12; shift >= 0; shift -= 4) {
        put_char(hex[(value >> (unsigned int)shift) & 0x0FU]);
    }
}

static void show_pci_devices(void)
{
    static struct pci_device_info devices[PCI_DEVICE_LIST_CAPACITY];
    unsigned int count = pci_discover(devices, PCI_DEVICE_LIST_CAPACITY);
    unsigned int shown = count < PCI_DEVICE_LIST_CAPACITY
        ? count : PCI_DEVICE_LIST_CAPACITY;

    put_string("PCI functions found: ");
    put_unsigned(count);
    put_char('\n');
    if (count == 0U) {
        put_string("No PCI functions were discovered.\n");
        return;
    }

    for (unsigned int i = 0U; i < shown; ++i) {
        put_string("PCI ");
        put_hex8(devices[i].bus);
        put_char(':');
        put_hex8(devices[i].device);
        put_char('.');
        put_unsigned(devices[i].function);
        put_string(" vendor=0x");
        put_hex16(devices[i].vendor_id);
        put_string(" device=0x");
        put_hex16(devices[i].device_id);
        put_string(" class=0x");
        put_hex8(devices[i].class_code);
        put_string(" subclass=0x");
        put_hex8(devices[i].subclass);
        put_string(" prog-if=0x");
        put_hex8(devices[i].programming_interface);
        put_char('\n');
    }
    if (count > shown) {
        put_string("Output limited to the first ");
        put_unsigned(shown);
        put_string(" functions.\n");
    }
}

static void show_network_info(void)
{
    struct rtl8139_status status;
    struct network_config config;
    rtl8139_get_status(&status);
    network_get_config(&config);
    put_string("Network adapter: RTL8139\n");
    if (!status.discovered) {
        put_string("State: unavailable (no RTL8139 found)\n");
        put_string("Details: ");
        put_string(rtl8139_error_string(status.error));
        put_char('\n');
        return;
    }

    put_string("PCI: ");
    put_hex8(status.bus);
    put_char(':');
    put_hex8(status.device);
    put_char('.');
    put_unsigned(status.function);
    put_string(" vendor=0x10EC device=0x8139\nI/O base: 0x");
    put_hex16(status.io_base);
    put_string("\nMAC: ");
    for (unsigned int i = 0U; i < sizeof(status.mac); ++i) {
        if (i != 0U) put_char(':');
        put_hex8(status.mac[i]);
    }
    put_string("\nLink: ");
    put_string(status.link_up ? "up\n" : "down\n");
    put_string("IPv4: ");
    for (unsigned int i = 0U; i < 4U; ++i) {
        if (i != 0U) put_char('.');
        put_unsigned(config.address[i]);
    }
    put_char('/');
    for (unsigned int i = 0U; i < 4U; ++i) {
        if (i != 0U) put_char('.');
        put_unsigned(config.netmask[i]);
    }
    put_string("  gateway: ");
    for (unsigned int i = 0U; i < 4U; ++i) {
        if (i != 0U) put_char('.');
        put_unsigned(config.gateway[i]);
    }
    put_string("\nDNS: ");
    for (unsigned int i = 0U; i < 4U; ++i) {
        if (i != 0U) put_char('.');
        put_unsigned(config.dns_server[i]);
    }
    put_string(config.dhcp_lease ? "\nDHCP: lease active\n"
                                 : "\nDHCP: no lease (QEMU defaults)\n");
    if (config.dhcp_lease) {
        put_string("Lease seconds: ");
        put_unsigned(config.lease_seconds);
        put_char('\n');
    }
    put_string("Controller: ");
    put_string(status.initialized ? "initialized; Ethernet, ARP, IPv4, ICMP, UDP ready\n"
                                  : "not initialized\n");
    if (!status.initialized) {
        put_string("Details: ");
        put_string(rtl8139_error_string(status.error));
        put_char('\n');
    }
}

static void show_dhcp(void)
{
    put_string("Requesting DHCP lease ...\n");
    if (!network_dhcp()) {
        put_string("DHCP failed or timed out; current network settings remain active.\n");
        return;
    }
    put_string("DHCP lease acquired.\n");
    show_network_info();
}

static void show_dns_lookup(const char *name)
{
    unsigned char address[4];
    put_string("DNS lookup: ");
    put_string(name);
    put_string(" ...\n");
    int result = network_dns_lookup(name, address);
    if (result != 1) {
        put_string(result == 0 ? "DNS lookup timed out or returned no A record.\n"
                               : "Invalid DNS name.\n");
        return;
    }
    put_string(name);
    put_string(" is ");
    for (unsigned int i = 0U; i < sizeof(address); ++i) {
        if (i != 0U) put_char('.');
        put_unsigned(address[i]);
    }
    put_char('\n');
}

static void show_arp_gateway(void)
{
    unsigned char mac[6];
    put_string("ARP: resolving 10.0.2.2 ...\n");
    if (!network_arp_gateway(mac)) {
        put_string("ARP request timed out. Check the QEMU RTL8139 connection.\n");
        return;
    }
    put_string("10.0.2.2 is at ");
    for (unsigned int i = 0U; i < sizeof(mac); ++i) {
        if (i != 0U) put_char(':');
        put_hex8(mac[i]);
    }
    put_char('\n');
}

static void show_ping(const char *destination)
{
    unsigned int elapsed = 0U;
    struct network_config config;
    network_get_config(&config);
    put_string("PING ");
    put_string(destination);
    put_string(" from ");
    for (unsigned int i = 0U; i < sizeof(config.address); ++i) {
        if (i != 0U) put_char('.');
        put_unsigned(config.address[i]);
    }
    put_string(" ...\n");
    int result = network_ping(destination, &elapsed);
    if (result > 0) {
        put_string("Reply from ");
        put_string(destination);
        put_string(": time=");
        put_unsigned(elapsed);
        put_string(" ticks\n");
    } else if (result == 0) {
        put_string("Request timed out.\n");
    } else {
        put_string("Invalid IPv4 address, DNS failure, or network adapter unavailable.\n");
    }
}

static void show_network_demo(void)
{
    struct network_config config;
    unsigned char dns_address[4];
    unsigned int elapsed = 0U;
    put_string("Stage 10 network demo\n");

    int dhcp_result = network_dhcp();
    put_string(dhcp_result ? "DHCP: lease acquired\n"
                           : "DHCP: unavailable; using current settings\n");
    network_get_config(&config);
    put_string("IPv4: ");
    for (unsigned int i = 0U; i < sizeof(config.address); ++i) {
        if (i != 0U) put_char('.');
        put_unsigned(config.address[i]);
    }
    put_char('\n');

    int dns_result = network_dns_lookup("example.com", dns_address);
    if (dns_result == 1) {
        put_string("DNS: example.com is ");
        for (unsigned int i = 0U; i < sizeof(dns_address); ++i) {
            if (i != 0U) put_char('.');
            put_unsigned(dns_address[i]);
        }
        put_char('\n');
    } else {
        put_string("DNS: lookup failed\n");
    }

    int ping_result = network_ping("10.0.2.2", &elapsed);
    if (ping_result > 0) {
        put_string("Gateway ping: reply in ");
        put_unsigned(elapsed);
        put_string(" ticks\n");
    } else {
        put_string("Gateway ping: failed or timed out\n");
    }

    if (dhcp_result && dns_result == 1 && ping_result > 0) {
        put_string("Network demo passed.\n");
    } else {
        put_string("Network demo incomplete; see the step results above.\n");
    }
}

static void show_power_status(void)
{
    struct power_status status;
    power_get_status(&status);
    put_string("Power control: ");
    put_string(status.acpi_tables_found ? "ACPI FADT found\n"
                                        : "ACPI tables not found\n");
    if (status.pm1a_control_port != 0U) {
        put_string("PM1a control port: 0x");
        put_hex16(status.pm1a_control_port);
        put_char('\n');
    } else {
        put_string("PM1a control port: QEMU/VirtualBox fallback 0x0604\n");
    }
    if (status.pm1b_control_port != 0U) {
        put_string("PM1b control port: 0x");
        put_hex16(status.pm1b_control_port);
        put_char('\n');
    }
    if (status.reset_port != 0U) {
        put_string("ACPI reset port: 0x");
        put_hex16(status.reset_port);
        put_string(" value: 0x");
        put_hex8(status.reset_value);
        put_char('\n');
    } else {
        put_string("Reset control: chipset/8042 fallback available\n");
    }
    put_string(status.s5_supported ? "ACPI S5 values: from DSDT AML\n"
                                  : "ACPI S5 values: QEMU-compatible fallback\n");
}

static void request_shutdown(void)
{
    if (session_uid != ACCOUNT_UID_ROOT) {
        put_string("Permission denied: shutdown requires root.\n");
        return;
    }
    if (!power_shutdown()) {
        put_string("Shutdown unavailable: ACPI could not be enabled.\n");
        return;
    }
    put_string("ACPI S5 shutdown requested.\n");
    for (;;) __asm__ volatile ("cli; hlt");
}

static void request_reboot(void)
{
    if (session_uid != ACCOUNT_UID_ROOT) {
        put_string("Permission denied: reboot requires root.\n");
        return;
    }
    put_string("ACPI reset requested.\n");
    (void)power_reboot();
    for (;;) __asm__ volatile ("cli; hlt");
}

static void show_audio_info(void)
{
    put_string("Audio output: PC speaker\n");
    put_string("Tone source: PIT channel 2, speaker gate port 0x61\n");
    put_string("Supported tone range: 37-20000 Hz\n");
}

static void run_audio_demo(void)
{
    put_string("Playing ascending and descending PC speaker tones ...\n");
    if (audio_play_demo()) {
        put_string("Audio demo completed; speaker output is off.\n");
    } else {
        put_string("Audio demo unavailable or tone setup failed.\n");
        audio_stop();
    }
}

static void cpuid_query(unsigned int leaf, unsigned int *eax,
                        unsigned int *ebx, unsigned int *ecx,
                        unsigned int *edx)
{
    __asm__ volatile ("cpuid"
                      : "=a"(*eax), "=b"(*ebx), "=c"(*ecx), "=d"(*edx)
                      : "a"(leaf), "c"(0U));
}

static void print_cpuid_vendor_word(unsigned int value)
{
    unsigned int index;
    for (index = 0U; index < 4U; ++index) {
        put_char((char)(value & 0xFFU));
        value >>= 8;
    }
}

static void show_smp_info(void)
{
    unsigned int eax;
    unsigned int ebx;
    unsigned int ecx;
    unsigned int edx;
    unsigned int max_leaf;
    unsigned int vendor_ebx;
    unsigned int vendor_edx;
    unsigned int vendor_ecx;

    cpuid_query(0U, &max_leaf, &vendor_ebx, &vendor_ecx, &vendor_edx);
    put_string("CPU vendor: ");
    print_cpuid_vendor_word(vendor_ebx);
    print_cpuid_vendor_word(vendor_edx);
    print_cpuid_vendor_word(vendor_ecx);
    put_char('\n');

    if (max_leaf < 1U) {
        put_string("CPUID topology: unavailable\n");
        put_string("SMP status: disabled; boot CPU only\n");
        return;
    }

    cpuid_query(1U, &eax, &ebx, &ecx, &edx);
    put_string("Local APIC feature: ");
    put_string((edx & (1U << 9)) != 0U ? "present\n" : "not reported\n");
    put_string("Logical CPUs per package (CPUID): ");
    if (((ebx >> 16) & 0xFFU) == 0U) {
        put_string("not reported\n");
        put_string("At least one CPU is online: the bootstrap processor\n");
    } else {
        put_unsigned((ebx >> 16) & 0xFFU);
        put_char('\n');
    }
    put_string("Bootstrap processor APIC ID: ");
    put_unsigned((ebx >> 24) & 0xFFU);
    put_string("\nSMP status: disabled; only the bootstrap processor is started\n");
    put_string("SMP prerequisites: kernel locks, interrupt routing, per-CPU state\n");
}

static void show_mouse_info(void)
{
    struct mouse_state state;
    mouse_get_state(&state);
    put_string("PS/2 mouse: ");
    put_string(state.available ? "ready\n" : "unavailable\n");
    put_string("Packets received: ");
    put_unsigned(state.packets);
    put_string("\nRelative X: ");
    put_signed(state.relative_x);
    put_string("\nRelative Y: ");
    put_signed(state.relative_y);
    put_string("\nButtons: left=");
    put_unsigned((state.buttons & 0x01U) != 0U);
    put_string(" right=");
    put_unsigned((state.buttons & 0x02U) != 0U);
    put_string(" middle=");
    put_unsigned((state.buttons & 0x04U) != 0U);
    put_string("\nButton presses: left=");
    put_unsigned(state.left_presses);
    put_string(" right=");
    put_unsigned(state.right_presses);
    put_string(" middle=");
    put_unsigned(state.middle_presses);
    put_char('\n');
}

static void poll_mouse_pointer(int mouse_enabled, int *last_relative_x,
                               int *last_relative_y, unsigned int *pointer_x,
                               unsigned int *pointer_y)
{
    if (!mouse_enabled || !display_is_graphical()) {
        return;
    }

    struct mouse_state state;
    mouse_get_state(&state);
    if (!state.available) {
        return;
    }
    int delta_x = state.relative_x - *last_relative_x;
    int delta_y = state.relative_y - *last_relative_y;
    *last_relative_x = state.relative_x;
    *last_relative_y = state.relative_y;
    if (delta_x == 0 && delta_y == 0) {
        return;
    }

    int next_x = (int)*pointer_x + delta_x;
    int next_y = (int)*pointer_y + delta_y;
    if (next_x < 0) {
        next_x = 0;
    } else if ((unsigned int)next_x >= boot_framebuffer.width) {
        next_x = (int)boot_framebuffer.width - 1;
    }
    if (next_y < 0) {
        next_y = 0;
    } else if ((unsigned int)next_y >= boot_framebuffer.height) {
        next_y = (int)boot_framebuffer.height - 1;
    }

    *pointer_x = (unsigned int)next_x;
    *pointer_y = (unsigned int)next_y;
    display_pointer_move(*pointer_x, *pointer_y);
}

static void show_framebuffer_info(void)
{
    put_string("Framebuffer: ");
    put_string(framebuffer_status_name(boot_framebuffer.status));
    put_char('\n');
    if (boot_framebuffer.status != FRAMEBUFFER_VALID) {
        return;
    }

    put_string("Address: 0x");
    put_hex32(boot_framebuffer.address_low);
    put_string("  Dimensions: ");
    put_unsigned(boot_framebuffer.width);
    put_char('x');
    put_unsigned(boot_framebuffer.height);
    put_string("  Pitch: ");
    put_unsigned(boot_framebuffer.pitch);
    put_string(" bytes  Pixel depth: ");
    put_unsigned(boot_framebuffer.bits_per_pixel);
    put_string(" bpp\nRGB masks (position:size): ");
    put_unsigned(boot_framebuffer.red_position);
    put_char(':');
    put_unsigned(boot_framebuffer.red_size);
    put_string(" ");
    put_unsigned(boot_framebuffer.green_position);
    put_char(':');
    put_unsigned(boot_framebuffer.green_size);
    put_string(" ");
    put_unsigned(boot_framebuffer.blue_position);
    put_char(':');
    put_unsigned(boot_framebuffer.blue_size);
    put_string("\nValidated bytes: ");
    put_unsigned(boot_framebuffer.byte_length_low);
    if (boot_framebuffer.byte_length_high != 0U) {
        put_string(" (high word ");
        put_unsigned(boot_framebuffer.byte_length_high);
        put_char(')');
    }
    put_char('\n');
}

static void run_graphics_demo(void)
{
    if (!display_is_graphical()) {
        put_string("Graphics demo unavailable: framebuffer is not mapped.\n");
        return;
    }

    /* The demo uses fixed coordinates; clear old shell text before drawing. */
    display_clear();
    unsigned int left = 20U;
    unsigned int y = 96U;
    unsigned int width = boot_framebuffer.width > 40U
        ? (boot_framebuffer.width - 40U) / 3U : 1U;
    display_draw_text(left, 64U, "FRAMEBUFFER DRAWING DEMO",
                      DISPLAY_COLOR_WHITE, DISPLAY_COLOR_BLACK);
    display_fill_rect(left, y, width, 42U, DISPLAY_COLOR_RED);
    display_fill_rect(left + width + 4U, y, width, 42U,
                      DISPLAY_COLOR_GREEN);
    display_fill_rect(left + (width + 4U) * 2U, y, width, 42U,
                      DISPLAY_COLOR_BLUE);
    display_draw_text(left, y + 54U, "RED", DISPLAY_COLOR_WHITE,
                      DISPLAY_COLOR_BLACK);
    display_draw_text(left + width + 4U, y + 54U, "GREEN",
                      DISPLAY_COLOR_WHITE, DISPLAY_COLOR_BLACK);
    display_draw_text(left + (width + 4U) * 2U, y + 54U, "BLUE",
                      DISPLAY_COLOR_WHITE, DISPLAY_COLOR_BLACK);
    for (unsigned int i = 0U; i < 16U; ++i) {
        display_draw_pixel(left + i, y + 104U, DISPLAY_COLOR_WHITE);
    }
    put_string("Graphics drawing demo displayed.\n");
}

static void draw_color_picker(unsigned int selected, unsigned int panel_x,
                              unsigned int panel_width,
                              unsigned int button_width,
                              unsigned int button_y)
{
    static const char *const labels[3] = { "RED", "GREEN", "BLUE" };
    static const unsigned int colors[3] = {
        DISPLAY_COLOR_RED, DISPLAY_COLOR_GREEN, DISPLAY_COLOR_BLUE
    };
    const unsigned int button_height = 54U;
    const unsigned int gap = 12U;

    for (unsigned int index = 0U; index < 3U; ++index) {
        unsigned int x = panel_x + 24U + index * (button_width + gap);
        display_fill_rect(x, button_y, button_width, button_height,
                          index == selected ? DISPLAY_COLOR_WHITE : 0x707880U);
        display_fill_rect(x + 3U, button_y + 3U, button_width - 6U,
                          button_height - 6U, colors[index]);
        display_draw_text(x + 12U, button_y + 18U, labels[index],
                          DISPLAY_COLOR_WHITE, colors[index]);
    }

    unsigned int preview_y = button_y + 82U;
    display_fill_rect(panel_x + 24U, preview_y, panel_width - 48U, 70U,
                      0x303840U);
    display_fill_rect(panel_x + 28U, preview_y + 4U,
                      panel_width - 56U, 62U, colors[selected]);
    display_draw_text(panel_x + 40U, preview_y + 25U,
                      "SELECTED COLOR", DISPLAY_COLOR_WHITE, colors[selected]);
    display_draw_text(panel_x + 24U, preview_y + 86U,
                      "Click a color. Press Q to return to the shell.",
                      DISPLAY_COLOR_WHITE, DISPLAY_COLOR_BLACK);
}

static void run_color_picker_demo(void)
{
    if (!display_is_graphical()) {
        put_string("UI demo unavailable: framebuffer is not mapped.\n");
        return;
    }
    if (boot_framebuffer.width < 360U || boot_framebuffer.height < 300U) {
        put_string("UI demo unavailable: framebuffer is too small.\n");
        return;
    }

    unsigned int panel_width = boot_framebuffer.width - 40U;
    if (panel_width > 640U) {
        panel_width = 640U;
    }
    unsigned int panel_x = (boot_framebuffer.width - panel_width) / 2U;
    unsigned int panel_y = (boot_framebuffer.height - 270U) / 2U;
    unsigned int gap = 12U;
    unsigned int button_width = (panel_width - 48U - gap * 2U) / 3U;
    unsigned int button_y = panel_y + 64U;
    unsigned int selected = 0U;
    unsigned int previous_left_presses;
    struct mouse_state state;
    mouse_get_state(&state);
    previous_left_presses = state.left_presses;

    display_clear();
    display_fill_rect(panel_x, panel_y, panel_width, 270U, 0x202830U);
    display_fill_rect(panel_x, panel_y, panel_width, 42U, 0x384450U);
    display_draw_text(panel_x + 20U, panel_y + 13U,
                      "TINYOS COLOR PICKER", DISPLAY_COLOR_WHITE, 0x384450U);
    draw_color_picker(selected, panel_x, panel_width,
                      button_width, button_y);

    for (;;) {
        poll_mouse_pointer(state.available, &last_mouse_relative_x,
                           &last_mouse_relative_y, &mouse_pointer_x,
                           &mouse_pointer_y);
        mouse_get_state(&state);
        if (state.available && state.left_presses != previous_left_presses) {
            previous_left_presses = state.left_presses;
            for (unsigned int index = 0U; index < 3U; ++index) {
                unsigned int left = panel_x + 24U +
                    index * (button_width + gap);
                unsigned int right = left + button_width;
                if (mouse_pointer_x >= left && mouse_pointer_x < right &&
                    mouse_pointer_y >= button_y &&
                    mouse_pointer_y < button_y + 54U) {
                    selected = index;
                    draw_color_picker(selected, panel_x, panel_width,
                                      button_width, button_y);
                    break;
                }
            }
        }

        if (keyboard_has_input()) {
            char key = keyboard_read_char();
            if (key == 'q' || key == 'Q') {
                break;
            }
        } else {
            __asm__ volatile ("hlt");
        }
    }

    display_clear();
    put_string("Interactive color picker closed.\n");
}

struct desktop_window {
    unsigned int x;
    unsigned int y;
    unsigned int width;
    unsigned int height;
    int open;
};

static void desktop_draw_frame(const struct desktop_window *window,
                               unsigned int index, int focused)
{
    unsigned int title_color = focused ? 0x40576AU : 0x344450U;
    unsigned int body_color = 0x1D2933U;
    unsigned int close_x = window->x + window->width - 30U;
    const char *title = index == 0U ? "TINYOS TERMINAL" :
                        index == 1U ? "FILE BROWSER" : "TEXT EDITOR";

    display_fill_rect(window->x - 2U, window->y - 2U,
                      window->width + 4U, window->height + 4U,
                      focused ? 0xB8C6D0U : 0x738390U);
    display_fill_rect(window->x, window->y, window->width,
                      window->height, body_color);
    display_fill_rect(window->x, window->y, window->width, 34U,
                      title_color);
    display_draw_text(window->x + 12U, window->y + 10U, title,
                      DISPLAY_COLOR_WHITE, title_color);
    display_fill_rect(close_x, window->y + 5U, 24U, 24U,
                      DISPLAY_COLOR_RED);
    display_draw_text(close_x + 8U, window->y + 9U, "X",
                      DISPLAY_COLOR_WHITE, DISPLAY_COLOR_RED);
}

static void desktop_draw_terminal(const struct desktop_window *window,
                                 int focused)
{
    desktop_draw_frame(window, 0U, focused);
    unsigned int max_columns = (window->width - 24U) / 8U;
    unsigned int visible_rows = (window->height - 92U) / 18U;
    unsigned int output_y = window->y + 44U;
    unsigned int max_output_y = window->y + window->height - 45U;
    if (visible_rows > 12U) visible_rows = 12U;
    if (max_columns > 58U) max_columns = 58U;
    if (max_columns > 0U && visible_rows > 0U) {
        display_fill_rect(window->x + 8U, output_y,
                          window->width - 16U, max_output_y - output_y,
                          0x111A21U);
        unsigned int start = 0U;
        unsigned int lines = 0U;
        for (unsigned int i = desktop_terminal_output_length; i > 0U; --i) {
            if (desktop_terminal_output[i - 1U] == '\n') {
                ++lines;
                if (lines >= visible_rows) {
                    start = i;
                    break;
                }
            }
        }
        char line[60];
        unsigned int line_length = 0U;
        unsigned int row = 0U;
        for (unsigned int i = start; i <= desktop_terminal_output_length &&
             row < visible_rows; ++i) {
            char character = i == desktop_terminal_output_length ? '\n' :
                             desktop_terminal_output[i];
            if (character == '\n') {
                line[line_length] = '\0';
                display_draw_text(window->x + 14U,
                    output_y + row * 18U, line,
                    DISPLAY_COLOR_WHITE, 0x111A21U);
                ++row;
                line_length = 0U;
            } else if (line_length < max_columns && line_length < 59U) {
                line[line_length++] = character;
            }
        }
    }

    unsigned int input_y = window->y + window->height - 34U;
    display_fill_rect(window->x + 8U, input_y - 2U,
                      window->width - 16U, 26U, 0x263B4DU);
    display_draw_text(window->x + 14U, input_y + 3U, "tinyos>",
                      DISPLAY_COLOR_WHITE, 0x263B4DU);
    unsigned int input_columns = (window->width - 86U) / 8U;
    unsigned int input_start = command_length > input_columns
        ? command_length - input_columns : 0U;
    unsigned int input_length = command_length - input_start;
    if (input_length > 59U) input_length = 59U;
    char input[60];
    for (unsigned int i = 0U; i < input_length; ++i) {
        input[i] = command[input_start + i];
    }
    input[input_length] = '\0';
    display_draw_text(window->x + 78U, input_y + 3U, input,
                      DISPLAY_COLOR_WHITE, 0x263B4DU);
}

static void desktop_current_path(char path[256])
{
    unsigned char segments[MAX_FILES];
    unsigned int count = 0U;
    unsigned char directory = current_directory;
    unsigned int length = 0U;
    path[length++] = '/';
    while (directory != FILE_PARENT_ROOT && count < MAX_FILES) {
        if (directory >= MAX_FILES || !files[directory].used) break;
        segments[count++] = directory;
        directory = files[directory].parent;
    }
    while (count > 0U) {
        const char *name = files[segments[--count]].name;
        for (unsigned int i = 0U; name[i] != '\0' && length < 253U; ++i) {
            path[length++] = name[i];
        }
        if (length < 254U) path[length++] = '/';
    }
    path[length] = '\0';
}

static unsigned int desktop_browser_visible_rows(
    const struct desktop_window *window)
{
    unsigned int rows = (window->height - 112U) / 20U;
    return rows == 0U ? 1U : rows;
}

static void desktop_draw_browser(const struct desktop_window *window,
                                 int focused, int selected_file,
                                 unsigned int scroll)
{
    desktop_draw_frame(window, 1U, focused);
    if (!file_store_ready) {
        display_draw_text(window->x + 14U, window->y + 52U,
                          "File store is unavailable.",
                          DISPLAY_COLOR_WHITE, 0x1D2933U);
        return;
    }

    if (!file_parent_allows(current_directory, session_uid, session_gid,
                            FILE_ACCESS_READ | FILE_ACCESS_EXECUTE)) {
        display_draw_text(window->x + 14U, window->y + 52U,
                          "Permission denied for this folder.",
                          DISPLAY_COLOR_WHITE, 0x1D2933U);
        return;
    }

    if (selected_file >= 0 && selected_file < (int)MAX_FILES &&
        files[selected_file].used && !files[selected_file].is_directory) {
        if (!file_access_allowed(&files[selected_file], session_uid,
                                 session_gid, FILE_ACCESS_READ)) {
            display_draw_text(window->x + 14U, window->y + 52U,
                              "Permission denied: file is not readable.",
                              DISPLAY_COLOR_WHITE, 0x1D2933U);
            return;
        }
        display_fill_rect(window->x + window->width - 154U,
                          window->y + 42U, 64U, 22U, 0x2D7180U);
        display_draw_text(window->x + window->width - 148U,
                          window->y + 49U, "EDIT",
                          DISPLAY_COLOR_WHITE, 0x2D7180U);
        display_fill_rect(window->x + window->width - 82U,
                          window->y + 42U, 68U, 22U, 0x2D7180U);
        display_draw_text(window->x + window->width - 74U,
                          window->y + 49U, "BACK",
                          DISPLAY_COLOR_WHITE, 0x2D7180U);
        display_draw_text(window->x + 14U, window->y + 50U,
                          files[selected_file].name,
                          DISPLAY_COLOR_WHITE, 0x1D2933U);
        unsigned int preview_y = window->y + 76U;
        unsigned int preview_height = window->height - 112U;
        /* display_draw_text advances one 8-pixel glyph plus 1 pixel spacing. */
        unsigned int columns = (window->width - 22U) / 9U;
        unsigned int rows = preview_height / 18U;
        if (columns > 58U) columns = 58U;
        if (columns == 0U) columns = 1U;
        display_fill_rect(window->x + 8U, preview_y,
                          window->width - 16U, preview_height, 0x111A21U);
        char line[60];
        unsigned int line_length = 0U;
        unsigned int row = 0U;
        const char *content = files[selected_file].content;
        for (unsigned int i = 0U; ; ++i) {
            char character = content[i];
            if (character == '\0' || character == '\n' ||
                line_length >= columns) {
                line[line_length] = '\0';
                if (row < rows) {
                    display_draw_text(window->x + 14U,
                        preview_y + row * 18U, line,
                        DISPLAY_COLOR_WHITE, 0x111A21U);
                }
                ++row;
                line_length = 0U;
                if (character == '\0' || row >= rows) break;
                if (character == '\n') continue;
            }
            line[line_length++] = character;
        }
        return;
    }

    char path[256];
    desktop_current_path(path);
    display_draw_text(window->x + 78U, window->y + 50U, path,
                      DISPLAY_COLOR_WHITE, 0x1D2933U);
    unsigned int list_y = window->y + 74U;
    unsigned int rows = desktop_browser_visible_rows(window);
    unsigned int row = 0U;
    display_fill_rect(window->x + 8U, list_y - 2U,
                      window->width - 16U, rows * 20U + 4U, 0x111A21U);
    for (unsigned int ordinal = scroll; ordinal < scroll + rows; ++ordinal) {
        int slot = -1;
        unsigned int seen = 0U;
        for (unsigned int i = 0U; i < MAX_FILES; ++i) {
            if (files[i].used && files[i].parent == current_directory) {
                if (seen == ordinal) {
                    slot = (int)i;
                    break;
                }
                ++seen;
            }
        }
        if (slot < 0) break;
        unsigned int y = list_y + row * 20U;
        display_fill_rect(window->x + 10U, y,
                          window->width - 20U, 19U,
                          (row & 1U) ? 0x1D2933U : 0x26343FU);
        display_draw_text(window->x + 16U, y + 2U,
                          files[slot].name, DISPLAY_COLOR_WHITE,
                          (row & 1U) ? 0x1D2933U : 0x26343FU);
        if (files[slot].is_directory) {
            display_draw_text(window->x + window->width - 28U,
                              y + 2U, ">", DISPLAY_COLOR_WHITE,
                              (row & 1U) ? 0x1D2933U : 0x26343FU);
        }
        ++row;
    }
    display_fill_rect(window->x + 10U, window->y + 42U,
                      58U, 22U, 0x2D7180U);
    display_draw_text(window->x + 17U, window->y + 49U, "UP",
                      DISPLAY_COLOR_WHITE, 0x2D7180U);
    display_fill_rect(window->x + 10U, window->y + window->height - 28U,
                      62U, 20U, 0x2D7180U);
    display_draw_text(window->x + 16U,
                      window->y + window->height - 23U, "PREV",
                      DISPLAY_COLOR_WHITE, 0x2D7180U);
    display_fill_rect(window->x + window->width - 72U,
                      window->y + window->height - 28U,
                      62U, 20U, 0x2D7180U);
    display_draw_text(window->x + window->width - 64U,
                      window->y + window->height - 23U, "NEXT",
                      DISPLAY_COLOR_WHITE, 0x2D7180U);
}

static void desktop_draw_editor(const struct desktop_window *window,
                                int focused)
{
    desktop_draw_frame(window, 2U, focused);
    if (desktop_editor_file < 0 || desktop_editor_file >= (int)MAX_FILES ||
        !files[desktop_editor_file].used ||
        files[desktop_editor_file].is_directory) {
        display_draw_text(window->x + 14U, window->y + 50U,
                          "No file is open.", DISPLAY_COLOR_WHITE,
                          0x1D2933U);
        return;
    }

    unsigned int columns = (window->width - 22U) / 9U;
    unsigned int rows = (window->height - 112U) / 18U;
    if (columns > 77U) columns = 77U;
    if (columns == 0U) columns = 1U;
    if (rows == 0U) rows = 1U;

    unsigned int cursor_line = 0U;
    unsigned int cursor_column = 0U;
    for (unsigned int i = 0U; i < desktop_editor_cursor; ++i) {
        if (desktop_editor_buffer[i] == '\n') {
            ++cursor_line;
            cursor_column = 0U;
        } else if (++cursor_column >= columns) {
            ++cursor_line;
            cursor_column = 0U;
        }
    }
    desktop_editor_scroll = cursor_line >= rows
        ? cursor_line - rows + 1U : 0U;

    unsigned int editor_x = window->x + 8U;
    unsigned int editor_y = window->y + 42U;
    unsigned int editor_height = window->height - 92U;
    display_fill_rect(editor_x, editor_y, window->width - 16U,
                      editor_height, 0x111A21U);
    unsigned int line_number = 0U;
    unsigned int offset = 0U;
    while (line_number < desktop_editor_scroll &&
           offset < desktop_editor_length) {
        unsigned int column = 0U;
        while (offset < desktop_editor_length &&
               desktop_editor_buffer[offset] != '\n' && column < columns) {
            ++offset;
            ++column;
        }
        if (offset < desktop_editor_length &&
            desktop_editor_buffer[offset] == '\n') ++offset;
        ++line_number;
    }

    char line[78];
    unsigned int row = 0U;
    while (row < rows && (offset <= desktop_editor_length)) {
        unsigned int line_start = offset;
        unsigned int line_length = 0U;
        while (offset < desktop_editor_length &&
               desktop_editor_buffer[offset] != '\n' &&
               line_length < columns) {
            line[line_length++] = desktop_editor_buffer[offset++];
        }
        line[line_length] = '\0';
        unsigned int y = editor_y + row * 18U;
        display_draw_text(window->x + 14U, y, line,
                          DISPLAY_COLOR_WHITE, 0x111A21U);
        if (line_number == cursor_line) {
            unsigned int caret_x = window->x + 14U + cursor_column * 9U;
            display_fill_rect(caret_x, y, 2U, 15U,
                              DISPLAY_COLOR_WHITE);
        }
        ++row;
        ++line_number;
        if (offset < desktop_editor_length &&
            desktop_editor_buffer[offset] == '\n') {
            ++offset;
        } else if (offset == line_start && offset == desktop_editor_length) {
            break;
        }
        if (offset == desktop_editor_length &&
            desktop_editor_length > 0U &&
            desktop_editor_buffer[desktop_editor_length - 1U] != '\n') {
            break;
        }
    }

    unsigned int button_y = window->y + window->height - 30U;
    display_fill_rect(window->x + 10U, button_y, 66U, 22U, 0x2D7180U);
    display_draw_text(window->x + 16U, button_y + 5U, "SAVE",
                      DISPLAY_COLOR_WHITE, 0x2D7180U);
    display_fill_rect(window->x + window->width - 82U, button_y,
                      72U, 22U, 0x2D7180U);
    display_draw_text(window->x + window->width - 76U, button_y + 5U,
                      "CLOSE", DISPLAY_COLOR_WHITE, 0x2D7180U);
    if (desktop_editor_status[0] != '\0') {
        display_draw_text(window->x + 88U, button_y + 5U,
                          desktop_editor_status, DISPLAY_COLOR_WHITE,
                          0x1D2933U);
    }
}

static int desktop_editor_open_file(int slot)
{
    if (!file_store_ready || slot < 0 || slot >= (int)MAX_FILES ||
        !files[slot].used || files[slot].is_directory) {
        desktop_editor_status = "Select a file first.";
        return 0;
    }
    if (!file_access_allowed(&files[slot], session_uid, session_gid,
                             FILE_ACCESS_READ)) {
        desktop_editor_status = "Permission denied: file is not readable.";
        return 0;
    }
    unsigned int length = 0U;
    while (length <= FILE_CONTENT_MAX && files[slot].content[length] != '\0') {
        ++length;
    }
    if (length > DESKTOP_EDITOR_BUFFER_MAX - 1U) {
        desktop_editor_status = "File exceeds the 4095-byte editor limit.";
        return 0;
    }
    for (unsigned int i = 0U; i <= length; ++i) {
        desktop_editor_buffer[i] = files[slot].content[i];
    }
    desktop_editor_length = length;
    desktop_editor_cursor = length;
    desktop_editor_file = slot;
    desktop_editor_dirty = 0;
    desktop_editor_status = "Ctrl+S saves; Ctrl+Q closes.";
    return 1;
}

static int desktop_editor_save(void)
{
    if (!file_store_ready || desktop_editor_file < 0 ||
        desktop_editor_file >= (int)MAX_FILES ||
        !files[desktop_editor_file].used ||
        files[desktop_editor_file].is_directory) {
        desktop_editor_status = "Save failed: file is unavailable.";
        return 0;
    }
    if (!file_access_allowed(&files[desktop_editor_file], session_uid,
                             session_gid, FILE_ACCESS_WRITE)) {
        desktop_editor_status = "Permission denied: file is not writable.";
        return 0;
    }
    file_entry_copy(&file_entry_backup, &files[desktop_editor_file]);
    for (unsigned int i = 0U; i <= desktop_editor_length; ++i) {
        files[desktop_editor_file].content[i] = desktop_editor_buffer[i];
    }
    int result = filesystem_save_change((unsigned int)desktop_editor_file,
                                        &file_entry_backup);
    if (result < 0) {
        desktop_editor_status = "Save failed; changes remain open.";
        return 0;
    }
    desktop_editor_dirty = 0;
    desktop_editor_status = "Saved to disk.";
    return 1;
}

static void desktop_editor_insert(char character)
{
    if (desktop_editor_length >= DESKTOP_EDITOR_BUFFER_MAX - 1U) {
        desktop_editor_status = "Editor is full (4095 bytes).";
        return;
    }
    for (unsigned int i = desktop_editor_length + 1U;
         i > desktop_editor_cursor; --i) {
        desktop_editor_buffer[i] = desktop_editor_buffer[i - 1U];
    }
    desktop_editor_buffer[desktop_editor_cursor++] = character;
    ++desktop_editor_length;
    desktop_editor_dirty = 1;
    desktop_editor_status = "Unsaved changes.";
}

static void desktop_editor_backspace(void)
{
    if (desktop_editor_cursor == 0U) return;
    for (unsigned int i = desktop_editor_cursor - 1U;
         i < desktop_editor_length; ++i) {
        desktop_editor_buffer[i] = desktop_editor_buffer[i + 1U];
    }
    --desktop_editor_cursor;
    --desktop_editor_length;
    desktop_editor_dirty = 1;
    desktop_editor_status = "Unsaved changes.";
}

static void desktop_editor_move_vertical(int direction,
                                         unsigned int columns)
{
    if (columns == 0U) return;
    unsigned int current_line = 0U;
    unsigned int current_column = 0U;
    for (unsigned int i = 0U; i < desktop_editor_cursor; ++i) {
        if (desktop_editor_buffer[i] == '\n') {
            ++current_line;
            current_column = 0U;
        } else if (++current_column >= columns) {
            ++current_line;
            current_column = 0U;
        }
    }
    if (direction < 0 && current_line == 0U) return;
    unsigned int target_line = direction < 0
        ? current_line - 1U : current_line + 1U;
    unsigned int offset = 0U;
    unsigned int line = 0U;
    while (line < target_line) {
        if (offset >= desktop_editor_length) return;
        unsigned int column = 0U;
        while (offset < desktop_editor_length &&
               desktop_editor_buffer[offset] != '\n' && column < columns) {
            ++offset;
            ++column;
        }
        if (offset < desktop_editor_length &&
            desktop_editor_buffer[offset] == '\n') {
            ++offset;
        } else if (offset >= desktop_editor_length) {
            return;
        }
        ++line;
    }

    unsigned int target_start = offset;
    unsigned int target_length = 0U;
    while (offset < desktop_editor_length &&
           desktop_editor_buffer[offset] != '\n' &&
           target_length < columns) {
        ++offset;
        ++target_length;
    }
    unsigned int column = current_column < target_length
        ? current_column : target_length;
    desktop_editor_cursor = target_start + column;
}

static void draw_desktop_scene(struct desktop_window windows[2],
                               unsigned int focused, int selected_file,
                               unsigned int browser_scroll,
                               const struct desktop_window *editor,
                               int editor_open, int alternate_theme)
{
    unsigned int screen_width = boot_framebuffer.width;
    unsigned int screen_height = boot_framebuffer.height;
    unsigned int desktop_color = alternate_theme ? 0x302538U : 0x142B3AU;
    unsigned int bar_color = alternate_theme ? 0x48364DU : 0x263B4DU;
    display_fill_rect(0U, 0U, screen_width, screen_height, desktop_color);
    display_fill_rect(0U, 0U, screen_width, 34U, bar_color);
    display_draw_text(16U, 10U, "TINYOS DESKTOP",
                      DISPLAY_COLOR_WHITE, bar_color);
    display_fill_rect(screen_width - 112U, 4U, 104U, 26U, 0x2D7180U);
    display_draw_text(screen_width - 104U, 10U,
                      alternate_theme ? "THEME: MINT" : "THEME: BLUE",
                      DISPLAY_COLOR_WHITE, 0x2D7180U);
    display_fill_rect(0U, screen_height - 30U, screen_width, 30U,
                      bar_color);
    display_draw_text(16U, screen_height - 22U,
                      "E edit | Ctrl+S save | Ctrl+Q close | Q return",
                      DISPLAY_COLOR_WHITE, bar_color);

    if (!editor_open) {
        unsigned int back = 1U - focused;
        if (windows[back].open) {
            if (back == 0U) desktop_draw_terminal(&windows[back], 0);
            else desktop_draw_browser(&windows[back], 0, selected_file,
                                      browser_scroll);
        }
        if (windows[focused].open) {
            if (focused == 0U) desktop_draw_terminal(&windows[focused], 1);
            else desktop_draw_browser(&windows[focused], 1, selected_file,
                                      browser_scroll);
        }
    }
    if (editor_open && editor != 0) {
        desktop_draw_editor(editor, 1);
    }
}

static int desktop_terminal_command_allowed(void)
{
    return command_is("help") || command_is("about") ||
           command_is("ls") || command_is("pwd") || command_is("df") ||
           command_is("clear") || command_starts_with("cd ") ||
           command_is("users") || command_is("whoami") ||
           command_is("netinfo") || command_is("dhcp") ||
           command_is("netdemo") ||
           command_is("powerinfo") || command_is("shutdown") ||
           command_is("reboot") || command_is("audioinfo") ||
           command_is("sounddemo") || command_is("smpinfo") ||
           command_starts_with("dns ") ||
           command_is("arp") || command_starts_with("ping ") ||
           command_starts_with("stat ") || command_starts_with("chmod ") ||
           command_starts_with("chown ") ||
           command_starts_with("permcheck ") ||
           command_starts_with("cat ") || command_starts_with("touch ") ||
           command_starts_with("write ") || command_starts_with("mkdir ") ||
           command_starts_with("rmdir ") || command_starts_with("rename ") ||
           command_starts_with("rm ") || command_starts_with("cp ") ||
           command_starts_with("echo ");
}

static void desktop_run_terminal_command(void)
{
    if (command_is("clear")) {
        desktop_terminal_output_length = 0U;
        desktop_terminal_output[0] = '\0';
        command_length = 0U;
        command[0] = '\0';
        return;
    }
    desktop_terminal_output_length = 0U;
    desktop_terminal_output[0] = '\0';
    desktop_terminal_capture = 1;
    put_string(command);
    put_char('\n');
    if (desktop_terminal_command_allowed()) {
        run_command();
    } else {
        put_string("Desktop terminal supports file and shell commands only.\n");
        command_length = 0U;
        command[0] = '\0';
        show_prompt();
    }
    desktop_terminal_capture = 0;
}

static void run_desktop_demo(void)
{
    if (!display_is_graphical()) {
        put_string("Desktop unavailable: framebuffer is not mapped.\n");
        return;
    }
    if (boot_framebuffer.width < 480U || boot_framebuffer.height < 360U) {
        put_string("Desktop unavailable: framebuffer is too small.\n");
        return;
    }

    struct desktop_window windows[2];
    struct desktop_window editor;
    windows[0].width = boot_framebuffer.width * 3U / 5U;
    if (windows[0].width > 460U) windows[0].width = 460U;
    if (windows[0].width < 280U) windows[0].width = 280U;
    windows[0].height = boot_framebuffer.height > 440U ? 340U :
                         boot_framebuffer.height - 100U;
    windows[0].x = 30U;
    windows[0].y = 54U;
    windows[0].open = 1;
    windows[1].width = boot_framebuffer.width / 2U;
    if (windows[1].width > 400U) windows[1].width = 400U;
    if (windows[1].width < 280U) windows[1].width = 280U;
    windows[1].height = boot_framebuffer.height > 440U ? 300U :
                         boot_framebuffer.height - 100U;
    windows[1].x = boot_framebuffer.width / 2U;
    windows[1].y = boot_framebuffer.height / 3U;
    windows[1].open = 1;
    unsigned int max_x0 = boot_framebuffer.width - windows[0].width - 10U;
    unsigned int max_x1 = boot_framebuffer.width - windows[1].width - 10U;
    unsigned int max_y0 = boot_framebuffer.height - windows[0].height - 40U;
    unsigned int max_y1 = boot_framebuffer.height - windows[1].height - 40U;
    if (windows[0].x > max_x0) windows[0].x = max_x0;
    if (windows[1].x > max_x1) windows[1].x = max_x1;
    if (windows[0].y > max_y0) windows[0].y = max_y0;
    if (windows[1].y > max_y1) windows[1].y = max_y1;

    editor.width = boot_framebuffer.width * 3U / 4U;
    if (editor.width > 640U) editor.width = 640U;
    if (editor.width < 360U) editor.width = 360U;
    editor.height = boot_framebuffer.height * 3U / 4U;
    if (editor.height > 480U) editor.height = 480U;
    if (editor.height < 280U) editor.height = 280U;
    editor.x = (boot_framebuffer.width - editor.width) / 2U;
    editor.y = (boot_framebuffer.height - editor.height) / 2U;
    editor.open = 0;

    unsigned int focused = 0U;
    unsigned int drag_offset_x = 0U;
    unsigned int drag_offset_y = 0U;
    unsigned int dragging = 2U;
    int editor_open = 0;
    int editor_dragging = 0;
    int alternate_theme = 0;
    unsigned int previous_left_presses;
    unsigned int browser_scroll = 0U;
    int selected_file = -1;
    command_length = 0U;
    command[0] = '\0';
    desktop_terminal_output_length = 0U;
    desktop_terminal_output[0] = '\0';
    struct mouse_state state;
    mouse_get_state(&state);
    previous_left_presses = state.left_presses;

    draw_desktop_scene(windows, focused, selected_file, browser_scroll,
                       &editor, editor_open, alternate_theme);
    for (;;) {
        poll_mouse_pointer(state.available, &last_mouse_relative_x,
                           &last_mouse_relative_y, &mouse_pointer_x,
                           &mouse_pointer_y);
        mouse_get_state(&state);

        if (state.available && state.left_presses != previous_left_presses) {
            previous_left_presses = state.left_presses;
            if (mouse_pointer_y < 34U &&
                mouse_pointer_x >= boot_framebuffer.width - 112U) {
                alternate_theme = !alternate_theme;
            } else if (editor_open) {
                if (mouse_pointer_x >= editor.x &&
                    mouse_pointer_x < editor.x + editor.width &&
                    mouse_pointer_y >= editor.y &&
                    mouse_pointer_y < editor.y + editor.height) {
                    unsigned int close_x = editor.x + editor.width - 30U;
                    if (mouse_pointer_y < editor.y + 34U &&
                        mouse_pointer_x >= close_x &&
                        mouse_pointer_x < close_x + 24U) {
                        editor_open = 0;
                        editor_dragging = 0;
                        focused = 1U;
                    } else if (mouse_pointer_y < editor.y + 34U) {
                        editor_dragging = 1;
                        drag_offset_x = mouse_pointer_x - editor.x;
                        drag_offset_y = mouse_pointer_y - editor.y;
                    } else if (mouse_pointer_y >=
                               editor.y + editor.height - 30U) {
                        if (mouse_pointer_x < editor.x + 84U) {
                            (void)desktop_editor_save();
                        } else if (mouse_pointer_x >=
                                   editor.x + editor.width - 90U) {
                            editor_open = 0;
                            focused = 1U;
                        }
                    }
                }
            } else {
                for (unsigned int pass = 0U; pass < 2U; ++pass) {
                    unsigned int index = pass == 0U ? focused : 1U - focused;
                    struct desktop_window *window = &windows[index];
                    if (!window->open || mouse_pointer_x < window->x ||
                        mouse_pointer_x >= window->x + window->width ||
                        mouse_pointer_y < window->y ||
                        mouse_pointer_y >= window->y + window->height) {
                        continue;
                    }
                    focused = index;
                    unsigned int close_x = window->x + window->width - 30U;
                    if (mouse_pointer_y < window->y + 34U &&
                        mouse_pointer_x >= close_x &&
                        mouse_pointer_x < close_x + 24U) {
                        window->open = 0;
                        dragging = 2U;
                        if (!windows[1U - index].open) goto desktop_done;
                        focused = 1U - index;
                    } else if (mouse_pointer_y < window->y + 34U) {
                        dragging = index;
                        drag_offset_x = mouse_pointer_x - window->x;
                        drag_offset_y = mouse_pointer_y - window->y;
                    } else {
                        dragging = 2U;
                        if (index == 1U && file_store_ready) {
                            if (selected_file >= 0 &&
                                mouse_pointer_y >= window->y + 42U &&
                                mouse_pointer_y < window->y + 64U &&
                                mouse_pointer_x >= window->x + window->width - 154U &&
                                mouse_pointer_x < window->x + window->width - 88U) {
                                if (desktop_editor_open_file(selected_file)) {
                                    editor_open = 1;
                                }
                            } else if (selected_file >= 0 &&
                                mouse_pointer_y >= window->y + 42U &&
                                mouse_pointer_y < window->y + 64U &&
                                mouse_pointer_x >= window->x + window->width - 82U) {
                                selected_file = -1;
                            } else if (selected_file < 0 &&
                                mouse_pointer_y >= window->y + 42U &&
                                mouse_pointer_y < window->y + 64U &&
                                mouse_pointer_x < window->x + 72U) {
                                if (current_directory != FILE_PARENT_ROOT &&
                                    file_access_allowed(
                                        &files[current_directory], session_uid,
                                        session_gid, FILE_ACCESS_EXECUTE)) {
                                    current_directory = files[current_directory].parent;
                                    browser_scroll = 0U;
                                }
                            } else if (selected_file < 0 &&
                                mouse_pointer_y >= window->y + window->height - 28U) {
                                unsigned int rows = desktop_browser_visible_rows(window);
                                unsigned int entries = entries_in_directory(current_directory);
                                if (mouse_pointer_x < window->x + 76U) {
                                    browser_scroll = browser_scroll > rows
                                        ? browser_scroll - rows : 0U;
                                } else if (mouse_pointer_x >=
                                           window->x + window->width - 76U &&
                                           browser_scroll + rows < entries) {
                                    browser_scroll += rows;
                                }
                            } else if (selected_file < 0 &&
                                mouse_pointer_y >= window->y + 74U &&
                                mouse_pointer_y < window->y + 74U +
                                    desktop_browser_visible_rows(window) * 20U) {
                                unsigned int row =
                                    (mouse_pointer_y - (window->y + 74U)) / 20U;
                                unsigned int ordinal = browser_scroll + row;
                                unsigned int seen = 0U;
                                for (unsigned int i = 0U; i < MAX_FILES; ++i) {
                                    if (files[i].used &&
                                        files[i].parent == current_directory) {
                                        if (seen == ordinal) {
                                            if (files[i].is_directory) {
                                                if (file_access_allowed(
                                                        &files[i], session_uid,
                                                        session_gid,
                                                        FILE_ACCESS_EXECUTE)) {
                                                    current_directory = (unsigned char)i;
                                                    browser_scroll = 0U;
                                                }
                                            } else if (file_access_allowed(
                                                           &files[i], session_uid,
                                                           session_gid,
                                                           FILE_ACCESS_READ)) {
                                                selected_file = (int)i;
                                            }
                                            break;
                                        }
                                        ++seen;
                                    }
                                }
                            }
                        }
                    }
                    break;
                }
            }
            draw_desktop_scene(windows, focused, selected_file, browser_scroll,
                               &editor, editor_open, alternate_theme);
        }

        if ((state.buttons & 0x01U) == 0U) {
            dragging = 2U;
            editor_dragging = 0;
        }
        if (editor_dragging && editor_open &&
            mouse_pointer_x >= drag_offset_x &&
            mouse_pointer_y >= drag_offset_y) {
            unsigned int next_x = mouse_pointer_x - drag_offset_x;
            unsigned int next_y = mouse_pointer_y - drag_offset_y;
            unsigned int max_x = boot_framebuffer.width - editor.width - 10U;
            unsigned int max_y = boot_framebuffer.height - editor.height - 40U;
            if (next_x < 10U) next_x = 10U;
            else if (next_x > max_x) next_x = max_x;
            if (next_y < 42U) next_y = 42U;
            else if (next_y > max_y) next_y = max_y;
            if (next_x != editor.x || next_y != editor.y) {
                editor.x = next_x;
                editor.y = next_y;
                draw_desktop_scene(windows, focused, selected_file,
                                   browser_scroll, &editor, editor_open,
                                   alternate_theme);
            }
        }
        if (dragging < 2U && windows[dragging].open &&
            mouse_pointer_x >= drag_offset_x &&
            mouse_pointer_y >= drag_offset_y) {
            struct desktop_window *window = &windows[dragging];
            unsigned int next_x = mouse_pointer_x - drag_offset_x;
            unsigned int next_y = mouse_pointer_y - drag_offset_y;
            unsigned int max_x = boot_framebuffer.width - window->width - 10U;
            unsigned int max_y = boot_framebuffer.height - window->height - 40U;
            if (next_x < 10U) next_x = 10U;
            else if (next_x > max_x) next_x = max_x;
            if (next_y < 42U) next_y = 42U;
            else if (next_y > max_y) next_y = max_y;
            if (next_x != window->x || next_y != window->y) {
                window->x = next_x;
                window->y = next_y;
                draw_desktop_scene(windows, focused, selected_file,
                                   browser_scroll, &editor, editor_open,
                                   alternate_theme);
            }
        }

        if (keyboard_has_input()) {
            char key = keyboard_read_char();
            if (editor_open) {
                if ((unsigned char)key == 19U) {
                    (void)desktop_editor_save();
                } else if ((unsigned char)key == 17U) {
                    if (desktop_editor_dirty) {
                        desktop_editor_status = "Unsaved changes discarded.";
                    }
                    editor_open = 0;
                    focused = 1U;
                } else if ((unsigned char)key == 0x1CU) {
                    if (desktop_editor_cursor > 0U) --desktop_editor_cursor;
                } else if ((unsigned char)key == 0x1DU) {
                    if (desktop_editor_cursor < desktop_editor_length) {
                        ++desktop_editor_cursor;
                    }
                } else if ((unsigned char)key == 0x1EU) {
                    unsigned int columns = (editor.width - 22U) / 9U;
                    if (columns > 77U) columns = 77U;
                    if (columns == 0U) columns = 1U;
                    desktop_editor_move_vertical(-1, columns);
                } else if ((unsigned char)key == 0x1FU) {
                    unsigned int columns = (editor.width - 22U) / 9U;
                    if (columns > 77U) columns = 77U;
                    desktop_editor_move_vertical(1, columns);
                } else if (key == '\b') {
                    desktop_editor_backspace();
                } else if (key == '\n') {
                    desktop_editor_insert('\n');
                } else if (key == '\t') {
                    desktop_editor_insert(' ');
                } else if ((unsigned char)key >= 32U) {
                    desktop_editor_insert(key);
                }
            } else if (key == '\t') {
                unsigned int next = 1U - focused;
                if (windows[next].open) focused = next;
            } else if ((key == '1' || key == '2') && command_length == 0U) {
                unsigned int next = (unsigned int)(key - '1');
                if (windows[next].open) focused = next;
            } else if (key == 'q' || key == 'Q') {
                if (focused != 0U || command_length == 0U) break;
                if (command_length < DESKTOP_TERMINAL_INPUT_MAX) {
                    command[command_length++] = key;
                    command[command_length] = '\0';
                }
            } else if (focused == 0U && key == '\n') {
                desktop_run_terminal_command();
                selected_file = -1;
                browser_scroll = 0U;
            } else if (focused == 0U && key == '\b') {
                if (command_length > 0U) {
                    command[--command_length] = '\0';
                }
            } else if (focused == 0U && key >= 32 &&
                       command_length < DESKTOP_TERMINAL_INPUT_MAX) {
                command[command_length++] = key;
                command[command_length] = '\0';
            } else if (focused == 1U && (key == 'b' || key == 'B')) {
                if (selected_file >= 0) selected_file = -1;
                else if (current_directory != FILE_PARENT_ROOT &&
                         file_access_allowed(&files[current_directory],
                                             session_uid, session_gid,
                                             FILE_ACCESS_EXECUTE)) {
                    current_directory = files[current_directory].parent;
                    browser_scroll = 0U;
                }
            } else if (focused == 1U && selected_file >= 0 &&
                       (key == 'e' || key == 'E')) {
                if (desktop_editor_open_file(selected_file)) {
                    editor_open = 1;
                }
            }
            if (editor_open) {
                desktop_draw_editor(&editor, 1);
            } else {
                draw_desktop_scene(windows, focused, selected_file,
                                   browser_scroll, &editor, editor_open,
                                   alternate_theme);
            }
        } else {
            __asm__ volatile ("hlt");
        }
    }

desktop_done:
    desktop_terminal_capture = 0;
    command_length = 0U;
    command[0] = '\0';
    display_clear();
    put_string("Desktop closed.\n");
}
static const char *task_state_name(enum task_state state)
{
    switch (state) {
    case TASK_READY: return "READY";
    case TASK_RUNNING: return "RUNNING";
    case TASK_BLOCKED: return "BLOCKED";
    case TASK_EXITED: return "EXITED";
    default: return "UNUSED";
    }
}

static void initialize_task_model(void)
{
    for (unsigned int i = 0U; i < MAX_TASKS; ++i) {
        tasks[i].id = i;
        tasks[i].state = TASK_UNUSED;
        tasks[i].uid = ACCOUNT_UID_ROOT;
        tasks[i].gid = ACCOUNT_GID_ROOT;
        tasks[i].name[0] = '\0';
        tasks[i].entry = 0;
        tasks[i].context.edi = 0U;
        tasks[i].context.esi = 0U;
        tasks[i].context.ebp = 0U;
        tasks[i].context.esp = 0U;
        tasks[i].context.ebx = 0U;
        tasks[i].context.edx = 0U;
        tasks[i].context.ecx = 0U;
        tasks[i].context.eax = 0U;
        tasks[i].context.eip = 0U;
        tasks[i].context.eflags = 0U;
        tasks[i].interrupt_esp = 0U;
        tasks[i].wake_tick = 0U;
    }

    tasks[0].state = TASK_RUNNING;
    tasks[0].name[0] = 'k';
    tasks[0].name[1] = 'e';
    tasks[0].name[2] = 'r';
    tasks[0].name[3] = 'n';
    tasks[0].name[4] = 'e';
    tasks[0].name[5] = 'l';
    tasks[0].name[6] = '\0';

    /* Bootstrap task context is captured when the scheduler is initialized. */
    __asm__ volatile (
        "movl %%esp, %0\n\t"
        "pushfl\n\t"
        "popl %1\n\t"
        "call 1f\n\t"
        "1: popl %2\n\t"
        : "=r" (tasks[0].context.esp),
          "=r" (tasks[0].context.eflags),
          "=r" (tasks[0].context.eip)
        :
        : "memory");

    task_count = 1U;
    current_task_id = 0U;
    task_switch_count = 0U;
    task_wakeup_pending = 0;
    task_model_ready = 1;
}

static void show_task_info(void)
{
    if (!task_model_ready) {
        put_string("Task model is not initialized.\n");
        return;
    }

    unsigned int blocked_count = 0U;
    for (unsigned int i = 0U; i < MAX_TASKS; ++i) {
        if (tasks[i].state == TASK_BLOCKED) {
            ++blocked_count;
        }
    }

    put_string("Task model: initialized\nRegistered tasks: ");
    put_unsigned(task_count);
    put_string(" / ");
    put_unsigned(MAX_TASKS);
    put_string("\nCurrent task: ");
    put_unsigned(current_task_id);
    put_string(" (");
    put_string(tasks[current_task_id].name);
    put_string(") ");
    put_string(task_state_name(tasks[current_task_id].state));
    put_string(" uid=");
    put_unsigned(tasks[current_task_id].uid);
    put_string(" gid=");
    put_unsigned(tasks[current_task_id].gid);
    put_string("\nBootstrap context snapshot: ESP=0x");
    put_hex32(tasks[0].context.esp);
    put_string(" EIP=0x");
    put_hex32(tasks[0].context.eip);
    put_string(" EFLAGS=0x");
    put_hex32(tasks[0].context.eflags);
    put_string("\nTask slots: ");
    put_unsigned(MAX_TASKS);
    put_string("; stack size per task: ");
    put_unsigned(TASK_STACK_SIZE);
    put_string(" bytes\nTask switching: ");
    put_string(task_switching_enabled ? "enabled\n" : "not enabled yet.\n");
    put_string("Blocked tasks: ");
    put_unsigned(blocked_count);
    put_char('\n');
    put_string("Cooperative switches completed: ");
    put_unsigned(task_switch_count);
    put_string("\nTimer preemptions completed: ");
    put_unsigned(timer_preemption_count);
    put_char('\n');
}

static void task_yield(void)
{
    process_sleep_wakeups();
    if (!task_switching_enabled || task_count < 2U) {
        return;
    }

    unsigned int previous_id = current_task_id;
    unsigned int next_id = previous_id;
    for (unsigned int offset = 1U; offset <= MAX_TASKS; ++offset) {
        unsigned int candidate = (previous_id + offset) % MAX_TASKS;
        if (tasks[candidate].state == TASK_READY) {
            next_id = candidate;
            break;
        }
    }

    if (next_id == previous_id) {
        if (tasks[previous_id].state == TASK_READY) {
            tasks[previous_id].state = TASK_RUNNING;
        }
        return;
    }

    if (tasks[previous_id].state == TASK_RUNNING) {
        tasks[previous_id].state = TASK_READY;
    }
    tasks[next_id].state = TASK_RUNNING;
    current_task_id = next_id;
    ++task_switch_count;
    task_switch(&tasks[previous_id].context, &tasks[next_id].context);
}

/* Block the current task until a timer deadline. Deadlines are compared
   modulo 32 bits; intervals must stay below half the counter range. */
static void task_sleep_ticks(unsigned int ticks)
{
    if (ticks == 0U || ticks >= 0x80000000U ||
        !task_switching_enabled || task_count < 2U) {
        task_yield();
        return;
    }

    unsigned int flags = save_and_disable_interrupts();
    unsigned int id = current_task_id;
    tasks[id].wake_tick = timer_ticks() + ticks;
    tasks[id].state = TASK_BLOCKED;
    restore_interrupts(flags);
    task_yield();
}

static void task_exit_current(void)
{
    unsigned int flags = save_and_disable_interrupts();
    tasks[current_task_id].state = TASK_EXITED;
    restore_interrupts(flags);
    if (timer_preemption_enabled) {
        /* The IRQ scheduler will return to another task on the next tick. */
        for (;;) {
            __asm__ volatile ("hlt");
        }
    }
    task_yield();
    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
}

static void task_bootstrap(void)
{
    unsigned int id = current_task_id;
    if (id < MAX_TASKS && tasks[id].entry != 0) {
        tasks[id].entry();
    }
    task_exit_current();
}

static void initialize_task_stack(unsigned int id, void (*entry)(void),
                                   const char *name)
{
    struct task_control_block *task = &tasks[id];
    unsigned int *stack = (unsigned int *)
        ((unsigned int)&task->kernel_stack[TASK_STACK_SIZE]);

    /* Build the stack frame expected by task_switch's four register pops
       and ret. The extra return address safely catches an unexpected return. */
    *--stack = (unsigned int)task_exit_current;
    *--stack = (unsigned int)task_bootstrap;
    *--stack = 0U; /* EBP */
    *--stack = 0U; /* EBX */
    *--stack = 0U; /* ESI */
    *--stack = 0U; /* EDI */
    task->context.esp = (unsigned int)stack;
    task->context.eip = (unsigned int)task_bootstrap;
    task->context.eflags = 0x202U;
    task->entry = entry;
    task->uid = tasks[current_task_id].uid;
    task->gid = tasks[current_task_id].gid;
    for (unsigned int i = 0U; i <= TASK_NAME_MAX; ++i) {
        task->name[i] = name[i];
        if (name[i] == '\0') {
            break;
        }
    }
    task->state = TASK_READY;
}

static void initialize_preempt_stack(unsigned int id, void (*entry)(void),
                                     const char *name)
{
    struct task_control_block *task = &tasks[id];
    unsigned short code_selector;
    unsigned int *stack = (unsigned int *)
        ((unsigned int)&task->kernel_stack[TASK_STACK_SIZE]);

    /* GRUB supplies the active GDT selectors; use the same code selector
       installed in our IDT instead of assuming it is always 0x08. */
    __asm__ volatile ("mov %%cs, %0" : "=r" (code_selector));

    /* irq_common restores this exact pusha + vector/error + iret layout. */
    *--stack = (unsigned int)task_exit_current; /* C return address after iret */
    *--stack = 0x202U;                         /* EFLAGS: interrupts enabled */
    *--stack = (unsigned int)code_selector;    /* Current kernel code segment */
    *--stack = (unsigned int)task_bootstrap;    /* EIP */
    *--stack = 0U;                             /* Error code */
    *--stack = 32U;                            /* IRQ vector */
    *--stack = 0U;                             /* EAX */
    *--stack = 0U;                             /* ECX */
    *--stack = 0U;                             /* EDX */
    *--stack = 0U;                             /* EBX */
    *--stack = 0U;                             /* Original ESP (ignored by popa) */
    *--stack = 0U;                             /* EBP */
    *--stack = 0U;                             /* ESI */
    *--stack = 0U;                             /* EDI */
    task->interrupt_esp = (unsigned int)stack;
    task->entry = entry;
    task->uid = tasks[current_task_id].uid;
    task->gid = tasks[current_task_id].gid;
    for (unsigned int i = 0U; i <= TASK_NAME_MAX; ++i) {
        task->name[i] = name[i];
        if (name[i] == '\0') {
            break;
        }
    }
    task->state = TASK_READY;
}

static unsigned int save_and_disable_interrupts(void)
{
    unsigned int flags;
    __asm__ volatile ("pushfl; popl %0; cli" : "=r" (flags) : : "memory");
    return flags;
}

static void restore_interrupts(unsigned int flags)
{
    __asm__ volatile ("pushl %0; popfl" : : "r" (flags) : "memory", "cc");
}

/* IRQ0 only records that time advanced. This short, bounded scan and the
   task-state changes happen later in ordinary task context. */
static void process_sleep_wakeups(void)
{
    unsigned int flags;
    unsigned int now;

    if (!task_wakeup_pending) {
        return;
    }

    flags = save_and_disable_interrupts();
    if (!task_wakeup_pending) {
        restore_interrupts(flags);
        return;
    }
    task_wakeup_pending = 0;
    now = timer_ticks();
    for (unsigned int i = 0U; i < MAX_TASKS; ++i) {
        if (tasks[i].state == TASK_BLOCKED &&
            (unsigned int)(now - tasks[i].wake_tick) < 0x80000000U) {
            tasks[i].wake_tick = 0U;
            tasks[i].state = TASK_READY;
        }
    }
    restore_interrupts(flags);
}

/* Reclaim only an exited worker after execution has switched away from its
   stack. Keep the stack storage reserved, but clear all reusable metadata. */
static int task_reap(unsigned int id)
{
    unsigned int flags;
    unsigned int *context_words;

    if (id == 0U || id >= MAX_TASKS || id == current_task_id ||
        tasks[id].state != TASK_EXITED) {
        return 0;
    }

    flags = save_and_disable_interrupts();
    if (tasks[id].state != TASK_EXITED) {
        restore_interrupts(flags);
        return 0;
    }

    tasks[id].state = TASK_UNUSED;
    tasks[id].wake_tick = 0U;
    tasks[id].interrupt_esp = 0U;
    tasks[id].entry = 0;
    context_words = (unsigned int *)&tasks[id].context;
    for (unsigned int i = 0U;
         i < sizeof(tasks[id].context) / sizeof(unsigned int); ++i) {
        context_words[i] = 0U;
    }
    for (unsigned int i = 0U; i <= TASK_NAME_MAX; ++i) {
        tasks[id].name[i] = '\0';
    }
    if (task_count > 1U) {
        --task_count;
    }
    restore_interrupts(flags);
    return 1;
}

static void task_preempt_worker_a(void)
{
    for (unsigned int step = 1U; step <= 3U; ++step) {
        unsigned int start = timer_ticks();
        while ((unsigned int)(timer_ticks() - start) < 4U) {
            __asm__ volatile ("pause");
        }
        unsigned int flags = save_and_disable_interrupts();
        put_string("Timer task A: slice ");
        put_unsigned(step);
        put_char('\n');
        restore_interrupts(flags);
    }
}

static void task_preempt_worker_b(void)
{
    for (unsigned int step = 1U; step <= 3U; ++step) {
        unsigned int start = timer_ticks();
        while ((unsigned int)(timer_ticks() - start) < 4U) {
            __asm__ volatile ("pause");
        }
        unsigned int flags = save_and_disable_interrupts();
        put_string("Timer task B: slice ");
        put_unsigned(step);
        put_char('\n');
        restore_interrupts(flags);
    }
}

static void run_preempt_demo(void)
{
    if (!task_model_ready || task_count != 1U ||
        tasks[1].state != TASK_UNUSED || tasks[2].state != TASK_UNUSED ||
        timer_preemption_enabled) {
        put_string("Preemption demo unavailable: tasks are already active.\n");
        return;
    }

    initialize_preempt_stack(1U, task_preempt_worker_a, "timer-a");
    initialize_preempt_stack(2U, task_preempt_worker_b, "timer-b");
    task_count = 3U;
    task_switching_enabled = 1;
    put_string("Timer preemption demo: two workers run without yielding.\n");
    timer_preemption_enabled = 1;
    while (tasks[1].state != TASK_EXITED || tasks[2].state != TASK_EXITED) {
        __asm__ volatile ("pause");
    }

    timer_preemption_enabled = 0;
    (void)task_reap(1U);
    (void)task_reap(2U);
    put_string("Preemption demo complete; timer switched between both workers.\n");
}

static void task_worker_a(void)
{
    for (unsigned int i = 1U; i <= 3U; ++i) {
        put_string("Task A: step ");
        put_unsigned(i);
        put_char('\n');
        task_yield();
    }
}

static void task_worker_b(void)
{
    for (unsigned int i = 1U; i <= 3U; ++i) {
        put_string("Task B: step ");
        put_unsigned(i);
        put_char('\n');
        task_yield();
    }
}

static void task_sleep_worker_a(void)
{
    for (unsigned int i = 1U; i <= 3U; ++i) {
        put_string("Sleep task A: working ");
        put_unsigned(i);
        put_char('\n');
        task_sleep_ticks(5U);
    }
}

static void task_sleep_worker_b(void)
{
    for (unsigned int i = 1U; i <= 3U; ++i) {
        put_string("Sleep task B: working ");
        put_unsigned(i);
        put_char('\n');
        task_sleep_ticks(8U);
    }
}

static void run_sleep_demo(void)
{
    if (!task_model_ready || task_count != 1U ||
        tasks[1].state != TASK_UNUSED || tasks[2].state != TASK_UNUSED) {
        put_string("Sleep demo unavailable: tasks are already active.\n");
        return;
    }

    initialize_task_stack(1U, task_sleep_worker_a, "sleep-a");
    initialize_task_stack(2U, task_sleep_worker_b, "sleep-b");
    task_count = 3U;
    task_switching_enabled = 1;
    put_string("Timed blocking demo: workers sleep for PIT ticks and wake up.\n");

    while (tasks[1].state != TASK_EXITED || tasks[2].state != TASK_EXITED) {
        task_yield();
        /* Let the PIT advance while no worker is runnable. */
        __asm__ volatile ("hlt");
    }

    (void)task_reap(1U);
    (void)task_reap(2U);
    put_string("Sleep demo complete; both workers woke and exited.\n");
}

static void run_task_demo(void)
{
    if (!task_model_ready || task_count != 1U ||
        tasks[1].state != TASK_UNUSED || tasks[2].state != TASK_UNUSED) {
        put_string("Task demo unavailable: tasks are already active.\n");
        return;
    }

    initialize_task_stack(1U, task_worker_a, "worker-a");
    initialize_task_stack(2U, task_worker_b, "worker-b");
    task_count = 3U;
    task_switching_enabled = 1;

    put_string("Cooperative task demo: A and B yield three times each.\n");
    while (tasks[1].state != TASK_EXITED || tasks[2].state != TASK_EXITED) {
        task_yield();
    }

    (void)task_reap(1U);
    (void)task_reap(2U);
    put_string("Task demo complete; returned to the shell task.\n");
}

static void put_hex64(unsigned int high, unsigned int low)
{
    put_hex32(high);
    put_hex32(low);
}

static const char *memory_type_name(unsigned int type)
{
    switch (type) {
        case 1U: return "available";
        case 2U: return "reserved";
        case 3U: return "ACPI reclaimable";
        case 4U: return "ACPI NVS";
        case 5U: return "bad RAM";
        default: return "unknown";
    }
}

static void capture_memory_map(unsigned int address, unsigned int length)
{
    const unsigned char *bytes = (const unsigned char *)address;
    unsigned int offset = 0;

    memory_region_count = 0;
    memory_map_truncated = 0;

    while (offset < length) {
        unsigned int remaining = length - offset;
        if (remaining < sizeof(unsigned int)) {
            return;
        }

        const struct multiboot_mmap_entry *entry =
            (const struct multiboot_mmap_entry *)(bytes + offset);
        if (entry->size < 20U || entry->size > remaining - sizeof(unsigned int)) {
            return;
        }

        if (memory_region_count < MAX_MEMORY_REGIONS) {
            struct memory_region *region = &memory_regions[memory_region_count++];
            region->base_low = entry->base_low;
            region->base_high = entry->base_high;
            region->length_low = entry->length_low;
            region->length_high = entry->length_high;
            region->type = entry->type;
        } else {
            memory_map_truncated = 1;
        }

        offset += entry->size + sizeof(unsigned int);
    }

    memory_map_available = memory_region_count > 0U;
}

static void initialize_page_allocator(void)
{
    kernel_end_address = (unsigned int)&__kernel_end;
    page_range_count = 0;
    active_page_count = 0;
    released_page_count = 0;
    page_allocator_available = 0;

    if (!memory_map_available || kernel_end_address > 0xFFFFF000U) {
        return;
    }

    for (unsigned int i = 0; i < memory_region_count; ++i) {
        const struct memory_region *region = &memory_regions[i];
        if (region->type != 1U || region->base_high != 0U ||
            region->length_high != 0U ||
            region->base_low > 0xFFFFFFFFU - region->length_low) {
            continue;
        }

        unsigned int region_end = region->base_low + region->length_low;
        unsigned int start = region->base_low;
        if (start < kernel_end_address) {
            start = kernel_end_address;
        }
        if (start < 0x00100000U) {
            start = 0x00100000U;
        }
        if (start > 0xFFFFF000U) {
            continue;
        }

        start = (start + PAGE_SIZE - 1U) & ~(PAGE_SIZE - 1U);
        unsigned int end = region_end & ~(PAGE_SIZE - 1U);
        /* Never hand out pages above the identity-mapped paging limit. */
        if (end > PAGING_MAPPED_LIMIT) {
            end = PAGING_MAPPED_LIMIT;
        }
        if (start >= end || page_range_count >= MAX_MEMORY_REGIONS) {
            continue;
        }

        page_ranges[page_range_count].start = start;
        page_ranges[page_range_count].end = end;
        ++page_range_count;
    }

    if (page_range_count > 0U) {
        current_range = 0;
        next_page = page_ranges[0].start;
        page_allocator_available = 1;
    }
}

static unsigned int total_pages(void)
{
    unsigned int total = 0;
    for (unsigned int i = 0; i < page_range_count; ++i) {
        total += (page_ranges[i].end - page_ranges[i].start) / PAGE_SIZE;
    }
    return total;
}

static unsigned int free_pages(void)
{
    unsigned int total = total_pages();
    return total >= active_page_count ? total - active_page_count : 0U;
}

static void map_framebuffer_for_kernel(void)
{
    framebuffer_virtual_address = 0U;
    if (boot_framebuffer.status != FRAMEBUFFER_VALID) {
        return;
    }

    unsigned long long length =
        ((unsigned long long)boot_framebuffer.byte_length_high << 32) |
        boot_framebuffer.byte_length_low;
    unsigned int offset = boot_framebuffer.address_low & (PAGE_SIZE - 1U);
    unsigned long long physical_base =
        (unsigned long long)(boot_framebuffer.address_low & ~(PAGE_SIZE - 1U));
    unsigned long long span = length + offset;
    unsigned long long page_count = (span + PAGE_SIZE - 1U) / PAGE_SIZE;
    unsigned long long table_count = (page_count + 1023ULL) / 1024ULL;
    unsigned int first_directory = FRAMEBUFFER_VIRTUAL_BASE >> 22;

    if (page_count == 0ULL || table_count > FRAMEBUFFER_MAX_PAGE_TABLES ||
        first_directory + (unsigned int)table_count > 1024U) {
        return;
    }

    for (unsigned int table = 0U; table < (unsigned int)table_count; ++table) {
        for (unsigned int entry = 0U; entry < 1024U; ++entry) {
            unsigned long long page_index =
                (unsigned long long)table * 1024ULL + entry;
            if (page_index < page_count) {
                unsigned long long physical = physical_base +
                    page_index * PAGE_SIZE;
                if (physical > 0xFFFFF000ULL) {
                    return;
                }
                framebuffer_page_tables[table][entry] =
                    (unsigned int)physical | 0x03U;
            } else {
                framebuffer_page_tables[table][entry] = 0U;
            }
        }
    }

    for (unsigned int table = 0U; table < (unsigned int)table_count; ++table) {
        page_directory[first_directory + table] =
            (unsigned int)&framebuffer_page_tables[table][0] | 0x03U;
    }
    framebuffer_virtual_address = FRAMEBUFFER_VIRTUAL_BASE + offset;
}

/* Identity-map the first PAGING_MAPPED_LIMIT bytes using 4 KiB pages.
   Must be called after initialize_page_allocator() so that the kernel
   and stack are already placed. */
static void initialize_paging(void)
{
    /* Zero the page directory. */
    for (unsigned int i = 0; i < 1024U; ++i) {
        page_directory[i] = 0;
    }
    for (unsigned int i = 0U; i < VM_DYNAMIC_TABLES; ++i) {
        dynamic_page_table_directory[i] = 0U;
        dynamic_page_table_used[i] = 0;
    }
    dynamic_mapped_pages = 0U;

    /* Fill each of the 8 page tables and wire them into the directory. */
    for (unsigned int table = 0; table < PAGE_TABLES_FOR_LIMIT; ++table) {
        for (unsigned int i = 0; i < 1024U; ++i) {
            unsigned int address = table * 0x400000U + i * PAGE_SIZE;
            if (address >= PAGING_MAPPED_LIMIT) {
                page_tables[table][i] = 0;
            } else {
                /* Present | Read/Write; supervisor-only (US bit is clear). */
                page_tables[table][i] = address | 0x03U;
            }
        }

        unsigned int table_address = (unsigned int)&page_tables[table][0];
        /* Present | Read/Write; supervisor-only (US bit is clear). */
        page_directory[table] = table_address | 0x03U;
    }

    map_framebuffer_for_kernel();

    /* Load page directory base and enable paging. */
    __asm__ volatile ("mov %0, %%cr3" : : "r"((unsigned int)page_directory));
    unsigned int cr0;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
    cr0 |= 0x80000000U; /* Set PG bit. */
    __asm__ volatile ("mov %0, %%cr0" : : "r"(cr0));

    paging_enabled = 1;
}

static void invalidate_page(unsigned int virtual_address)
{
    __asm__ volatile ("invlpg (%0)" : : "r"(virtual_address) : "memory");
}

/* Find or create one of the bounded page tables used for non-identity maps. */
static int dynamic_table_for(unsigned int directory_index, int create,
                             unsigned int **table)
{
    if ((page_directory[directory_index] & 0x01U) != 0U) {
        unsigned int physical = page_directory[directory_index] & 0xFFFFF000U;
        for (unsigned int i = 0U; i < VM_DYNAMIC_TABLES; ++i) {
            if (dynamic_page_table_used[i] &&
                dynamic_page_table_directory[i] == directory_index &&
                (unsigned int)&dynamic_page_tables[i][0] == physical) {
                *table = dynamic_page_tables[i];
                return (int)i;
            }
        }
        return -1;
    }
    if (!create) {
        return -1;
    }

    for (unsigned int i = 0U; i < VM_DYNAMIC_TABLES; ++i) {
        if (dynamic_page_table_used[i]) {
            continue;
        }
        for (unsigned int entry = 0U; entry < 1024U; ++entry) {
            dynamic_page_tables[i][entry] = 0U;
        }
        dynamic_page_table_directory[i] = directory_index;
        dynamic_page_table_used[i] = 1;
        page_directory[directory_index] =
            (unsigned int)&dynamic_page_tables[i][0] | 0x03U;
        *table = dynamic_page_tables[i];
        return (int)i;
    }
    return -1;
}

static int vm_map_page_flags(unsigned int virtual_address,
                             unsigned int physical_address,
                             unsigned int flags)
{
    if (!paging_enabled || virtual_address < PAGING_MAPPED_LIMIT ||
        (virtual_address >= FRAMEBUFFER_VIRTUAL_BASE &&
         virtual_address < FRAMEBUFFER_VIRTUAL_BASE +
                           FRAMEBUFFER_VIRTUAL_SIZE) ||
        (virtual_address & (PAGE_SIZE - 1U)) != 0U ||
        (physical_address & (PAGE_SIZE - 1U)) != 0U) {
        return 0;
    }

    unsigned int directory_index = virtual_address >> 22;
    unsigned int table_index = (virtual_address >> 12) & 0x3FFU;
    unsigned int *table = 0;
    if (dynamic_table_for(directory_index, 1, &table) < 0 ||
        (table[table_index] & 0x01U) != 0U) {
        return 0;
    }

    table[table_index] = physical_address | flags;
    if ((flags & 0x04U) != 0U) {
        page_directory[directory_index] |= 0x04U;
    }
    ++dynamic_mapped_pages;
    invalidate_page(virtual_address);
    return 1;
}

static int vm_map_page(unsigned int virtual_address, unsigned int physical_address)
{
    return vm_map_page_flags(virtual_address, physical_address, 0x03U);
}

static int vm_page_is_mapped(unsigned int virtual_address)
{
    unsigned int directory_index = virtual_address >> 22;
    unsigned int table_index = (virtual_address >> 12) & 0x3FFU;
    unsigned int *table = 0;
    if (directory_index >= 1024U ||
        dynamic_table_for(directory_index, 0, &table) < 0) {
        return 0;
    }
    return (table[table_index] & 0x01U) != 0U;
}

static int vm_unmap_page(unsigned int virtual_address)
{
    if (!paging_enabled || virtual_address < PAGING_MAPPED_LIMIT ||
        (virtual_address & (PAGE_SIZE - 1U)) != 0U) {
        return 0;
    }

    unsigned int directory_index = virtual_address >> 22;
    unsigned int table_index = (virtual_address >> 12) & 0x3FFU;
    unsigned int *table = 0;
    int slot = dynamic_table_for(directory_index, 0, &table);
    if (slot < 0 || (table[table_index] & 0x01U) == 0U) {
        return 0;
    }

    table[table_index] = 0U;
    if (dynamic_mapped_pages > 0U) {
        --dynamic_mapped_pages;
    }
    invalidate_page(virtual_address);

    int empty = 1;
    for (unsigned int i = 0U; i < 1024U; ++i) {
        if ((table[i] & 0x01U) != 0U) {
            empty = 0;
            break;
        }
    }
    if (empty) {
        page_directory[directory_index] = 0U;
        dynamic_page_table_used[(unsigned int)slot] = 0;
        dynamic_page_table_directory[(unsigned int)slot] = 0U;
    }
    return 1;
}

static int read_physical_bytes(unsigned int address,
                               unsigned char *destination,
                               unsigned int length)
{
    if (!paging_enabled || destination == 0 ||
        (length != 0U && address > 0xFFFFFFFFU - (length - 1U))) return 0;
    while (length != 0U) {
        if (address < PAGING_MAPPED_LIMIT) {
            unsigned int chunk = PAGING_MAPPED_LIMIT - address;
            if (chunk > length) chunk = length;
            volatile const unsigned char *source =
                (volatile const unsigned char *)address;
            for (unsigned int i = 0U; i < chunk; ++i) {
                destination[i] = source[i];
            }
            address += chunk;
            destination += chunk;
            length -= chunk;
            continue;
        }
        unsigned int physical_page = address & ~(PAGE_SIZE - 1U);
        unsigned int page_offset = address & (PAGE_SIZE - 1U);
        unsigned int chunk = PAGE_SIZE - page_offset;
        if (chunk > length) chunk = length;
        if (!vm_map_page(POWER_PHYSICAL_MAP_BASE, physical_page)) return 0;
        volatile const unsigned char *source =
            (volatile const unsigned char *)(POWER_PHYSICAL_MAP_BASE +
                                              page_offset);
        for (unsigned int i = 0U; i < chunk; ++i) {
            destination[i] = source[i];
        }
        if (!vm_unmap_page(POWER_PHYSICAL_MAP_BASE)) return 0;
        address += chunk;
        destination += chunk;
        length -= chunk;
    }
    return 1;
}

static unsigned int vm_page_flags(unsigned int virtual_address)
{
    unsigned int directory_index = virtual_address >> 22;
    unsigned int table_index = (virtual_address >> 12) & 0x3FFU;
    unsigned int *table = 0;
    if (directory_index >= 1024U ||
        dynamic_table_for(directory_index, 0, &table) < 0) {
        return 0U;
    }
    return table[table_index] & 0xFFFU;
}

/* Validate every user page a syscall will read before dereferencing it.
   User pointers must be present in both paging levels and stay below the
   small, fixed output limit. */
static int syscall_user_buffer_readable(unsigned int address,
                                        unsigned int length)
{
    if (length == 0U || length > SYSCALL_WRITE_MAX ||
        address > 0xFFFFFFFFU - (length - 1U)) {
        return 0;
    }

    unsigned int last = address + length - 1U;
    unsigned int page = address & ~(PAGE_SIZE - 1U);
    unsigned int last_page = last & ~(PAGE_SIZE - 1U);
    unsigned int *directory = active_user_address_space != 0
        ? active_user_address_space : page_directory;
    for (;;) {
        unsigned int directory_index = page >> 22;
        unsigned int page_index = (page >> 12) & 0x3FFU;
        unsigned int directory_entry = directory[directory_index];
        unsigned int directory_flags = directory_entry & 0xFFFU;
        unsigned int page_flags = 0U;
        if ((directory_entry & 0x01U) != 0U) {
            unsigned int *table =
                (unsigned int *)(directory_entry & 0xFFFFF000U);
            page_flags = table[page_index] & 0xFFFU;
        }
        if ((directory_flags & 0x05U) != 0x05U ||
            (page_flags & 0x05U) != 0x05U) {
            return 0;
        }
        if (page == last_page) {
            return 1;
        }
        page += PAGE_SIZE;
    }
}

static int syscall_user_buffer_writable(unsigned int address,
                                        unsigned int length)
{
    if (length == 0U || length > SYSCALL_WRITE_MAX ||
        address > 0xFFFFFFFFU - (length - 1U)) {
        return 0;
    }

    unsigned int last = address + length - 1U;
    unsigned int page = address & ~(PAGE_SIZE - 1U);
    unsigned int last_page = last & ~(PAGE_SIZE - 1U);
    unsigned int *directory = active_user_address_space != 0
        ? active_user_address_space : page_directory;
    for (;;) {
        unsigned int directory_entry = directory[page >> 22];
        unsigned int page_flags = 0U;
        if ((directory_entry & 0x01U) != 0U) {
            unsigned int *table =
                (unsigned int *)(directory_entry & 0xFFFFF000U);
            page_flags = table[(page >> 12) & 0x3FFU] & 0xFFFU;
        }
        if ((directory_entry & 0x07U) != 0x07U ||
            (page_flags & 0x07U) != 0x07U) {
            return 0;
        }
        if (page == last_page) {
            return 1;
        }
        page += PAGE_SIZE;
    }
}

static unsigned int allocate_page(void)
{
    if (!page_allocator_available || active_page_count >= MAX_TRACKED_PAGES) {
        return 0U;
    }

    unsigned int result = 0U;
    if (released_page_count > 0U) {
        result = released_pages[--released_page_count];
    } else {
        while (current_range < page_range_count) {
            const struct page_range *range = &page_ranges[current_range];
            if (next_page <= range->end && range->end - next_page >= PAGE_SIZE) {
                result = next_page;
                next_page += PAGE_SIZE;
                break;
            }

            ++current_range;
            if (current_range < page_range_count) {
                next_page = page_ranges[current_range].start;
            }
        }
    }

    if (result != 0U) {
        active_pages[active_page_count++] = result;
    }
    return result;
}

static int parse_hex_address(const char *text, unsigned int *address)
{
    unsigned int value = 0U;
    unsigned int digits = 0U;

    if (text[0] == '0' && text[1] == 'x') {
        text += 2;
    }

    while (*text != '\0') {
        unsigned int digit;
        if (*text >= '0' && *text <= '9') {
            digit = (unsigned int)(*text - '0');
        } else if (*text >= 'a' && *text <= 'f') {
            digit = (unsigned int)(*text - 'a') + 10U;
        } else if (*text >= 'A' && *text <= 'F') {
            digit = (unsigned int)(*text - 'A') + 10U;
        } else {
            return 0;
        }

        if (digits >= 8U || value > (0xFFFFFFFFU - digit) / 16U) {
            return 0;
        }
        value = value * 16U + digit;
        ++digits;
        ++text;
    }

    if (digits == 0U || (value & (PAGE_SIZE - 1U)) != 0U) {
        return 0;
    }

    *address = value;
    return 1;
}

static int release_page(unsigned int address)
{
    if (released_page_count >= MAX_TRACKED_PAGES) {
        return 0;
    }

    for (unsigned int i = 0; i < active_page_count; ++i) {
        if (active_pages[i] == address) {
            active_pages[i] = active_pages[active_page_count - 1U];
            --active_page_count;
            released_pages[released_page_count++] = address;
            return 1;
        }
    }

    return 0;
}

static void clear_physical_page(unsigned int address)
{
    volatile unsigned char *page = (volatile unsigned char *)address;
    for (unsigned int i = 0U; i < PAGE_SIZE; ++i) {
        page[i] = 0U;
    }
}

/* Map a copied, read-only user code page and a separate writable user stack.
   The kernel's low identity map remains supervisor-only. */
static int prepare_user_demo_memory(void)
{
    unsigned int blob_start = (unsigned int)user_blob_start;
    unsigned int blob_end = (unsigned int)user_blob_end;
    unsigned int blob_size = blob_end - blob_start;
    if (blob_end < blob_start || blob_size == 0U || blob_size > PAGE_SIZE) {
        return 0;
    }

    user_code_physical = allocate_page();
    if (user_code_physical == 0U) {
        return 0;
    }
    user_stack_physical = allocate_page();
    if (user_stack_physical == 0U) {
        (void)release_page(user_code_physical);
        user_code_physical = 0U;
        return 0;
    }

    clear_physical_page(user_code_physical);
    clear_physical_page(user_stack_physical);
    unsigned char *destination = (unsigned char *)user_code_physical;
    const unsigned char *source = user_blob_start;
    for (unsigned int i = 0U; i < blob_size; ++i) {
        destination[i] = source[i];
    }

    if (!vm_map_page_flags(USER_CODE_ADDRESS, user_code_physical, 0x05U) ||
        !vm_map_page_flags(USER_STACK_ADDRESS, user_stack_physical, 0x07U)) {
        (void)vm_unmap_page(USER_STACK_ADDRESS);
        (void)vm_unmap_page(USER_CODE_ADDRESS);
        (void)release_page(user_stack_physical);
        (void)release_page(user_code_physical);
        user_code_physical = 0U;
        user_stack_physical = 0U;
        return 0;
    }

    return 1;
}

static void cleanup_user_demo_memory(void)
{
    (void)vm_unmap_page(USER_CODE_ADDRESS);
    (void)vm_unmap_page(USER_STACK_ADDRESS);
    if (user_stack_physical != 0U) {
        (void)release_page(user_stack_physical);
        user_stack_physical = 0U;
    }
    if (user_code_physical != 0U) {
        (void)release_page(user_code_physical);
        user_code_physical = 0U;
    }
}

static void load_page_directory(unsigned int *directory)
{
    __asm__ volatile ("mov %0, %%cr3" : : "r"((unsigned int)directory) : "memory");
}

static unsigned int address_space_directory_flags(unsigned int *directory,
                                                  unsigned int address)
{
    return directory[address >> 22] & 0xFFFU;
}

static unsigned int address_space_page_flags(unsigned int *directory,
                                             unsigned int address)
{
    unsigned int directory_index = address >> 22;
    unsigned int page_index = (address >> 12) & 0x3FFU;
    unsigned int entry = directory[directory_index];
    if ((entry & 0x01U) == 0U) {
        return 0U;
    }
    unsigned int *table = (unsigned int *)(entry & 0xFFFFF000U);
    return table[page_index] & 0xFFFU;
}

/* Build a small process address space with a supervisor-only kernel identity
   map plus one user code page and one user stack page. */
static int prepare_user_address_space(void)
{
    unsigned int blob_start = (unsigned int)user_blob_start;
    unsigned int blob_end = (unsigned int)user_blob_end;
    unsigned int blob_size = blob_end - blob_start;

    if (!paging_enabled || !page_allocator_available ||
        USER_CODE_ADDRESS < PAGING_MAPPED_LIMIT ||
        USER_ADDRESS_SPACE_DIRECTORY < PAGE_TABLES_FOR_LIMIT ||
        USER_ADDRESS_SPACE_DIRECTORY >= 1024U ||
        (USER_CODE_ADDRESS & (PAGE_SIZE - 1U)) != 0U ||
        (USER_STACK_ADDRESS & (PAGE_SIZE - 1U)) != 0U ||
        USER_CODE_ADDRESS >> 22 != USER_STACK_ADDRESS >> 22 ||
        (page_directory[USER_ADDRESS_SPACE_DIRECTORY] & 0x01U) != 0U ||
        blob_end < blob_start || blob_size == 0U || blob_size > PAGE_SIZE) {
        return 0;
    }

    address_space_code_physical = allocate_page();
    if (address_space_code_physical == 0U) {
        return 0;
    }
    address_space_stack_physical = allocate_page();
    if (address_space_stack_physical == 0U) {
        (void)release_page(address_space_code_physical);
        address_space_code_physical = 0U;
        return 0;
    }

    for (unsigned int i = 0U; i < 1024U; ++i) {
        user_address_space_directory[i] = 0U;
        user_address_space_table[i] = 0U;
    }
    for (unsigned int i = 0U; i < PAGE_TABLES_FOR_LIMIT; ++i) {
        /* Keep every shared kernel mapping supervisor-only in the process. */
        user_address_space_directory[i] = page_directory[i] & ~0x04U;
    }
    copy_kernel_device_mappings();

    clear_physical_page(address_space_code_physical);
    clear_physical_page(address_space_stack_physical);
    unsigned char *destination = (unsigned char *)address_space_code_physical;
    const unsigned char *source = user_blob_start;
    for (unsigned int i = 0U; i < blob_size; ++i) {
        destination[i] = source[i];
    }

    /* Minimal 32-bit process entry stack: argc=0, argv[0]=NULL, envp[0]=NULL. */
    unsigned int *stack = (unsigned int *)address_space_stack_physical;
    unsigned int initial_words = PAGE_SIZE / sizeof(unsigned int) - 3U;
    stack[initial_words] = 0U;
    stack[initial_words + 1U] = 0U;
    stack[initial_words + 2U] = 0U;

    unsigned int code_index = (USER_CODE_ADDRESS >> 12) & 0x3FFU;
    unsigned int stack_index = (USER_STACK_ADDRESS >> 12) & 0x3FFU;
    user_address_space_table[code_index] = address_space_code_physical | 0x05U;
    user_address_space_table[stack_index] = address_space_stack_physical | 0x07U;
    user_address_space_directory[USER_ADDRESS_SPACE_DIRECTORY] =
        (unsigned int)&user_address_space_table[0] | 0x07U;
    return 1;
}

static void cleanup_user_address_space(void)
{
    for (unsigned int i = 0U; i < 1024U; ++i) {
        user_address_space_directory[i] = 0U;
        user_address_space_table[i] = 0U;
    }
    if (address_space_stack_physical != 0U) {
        (void)release_page(address_space_stack_physical);
        address_space_stack_physical = 0U;
    }
    if (address_space_code_physical != 0U) {
        (void)release_page(address_space_code_physical);
        address_space_code_physical = 0U;
    }
}

/* Keep kernel device mappings available while a process address space is
   active. The framebuffer lives outside the low identity map, and kernel
   console writes from syscalls must remain supervisor-only in ring 3. */
static void copy_kernel_device_mappings(void)
{
    unsigned int first = FRAMEBUFFER_VIRTUAL_BASE >> 22;
    unsigned int count = FRAMEBUFFER_VIRTUAL_SIZE / 0x400000U;
    for (unsigned int i = 0U; i < count && first + i < 1024U; ++i) {
        unsigned int entry = page_directory[first + i];
        if ((entry & 0x01U) != 0U) {
            user_address_space_directory[first + i] = entry & ~0x04U;
        }
    }
}

static int user_address_space_permissions_valid(void)
{
    unsigned int code_directory = address_space_directory_flags(
        user_address_space_directory, USER_CODE_ADDRESS);
    unsigned int stack_directory = address_space_directory_flags(
        user_address_space_directory, USER_STACK_ADDRESS);
    unsigned int code_page = address_space_page_flags(
        user_address_space_directory, USER_CODE_ADDRESS);
    unsigned int stack_page = address_space_page_flags(
        user_address_space_directory, USER_STACK_ADDRESS);
    unsigned int vga_directory = address_space_directory_flags(
        user_address_space_directory, 0x000B8000U);
    unsigned int vga_page = address_space_page_flags(
        user_address_space_directory, 0x000B8000U);
    unsigned int *stack = (unsigned int *)address_space_stack_physical;
    unsigned int initial_words = PAGE_SIZE / sizeof(unsigned int) - 3U;

    return (code_directory & 0x05U) == 0x05U &&
           (stack_directory & 0x07U) == 0x07U &&
           (code_page & 0x05U) == 0x05U && (code_page & 0x02U) == 0U &&
           (stack_page & 0x07U) == 0x07U &&
           (vga_directory & 0x04U) == 0U && (vga_page & 0x05U) == 0x01U &&
           (page_directory[USER_ADDRESS_SPACE_DIRECTORY] & 0x01U) == 0U &&
           stack[initial_words] == 0U && stack[initial_words + 1U] == 0U &&
           stack[initial_words + 2U] == 0U;
}

static unsigned int kernel_page_flags(unsigned int virtual_address)
{
    unsigned int directory_index = virtual_address >> 22;
    unsigned int table_index = (virtual_address >> 12) & 0x3FFU;
    if (directory_index >= PAGE_TABLES_FOR_LIMIT ||
        (page_directory[directory_index] & 0x01U) == 0U) {
        return 0U;
    }
    return page_tables[directory_index][table_index] & 0xFFFU;
}

static void show_vm_info(void)
{
    unsigned int used_tables = 0U;
    for (unsigned int i = 0U; i < VM_DYNAMIC_TABLES; ++i) {
        if (dynamic_page_table_used[i]) {
            ++used_tables;
        }
    }
    put_string("Virtual memory: ");
    put_string(paging_enabled ? "enabled\n" : "disabled\n");
    put_string("Identity map: first ");
    put_unsigned(PAGING_MAPPED_LIMIT / 0x100000U);
    put_string(" MiB\nDynamic pages mapped: ");
    put_unsigned(dynamic_mapped_pages);
    put_string("\nDynamic page tables in use: ");
    put_unsigned(used_tables);
    put_string(" / ");
    put_unsigned(VM_DYNAMIC_TABLES);
    put_char('\n');
}

static void run_vm_test(void)
{
    const unsigned int first_pattern = 0x13579BDFU;
    const unsigned int second_pattern = 0x2468ACE0U;
    unsigned int physical = allocate_page();
    if (physical == 0U) {
        put_string("VM test failed: no physical page available.\n");
        return;
    }

    if (!vm_map_page(VM_TEST_VIRTUAL_ADDRESS, physical)) {
        (void)release_page(physical);
        put_string("VM test failed: could not create the virtual mapping.\n");
        return;
    }

    volatile unsigned int *identity = (volatile unsigned int *)physical;
    volatile unsigned int *alias =
        (volatile unsigned int *)VM_TEST_VIRTUAL_ADDRESS;
    identity[0] = first_pattern;
    int alias_reads_identity = vm_page_is_mapped(VM_TEST_VIRTUAL_ADDRESS) &&
                              alias[0] == first_pattern;
    alias[1] = second_pattern;
    int identity_reads_alias = identity[1] == second_pattern;
    int unmap_ok = vm_unmap_page(VM_TEST_VIRTUAL_ADDRESS);
    int mapping_removed = !vm_page_is_mapped(VM_TEST_VIRTUAL_ADDRESS);
    int page_released = unmap_ok && release_page(physical);

    if (alias_reads_identity && identity_reads_alias && unmap_ok &&
        mapping_removed && page_released) {
        put_string("VM test passed: mapped alias reads/writes physical page; unmap and cleanup succeeded.\n");
    } else {
        put_string("VM test failed: alias read/write, unmap, or cleanup check failed.\n");
    }
}

static int command_is(const char *expected)
{
    unsigned int i = 0;
    while (command[i] != '\0' && expected[i] != '\0') {
        if (command[i] != expected[i]) {
            return 0;
        }
        ++i;
    }
    return command[i] == '\0' && expected[i] == '\0';
}

static int command_starts_with(const char *prefix)
{
    unsigned int i = 0;
    while (prefix[i] != '\0') {
        if (command[i] != prefix[i]) {
            return 0;
        }
        ++i;
    }
    return 1;
}

/* --- In-memory file store helpers --- */

/* Find a file or directory with this name in the specified directory. */
static int entry_find(const char *name, unsigned char parent)
{
    for (unsigned int i = 0; i < MAX_FILES; ++i) {
        if (files[i].used && files[i].parent == parent) {
            const char *a = files[i].name;
            const char *b = name;
            int same = 1;
            while (*a != '\0' || *b != '\0') {
                if (*a != *b) {
                    same = 0;
                    break;
                }
                if (*a != '\0') {
                    ++a;
                }
                if (*b != '\0') {
                    ++b;
                }
            }
            if (same) {
                return (int)i;
            }
        }
    }
    return -1;
}

/* Returns the index of the first unused slot, or -1 if the store is full. */
static int file_free_slot(void)
{
    for (unsigned int i = 0; i < MAX_FILES; ++i) {
        if (!files[i].used) {
            return (int)i;
        }
    }
    return -1;
}

/* Returns a pointer into command[] past the command keyword, skipping
   any spaces, or NULL if the rest of the line is empty. */
static const char *command_args_after(const char *prefix)
{
    const char *p = command;
    while (*p != '\0' && *prefix != '\0') {
        if (*p != *prefix) {
            return 0;
        }
        ++p;
        ++prefix;
    }
    while (*p == ' ') {
        ++p;
    }
    if (*p == '\0') {
        return 0;
    }
    return p;
}

/* Returns the length of a NUL-terminated string. */
static unsigned int string_length(const char *s)
{
    unsigned int len = 0;
    while (s[len] != '\0') {
        ++len;
    }
    return len;
}

static int filesystem_bounded_content_length(const char *content,
                                              unsigned int *length)
{
    if (content == 0 || length == 0) {
        return 0;
    }
    for (unsigned int i = 0; i <= FILE_CONTENT_MAX; ++i) {
        if (content[i] == '\0') {
            *length = i;
            return 1;
        }
    }
    *length = 0U;
    return 0;
}

static int strings_equal(const char *a, const char *b)
{
    while (*a != '\0' && *b != '\0') {
        if (*a != *b) {
            return 0;
        }
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

/* Returns 1 if the name is valid (non-empty, no spaces, fits in 15 chars). */
static int file_name_valid(const char *name)
{
    unsigned int len = 0;
    if (name[0] == '\0') {
        return 0;
    }
    if ((name[0] == '.' && name[1] == '\0') ||
        (name[0] == '.' && name[1] == '.' && name[2] == '\0')) {
        return 0;
    }
    while (name[len] != '\0') {
        if (name[len] == ' ' || name[len] == '\n' || name[len] == '\b' ||
            name[len] == '/' || name[len] == '\\') {
            return 0;
        }
        ++len;
        if (len > FILENAME_MAX_LEN) {
            return 0;
        }
    }
    return 1;
}

/* Copies a NUL-terminated string. Returns 0 if it does not fit in max. */
static int copy_string(char *dest, unsigned int max, const char *src)
{
    unsigned int i = 0;
    while (src[i] != '\0') {
        if (i >= max) {
            return 0; /* Would overflow. */
        }
        dest[i] = src[i];
        ++i;
    }
    dest[i] = '\0';
    return 1;
}

static const unsigned char filesystem_magic[8] = {
    'T', 'I', 'N', 'Y', 'F', 'S', '0', '1'
};

static int sector_is_zero(const unsigned char *sector)
{
    for (unsigned int i = 0; i < DISK_SECTOR_SIZE; ++i) {
        if (sector[i] != 0U) {
            return 0;
        }
    }
    return 1;
}

/* Legacy versions store up to eight sectors at a fixed location per slot. */
static unsigned int legacy_filesystem_data_lba(unsigned int slot,
                                               unsigned int file_sector)
{
    if (file_sector == 0U) {
        return FILESYSTEM_DATA_LBA + slot;
    }
    return FILESYSTEM_EXTENSION_LBA +
           slot * LEGACY_FILE_EXTRA_SECTORS_PER_SLOT + (file_sector - 1U);
}

static unsigned int filesystem_cluster_lba(unsigned short cluster)
{
    return FILESYSTEM_DATA_START_LBA + (unsigned int)cluster;
}

static int filesystem_load_fat(void)
{
    int result = block_read_sectors(FILESYSTEM_FAT_LBA,
                                   FILESYSTEM_FAT_SECTORS,
                                   filesystem_fat_disk);
    if (result < 0) {
        return result;
    }
    for (unsigned int i = 0; i < FILESYSTEM_FAT_ENTRIES; ++i) {
        filesystem_fat[i] = (unsigned short)filesystem_fat_disk[i * 2U] |
            ((unsigned short)filesystem_fat_disk[i * 2U + 1U] << 8);
        if (i < FILESYSTEM_CLUSTER_COUNT) {
            unsigned short value = filesystem_fat[i];
            if (value != FILESYSTEM_CLUSTER_FREE &&
                value != FILESYSTEM_CLUSTER_END &&
                value >= FILESYSTEM_CLUSTER_COUNT) {
                return FILESYSTEM_CORRUPT_ERROR;
            }
        } else if (filesystem_fat[i] != FILESYSTEM_CLUSTER_FREE) {
            return FILESYSTEM_CORRUPT_ERROR;
        }
    }
    return 0;
}

static int filesystem_write_fat(void)
{
    for (unsigned int i = 0; i < FILESYSTEM_FAT_ENTRIES; ++i) {
        if ((i < FILESYSTEM_CLUSTER_COUNT &&
             filesystem_fat[i] != FILESYSTEM_CLUSTER_FREE &&
             filesystem_fat[i] != FILESYSTEM_CLUSTER_END &&
             filesystem_fat[i] >= FILESYSTEM_CLUSTER_COUNT) ||
            (i >= FILESYSTEM_CLUSTER_COUNT &&
             filesystem_fat[i] != FILESYSTEM_CLUSTER_FREE)) {
            return FILESYSTEM_CORRUPT_ERROR;
        }
        filesystem_fat_disk[i * 2U] =
            (unsigned char)(filesystem_fat[i] & 0xFFU);
        filesystem_fat_disk[i * 2U + 1U] =
            (unsigned char)((filesystem_fat[i] >> 8) & 0xFFU);
    }
    int result = block_write_sectors(FILESYSTEM_FAT_LBA,
                                    FILESYSTEM_FAT_SECTORS,
                                    filesystem_fat_disk);
    return result < 0 ? result : 0;
}

static int filesystem_allocate_chain(unsigned int count,
                                     unsigned short *first_cluster)
{
    unsigned short allocated[FILESYSTEM_MAX_FILE_SECTORS];
    if (first_cluster == 0 || count > FILESYSTEM_MAX_FILE_SECTORS) {
        return FILESYSTEM_CORRUPT_ERROR;
    }
    *first_cluster = FILESYSTEM_CLUSTER_FREE;
    if (count == 0U) {
        return 0;
    }

    unsigned int allocated_count = 0U;
    for (unsigned int cluster = 0; cluster < FILESYSTEM_CLUSTER_COUNT &&
         allocated_count < count; ++cluster) {
        if (filesystem_fat[cluster] == FILESYSTEM_CLUSTER_FREE) {
            allocated[allocated_count++] = (unsigned short)cluster;
        }
    }
    if (allocated_count != count) {
        return FILESYSTEM_FULL_ERROR;
    }
    for (unsigned int i = 0; i < count; ++i) {
        filesystem_fat[allocated[i]] = i + 1U < count
            ? allocated[i + 1U] : FILESYSTEM_CLUSTER_END;
    }
    *first_cluster = allocated[0];
    return 0;
}

static int filesystem_release_chain(unsigned short first_cluster,
                                    unsigned int count)
{
    unsigned short chain[FILESYSTEM_MAX_FILE_SECTORS];
    if (count > FILESYSTEM_MAX_FILE_SECTORS) {
        return FILESYSTEM_CORRUPT_ERROR;
    }
    if (count == 0U) {
        return first_cluster == FILESYSTEM_CLUSTER_FREE
            ? 0 : FILESYSTEM_CORRUPT_ERROR;
    }
    if (first_cluster >= FILESYSTEM_CLUSTER_COUNT) {
        return FILESYSTEM_CORRUPT_ERROR;
    }

    unsigned short cluster = first_cluster;
    for (unsigned int i = 0; i < count; ++i) {
        if (cluster >= FILESYSTEM_CLUSTER_COUNT ||
            filesystem_fat[cluster] == FILESYSTEM_CLUSTER_FREE) {
            return FILESYSTEM_CORRUPT_ERROR;
        }
        for (unsigned int prior = 0U; prior < i; ++prior) {
            if (chain[prior] == cluster) {
                return FILESYSTEM_CORRUPT_ERROR;
            }
        }
        chain[i] = cluster;
        unsigned short next = filesystem_fat[cluster];
        if (i + 1U == count) {
            if (next != FILESYSTEM_CLUSTER_END) {
                return FILESYSTEM_CORRUPT_ERROR;
            }
        } else {
            if (next == FILESYSTEM_CLUSTER_END ||
                next == FILESYSTEM_CLUSTER_FREE ||
                next >= FILESYSTEM_CLUSTER_COUNT) {
                return FILESYSTEM_CORRUPT_ERROR;
            }
            cluster = next;
        }
    }
    for (unsigned int i = 0; i < count; ++i) {
        filesystem_fat[chain[i]] = FILESYSTEM_CLUSTER_FREE;
    }
    return 0;
}

static int filesystem_write_data_chain(unsigned short first_cluster,
                                       unsigned int sector_count,
                                       const char *content)
{
    unsigned int length;
    unsigned int expected_count;
    unsigned short chain[FILESYSTEM_MAX_FILE_SECTORS];
    if (!filesystem_bounded_content_length(content, &length) ||
        length > FILE_CONTENT_MAX) {
        return FILESYSTEM_CORRUPT_ERROR;
    }
    expected_count = length == 0U ? 0U :
        (length + DISK_SECTOR_SIZE - 1U) / DISK_SECTOR_SIZE;
    if (sector_count != expected_count ||
        sector_count > FILESYSTEM_MAX_FILE_SECTORS ||
        (sector_count == 0U && first_cluster != FILESYSTEM_CLUSTER_FREE) ||
        (sector_count != 0U && first_cluster >= FILESYSTEM_CLUSTER_COUNT)) {
        return FILESYSTEM_CORRUPT_ERROR;
    }

    /* Validate the full chain before writing any data sector. */
    unsigned short cluster = first_cluster;
    for (unsigned int i = 0U; i < sector_count; ++i) {
        if (cluster >= FILESYSTEM_CLUSTER_COUNT ||
            filesystem_fat[cluster] == FILESYSTEM_CLUSTER_FREE) {
            return FILESYSTEM_CORRUPT_ERROR;
        }
        for (unsigned int prior = 0U; prior < i; ++prior) {
            if (chain[prior] == cluster) {
                return FILESYSTEM_CORRUPT_ERROR;
            }
        }
        chain[i] = cluster;
        unsigned short next = filesystem_fat[cluster];
        if (i + 1U == sector_count) {
            if (next != FILESYSTEM_CLUSTER_END) {
                return FILESYSTEM_CORRUPT_ERROR;
            }
        } else {
            if (next == FILESYSTEM_CLUSTER_END ||
                next == FILESYSTEM_CLUSTER_FREE ||
                next >= FILESYSTEM_CLUSTER_COUNT) {
                return FILESYSTEM_CORRUPT_ERROR;
            }
            cluster = next;
        }
    }

    unsigned int offset = 0U;
    for (unsigned int file_sector = 0; file_sector < sector_count; ++file_sector) {
        cluster = chain[file_sector];
        for (unsigned int i = 0; i < DISK_SECTOR_SIZE; ++i) {
            filesystem_fat_disk[i] = 0U;
        }
        unsigned int bytes_here = length - offset;
        if (bytes_here > DISK_SECTOR_SIZE) {
            bytes_here = DISK_SECTOR_SIZE;
        }
        for (unsigned int i = 0; i < bytes_here; ++i) {
            filesystem_fat_disk[i] = (unsigned char)content[offset + i];
        }
        int result = block_write_sectors(filesystem_cluster_lba(cluster), 1U,
                                        filesystem_fat_disk);
        if (result < 0) {
            return result;
        }
        offset += bytes_here;
    }
    return 0;
}

static int filesystem_read_data_chain(unsigned short first_cluster,
                                      unsigned int sector_count,
                                      unsigned int length,
                                      char *content)
{
    unsigned int expected_count;
    unsigned short chain[FILESYSTEM_MAX_FILE_SECTORS];
    if (content == 0 || length > FILE_CONTENT_MAX) {
        return FILESYSTEM_CORRUPT_ERROR;
    }
    expected_count = length == 0U ? 0U :
        (length + DISK_SECTOR_SIZE - 1U) / DISK_SECTOR_SIZE;
    if (sector_count != expected_count ||
        sector_count > FILESYSTEM_MAX_FILE_SECTORS ||
        (sector_count == 0U && first_cluster != FILESYSTEM_CLUSTER_FREE) ||
        (sector_count != 0U && first_cluster >= FILESYSTEM_CLUSTER_COUNT)) {
        return FILESYSTEM_CORRUPT_ERROR;
    }

    /* Validate the entire chain before reading any sectors into the file. */
    unsigned short cluster = first_cluster;
    for (unsigned int i = 0U; i < sector_count; ++i) {
        if (cluster >= FILESYSTEM_CLUSTER_COUNT ||
            filesystem_fat[cluster] == FILESYSTEM_CLUSTER_FREE) {
            return FILESYSTEM_CORRUPT_ERROR;
        }
        for (unsigned int prior = 0U; prior < i; ++prior) {
            if (chain[prior] == cluster) {
                return FILESYSTEM_CORRUPT_ERROR;
            }
        }
        chain[i] = cluster;
        unsigned short next = filesystem_fat[cluster];
        if (i + 1U == sector_count) {
            if (next != FILESYSTEM_CLUSTER_END) {
                return FILESYSTEM_CORRUPT_ERROR;
            }
        } else {
            if (next == FILESYSTEM_CLUSTER_END ||
                next == FILESYSTEM_CLUSTER_FREE ||
                next >= FILESYSTEM_CLUSTER_COUNT) {
                return FILESYSTEM_CORRUPT_ERROR;
            }
            cluster = next;
        }
    }

    unsigned int offset = 0U;
    for (unsigned int file_sector = 0; file_sector < sector_count; ++file_sector) {
        cluster = chain[file_sector];
        if (filesystem_cluster_seen[cluster]) {
            return FILESYSTEM_CORRUPT_ERROR;
        }
        filesystem_cluster_seen[cluster] = 1U;
        int result = block_read_sectors(filesystem_cluster_lba(cluster), 1U,
                                       filesystem_fat_disk);
        if (result < 0) {
            return result;
        }
        unsigned int bytes_here = length - offset;
        if (bytes_here > DISK_SECTOR_SIZE) {
            bytes_here = DISK_SECTOR_SIZE;
        }
        for (unsigned int i = 0; i < bytes_here; ++i) {
            if (filesystem_fat_disk[i] == 0U) {
                return FILESYSTEM_CORRUPT_ERROR;
            }
            content[offset + i] = (char)filesystem_fat_disk[i];
        }
        for (unsigned int i = bytes_here; i < DISK_SECTOR_SIZE; ++i) {
            if (filesystem_fat_disk[i] != 0U) {
                return FILESYSTEM_CORRUPT_ERROR;
            }
        }
        offset += bytes_here;
    }
    content[length] = '\0';
    return 0;
}

static void filesystem_make_superblock(unsigned char *sector)
{
    for (unsigned int i = 0; i < DISK_SECTOR_SIZE; ++i) {
        sector[i] = 0U;
    }
    for (unsigned int i = 0; i < sizeof(filesystem_magic); ++i) {
        sector[i] = filesystem_magic[i];
    }
    sector[8] = FILESYSTEM_VERSION; /* Little-endian version number. */
    auth_superblock_initialize(sector);
}

static int filesystem_has_magic(const unsigned char *sector)
{
    for (unsigned int i = 0; i < sizeof(filesystem_magic); ++i) {
        if (sector[i] != filesystem_magic[i]) {
            return 0;
        }
    }
    return 1;
}

static int filesystem_write_directory(void)
{
    unsigned char sector[DISK_SECTOR_SIZE];
    for (unsigned int i = 0; i < DISK_SECTOR_SIZE; ++i) {
        sector[i] = 0U;
    }

    for (unsigned int slot = 0; slot < MAX_FILES; ++slot) {
        if (!files[slot].used) {
            continue;
        }
        if (files[slot].used != 1 ||
            (files[slot].is_directory != 0 &&
             files[slot].is_directory != 1) ||
            account_by_uid(files[slot].owner_uid) == 0 ||
            !account_group_exists(files[slot].owner_gid) ||
            (files[slot].mode & ~FILE_MODE_VALID_MASK) != 0U) {
            return FILESYSTEM_CORRUPT_ERROR;
        }
        if (!file_name_valid(files[slot].name)) {
            return FILESYSTEM_CORRUPT_ERROR;
        }
        if (files[slot].parent != FILE_PARENT_ROOT &&
            (files[slot].parent >= MAX_FILES ||
             !files[files[slot].parent].used ||
             !files[files[slot].parent].is_directory ||
             files[slot].parent == slot)) {
            return FILESYSTEM_CORRUPT_ERROR;
        }
        unsigned int ancestor = files[slot].parent;
        for (unsigned int depth = 0U; ancestor != FILE_PARENT_ROOT; ++depth) {
            if (depth >= MAX_FILES || ancestor >= MAX_FILES ||
                !files[ancestor].used || !files[ancestor].is_directory ||
                ancestor == slot) {
                return FILESYSTEM_CORRUPT_ERROR;
            }
            ancestor = files[ancestor].parent;
        }
        unsigned int content_length = 0U;
        if (!files[slot].is_directory &&
            !filesystem_bounded_content_length(files[slot].content,
                                               &content_length)) {
            return FILESYSTEM_CORRUPT_ERROR;
        }
        if (content_length > FILE_CONTENT_MAX) {
            return FILESYSTEM_CORRUPT_ERROR;
        }
        unsigned int required_clusters = files[slot].is_directory ||
            content_length == 0U ? 0U :
            (content_length + DISK_SECTOR_SIZE - 1U) / DISK_SECTOR_SIZE;
        if (files[slot].cluster_count != required_clusters ||
            (required_clusters == 0U &&
             files[slot].first_cluster != FILESYSTEM_CLUSTER_FREE) ||
            (required_clusters != 0U &&
             files[slot].first_cluster >= FILESYSTEM_CLUSTER_COUNT)) {
            return FILESYSTEM_CORRUPT_ERROR;
        }
        for (unsigned int other = 0; other < slot; ++other) {
            if (files[other].used && files[other].parent == files[slot].parent &&
                string_length(files[other].name) == string_length(files[slot].name)) {
                unsigned int i = 0;
                while (files[slot].name[i] != '\0' &&
                       files[slot].name[i] == files[other].name[i]) {
                    ++i;
                }
                if (files[slot].name[i] == '\0' && files[other].name[i] == '\0') {
                    return FILESYSTEM_CORRUPT_ERROR;
                }
            }
        }

        unsigned int offset = slot * FILESYSTEM_ENTRY_SIZE;
        for (unsigned int i = 0; i <= FILENAME_MAX_LEN; ++i) {
            sector[offset + i] = (unsigned char)files[slot].name[i];
        }
        sector[offset + 16U] = (unsigned char)(content_length & 0xFFU);
        sector[offset + 17U] = (unsigned char)((content_length >> 8) & 0xFFU);
        sector[offset + 18U] = 1U;
        sector[offset + 19U] = files[slot].is_directory
            ? ENTRY_TYPE_DIRECTORY : ENTRY_TYPE_FILE;
        sector[offset + 20U] = files[slot].parent;
        sector[offset + 21U] = (unsigned char)(files[slot].first_cluster & 0xFFU);
        sector[offset + 22U] = (unsigned char)(files[slot].first_cluster >> 8);
        sector[offset + 23U] = (unsigned char)(files[slot].cluster_count & 0xFFU);
        sector[offset + 24U] = (unsigned char)(files[slot].cluster_count >> 8);
        sector[offset + 25U] = (unsigned char)(files[slot].owner_uid & 0xFFU);
        sector[offset + 26U] = (unsigned char)(files[slot].owner_uid >> 8);
        sector[offset + 27U] = (unsigned char)(files[slot].owner_gid & 0xFFU);
        sector[offset + 28U] = (unsigned char)(files[slot].owner_gid >> 8);
        sector[offset + 29U] = (unsigned char)(files[slot].mode & 0xFFU);
        sector[offset + 30U] = (unsigned char)(files[slot].mode >> 8);
    }

    int result = block_write_sectors(FILESYSTEM_DIRECTORY_LBA, 1U, sector);
    return result < 0 ? result : 1;
}

static int filesystem_save_change(unsigned int slot,
                                  const struct file_entry *previous)
{
    if (slot >= MAX_FILES || previous == 0 || previous == &files[slot]) {
        return FILESYSTEM_CORRUPT_ERROR;
    }
    int new_is_file = files[slot].used && !files[slot].is_directory;
    int old_is_file = previous->used && !previous->is_directory;
    int result;

    if (new_is_file) {
        unsigned int length;
        if (!filesystem_bounded_content_length(files[slot].content, &length)) {
            file_entry_copy(&files[slot], previous);
            return FILESYSTEM_CORRUPT_ERROR;
        }
        unsigned int count = length == 0U ? 0U :
            (length + DISK_SECTOR_SIZE - 1U) / DISK_SECTOR_SIZE;
        unsigned short first;
        result = filesystem_allocate_chain(count, &first);
        if (result < 0) {
            file_entry_copy(&files[slot], previous);
            return result;
        }
        files[slot].first_cluster = first;
        files[slot].cluster_count = (unsigned short)count;
        if (count != 0U) {
            result = filesystem_write_data_chain(first, count, files[slot].content);
            if (result < 0) {
                (void)filesystem_release_chain(first, count);
                file_entry_copy(&files[slot], previous);
                return result;
            }
            result = filesystem_write_fat();
            if (result < 0) {
                (void)filesystem_release_chain(first, count);
                file_entry_copy(&files[slot], previous);
                file_store_ready = 0;
                file_store_error = result;
                return result;
            }
        }
    }

    result = filesystem_write_directory();
    if (result < 0) {
        if (new_is_file && files[slot].cluster_count != 0U) {
            (void)filesystem_release_chain(files[slot].first_cluster,
                                           files[slot].cluster_count);
            (void)filesystem_write_fat();
        }
        file_entry_copy(&files[slot], previous);
        (void)filesystem_write_directory();
        file_store_ready = 0;
        file_store_error = result;
        return result;
    }

    if (old_is_file && previous->cluster_count != 0U) {
        result = filesystem_release_chain(previous->first_cluster,
                                          previous->cluster_count);
        if (result < 0) {
            file_store_ready = 0;
            file_store_error = result;
            return result;
        }
        result = filesystem_write_fat();
        if (result < 0) {
            file_store_ready = 0;
            file_store_error = result;
            return result;
        }
    }
    return 0;
}

/* Persist a name-only update without allocating new data clusters or touching
   the file's existing data chain. */
static int filesystem_save_metadata_change(unsigned int slot,
                                           const struct file_entry *previous)
{
    if (slot >= MAX_FILES || previous == 0 || previous == &files[slot]) {
        return FILESYSTEM_CORRUPT_ERROR;
    }
    int result = filesystem_write_directory();
    if (result < 0) {
        file_entry_copy(&files[slot], previous);
        (void)filesystem_write_directory();
        file_store_ready = 0;
        file_store_error = result;
        return result;
    }
    return 0;
}

/* Verify a whole LBA range before formatting or claiming previously unused
   sectors. The bounded chunk keeps the kernel stack small. */
static int filesystem_check_zero_range(unsigned int first_lba,
                                       unsigned int last_lba)
{
    unsigned int lba = first_lba;
    while (lba <= last_lba) {
        unsigned int count = last_lba - lba + 1U;
        if (count > 32U) {
            count = 32U;
        }
        int result = block_read_sectors(lba, count, filesystem_scan_buffer);
        if (result < 0) {
            return result;
        }
        for (unsigned int sector = 0; sector < count; ++sector) {
            if (!sector_is_zero(filesystem_scan_buffer +
                                sector * DISK_SECTOR_SIZE)) {
                return FILESYSTEM_FORMAT_ERROR;
            }
        }
        lba += count;
    }
    return 0;
}

static void filesystem_reset_fat(void)
{
    for (unsigned int i = 0; i < FILESYSTEM_FAT_ENTRIES; ++i) {
        filesystem_fat[i] = FILESYSTEM_CLUSTER_FREE;
    }
}

static int initialize_file_store(void)
{
    unsigned char superblock[DISK_SECTOR_SIZE];
    unsigned char directory[DISK_SECTOR_SIZE];
    unsigned char data_sector[DISK_SECTOR_SIZE];
    int result = block_read_sectors(FILESYSTEM_SUPER_LBA, 1U, superblock);
    if (result < 0) {
        file_store_error = result;
        return result;
    }

    if (!filesystem_has_magic(superblock)) {
        if (!sector_is_zero(superblock)) {
            file_store_error = FILESYSTEM_FORMAT_ERROR;
            return file_store_error;
        }

        /* The format owns LBAs 0..4095. Do not format if any are nonblank;
           LBA 4096 remains reserved for disktest and is deliberately skipped. */
        result = filesystem_check_zero_range(0U, DISK_TEST_SECTOR - 1U);
        if (result < 0) {
            file_store_error = result;
            return result;
        }

        for (unsigned int i = 0; i < DISK_SECTOR_SIZE; ++i) {
            directory[i] = 0U;
        }
        filesystem_reset_fat();
        result = filesystem_write_fat();
        if (result < 0) {
            file_store_error = result;
            return result;
        }
        result = block_write_sectors(FILESYSTEM_DIRECTORY_LBA, 1U, directory);
        if (result < 0) {
            file_store_error = result;
            return result;
        }
        filesystem_make_superblock(superblock);
        result = block_write_sectors(FILESYSTEM_SUPER_LBA, 1U, superblock);
        if (result < 0) {
            file_store_error = result;
            return result;
        }
        file_store_ready = 1;
        file_store_error = 0;
        return 0;
    }

    unsigned int version = superblock[8];
    if (version < 1U || version > FILESYSTEM_VERSION ||
        superblock[9] != 0U || superblock[10] != 0U || superblock[11] != 0U) {
        file_store_error = FILESYSTEM_FORMAT_ERROR;
        return file_store_error;
    }

    result = auth_superblock_load(superblock, version);
    if (result < 0) {
        file_store_error = result;
        return result;
    }

    if (version >= 4U) {
        result = filesystem_load_fat();
        if (result < 0) {
            file_store_error = result;
            return result;
        }
    }

    result = block_read_sectors(FILESYSTEM_DIRECTORY_LBA, 1U, directory);
    if (result < 0) {
        file_store_error = result;
        return result;
    }
    for (unsigned int i = 0; i < MAX_FILES; ++i) {
        files[i].used = 0;
        files[i].is_directory = 0;
        files[i].parent = FILE_PARENT_ROOT;
        files[i].name[0] = '\0';
        files[i].content[0] = '\0';
        files[i].first_cluster = FILESYSTEM_CLUSTER_FREE;
        files[i].cluster_count = 0U;
        files[i].owner_uid = ACCOUNT_UID_ROOT;
        files[i].owner_gid = ACCOUNT_GID_ROOT;
        files[i].mode = file_default_mode(0);
    }

    for (unsigned int slot = 0; slot < MAX_FILES; ++slot) {
        unsigned int offset = slot * FILESYSTEM_ENTRY_SIZE;
        unsigned char used = directory[offset + 18U];
        if (used == 0U) {
            if (version >= 5U) {
                for (unsigned int byte = 0U; byte < FILESYSTEM_ENTRY_SIZE; ++byte) {
                    if (directory[offset + byte] != 0U) {
                        file_store_error = FILESYSTEM_CORRUPT_ERROR;
                        return file_store_error;
                    }
                }
            }
            continue;
        }
        if (used != 1U) {
            file_store_error = FILESYSTEM_CORRUPT_ERROR;
            return file_store_error;
        }

        char name[FILENAME_MAX_LEN + 1U];
        int terminated = 0;
        for (unsigned int i = 0; i <= FILENAME_MAX_LEN; ++i) {
            name[i] = (char)directory[offset + i];
            if (name[i] == '\0') {
                terminated = 1;
                break;
            }
        }
        unsigned char entry_type = version == 1U
            ? ENTRY_TYPE_FILE : directory[offset + 19U];
        unsigned char parent = version == 1U
            ? FILE_PARENT_ROOT : directory[offset + 20U];
        if (!terminated || !file_name_valid(name) ||
            (entry_type != ENTRY_TYPE_FILE && entry_type != ENTRY_TYPE_DIRECTORY) ||
            (parent != FILE_PARENT_ROOT && parent >= MAX_FILES)) {
            file_store_error = FILESYSTEM_CORRUPT_ERROR;
            return file_store_error;
        }

        unsigned int length = (unsigned int)directory[offset + 16U] |
                              ((unsigned int)directory[offset + 17U] << 8);
        unsigned int version_content_limit = version <= 2U ? 256U :
            (version == 3U ? 4096U : FILE_CONTENT_MAX);
        if (length > version_content_limit ||
            (entry_type == ENTRY_TYPE_DIRECTORY && length != 0U)) {
            file_store_error = FILESYSTEM_CORRUPT_ERROR;
            return file_store_error;
        }

        copy_string(files[slot].name, FILENAME_MAX_LEN, name);
        files[slot].used = 1;
        files[slot].is_directory = entry_type == ENTRY_TYPE_DIRECTORY;
        files[slot].parent = parent;
        file_set_default_permissions(&files[slot], files[slot].is_directory);
        files[slot].content[0] = '\0';
        if (version >= 4U) {
            for (unsigned int i = 0U; i <= FILENAME_MAX_LEN; ++i) {
                if (name[i] == '\0') {
                    for (unsigned int padding = i + 1U;
                         padding <= FILENAME_MAX_LEN; ++padding) {
                        if (directory[offset + padding] != 0U) {
                            file_store_error = FILESYSTEM_CORRUPT_ERROR;
                            return file_store_error;
                        }
                    }
                    break;
                }
            }
            unsigned int reserved_start = version == 4U ? 25U : 31U;
            for (unsigned int byte = reserved_start;
                 byte < FILESYSTEM_ENTRY_SIZE; ++byte) {
                if (directory[offset + byte] != 0U) {
                    file_store_error = FILESYSTEM_CORRUPT_ERROR;
                    return file_store_error;
                }
            }
            if (version >= 5U) {
                files[slot].owner_uid =
                    (unsigned short)directory[offset + 25U] |
                    ((unsigned short)directory[offset + 26U] << 8);
                files[slot].owner_gid =
                    (unsigned short)directory[offset + 27U] |
                    ((unsigned short)directory[offset + 28U] << 8);
                files[slot].mode =
                    (unsigned short)directory[offset + 29U] |
                    ((unsigned short)directory[offset + 30U] << 8);
                if (account_by_uid(files[slot].owner_uid) == 0 ||
                    !account_group_exists(files[slot].owner_gid) ||
                    (files[slot].mode & ~FILE_MODE_VALID_MASK) != 0U) {
                    file_store_error = FILESYSTEM_CORRUPT_ERROR;
                    return file_store_error;
                }
            }
            files[slot].first_cluster =
                (unsigned short)directory[offset + 21U] |
                ((unsigned short)directory[offset + 22U] << 8);
            files[slot].cluster_count =
                (unsigned short)directory[offset + 23U] |
                ((unsigned short)directory[offset + 24U] << 8);
            unsigned int expected_count = files[slot].is_directory || length == 0U
                ? 0U : (length + DISK_SECTOR_SIZE - 1U) / DISK_SECTOR_SIZE;
            if (files[slot].cluster_count != expected_count ||
                (expected_count == 0U &&
                 files[slot].first_cluster != FILESYSTEM_CLUSTER_FREE) ||
                (expected_count != 0U &&
                 files[slot].first_cluster >= FILESYSTEM_CLUSTER_COUNT)) {
                file_store_error = FILESYSTEM_CORRUPT_ERROR;
                return file_store_error;
            }
        }
    }

    for (unsigned int slot = 0; slot < MAX_FILES; ++slot) {
        if (!files[slot].used) {
            continue;
        }
        if (files[slot].parent != FILE_PARENT_ROOT) {
            unsigned int parent = files[slot].parent;
            if (!files[parent].used || !files[parent].is_directory || parent == slot) {
                file_store_error = FILESYSTEM_CORRUPT_ERROR;
                return file_store_error;
            }
        }
        if (entry_find(files[slot].name, files[slot].parent) != (int)slot) {
            file_store_error = FILESYSTEM_CORRUPT_ERROR;
            return file_store_error;
        }

        unsigned int ancestor = files[slot].parent;
        for (unsigned int depth = 0; ancestor != FILE_PARENT_ROOT; ++depth) {
            if (depth >= MAX_FILES || ancestor == slot) {
                file_store_error = FILESYSTEM_CORRUPT_ERROR;
                return file_store_error;
            }
            ancestor = files[ancestor].parent;
        }
    }

    for (unsigned int i = 0; i < FILESYSTEM_CLUSTER_COUNT; ++i) {
        filesystem_cluster_seen[i] = 0U;
    }
    for (unsigned int slot = 0; slot < MAX_FILES; ++slot) {
        if (!files[slot].used || files[slot].is_directory) {
            continue;
        }
        unsigned int offset = slot * FILESYSTEM_ENTRY_SIZE;
        unsigned int length = (unsigned int)directory[offset + 16U] |
                              ((unsigned int)directory[offset + 17U] << 8);
        if (version >= 4U) {
            result = filesystem_read_data_chain(files[slot].first_cluster,
                                                files[slot].cluster_count,
                                                length, files[slot].content);
            if (result < 0) {
                file_store_error = result;
                return result;
            }
        } else {
            unsigned int remaining = length;
            unsigned int content_offset = 0U;
            unsigned int file_sector = 0U;
            while (remaining > 0U) {
                result = block_read_sectors(
                    legacy_filesystem_data_lba(slot, file_sector), 1U,
                    data_sector);
                if (result < 0) {
                    file_store_error = result;
                    return result;
                }
                unsigned int bytes_here = remaining;
                if (bytes_here > DISK_SECTOR_SIZE) {
                    bytes_here = DISK_SECTOR_SIZE;
                }
                for (unsigned int i = 0; i < bytes_here; ++i) {
                    if (data_sector[i] == 0U) {
                        file_store_error = FILESYSTEM_CORRUPT_ERROR;
                        return file_store_error;
                    }
                    files[slot].content[content_offset + i] = (char)data_sector[i];
                }
                remaining -= bytes_here;
                content_offset += bytes_here;
                ++file_sector;
            }
            files[slot].content[length] = '\0';
        }
    }

    current_directory = FILE_PARENT_ROOT;
    if (version < 4U) {
        /* The new data area was unused by v1-v3. Verify it before migration,
           preserving unknown disk contents rather than overwriting them. */
        result = filesystem_check_zero_range(FILESYSTEM_FAT_LBA,
                                             DISK_TEST_SECTOR - 1U);
        if (result < 0) {
            file_store_error = result;
            return result;
        }
        filesystem_reset_fat();
        for (unsigned int slot = 0; slot < MAX_FILES; ++slot) {
            if (!files[slot].used || files[slot].is_directory) {
                continue;
            }
            unsigned int length;
            if (!filesystem_bounded_content_length(files[slot].content,
                                                   &length)) {
                file_store_error = FILESYSTEM_CORRUPT_ERROR;
                return file_store_error;
            }
            unsigned int count = length == 0U ? 0U :
                (length + DISK_SECTOR_SIZE - 1U) / DISK_SECTOR_SIZE;
            unsigned short first;
            result = filesystem_allocate_chain(count, &first);
            if (result < 0) {
                file_store_error = result;
                return result;
            }
            files[slot].first_cluster = first;
            files[slot].cluster_count = (unsigned short)count;
            if (count != 0U) {
                result = filesystem_write_data_chain(first, count,
                                                     files[slot].content);
                if (result < 0) {
                    file_store_error = result;
                    return result;
                }
            }
        }
        result = filesystem_write_fat();
        if (result < 0) {
            file_store_error = result;
            return result;
        }
        result = filesystem_write_directory();
        if (result < 0) {
            file_store_error = result;
            return result;
        }
        auth_superblock_initialize(superblock);
        superblock[8] = FILESYSTEM_VERSION;
        result = block_write_sectors(FILESYSTEM_SUPER_LBA, 1U, superblock);
        if (result < 0) {
            file_store_error = result;
            return result;
        }
    } else if (version == 4U) {
        /* Version 4 already uses the FAT data area. Add default root-owned
           permissions without moving file data or reallocating clusters. */
        for (unsigned int slot = 0U; slot < MAX_FILES; ++slot) {
            if (files[slot].used) {
                files[slot].owner_uid = ACCOUNT_UID_ROOT;
                files[slot].owner_gid = ACCOUNT_GID_ROOT;
                files[slot].mode = file_default_mode(files[slot].is_directory);
            }
        }
        result = filesystem_write_directory();
        if (result < 0) {
            file_store_error = result;
            return result;
        }
        auth_superblock_initialize(superblock);
        superblock[8] = FILESYSTEM_VERSION;
        result = block_write_sectors(FILESYSTEM_SUPER_LBA, 1U, superblock);
        if (result < 0) {
            file_store_error = result;
            return result;
        }
    } else if (version == 5U) {
        /* Version 5 already stores owner and mode fields. Add credentials
           without changing the directory, FAT, or file data. */
        auth_superblock_initialize(superblock);
        superblock[8] = FILESYSTEM_VERSION;
        result = block_write_sectors(FILESYSTEM_SUPER_LBA, 1U, superblock);
        if (result < 0) {
            file_store_error = result;
            return result;
        }
    } else {
        /* Preserve unreferenced data until the user reviews it with fsck. */
        int found_orphan = 0;
        for (unsigned int i = 0; i < FILESYSTEM_CLUSTER_COUNT; ++i) {
            if (filesystem_fat[i] != FILESYSTEM_CLUSTER_FREE &&
                !filesystem_cluster_seen[i]) {
                found_orphan = 1;
            }
        }
        if (found_orphan) {
            file_store_error = FILESYSTEM_CORRUPT_ERROR;
            return file_store_error;
        }
    }

    file_store_ready = 1;
    file_store_error = 0;
    return 0;
}

static const char *file_store_error_message(int error)
{
    if (error == FILESYSTEM_FORMAT_ERROR) {
        return "disk area is not a TinyOS filesystem; no data was changed";
    }
    if (error == FILESYSTEM_CORRUPT_ERROR) {
        return "TinyOS filesystem metadata is invalid";
    }
    if (error == FILESYSTEM_FULL_ERROR) {
        return "disk is full; no free data clusters are available";
    }
    return block_error_string(error);
}

static void show_filesystem_space(void)
{
    unsigned int free_clusters = 0U;
    for (unsigned int i = 0; i < FILESYSTEM_CLUSTER_COUNT; ++i) {
        if (filesystem_fat[i] == FILESYSTEM_CLUSTER_FREE) {
            ++free_clusters;
        }
    }
    put_string("Data clusters: ");
    put_unsigned(FILESYSTEM_CLUSTER_COUNT);
    put_string(" (512 bytes each)\nUsed clusters: ");
    put_unsigned(FILESYSTEM_CLUSTER_COUNT - free_clusters);
    put_string("\nFree clusters: ");
    put_unsigned(free_clusters);
    put_string("\nFree bytes: ");
    put_unsigned(free_clusters * DISK_SECTOR_SIZE);
    put_char('\n');
}

static void inspect_file_chain(unsigned int slot)
{
    const struct file_entry *file;
    unsigned int length;
    if (slot >= MAX_FILES || !files[slot].used ||
        !filesystem_bounded_content_length(files[slot].content, &length)) {
        put_string("Filesystem check failed: invalid file entry or unterminated content.\n");
        return;
    }
    file = &files[slot];
    unsigned int expected_count = length == 0U ? 0U :
        (length + DISK_SECTOR_SIZE - 1U) / DISK_SECTOR_SIZE;
    int result = block_read_sectors(FILESYSTEM_DIRECTORY_LBA, 1U,
                                   filesystem_scan_buffer);
    if (result < 0) {
        put_string("Filesystem check could not read directory: ");
        put_string(block_error_string(result));
        put_char('\n');
        return;
    }

    unsigned int offset = slot * FILESYSTEM_ENTRY_SIZE;
    unsigned char expected_type = file->is_directory
        ? ENTRY_TYPE_DIRECTORY : ENTRY_TYPE_FILE;
    if (filesystem_scan_buffer[offset + 18U] != 1U ||
        filesystem_scan_buffer[offset + 19U] != expected_type ||
        filesystem_scan_buffer[offset + 20U] != file->parent ||
        (unsigned int)filesystem_scan_buffer[offset + 16U] +
            ((unsigned int)filesystem_scan_buffer[offset + 17U] << 8) != length ||
        ((unsigned short)filesystem_scan_buffer[offset + 21U] |
         ((unsigned short)filesystem_scan_buffer[offset + 22U] << 8)) !=
            file->first_cluster ||
        ((unsigned short)filesystem_scan_buffer[offset + 23U] |
         ((unsigned short)filesystem_scan_buffer[offset + 24U] << 8)) !=
            file->cluster_count) {
        put_string("Filesystem check failed: directory metadata differs from disk.\n");
        return;
    }
    for (unsigned int i = 0; i <= FILENAME_MAX_LEN; ++i) {
        if (filesystem_scan_buffer[offset + i] !=
            (unsigned char)file->name[i]) {
            put_string("Filesystem check failed: filename differs from disk.\n");
            return;
        }
    }

    result = block_read_sectors(FILESYSTEM_FAT_LBA, FILESYSTEM_FAT_SECTORS,
                               filesystem_fat_disk);
    if (result < 0) {
        put_string("Filesystem check could not read allocation map: ");
        put_string(block_error_string(result));
        put_char('\n');
        return;
    }
    for (unsigned int i = 0; i < FILESYSTEM_FAT_ENTRIES; ++i) {
        unsigned short disk_value =
            (unsigned short)filesystem_fat_disk[i * 2U] |
            ((unsigned short)filesystem_fat_disk[i * 2U + 1U] << 8);
        if (disk_value != filesystem_fat[i]) {
            put_string("Filesystem check failed: allocation map differs at entry ");
            put_unsigned(i);
            put_char('.');
            put_char('\n');
            return;
        }
        if ((i < FILESYSTEM_CLUSTER_COUNT &&
             disk_value != FILESYSTEM_CLUSTER_FREE &&
             disk_value != FILESYSTEM_CLUSTER_END &&
             disk_value >= FILESYSTEM_CLUSTER_COUNT) ||
            (i >= FILESYSTEM_CLUSTER_COUNT &&
             disk_value != FILESYSTEM_CLUSTER_FREE)) {
            put_string("Filesystem check failed: invalid allocation-map entry ");
            put_unsigned(i);
            put_char('.');
            put_char('\n');
            return;
        }
    }

    if (file->is_directory) {
        put_string("Directories do not have data clusters.\n");
        return;
    }
    if (file->cluster_count != expected_count ||
        (expected_count == 0U &&
         file->first_cluster != FILESYSTEM_CLUSTER_FREE) ||
        (expected_count != 0U &&
         file->first_cluster >= FILESYSTEM_CLUSTER_COUNT)) {
        put_string("Filesystem check failed: file size and cluster metadata disagree.\n");
        return;
    }

    for (unsigned int i = 0; i < FILESYSTEM_CLUSTER_COUNT; ++i) {
        filesystem_cluster_seen[i] = 0U;
    }
    put_string("Cluster chain for ");
    put_string(file->name);
    put_string(": ");
    if (expected_count == 0U) {
        put_string("(empty)");
    }

    unsigned short cluster = file->first_cluster;
    unsigned int content_offset = 0U;
    for (unsigned int i = 0; i < expected_count; ++i) {
        if (cluster >= FILESYSTEM_CLUSTER_COUNT ||
            filesystem_cluster_seen[cluster] ||
            filesystem_fat[cluster] == FILESYSTEM_CLUSTER_FREE) {
            put_string("\nFilesystem check failed: invalid or repeated cluster.\n");
            return;
        }
        filesystem_cluster_seen[cluster] = 1U;
        if (i != 0U) {
            put_string(" -> ");
        }
        put_unsigned(cluster);

        unsigned short next = filesystem_fat[cluster];
        if (i + 1U == expected_count) {
            if (next != FILESYSTEM_CLUSTER_END) {
                put_string("\nFilesystem check failed: chain does not end at the expected cluster.\n");
                return;
            }
        } else {
            if (next == FILESYSTEM_CLUSTER_END ||
                next == FILESYSTEM_CLUSTER_FREE ||
                next >= FILESYSTEM_CLUSTER_COUNT) {
                put_string("\nFilesystem check failed: chain link is invalid or too short.\n");
                return;
            }
        }

        result = block_read_sectors(filesystem_cluster_lba(cluster), 1U,
                                   filesystem_fat_disk);
        if (result < 0) {
            put_string("\nFilesystem check could not read file data: ");
            put_string(block_error_string(result));
            put_char('\n');
            return;
        }
        unsigned int bytes_here = length - content_offset;
        if (bytes_here > DISK_SECTOR_SIZE) {
            bytes_here = DISK_SECTOR_SIZE;
        }
        for (unsigned int byte = 0; byte < bytes_here; ++byte) {
            if (filesystem_fat_disk[byte] !=
                (unsigned char)file->content[content_offset + byte]) {
                put_string("\nFilesystem check failed: data mismatch at byte ");
                put_unsigned(content_offset + byte);
                put_string(".\n");
                return;
            }
        }
        for (unsigned int byte = bytes_here; byte < DISK_SECTOR_SIZE; ++byte) {
            if (filesystem_fat_disk[byte] != 0U) {
                put_string("\nFilesystem check failed: nonzero data after end of file.\n");
                return;
            }
        }
        content_offset += bytes_here;
        cluster = next;
    }

    /* Check other live entries too, so a shared cluster or orphan is caught. */
    for (unsigned int other = 0; other < MAX_FILES; ++other) {
        if (other == slot || !files[other].used || files[other].is_directory) {
            continue;
        }
        unsigned int other_length;
        if (!filesystem_bounded_content_length(files[other].content,
                                               &other_length)) {
            put_string("\nFilesystem check failed: another file has unterminated content.\n");
            return;
        }
        unsigned int other_count = other_length == 0U ? 0U :
            (other_length + DISK_SECTOR_SIZE - 1U) / DISK_SECTOR_SIZE;
        if (files[other].cluster_count != other_count ||
            (other_count == 0U &&
             files[other].first_cluster != FILESYSTEM_CLUSTER_FREE) ||
            (other_count != 0U &&
             files[other].first_cluster >= FILESYSTEM_CLUSTER_COUNT)) {
            put_string("\nFilesystem check failed: another file has invalid cluster metadata.\n");
            return;
        }
        cluster = files[other].first_cluster;
        for (unsigned int i = 0; i < other_count; ++i) {
            if (cluster >= FILESYSTEM_CLUSTER_COUNT ||
                filesystem_cluster_seen[cluster] ||
                filesystem_fat[cluster] == FILESYSTEM_CLUSTER_FREE) {
                put_string("\nFilesystem check failed: files share a cluster or contain a loop.\n");
                return;
            }
            filesystem_cluster_seen[cluster] = 1U;
            unsigned short next = filesystem_fat[cluster];
            if (i + 1U == other_count) {
                if (next != FILESYSTEM_CLUSTER_END) {
                    put_string("\nFilesystem check failed: another file has an invalid chain end.\n");
                    return;
                }
            } else {
                if (next == FILESYSTEM_CLUSTER_END ||
                    next == FILESYSTEM_CLUSTER_FREE ||
                    next >= FILESYSTEM_CLUSTER_COUNT) {
                    put_string("\nFilesystem check failed: another file has a broken chain.\n");
                    return;
                }
            }
            cluster = next;
        }
    }
    for (unsigned int i = 0; i < FILESYSTEM_CLUSTER_COUNT; ++i) {
        if (filesystem_fat[i] != FILESYSTEM_CLUSTER_FREE &&
            !filesystem_cluster_seen[i]) {
            put_string("\nFilesystem check failed: orphaned allocated cluster ");
            put_unsigned(i);
            put_string(".\n");
            return;
        }
    }
    put_string("\nFilesystem check passed: directory, chains, and file data match.\n");
}

struct filesystem_audit_summary {
    unsigned int entries;
    unsigned int files;
    unsigned int directories;
    unsigned int clusters_checked;
    unsigned int errors;
    unsigned int orphans;
    int scan_complete;
};

static void filesystem_audit_error(struct filesystem_audit_summary *summary,
                                   const char *message)
{
    ++summary->errors;
    put_string("ERROR: ");
    put_string(message);
    put_char('\n');
}

static unsigned char filesystem_expected_entry_byte(unsigned int slot,
                                                     unsigned int length,
                                                     unsigned int byte)
{
    const struct file_entry *file = &files[slot];
    if (!file->used) {
        return 0U;
    }
    if (byte <= FILENAME_MAX_LEN) {
        return (unsigned char)file->name[byte];
    }
    switch (byte) {
        case 16U: return (unsigned char)(length & 0xFFU);
        case 17U: return (unsigned char)((length >> 8) & 0xFFU);
        case 18U: return 1U;
        case 19U: return file->is_directory
            ? ENTRY_TYPE_DIRECTORY : ENTRY_TYPE_FILE;
        case 20U: return file->parent;
        case 21U: return (unsigned char)(file->first_cluster & 0xFFU);
        case 22U: return (unsigned char)(file->first_cluster >> 8);
        case 23U: return (unsigned char)(file->cluster_count & 0xFFU);
        case 24U: return (unsigned char)(file->cluster_count >> 8);
        case 25U: return (unsigned char)(file->owner_uid & 0xFFU);
        case 26U: return (unsigned char)(file->owner_uid >> 8);
        case 27U: return (unsigned char)(file->owner_gid & 0xFFU);
        case 28U: return (unsigned char)(file->owner_gid >> 8);
        case 29U: return (unsigned char)(file->mode & 0xFFU);
        case 30U: return (unsigned char)(file->mode >> 8);
        default: return 0U;
    }
}

static void filesystem_run_audit(struct filesystem_audit_summary *summary)
{
    unsigned int lengths[MAX_FILES];
    unsigned char content_valid[MAX_FILES];

    summary->entries = 0U;
    summary->files = 0U;
    summary->directories = 0U;
    summary->clusters_checked = 0U;
    summary->errors = 0U;
    summary->orphans = 0U;
    summary->scan_complete = 0;

    int result = block_read_sectors(FILESYSTEM_DIRECTORY_LBA, 1U,
                                   filesystem_scan_buffer);
    if (result < 0) {
        filesystem_audit_error(summary, "could not read the directory sector.");
        put_string(block_error_string(result));
        put_char('\n');
        return;
    }

    for (unsigned int slot = 0; slot < MAX_FILES; ++slot) {
        lengths[slot] = 0U;
        content_valid[slot] = 1U;
        if (files[slot].used) {
            ++summary->entries;
            if (files[slot].used != 1 ||
                (files[slot].is_directory != 0 &&
                 files[slot].is_directory != 1)) {
                filesystem_audit_error(summary,
                                       "an entry has an invalid in-memory type flag.");
            }
            if (files[slot].is_directory) {
                ++summary->directories;
            } else {
                ++summary->files;
            }
            if (!filesystem_bounded_content_length(files[slot].content,
                                                   &lengths[slot])) {
                content_valid[slot] = 0U;
                filesystem_audit_error(summary,
                                       "a file content buffer is not terminated.");
            }

            int name_terminated = 0;
            for (unsigned int i = 0; i <= FILENAME_MAX_LEN; ++i) {
                if (files[slot].name[i] == '\0') {
                    name_terminated = 1;
                    break;
                }
            }
            if (!name_terminated || !file_name_valid(files[slot].name)) {
                filesystem_audit_error(summary,
                                       "a directory entry has an invalid name.");
            }
            if (account_by_uid(files[slot].owner_uid) == 0 ||
                !account_group_exists(files[slot].owner_gid) ||
                (files[slot].mode & ~FILE_MODE_VALID_MASK) != 0U) {
                filesystem_audit_error(summary,
                                       "an entry has invalid ownership or permission bits.");
            }
            if (files[slot].is_directory && lengths[slot] != 0U) {
                filesystem_audit_error(summary,
                                       "a directory entry contains file data.");
            }
            if (files[slot].parent != FILE_PARENT_ROOT &&
                (files[slot].parent >= MAX_FILES ||
                 !files[files[slot].parent].used ||
                 !files[files[slot].parent].is_directory ||
                 files[slot].parent == slot)) {
                filesystem_audit_error(summary,
                                       "a directory entry has an invalid parent.");
            }
            unsigned int ancestor = files[slot].parent;
            for (unsigned int depth = 0;
                 ancestor != FILE_PARENT_ROOT && ancestor < MAX_FILES;
                 ++depth) {
                if (depth >= MAX_FILES || ancestor == slot) {
                    filesystem_audit_error(summary,
                                           "the directory tree contains a cycle.");
                    break;
                }
                ancestor = files[ancestor].parent;
            }
            for (unsigned int other = 0; other < slot; ++other) {
                if (!files[other].used ||
                    files[other].parent != files[slot].parent) {
                    continue;
                }
                unsigned int i = 0U;
                while (i <= FILENAME_MAX_LEN &&
                       files[other].name[i] == files[slot].name[i] &&
                       files[slot].name[i] != '\0') {
                    ++i;
                }
                if (i <= FILENAME_MAX_LEN &&
                    files[other].name[i] == '\0' &&
                    files[slot].name[i] == '\0') {
                    filesystem_audit_error(summary,
                                           "duplicate names exist in one directory.");
                    break;
                }
            }
        }

        unsigned int offset = slot * FILESYSTEM_ENTRY_SIZE;
        for (unsigned int byte = 0; byte < FILESYSTEM_ENTRY_SIZE; ++byte) {
            unsigned char expected = filesystem_expected_entry_byte(
                slot, lengths[slot], byte);
            if (filesystem_scan_buffer[offset + byte] != expected) {
                filesystem_audit_error(summary,
                                       "a directory entry differs from the disk.");
                break;
            }
        }
    }

    result = block_read_sectors(FILESYSTEM_FAT_LBA, FILESYSTEM_FAT_SECTORS,
                               filesystem_fat_disk);
    if (result < 0) {
        filesystem_audit_error(summary,
                               "could not read the allocation map.");
        put_string(block_error_string(result));
        put_char('\n');
        return;
    }

    int allocation_map_matches = 1;
    for (unsigned int i = 0; i < FILESYSTEM_FAT_ENTRIES; ++i) {
        unsigned short disk_value =
            (unsigned short)filesystem_fat_disk[i * 2U] |
            ((unsigned short)filesystem_fat_disk[i * 2U + 1U] << 8);
        if (disk_value != filesystem_fat[i]) {
            if (allocation_map_matches) {
                filesystem_audit_error(summary,
                                       "the on-disk allocation map differs from memory.");
                put_string("First differing allocation entry: ");
                put_unsigned(i);
                put_char('\n');
            }
            allocation_map_matches = 0;
        }
        if ((i < FILESYSTEM_CLUSTER_COUNT &&
             disk_value != FILESYSTEM_CLUSTER_FREE &&
             disk_value != FILESYSTEM_CLUSTER_END &&
             disk_value >= FILESYSTEM_CLUSTER_COUNT) ||
            (i >= FILESYSTEM_CLUSTER_COUNT &&
             disk_value != FILESYSTEM_CLUSTER_FREE)) {
            filesystem_audit_error(summary,
                                   "the allocation map contains an invalid value.");
            allocation_map_matches = 0;
        }
    }
    if (!allocation_map_matches) {
        return;
    }

    for (unsigned int i = 0; i < FILESYSTEM_CLUSTER_COUNT; ++i) {
        filesystem_cluster_seen[i] = 0U;
    }
    for (unsigned int slot = 0; slot < MAX_FILES; ++slot) {
        if (!files[slot].used) {
            continue;
        }
        if (files[slot].is_directory) {
            if (files[slot].cluster_count != 0U ||
                files[slot].first_cluster != FILESYSTEM_CLUSTER_FREE) {
                filesystem_audit_error(summary,
                                       "a directory has allocated data clusters.");
            }
            continue;
        }
        if (!content_valid[slot]) {
            continue;
        }

        unsigned int expected_count = lengths[slot] == 0U ? 0U :
            (lengths[slot] + DISK_SECTOR_SIZE - 1U) / DISK_SECTOR_SIZE;
        if (files[slot].cluster_count != expected_count ||
            (expected_count == 0U &&
             files[slot].first_cluster != FILESYSTEM_CLUSTER_FREE) ||
            (expected_count != 0U &&
             files[slot].first_cluster >= FILESYSTEM_CLUSTER_COUNT)) {
            filesystem_audit_error(summary,
                                   "file size and cluster metadata disagree.");
            continue;
        }

        unsigned short cluster = files[slot].first_cluster;
        unsigned int content_offset = 0U;
        for (unsigned int i = 0; i < expected_count; ++i) {
            if (cluster >= FILESYSTEM_CLUSTER_COUNT ||
                filesystem_cluster_seen[cluster] ||
                filesystem_fat[cluster] == FILESYSTEM_CLUSTER_FREE) {
                filesystem_audit_error(summary,
                                       "a file chain contains a loop or shared cluster.");
                break;
            }
            filesystem_cluster_seen[cluster] = 1U;
            ++summary->clusters_checked;

            unsigned short next = filesystem_fat[cluster];
            if (i + 1U == expected_count) {
                if (next != FILESYSTEM_CLUSTER_END) {
                    filesystem_audit_error(summary,
                                           "a file chain does not end at its expected length.");
                    break;
                }
            } else if (next == FILESYSTEM_CLUSTER_END ||
                       next == FILESYSTEM_CLUSTER_FREE ||
                       next >= FILESYSTEM_CLUSTER_COUNT) {
                filesystem_audit_error(summary,
                                       "a file chain has a broken link.");
                break;
            }

            result = block_read_sectors(filesystem_cluster_lba(cluster), 1U,
                                       filesystem_fat_disk);
            if (result < 0) {
                filesystem_audit_error(summary,
                                       "could not read a file data sector.");
                put_string(block_error_string(result));
                put_char('\n');
                content_offset = lengths[slot];
                break;
            }
            unsigned int bytes_here = lengths[slot] - content_offset;
            if (bytes_here > DISK_SECTOR_SIZE) {
                bytes_here = DISK_SECTOR_SIZE;
            }
            int data_matches = 1;
            for (unsigned int byte = 0; byte < bytes_here; ++byte) {
                if (filesystem_fat_disk[byte] !=
                    (unsigned char)files[slot].content[content_offset + byte]) {
                    data_matches = 0;
                    break;
                }
            }
            for (unsigned int byte = bytes_here;
                 data_matches && byte < DISK_SECTOR_SIZE; ++byte) {
                if (filesystem_fat_disk[byte] != 0U) {
                    data_matches = 0;
                }
            }
            if (!data_matches) {
                filesystem_audit_error(summary,
                                       "a file data sector differs from its contents.");
            }
            content_offset += bytes_here;
            cluster = next;
        }
    }

    for (unsigned int i = 0; i < FILESYSTEM_CLUSTER_COUNT; ++i) {
        if (filesystem_fat[i] != FILESYSTEM_CLUSTER_FREE &&
            !filesystem_cluster_seen[i]) {
            ++summary->orphans;
        }
    }
    summary->scan_complete = 1;
}

static void show_filesystem_audit_summary(
    const struct filesystem_audit_summary *summary)
{
    put_string("Entries checked: ");
    put_unsigned(summary->entries);
    put_string(" (files: ");
    put_unsigned(summary->files);
    put_string(", directories: ");
    put_unsigned(summary->directories);
    put_string(")\nClusters checked: ");
    put_unsigned(summary->clusters_checked);
    put_string("\nErrors: ");
    put_unsigned(summary->errors);
    put_string("\nUnreferenced allocated clusters: ");
    put_unsigned(summary->orphans);
    put_char('\n');
    if (summary->scan_complete && summary->errors == 0U &&
        summary->orphans == 0U) {
        put_string("Filesystem is clean.\n");
    } else if (summary->scan_complete && summary->errors == 0U) {
        put_string("Only unreferenced clusters were found. Run fsck repair to preview safe cleanup.\n");
    } else {
        put_string("Filesystem has errors; automatic repair is disabled.\n");
    }
}

static void run_filesystem_check(void)
{
    struct filesystem_audit_summary summary;
    put_string("Read-only filesystem check:\n");
    filesystem_run_audit(&summary);
    show_filesystem_audit_summary(&summary);
}

static void run_filesystem_repair_preview(int confirm)
{
    struct filesystem_audit_summary summary;
    put_string("Filesystem repair safety check:\n");
    filesystem_run_audit(&summary);
    show_filesystem_audit_summary(&summary);
    if (!summary.scan_complete || summary.errors != 0U) {
        put_string("Repair refused: resolve filesystem errors before cleanup.\n");
        return;
    }
    if (summary.orphans == 0U) {
        put_string("No orphaned clusters need cleanup.\n");
        return;
    }
    if (!confirm) {
        put_string("Preview: only unreferenced clusters would be marked free.\n");
        put_string("To apply this repair, enter: fsck repair confirm\n");
        return;
    }

    unsigned int reclaimed = 0U;
    for (unsigned int i = 0; i < FILESYSTEM_CLUSTER_COUNT; ++i) {
        if (filesystem_fat[i] != FILESYSTEM_CLUSTER_FREE &&
            !filesystem_cluster_seen[i]) {
            filesystem_fat[i] = FILESYSTEM_CLUSTER_FREE;
            ++reclaimed;
        }
    }
    int result = filesystem_write_fat();
    if (result < 0) {
        int reload_result = filesystem_load_fat();
        put_string("Repair write failed: ");
        put_string(block_error_string(result));
        put_char('\n');
        if (reload_result < 0) {
            file_store_ready = 0;
            file_store_error = reload_result;
            put_string("Could not reload the allocation map; file commands are disabled until reboot.\n");
        } else {
            put_string("Allocation map reloaded. Run fsck again to inspect the result.\n");
        }
        return;
    }
    file_store_ready = 1;
    file_store_error = 0;
    put_string("Repair complete: reclaimed ");
    put_unsigned(reclaimed);
    put_string(" unreferenced clusters; file contents were not changed.\n");
}

static int filesystem_command_needs_audit(void)
{
    return command_is("ls") || command_is("pwd") || command_is("df") ||
           command_is("fsbounds") ||
           command_starts_with("install ") || command_is("run") ||
           command_starts_with("run ") || command_starts_with("mkdir ") ||
           command_starts_with("cd ") || command_starts_with("rmdir ") ||
           command_starts_with("touch ") || command_starts_with("write ") ||
           command_starts_with("cat ") || command_starts_with("rm ") ||
           command_is("rename") || command_starts_with("rename ") ||
           command_starts_with("stat ") || command_starts_with("chmod ") ||
           command_starts_with("permcheck ") ||
           command_is("cp") || command_starts_with("cp ");
}

static int filesystem_preflight_audit(void)
{
    struct filesystem_audit_summary summary;
    filesystem_run_audit(&summary);
    if (!summary.scan_complete || summary.errors != 0U ||
        summary.orphans != 0U) {
        show_filesystem_audit_summary(&summary);
        put_string("Operation refused: filesystem is not clean; inspect with fsck.\n");
        return 0;
    }
    return 1;
}

static void run_filesystem_bounds_demo(void)
{
    if (!file_store_ready) {
        report_file_store_unavailable();
        return;
    }

    for (unsigned int i = 0U; i < FILESYSTEM_FAT_ENTRIES; ++i) {
        filesystem_fat_backup[i] = filesystem_fat[i];
    }
    for (unsigned int i = 0U; i < FILESYSTEM_CLUSTER_COUNT; ++i) {
        filesystem_fat[i] = FILESYSTEM_CLUSTER_END;
    }

    unsigned short first = FILESYSTEM_CLUSTER_FREE;
    int full_result = filesystem_allocate_chain(1U, &first);
    int too_many_result = filesystem_allocate_chain(
        FILESYSTEM_MAX_FILE_SECTORS + 1U, &first);
    int null_result = filesystem_allocate_chain(1U, 0);
    int bad_write_result = filesystem_write_data_chain(
        (unsigned short)FILESYSTEM_CLUSTER_COUNT, 1U, "x");
    char read_buffer[2];
    int bad_read_result = filesystem_read_data_chain(
        (unsigned short)FILESYSTEM_CLUSTER_COUNT, 1U, 1U, read_buffer);
    unsigned char io_probe[DISK_SECTOR_SIZE];
    for (unsigned int i = 0U; i < DISK_SECTOR_SIZE; ++i) {
        io_probe[i] = 0U;
    }
    unsigned int disk_sectors = block_sector_count();
    int bad_lba_read = block_read_sectors(disk_sectors, 1U, io_probe);
    int bad_lba_write = block_write_sectors(disk_sectors, 1U, io_probe);
    int zero_count_read = block_read_sectors(0U, 0U, io_probe);

    for (unsigned int i = 0U; i < FILESYSTEM_FAT_ENTRIES; ++i) {
        filesystem_fat[i] = filesystem_fat_backup[i];
    }

    if (full_result == FILESYSTEM_FULL_ERROR &&
        too_many_result == FILESYSTEM_CORRUPT_ERROR &&
        null_result == FILESYSTEM_CORRUPT_ERROR &&
        bad_write_result == FILESYSTEM_CORRUPT_ERROR &&
        bad_read_result == FILESYSTEM_CORRUPT_ERROR &&
        bad_lba_read < 0 && bad_lba_write < 0 && zero_count_read < 0) {
        put_string("Filesystem bounds demo passed: full allocation and invalid filesystem/disk read-write bounds were rejected; disk data was untouched.\n");
    } else {
        put_string("Filesystem bounds demo failed: full=");
        put_hex32((unsigned int)full_result);
        put_string(" oversized=");
        put_hex32((unsigned int)too_many_result);
        put_string(" null=");
        put_hex32((unsigned int)null_result);
        put_string(" bad-write=");
        put_hex32((unsigned int)bad_write_result);
        put_string(" bad-read=");
        put_hex32((unsigned int)bad_read_result);
        put_string(" bad-LBA-read=");
        put_hex32((unsigned int)bad_lba_read);
        put_string(" bad-LBA-write=");
        put_hex32((unsigned int)bad_lba_write);
        put_string(" zero-count=");
        put_hex32((unsigned int)zero_count_read);
        put_char('\n');
    }
}

/* --- End file store helpers --- */

static struct idt_entry idt[256];

/* These helpers are defined below initialize_idt(). */
static void set_irq_gates(unsigned short selector);

/* Save the interrupted task's IRQ frame and select the next ready task.
   This bounded state switch does not scan deadlines or perform cleanup. */
static unsigned int schedule_from_timer(unsigned int saved_stack_pointer)
{
    unsigned int previous_id = current_task_id;
    unsigned int next_id = previous_id;

    tasks[previous_id].interrupt_esp = saved_stack_pointer;
    if (tasks[previous_id].state == TASK_RUNNING) {
        tasks[previous_id].state = TASK_READY;
    }

    for (unsigned int offset = 1U; offset <= MAX_TASKS; ++offset) {
        unsigned int candidate = (previous_id + offset) % MAX_TASKS;
        if (tasks[candidate].state == TASK_READY) {
            next_id = candidate;
            break;
        }
    }

    if (next_id == previous_id) {
        if (tasks[previous_id].state == TASK_READY) {
            tasks[previous_id].state = TASK_RUNNING;
        }
        return saved_stack_pointer;
    }

    tasks[next_id].state = TASK_RUNNING;
    current_task_id = next_id;
    ++timer_preemption_count;
    return tasks[next_id].interrupt_esp;
}

static void set_idt_gate(unsigned int vector, unsigned int handler,
                         unsigned short selector)
{
    idt[vector].offset_low = (unsigned short)(handler & 0xFFFFU);
    idt[vector].selector = selector;
    idt[vector].zero = 0;
    idt[vector].flags = (vector == 3U || vector == 128U) ? 0xEEU : 0x8EU;
    idt[vector].offset_high = (unsigned short)((handler >> 16) & 0xFFFFU);
}

static void initialize_idt(void)
{
    static void (*const stubs[32])(void) = {
        isr0, isr1, isr2, isr3, isr4, isr5, isr6, isr7,
        isr8, isr9, isr10, isr11, isr12, isr13, isr14, isr15,
        isr16, isr17, isr18, isr19, isr20, isr21, isr22, isr23,
        isr24, isr25, isr26, isr27, isr28, isr29, isr30, isr31
    };
    unsigned short code_selector;
    __asm__ volatile ("mov %%cs, %0" : "=r"(code_selector));

    for (unsigned int i = 0; i < 256U; ++i) {
        idt[i].offset_low = 0;
        idt[i].selector = 0;
        idt[i].zero = 0;
        idt[i].flags = 0;
        idt[i].offset_high = 0;
    }

    for (unsigned int i = 0; i < 32U; ++i) {
        set_idt_gate(i, (unsigned int)stubs[i], code_selector);
    }
    set_idt_gate(128U, (unsigned int)syscall128, code_selector);

    /* Set up IRQ gates for hardware interrupts 32-47 */
    set_irq_gates(code_selector);

    pic_initialize();
    timer_initialize();
}

/* Set up IRQ gates for hardware interrupts 32-47 */
static void set_irq_gates(unsigned short selector)
{
    extern void irq32(void), irq33(void), irq34(void), irq35(void);
    extern void irq36(void), irq37(void), irq38(void), irq39(void);
    extern void irq40(void), irq41(void), irq42(void), irq43(void);
    extern void irq44(void), irq45(void), irq46(void), irq47(void);

    static void (*const irq_stubs[16])(void) = {
        irq32, irq33, irq34, irq35, irq36, irq37, irq38, irq39,
        irq40, irq41, irq42, irq43, irq44, irq45, irq46, irq47
    };

    for (unsigned int i = 0; i < 16U; ++i) {
        unsigned int vector = 32U + i;
        idt[vector].offset_low = (unsigned short)((unsigned int)irq_stubs[i] & 0xFFFFU);
        idt[vector].selector = selector;
        idt[vector].zero = 0;
        idt[vector].flags = 0x8E; /* Present, 32-bit interrupt gate, Ring 0 */
        idt[vector].offset_high = (unsigned short)(((unsigned int)irq_stubs[i] >> 16) & 0xFFFFU);
    }

    struct idt_pointer pointer;
    pointer.limit = (unsigned short)(sizeof(idt) - 1U);
    pointer.base = (unsigned int)idt;
    idt_load(&pointer);
}

unsigned int irq_handler(unsigned int irq_vector,
                         unsigned int saved_stack_pointer)
{
    unsigned int return_stack = saved_stack_pointer;
    switch (irq_vector) {
        case 32: /* IRQ0: PIT timer */
            timer_handle_interrupt();
            task_wakeup_pending = 1;
            pic_send_eoi(irq_vector);
            if (timer_preemption_enabled && task_model_ready && task_count > 1U) {
                return_stack = schedule_from_timer(saved_stack_pointer);
            }
            break;

        case 33: /* IRQ1: PS/2 keyboard */
            keyboard_handle_interrupt();
            pic_send_eoi(irq_vector);
            break;

        case 44: /* IRQ12: PS/2 mouse */
            mouse_handle_interrupt();
            pic_send_eoi(irq_vector);
            break;

        default:
            pic_send_eoi(irq_vector);
            break;
    }
    return return_stack;
}
static void report_page_fault(unsigned int error_code, unsigned int address)
{
    put_string("Page fault address: 0x");
    put_hex32(address);
    put_char('\n');

    if ((error_code & 0x01U) != 0U) {
        put_string("Reason: protection violation (page is present, access denied).\n");
    } else {
        put_string("Reason: non-present page (address is not mapped).\n");
    }
    put_string("Access: ");
    put_string((error_code & 0x02U) != 0U ? "write\n" : "read\n");
    put_string("Privilege: ");
    put_string((error_code & 0x04U) != 0U ? "user mode\n" : "supervisor mode\n");
    if ((error_code & 0x08U) != 0U) {
        put_string("Detail: reserved page-table bit was set.\n");
    }
    if ((error_code & 0x10U) != 0U) {
        put_string("Operation: instruction fetch.\n");
    } else {
        put_string("Operation: data access.\n");
    }
}

static void show_page_fault_demo(void)
{
    put_string("Simulated page-fault reports (no fault is triggered):\n");
    put_string("Example 1: read from an unmapped address\n");
    report_page_fault(0x00U, 0x08000000U);
    put_string("Example 2: user-mode instruction fetch blocked by protection\n");
    report_page_fault(0x15U, 0x00400000U);
}

struct exception_stack_frame {
    unsigned int vector;
    unsigned int error_code;
    unsigned int eip;
    unsigned int cs;
    unsigned int eflags;
    unsigned int user_esp;
    unsigned int user_ss;
} __attribute__((packed));

void exception_handler(unsigned int vector, unsigned int error_code,
                       struct exception_stack_frame *frame)
{
    if (vector == 3U && ring3_demo_active != 0 && frame != 0 &&
        (frame->cs & 3U) == 3U) {
        frame->eip = (unsigned int)ring3_demo_return_trampoline;
        frame->cs = 0x08U;
        ring3_demo_trap_seen = 1;
        return;
    }
    if (vector == 14U && user_demo_active != 0 && frame != 0 &&
        (frame->cs & 3U) == 3U) {
        unsigned int cr2;
        __asm__ volatile ("mov %%cr2, %0" : "=r"(cr2));
        if (cr2 == 0x000B8000U && (error_code & 0x07U) == 0x07U) {
            frame->eip = (unsigned int)ring3_demo_return_trampoline;
            frame->cs = 0x08U;
            user_protection_fault_seen = 1;
            return;
        }
    }
    clear_screen();
    put_string("TinyOS stopped after a CPU exception.\n");
    put_string("Exception vector: 0x");
    put_hex32(vector);
    put_string("\nError code: 0x");
    put_hex32(error_code);
    put_string("\n");
    if (vector == 14U) {
        unsigned int cr2;
        __asm__ volatile ("mov %%cr2, %0" : "=r"(cr2));
        report_page_fault(error_code, cr2);
    }
    put_string("System halted.\n");
    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
}

/* int 0x80 saves the user register set before entering this C dispatcher. */
struct syscall_cpu_frame {
    unsigned int edi;
    unsigned int esi;
    unsigned int ebp;
    unsigned int saved_esp;
    unsigned int ebx;
    unsigned int edx;
    unsigned int ecx;
    unsigned int eax;
    unsigned int vector;
    unsigned int error_code;
    unsigned int eip;
    unsigned int cs;
    unsigned int eflags;
    unsigned int user_esp;
    unsigned int user_ss;
} __attribute__((packed));

enum syscall_number {
    SYSCALL_WRITE = 1U,
    SYSCALL_EXIT = 2U,
    SYSCALL_YIELD = 3U,
    SYSCALL_FILE_OPEN = 4U,
    SYSCALL_FILE_READ = 5U,
    SYSCALL_FILE_WRITE = 6U,
    SYSCALL_FILE_CLOSE = 7U
};

static int syscall_copy_filename(unsigned int address,
                                 char name[FILENAME_MAX_LEN + 1U])
{
    if (address == 0U) {
        return 0;
    }
    for (unsigned int i = 0U; i <= FILENAME_MAX_LEN; ++i) {
        if (address > 0xFFFFFFFFU - i ||
            !syscall_user_buffer_readable(address + i, 1U)) {
            return 0;
        }
        char character = ((const char *)address)[i];
        name[i] = character;
        if (character == '\0') {
            return file_name_valid(name);
        }
    }
    return 0;
}

static int syscall_open_file(unsigned int name_address, unsigned int flags)
{
    char name[FILENAME_MAX_LEN + 1U];
    unsigned short uid = current_process_uid();
    unsigned short gid = current_process_gid();
    unsigned int handle_index = MAX_APP_FILE_HANDLES;
    for (unsigned int i = 0U; i < MAX_APP_FILE_HANDLES; ++i) {
        if (!app_file_handles[i].open) {
            handle_index = i;
            break;
        }
    }
    if (!file_store_ready ||
        handle_index >= MAX_APP_FILE_HANDLES ||
        !syscall_copy_filename(name_address, name) ||
        (flags & ~(APP_FILE_READ | APP_FILE_WRITE | APP_FILE_CREATE |
                   APP_FILE_TRUNCATE)) != 0U ||
        (flags & (APP_FILE_READ | APP_FILE_WRITE)) == 0U ||
        ((flags & APP_FILE_TRUNCATE) != 0U &&
         (flags & APP_FILE_WRITE) == 0U) ||
        ((flags & APP_FILE_CREATE) != 0U &&
         (flags & APP_FILE_WRITE) == 0U)) {
        return -1;
    }

    int slot = entry_find(name, current_directory);
    if (!file_parent_allows(current_directory, process_uid, process_gid,
                            FILE_ACCESS_EXECUTE)) {
        return -1;
    }
    if (slot < 0 && (flags & APP_FILE_CREATE) != 0U) {
        if (!file_parent_allows(current_directory, uid, gid,
                                FILE_ACCESS_WRITE | FILE_ACCESS_EXECUTE)) {
            return -1;
        }
        slot = file_free_slot();
        if (slot < 0) {
            return -1;
        }
        file_entry_copy(&file_entry_backup, &files[slot]);
        files[slot].name[0] = '\0';
        files[slot].content[0] = '\0';
        if (!copy_string(files[slot].name, FILENAME_MAX_LEN, name)) {
            file_entry_copy(&files[slot], &file_entry_backup);
            return -1;
        }
        files[slot].used = 1;
        files[slot].is_directory = 0;
        files[slot].parent = current_directory;
        files[slot].first_cluster = FILESYSTEM_CLUSTER_FREE;
        files[slot].cluster_count = 0U;
        files[slot].owner_uid = uid;
        files[slot].owner_gid = gid;
        files[slot].mode = file_default_mode(0);
        if (filesystem_save_change((unsigned int)slot, &file_entry_backup) < 0) {
            return -1;
        }
    }
    if (slot < 0 || files[slot].is_directory) {
        return -1;
    }
    if (!file_parent_allows(current_directory, uid, gid,
                            FILE_ACCESS_EXECUTE) ||
        ((flags & APP_FILE_READ) != 0U &&
         !file_access_allowed(&files[slot], uid, gid,
                              FILE_ACCESS_READ)) ||
        ((flags & APP_FILE_WRITE) != 0U &&
         !file_access_allowed(&files[slot], uid, gid,
                              FILE_ACCESS_WRITE))) {
        return -1;
    }

    if ((flags & APP_FILE_TRUNCATE) != 0U) {
        file_entry_copy(&file_entry_backup, &files[slot]);
        files[slot].content[0] = '\0';
        if (filesystem_save_change((unsigned int)slot,
                                   &file_entry_backup) < 0) {
            return -1;
        }
    }

    app_file_handles[handle_index].slot = (unsigned int)slot;
    app_file_handles[handle_index].offset = 0U;
    app_file_handles[handle_index].flags = flags;
    app_file_handles[handle_index].uid = uid;
    app_file_handles[handle_index].gid = gid;
    app_file_handles[handle_index].open = 1;
    return (int)(handle_index + 1U);
}

static int syscall_read_file(unsigned int descriptor, unsigned int address,
                             unsigned int length)
{
    if (descriptor == 0U || descriptor > MAX_APP_FILE_HANDLES ||
        length > SYSCALL_WRITE_MAX ||
        !app_file_handles[descriptor - 1U].open ||
        (app_file_handles[descriptor - 1U].flags & APP_FILE_READ) == 0U ||
        (length != 0U && !syscall_user_buffer_writable(address, length))) {
        return -1;
    }

    struct app_file_handle *handle = &app_file_handles[descriptor - 1U];
    unsigned int content_length;
    if (handle->slot >= MAX_FILES ||
        !file_access_allowed(&files[handle->slot], handle->uid, handle->gid,
                             FILE_ACCESS_READ) ||
        !filesystem_bounded_content_length(
            files[handle->slot].content, &content_length)) {
        return -1;
    }
    if (handle->offset >= content_length || length == 0U) {
        return 0;
    }
    unsigned int count = content_length - handle->offset;
    if (count > length) {
        count = length;
    }
    unsigned char *destination = (unsigned char *)address;
    const char *source = files[handle->slot].content + handle->offset;
    for (unsigned int i = 0U; i < count; ++i) {
        destination[i] = (unsigned char)source[i];
    }
    handle->offset += count;
    return (int)count;
}

static int syscall_write_file(unsigned int descriptor, unsigned int address,
                              unsigned int length)
{
    if (descriptor == 0U || descriptor > MAX_APP_FILE_HANDLES ||
        length > SYSCALL_WRITE_MAX ||
        !app_file_handles[descriptor - 1U].open ||
        (app_file_handles[descriptor - 1U].flags & APP_FILE_WRITE) == 0U) {
        return -1;
    }
    if (length == 0U) {
        return 0;
    }
    if (!syscall_user_buffer_readable(address, length)) {
        return -1;
    }

    struct app_file_handle *handle = &app_file_handles[descriptor - 1U];
    unsigned int old_length;
    if (handle->slot >= MAX_FILES ||
        !file_access_allowed(&files[handle->slot], handle->uid, handle->gid,
                             FILE_ACCESS_WRITE) ||
        !filesystem_bounded_content_length(
            files[handle->slot].content, &old_length) ||
        handle->offset > FILE_CONTENT_MAX ||
        length > FILE_CONTENT_MAX - handle->offset) {
        return -1;
    }
    const unsigned char *source = (const unsigned char *)address;
    for (unsigned int i = 0U; i < length; ++i) {
        if (source[i] == 0U) {
            return -1;
        }
    }

    file_entry_copy(&file_entry_backup, &files[handle->slot]);
    unsigned int end = handle->offset + length;
    unsigned int new_length = old_length > end ? old_length : end;
    while (old_length < handle->offset) {
        files[handle->slot].content[old_length++] = ' ';
    }
    for (unsigned int i = 0U; i < length; ++i) {
        files[handle->slot].content[handle->offset + i] = (char)source[i];
    }
    files[handle->slot].content[new_length] = '\0';
    if (filesystem_save_change(handle->slot, &file_entry_backup) < 0) {
        return -1;
    }
    handle->offset = end;
    return (int)length;
}

void syscall_handler(struct syscall_cpu_frame *frame)
{
    if (frame == 0 || frame->vector != 128U ||
        (frame->cs & 3U) != 3U ||
        (syscall_demo_active == 0 && embedded_app_active == 0)) {
        return;
    }

    switch (frame->eax) {
        case SYSCALL_WRITE:
            if (syscall_demo_active != 0) {
                if (frame->ebx == 0x000B8000U && frame->ecx == 4U) {
                    syscall_demo_bad_pointer_seen = 1;
                } else if (frame->ebx == USER_STACK_ADDRESS + PAGE_SIZE - 1U &&
                           frame->ecx == 2U) {
                    syscall_demo_cross_page_seen = 1;
                } else if (frame->ecx > SYSCALL_WRITE_MAX) {
                    syscall_demo_large_buffer_seen = 1;
                }
            }

            if (!syscall_user_buffer_readable(frame->ebx, frame->ecx)) {
                frame->eax = 0xFFFFFFFFU;
                break;
            }

            const unsigned char *message =
                (const unsigned char *)frame->ebx;
            for (unsigned int i = 0; i < frame->ecx; ++i) {
                put_char((char)message[i]);
            }
            if (syscall_demo_active != 0) {
                syscall_demo_write_seen = 1;
            }
            frame->eax = frame->ecx;
            break;

        case SYSCALL_YIELD:
            if (syscall_demo_active != 0) {
                ++syscall_demo_yield_seen;
            }
            task_yield();
            frame->eax = 0U;
            break;

        case SYSCALL_FILE_OPEN:
            frame->eax = (unsigned int)syscall_open_file(frame->ebx,
                                                         frame->ecx);
            break;

        case SYSCALL_FILE_READ:
            frame->eax = (unsigned int)syscall_read_file(frame->ebx,
                                                         frame->ecx,
                                                         frame->edx);
            break;

        case SYSCALL_FILE_WRITE:
            frame->eax = (unsigned int)syscall_write_file(frame->ebx,
                                                           frame->ecx,
                                                           frame->edx);
            break;

        case SYSCALL_FILE_CLOSE:
            if (frame->ebx != 0U && frame->ebx <= MAX_APP_FILE_HANDLES &&
                app_file_handles[frame->ebx - 1U].open) {
                app_file_handles[frame->ebx - 1U].open = 0;
                frame->eax = 0U;
            } else {
                frame->eax = 0xFFFFFFFFU;
            }
            break;

        case SYSCALL_EXIT:
            if (syscall_demo_active != 0) {
                syscall_demo_exit_seen = 1;
                syscall_demo_exit_status = frame->ebx;
            }
            if (embedded_app_active != 0) {
                embedded_app_exit_seen = 1;
                embedded_app_exit_status = frame->ebx;
            }
            frame->eip = (unsigned int)ring3_demo_return_trampoline;
            frame->cs = 0x08U;
            break;

        default:
            if (syscall_demo_active != 0) {
                syscall_demo_unknown_number_seen = 1;
            }
            frame->eax = 0xFFFFFFFFU;
            break;
    }
}

static void show_prompt(void)
{
    put_string("tinyos> ");
}

static void auth_clear_input(void)
{
    secure_zero(auth_input, sizeof(auth_input));
    auth_input_length = 0U;
}

static void auth_clear_secrets(void)
{
    auth_clear_input();
    secure_zero(auth_pending_password, sizeof(auth_pending_password));
}

static void auth_begin_login(void)
{
    login_required = 1;
    session_uid = 0xFFFFU;
    session_gid = 0xFFFFU;
    process_uid = 0xFFFFU;
    process_gid = 0xFFFFU;
    if (current_task_id < MAX_TASKS) {
        tasks[current_task_id].uid = 0xFFFFU;
        tasks[current_task_id].gid = 0xFFFFU;
    }
    auth_flow = AUTH_FLOW_LOGIN_NAME;
    auth_username_visible = 1;
    auth_clear_secrets();
    put_string("login: ");
}

static void auth_begin_password_change(const char *name)
{
    const struct user_account *account = name == 0
        ? account_by_uid(session_uid) : account_by_name(name);
    if (account == 0) {
        put_string("Usage: passwd [root|guest]\n");
        return;
    }
    if (session_uid != ACCOUNT_UID_ROOT && account->uid != session_uid) {
        put_string("Permission denied: only root can set another account's password.\n");
        return;
    }
    if (account->uid != ACCOUNT_UID_ROOT &&
        !account_password_is_set((unsigned int)account_index_by_uid(
            ACCOUNT_UID_ROOT))) {
        put_string("Set the root password before enabling another account.\n");
        return;
    }
    if (!file_store_ready) {
        report_file_store_unavailable();
        return;
    }
    int index = account_index_by_uid(account->uid);
    if (index < 0) {
        put_string("Password setup failed: account is unavailable.\n");
        return;
    }
    auth_target_index = (unsigned int)index;
    auth_flow = AUTH_FLOW_PASSWORD_NEW;
    auth_username_visible = 0;
    auth_clear_secrets();
    put_string("New password (8-31 characters; input hidden): ");
}

static void auth_finish_password_change(void)
{
    struct account_credential previous = account_credentials[auth_target_index];
    struct account_credential *credential =
        &account_credentials[auth_target_index];
    auth_generate_salt(credential->uid, credential->salt);
    password_hash(auth_pending_password, credential->salt, credential->digest);
    credential->enabled = 1U;
    int result = auth_superblock_write();
    if (result < 0) {
        account_credentials[auth_target_index] = previous;
        put_string("Password save failed: ");
        put_string(block_error_string(result));
        put_char('\n');
    } else {
        put_string("Password saved for ");
        put_string(user_accounts[auth_target_index].name);
        put_string(".\n");
    }
    auth_flow = AUTH_FLOW_NONE;
    auth_clear_secrets();
    show_prompt();
}

static void auth_handle_character(char character)
{
    if (character == '\b') {
        if (auth_input_length > 0U) {
            --auth_input_length;
            auth_input[auth_input_length] = '\0';
            if (auth_username_visible) put_char('\b');
        }
        return;
    }
    if (character != '\n') {
        if (character != '\0' && auth_input_length < AUTH_INPUT_MAX - 1U) {
            auth_input[auth_input_length++] = character;
            auth_input[auth_input_length] = '\0';
            if (auth_username_visible) put_char(character);
        }
        return;
    }

    put_char('\n');
    if (auth_flow == AUTH_FLOW_LOGIN_NAME) {
        const struct user_account *account = account_by_name(auth_input);
        int index = account == 0 ? -1 : account_index_by_uid(account->uid);
        if (index < 0 || !account_password_is_set((unsigned int)index)) {
            put_string("Login failed.\n");
            auth_begin_login();
            return;
        }
        auth_target_index = (unsigned int)index;
        auth_flow = AUTH_FLOW_LOGIN_PASSWORD;
        auth_username_visible = 0;
        auth_clear_input();
        put_string("password (input hidden): ");
        return;
    }
    if (auth_flow == AUTH_FLOW_LOGIN_PASSWORD) {
        unsigned char candidate[AUTH_DIGEST_SIZE];
        struct account_credential *credential =
            &account_credentials[auth_target_index];
        password_hash(auth_input, credential->salt, candidate);
        int accepted = bytes_equal_constant_time(candidate,
                                                  credential->digest,
                                                  AUTH_DIGEST_SIZE);
        secure_zero(candidate, sizeof(candidate));
        if (accepted) {
            session_uid = user_accounts[auth_target_index].uid;
            session_gid = user_accounts[auth_target_index].gid;
            process_uid = session_uid;
            process_gid = session_gid;
            if (current_task_id < MAX_TASKS) {
                tasks[current_task_id].uid = session_uid;
                tasks[current_task_id].gid = session_gid;
            }
            login_required = 0;
            auth_flow = AUTH_FLOW_NONE;
            auth_clear_secrets();
            put_string("Welcome, ");
            put_string(user_accounts[auth_target_index].name);
            put_string(".\n");
            show_prompt();
        } else {
            put_string("Login failed.\n");
            auth_begin_login();
        }
        return;
    }
    if (auth_flow == AUTH_FLOW_LOCK_PASSWORD) {
        unsigned char candidate[AUTH_DIGEST_SIZE];
        struct account_credential *credential =
            &account_credentials[auth_target_index];
        password_hash(auth_input, credential->salt, candidate);
        int accepted = bytes_equal_constant_time(candidate,
                                                  credential->digest,
                                                  AUTH_DIGEST_SIZE);
        secure_zero(candidate, sizeof(candidate));
        if (accepted) {
            auth_flow = AUTH_FLOW_NONE;
            auth_clear_secrets();
            clear_screen();
            put_string("Session unlocked for ");
            put_string(user_accounts[auth_target_index].name);
            put_string(".\n");
            show_prompt();
        } else {
            auth_clear_input();
            put_string("Incorrect password.\n");
            put_string("Password to unlock (input hidden): ");
        }
        return;
    }
    if (auth_flow == AUTH_FLOW_PASSWORD_NEW) {
        if (auth_input_length < AUTH_PASSWORD_MIN) {
            put_string("Password is too short; use at least 8 characters.\n");
            auth_flow = AUTH_FLOW_NONE;
            auth_clear_secrets();
            show_prompt();
            return;
        }
        for (unsigned int i = 0U; i <= auth_input_length; ++i) {
            auth_pending_password[i] = auth_input[i];
        }
        auth_flow = AUTH_FLOW_PASSWORD_CONFIRM;
        auth_clear_input();
        auth_username_visible = 0;
        put_string("Confirm password (input hidden): ");
        return;
    }
    if (auth_flow == AUTH_FLOW_PASSWORD_CONFIRM) {
        if (!strings_equal(auth_input, auth_pending_password)) {
            put_string("Passwords did not match. Password unchanged.\n");
            auth_flow = AUTH_FLOW_NONE;
            auth_clear_secrets();
            show_prompt();
            return;
        }
        auth_finish_password_change();
    }
}

static void auth_logout(void)
{
    process_uid = ACCOUNT_UID_ROOT;
    process_gid = ACCOUNT_GID_ROOT;
    auth_begin_login();
}

static void auth_begin_lock(void)
{
    int index = account_index_by_uid(session_uid);
    if (login_required || index < 0 || !account_password_is_set((unsigned int)index)) {
        put_string("Set a password for the current account before locking.\n");
        return;
    }
    auth_target_index = (unsigned int)index;
    auth_flow = AUTH_FLOW_LOCK_PASSWORD;
    auth_username_visible = 0;
    auth_clear_secrets();
    clear_screen();
    put_string("TINYOS LOCKED\nAccount: ");
    put_string(user_accounts[auth_target_index].name);
    put_string("\nEnter the account password to unlock (input hidden): ");
}

static void show_memory_info(void)
{
    if (!memory_info_available) {
        put_string("GRUB did not provide memory information.\n");
        return;
    }

    put_string("Lower memory reported by GRUB: ");
    put_unsigned(memory_lower_kib);
    put_string(" KiB\n");
    put_string("Upper memory reported by GRUB: ");
    put_unsigned(memory_upper_kib);
    put_string(" KiB (above 1 MiB)\n");
    put_string("Kernel end: 0x");
    put_hex32(kernel_end_address);
    put_char('\n');
}

static void show_memory_map(void)
{
    if (!memory_map_available) {
        put_string("GRUB did not provide a memory map.\n");
        return;
    }

    put_string("GRUB memory map (base, length, type):\n");
    for (unsigned int i = 0; i < memory_region_count; ++i) {
        const struct memory_region *region = &memory_regions[i];
        put_string("base=0x");
        put_hex64(region->base_high, region->base_low);
        put_string(" length=0x");
        put_hex64(region->length_high, region->length_low);
        put_string(" ");
        put_string(memory_type_name(region->type));
        put_char('\n');
    }

    if (memory_map_truncated) {
        put_string("Map output truncated.\n");
    }
}

static void show_pages(void)
{
    if (!page_allocator_available) {
        put_string("Page allocator is not available.\n");
        return;
    }

    put_string("Page size: ");
    put_unsigned(PAGE_SIZE);
    put_string(" bytes\nAllocated pages: ");
    put_unsigned(active_page_count);
    put_string("\nFree pages: ");
    put_unsigned(free_pages());
    put_string("\n");
}

static void show_paging(void)
{
    if (paging_enabled) {
        put_string("Paging: enabled\n");
        put_string("Identity-mapped first ");
        put_unsigned(PAGING_MAPPED_LIMIT / 0x100000U);
        put_string(" MiB with 4 KiB pages; dynamic page mappings are available.\n");
    } else {
        put_string("Paging: disabled\n");
    }
}

static void show_heap_info(void)
{
    struct kernel_heap_stats stats;
    if (!heap_get_stats(&stats)) {
        put_string("Kernel heap is unavailable or corrupted.\n");
        return;
    }

    put_string("Kernel heap: 64 KiB fixed arena\nAllocated payload: ");
    put_unsigned(stats.used);
    put_string(" bytes\nFree payload: ");
    put_unsigned(stats.free);
    put_string(" bytes\nLargest free block: ");
    put_unsigned(stats.largest_free);
    put_string(" bytes\nActive allocations: ");
    put_unsigned(stats.allocations);
    if (stats.debug_enabled) {
        put_string("\nHeap debug checks: enabled");
    } else {
        put_string("\nHeap debug checks: disabled (use debug build)");
    }
    put_char('\n');
}

static void show_heap_check(void)
{
    struct kernel_heap_stats stats;
    if (!heap_get_stats(&stats)) {
        put_string("Heap check failed: heap metadata is damaged or inconsistent.\n");
        return;
    }

    put_string("Heap check passed: ");
    put_unsigned(stats.allocations);
    put_string(" active allocation(s).\nDebug checks: ");
    put_string(stats.debug_enabled ? "enabled" : "disabled");
    put_string("\nInvalid frees rejected: ");
    put_unsigned(stats.invalid_frees);
    put_string("\nDouble frees rejected: ");
    put_unsigned(stats.double_frees);
    put_char('\n');
}

static void run_heap_demo(void)
{
    unsigned char *first = (unsigned char *)kmalloc(1U);
    unsigned char *middle = (unsigned char *)kmalloc(17U);
    unsigned char *last = (unsigned char *)kmalloc(40U);
    if (first == 0 || middle == 0 || last == 0) {
        if (first != 0) (void)kfree(first);
        if (middle != 0) (void)kfree(middle);
        if (last != 0) (void)kfree(last);
        put_string("Heap demo could not allocate memory.\n");
        return;
    }

    first[0] = 0xA5U;
    for (unsigned int i = 0U; i < 17U; ++i) {
        middle[i] = (unsigned char)(i ^ 0x5AU);
    }
    for (unsigned int i = 0U; i < 40U; ++i) {
        last[i] = (unsigned char)(i + 1U);
    }

    int aligned = (((unsigned int)first & 15U) == 0U) &&
                  (((unsigned int)middle & 15U) == 0U) &&
                  (((unsigned int)last & 15U) == 0U);
    int data_ok = first[0] == 0xA5U;
    for (unsigned int i = 0U; i < 17U; ++i) {
        data_ok = data_ok && middle[i] == (unsigned char)(i ^ 0x5AU);
    }
    for (unsigned int i = 0U; i < 40U; ++i) {
        data_ok = data_ok && last[i] == (unsigned char)(i + 1U);
    }

    int frees_ok = kfree(middle) && kfree(first) && kfree(last);
    unsigned char *coalesced = (unsigned char *)kmalloc(1024U);
    int coalesce_ok = coalesced != 0 && kfree(coalesced);
    int invalid_free_ok = 0;
    int double_free_ok = 0;
    if (coalesce_ok) {
        int stack_value = 0;
        invalid_free_ok = !kfree(&stack_value);
        double_free_ok = !kfree(coalesced);
    }
    if (aligned && data_ok && frees_ok && coalesce_ok &&
        invalid_free_ok && double_free_ok) {
        put_string("Heap demo passed: alignment, data, coalescing, and bad-free rejection work.\n");
    } else {
        put_string("Heap demo failed: ");
        if (!aligned) put_string("alignment ");
        if (!data_ok) put_string("data ");
        if (!frees_ok) put_string("free ");
        if (!coalesce_ok) put_string("coalescing/allocation ");
        if (!invalid_free_ok) put_string("invalid-free rejection ");
        if (!double_free_ok) put_string("double-free rejection ");
        put_char('\n');
    }
}

static void show_disk_info(void)
{
    int result = block_initialize();
    if (result != 0) {
        put_string("Disk unavailable: ");
        put_string(block_error_string(result));
        put_char('\n');
        return;
    }

    unsigned int sectors = block_sector_count();
    put_string("Primary IDE disk: ready\nSectors: ");
    put_unsigned(sectors);
    put_string("\nCapacity: ");
    put_unsigned(sectors / 2048U);
    put_string(" MiB\nTest sector: ");
    put_unsigned(DISK_TEST_SECTOR);
    put_char('\n');
}

static void report_file_store_unavailable(void);

static void show_filesystem_info(void)
{
    if (!file_store_ready) {
        report_file_store_unavailable();
        return;
    }

    put_string("TinyOS filesystem: ready\nFormat version: ");
    put_unsigned(FILESYSTEM_VERSION);
    put_string(" (versions 1-5 migrate forward; file data is preserved)\nSector size: ");
    put_unsigned(DISK_SECTOR_SIZE);
    put_string(" bytes\nSuperblock: LBA ");
    put_unsigned(FILESYSTEM_SUPER_LBA);
    put_string("\nDirectory: LBA ");
    put_unsigned(FILESYSTEM_DIRECTORY_LBA);
    put_string(" (16 entries, 32 bytes each)\nAllocation table: LBA ");
    put_unsigned(FILESYSTEM_FAT_LBA);
    put_string("-");
    put_unsigned(FILESYSTEM_FAT_LBA + FILESYSTEM_FAT_SECTORS - 1U);
    put_string(" (4096 little-endian 16-bit entries)\nData clusters: ");
    put_unsigned(FILESYSTEM_CLUSTER_COUNT);
    put_string(" clusters, 512 bytes each; LBAs ");
    put_unsigned(FILESYSTEM_DATA_START_LBA);
    put_string("-");
    put_unsigned(FILESYSTEM_DATA_END_LBA);
    put_string("\nReserved disk-test sector: LBA ");
    put_unsigned(DISK_TEST_SECTOR);
    put_char('\n');
}

static void run_disk_test(void)
{
    unsigned char write_buffer[DISK_SECTOR_SIZE];
    unsigned char read_buffer[DISK_SECTOR_SIZE];
    unsigned int sectors = block_sector_count();

    if (sectors <= DISK_TEST_SECTOR) {
        put_string("Disk test unavailable: disk is missing or too small.\n");
        return;
    }

    for (unsigned int i = 0; i < DISK_SECTOR_SIZE; ++i) {
        write_buffer[i] = (unsigned char)(0xA5U ^ (i * 37U));
        read_buffer[i] = 0U;
    }

    int result = block_write_sectors(DISK_TEST_SECTOR, 1U, write_buffer);
    if (result < 0) {
        put_string("Disk write failed: ");
        put_string(block_error_string(result));
        put_char('\n');
        return;
    }

    result = block_read_sectors(DISK_TEST_SECTOR, 1U, read_buffer);
    if (result < 0) {
        put_string("Disk read failed: ");
        put_string(block_error_string(result));
        put_char('\n');
        return;
    }

    for (unsigned int i = 0; i < DISK_SECTOR_SIZE; ++i) {
        if (read_buffer[i] != write_buffer[i]) {
            put_string("Disk test failed: data did not match.\n");
            return;
        }
    }

    put_string("Disk test passed: wrote and verified sector ");
    put_unsigned(DISK_TEST_SECTOR);
    put_string(".\n");
}

static void report_file_store_unavailable(void)
{
    put_string("File store unavailable: ");
    put_string(file_store_error_message(file_store_error));
    put_char('\n');
}

static unsigned int entries_in_directory(unsigned char parent)
{
    unsigned int count = 0;
    for (unsigned int i = 0; i < MAX_FILES; ++i) {
        if (files[i].used && files[i].parent == parent) {
            ++count;
        }
    }
    return count;
}

static void show_current_path(void)
{
    unsigned char path[MAX_FILES];
    unsigned int count = 0;
    unsigned char dir = current_directory;
    while (dir != FILE_PARENT_ROOT && count < MAX_FILES) {
        path[count++] = dir;
        dir = files[dir].parent;
    }
    put_char('/');
    while (count > 0U) {
        unsigned char slot = path[--count];
        put_string(files[slot].name);
        put_char('/');
    }
    put_char('\n');
}

static void run_ring3_demo(void)
{
    if (paging_enabled == 0) {
        put_string("Paging must be enabled before ring3demo.\n");
        return;
    }
    if (!prepare_user_demo_memory()) {
        put_string("Could not allocate/map the temporary user pages.\n");
        return;
    }
    ring3_demo_trap_seen = 0;
    ring3_demo_active = 1;
    enter_user_mode(USER_CODE_ADDRESS +
                        ((unsigned int)ring3_demo_user -
                         (unsigned int)user_blob_start),
                    USER_STACK_ADDRESS + PAGE_SIZE - 16U);
    ring3_demo_active = 0;
    cleanup_user_demo_memory();
    __asm__ volatile ("sti");
    put_string(ring3_demo_trap_seen != 0
        ? "Ring 3 entry and TSS kernel-stack return passed.\n"
        : "Ring 3 demo returned without the expected breakpoint.\n");
}

static void run_address_space_demo(void)
{
    if (!prepare_user_address_space()) {
        put_string("Could not create the separate user address space.\n");
        return;
    }
    if (!user_address_space_permissions_valid()) {
        cleanup_user_address_space();
        put_string("Address-space permission or initial-stack check failed.\n");
        return;
    }

    put_string("User address space: separate page directory loaded for the demo.\n");
    put_string("User code: user/read-only; user stack: user/read-write.\n");
    put_string("Kernel VGA mapping: supervisor-only; kernel address space has no user mappings.\n");
    put_string("Initial stack: argc=0, argv=NULL, envp=NULL.\n");

    ring3_demo_trap_seen = 0;
    ring3_demo_active = 1;
    load_page_directory(user_address_space_directory);
    enter_user_mode(USER_CODE_ADDRESS +
                        ((unsigned int)ring3_demo_user -
                         (unsigned int)user_blob_start),
                    USER_STACK_ADDRESS + PAGE_SIZE - 3U * sizeof(unsigned int));
    load_page_directory(page_directory);
    ring3_demo_active = 0;
    cleanup_user_address_space();
    __asm__ volatile ("sti");
    put_string(ring3_demo_trap_seen != 0
        ? "Address-space demo passed: ring 3 returned safely to the kernel.\n"
        : "Address-space demo failed: user code did not return as expected.\n");
}

/* Load a small ELF from the persistent file store into the user window. */
static int prepare_user_elf_address_space(
    const unsigned char *image,
    const struct elf32_image_info *info)
{
    if (!paging_enabled || !page_allocator_available || image == 0 ||
        info == 0 || info->load_segment_count != 1U ||
        (page_directory[USER_ADDRESS_SPACE_DIRECTORY] & 0x01U) != 0U) {
        return 0;
    }

    const struct elf32_load_segment *segment = &info->segments[0];
    if (segment->virtual_address < USER_CODE_ADDRESS ||
        segment->virtual_address >= USER_STACK_ADDRESS ||
        segment->memory_size > USER_STACK_ADDRESS - segment->virtual_address ||
        segment->file_size > PAGE_SIZE ||
        (segment->flags & 0x01U) == 0U ||
        (segment->flags & 0x02U) != 0U ||
        info->entry < segment->virtual_address ||
        info->entry >= segment->virtual_address + segment->file_size) {
        return 0;
    }

    address_space_code_physical = allocate_page();
    if (address_space_code_physical == 0U) {
        return 0;
    }
    address_space_stack_physical = allocate_page();
    if (address_space_stack_physical == 0U) {
        (void)release_page(address_space_code_physical);
        address_space_code_physical = 0U;
        return 0;
    }

    for (unsigned int i = 0U; i < 1024U; ++i) {
        user_address_space_directory[i] = 0U;
        user_address_space_table[i] = 0U;
    }
    for (unsigned int i = 0U; i < PAGE_TABLES_FOR_LIMIT; ++i) {
        user_address_space_directory[i] = page_directory[i] & ~0x04U;
    }
    copy_kernel_device_mappings();

    clear_physical_page(address_space_code_physical);
    clear_physical_page(address_space_stack_physical);
    unsigned char *destination = (unsigned char *)address_space_code_physical;
    unsigned int code_offset = segment->virtual_address - USER_CODE_ADDRESS;
    for (unsigned int i = 0U; i < segment->file_size; ++i) {
        destination[code_offset + i] = image[segment->offset + i];
    }

    unsigned int *stack = (unsigned int *)address_space_stack_physical;
    unsigned int initial_words = PAGE_SIZE / sizeof(unsigned int) - 3U;
    stack[initial_words] = 0U;
    stack[initial_words + 1U] = 0U;
    stack[initial_words + 2U] = 0U;

    unsigned int code_index = (USER_CODE_ADDRESS >> 12) & 0x3FFU;
    unsigned int stack_index = (USER_STACK_ADDRESS >> 12) & 0x3FFU;
    user_address_space_table[code_index] = address_space_code_physical | 0x05U;
    user_address_space_table[stack_index] = address_space_stack_physical | 0x07U;
    user_address_space_directory[USER_ADDRESS_SPACE_DIRECTORY] =
        (unsigned int)&user_address_space_table[0] | 0x07U;
    return 1;
}

static int app_hex_digit(char character)
{
    if (character >= '0' && character <= '9') {
        return character - '0';
    }
    if (character >= 'a' && character <= 'f') {
        return character - 'a' + 10;
    }
    if (character >= 'A' && character <= 'F') {
        return character - 'A' + 10;
    }
    return -1;
}

static void run_stored_application(const char *app_name)
{
    char file_name[FILENAME_MAX_LEN + 1U];
    if (!file_store_ready) {
        report_file_store_unavailable();
        return;
    }
    unsigned int name_length = string_length(app_name);
    if (name_length == 0U || name_length > FILENAME_MAX_LEN - 4U ||
        !file_name_valid(app_name)) {
        put_string("Invalid app name. Use run <name> (max 11 characters).\n");
        return;
    }
    for (unsigned int i = 0U; i < name_length; ++i) {
        file_name[i] = app_name[i];
    }
    file_name[name_length] = '.';
    file_name[name_length + 1U] = 'e';
    file_name[name_length + 2U] = 'l';
    file_name[name_length + 3U] = 'f';
    file_name[name_length + 4U] = '\0';

    int slot = entry_find(file_name, current_directory);
    if (!file_parent_allows(current_directory, session_uid, session_gid,
                            FILE_ACCESS_EXECUTE)) {
        put_string("Permission denied: cannot search this directory.\n");
        return;
    }
    if (slot < 0) {
        put_string("App file not found: ");
        put_string(file_name);
        put_string(". Use install hello to add the sample app.\n");
        return;
    }
    if (files[slot].is_directory) {
        put_string("App path is a directory: ");
        put_string(file_name);
        put_char('\n');
        return;
    }
    if (!file_access_allowed(&files[slot], session_uid, session_gid,
                             FILE_ACCESS_READ | FILE_ACCESS_EXECUTE)) {
        put_string("Permission denied: app is not readable and executable.\n");
        return;
    }

    unsigned int encoded_size;
    if (!filesystem_bounded_content_length(files[slot].content,
                                           &encoded_size)) {
        put_string("Stored app has unterminated or oversized content.\n");
        return;
    }
    if (encoded_size == 0U || (encoded_size & 1U) != 0U ||
        encoded_size / 2U > sizeof(app_image_buffer)) {
        put_string("Stored app is empty or has an invalid hex encoding.\n");
        return;
    }
    unsigned int image_size = encoded_size / 2U;
    for (unsigned int i = 0U; i < image_size; ++i) {
        int high = app_hex_digit(files[slot].content[i * 2U]);
        int low = app_hex_digit(files[slot].content[i * 2U + 1U]);
        if (high < 0 || low < 0) {
            put_string("Stored app contains a non-hexadecimal byte.\n");
            return;
        }
        app_image_buffer[i] = (unsigned char)((high << 4) | low);
    }

    struct elf32_image_info info;
    if (elf32_validate(app_image_buffer, image_size, &info) != ELF32_VALID) {
        put_string("Stored app failed ELF32 validation.\n");
        return;
    }
    if (!prepare_user_elf_address_space(app_image_buffer, &info)) {
        put_string("Could not load app into a user address space.\n");
        return;
    }

    embedded_app_exit_seen = 0;
    embedded_app_exit_status = 0xFFFFFFFFU;
    for (unsigned int i = 0U; i < MAX_APP_FILE_HANDLES; ++i) {
        app_file_handles[i].open = 0;
        app_file_handles[i].slot = 0U;
        app_file_handles[i].offset = 0U;
        app_file_handles[i].flags = 0U;
    }
    unsigned short previous_process_uid = process_uid;
    unsigned short previous_process_gid = process_gid;
    process_uid = session_uid;
    process_gid = session_gid;
    if (current_task_id < MAX_TASKS) {
        tasks[current_task_id].uid = process_uid;
        tasks[current_task_id].gid = process_gid;
    }
    embedded_app_active = 1;
    active_user_address_space = user_address_space_directory;
    load_page_directory(user_address_space_directory);
    enter_user_mode(info.entry, USER_STACK_ADDRESS + PAGE_SIZE -
                    3U * sizeof(unsigned int));
    load_page_directory(page_directory);
    active_user_address_space = 0;
    embedded_app_active = 0;
    process_uid = previous_process_uid;
    process_gid = previous_process_gid;
    if (current_task_id < MAX_TASKS) {
        tasks[current_task_id].uid = process_uid;
        tasks[current_task_id].gid = process_gid;
    }
    for (unsigned int i = 0U; i < MAX_APP_FILE_HANDLES; ++i) {
        app_file_handles[i].open = 0;
    }
    cleanup_user_address_space();
    __asm__ volatile ("sti");

    if (embedded_app_exit_seen != 0) {
        put_string("Application '");
        put_string(app_name);
        put_string("' exited with status ");
        put_unsigned(embedded_app_exit_status);
        put_string(".\n");
    } else {
        put_string("Application '");
        put_string(app_name);
        put_string("' returned without an exit status.\n");
    }
}

static void install_sample_application(const char *app_name)
{
    if (!file_store_ready) {
        report_file_store_unavailable();
        return;
    }
    const unsigned char *image;
    unsigned int image_size;
    if (strings_equal(app_name, "hello")) {
        image = boot_app_image;
        image_size = boot_app_image_size;
    } else if (strings_equal(app_name, "filedemo")) {
        image = boot_filedemo_image;
        image_size = boot_filedemo_image_size;
    } else {
        put_string("Usage: install hello|filedemo\n");
        return;
    }
    if (image_size == 0U) {
        put_string("Sample ELF is unavailable from the boot ISO. Rebuild and boot the latest ISO.\n");
        return;
    }

    struct elf32_image_info info;
    if (elf32_validate(image, image_size, &info) !=
        ELF32_VALID) {
        put_string("Sample app from the boot ISO failed ELF32 validation.\n");
        return;
    }
    if (image_size > FILE_CONTENT_MAX / 2U) {
        put_string("Sample app is too large for the TinyOS file store.\n");
        return;
    }

    static const char hex_digits[] = "0123456789ABCDEF";
    for (unsigned int i = 0U; i < image_size; ++i) {
        unsigned char byte = image[i];
        filesystem_write_buffer[i * 2U] = hex_digits[byte >> 4];
        filesystem_write_buffer[i * 2U + 1U] = hex_digits[byte & 0x0FU];
    }
    filesystem_write_buffer[image_size * 2U] = '\0';

    char file_name[FILENAME_MAX_LEN + 1U];
    unsigned int name_length = string_length(app_name);
    if (name_length == 0U || name_length + 4U > FILENAME_MAX_LEN) {
        put_string("Invalid app name.\n");
        return;
    }
    for (unsigned int i = 0U; i < name_length; ++i) {
        file_name[i] = app_name[i];
    }
    file_name[name_length] = '.';
    file_name[name_length + 1U] = 'e';
    file_name[name_length + 2U] = 'l';
    file_name[name_length + 3U] = 'f';
    file_name[name_length + 4U] = '\0';
    int slot = entry_find(file_name, current_directory);
    if (!file_parent_allows(current_directory, session_uid, session_gid,
                            FILE_ACCESS_EXECUTE) ||
        (slot < 0 && !file_parent_allows(current_directory, session_uid,
                                         session_gid,
                                         FILE_ACCESS_WRITE |
                                         FILE_ACCESS_EXECUTE)) ||
        (slot >= 0 && !file_access_allowed(&files[slot], session_uid,
                                           session_gid, FILE_ACCESS_WRITE))) {
        put_string("Permission denied: cannot install into this directory/file.\n");
        return;
    }
    if (slot >= 0 && files[slot].is_directory) {
        put_string("Cannot install app: destination is a directory.\n");
        return;
    }
    if (slot < 0) {
        slot = file_free_slot();
    }
    if (slot < 0) {
        put_string("Entry store is full (max 16 total entries).\n");
        return;
    }

    file_entry_copy(&file_entry_backup, &files[slot]);
    copy_string(files[slot].name, FILENAME_MAX_LEN, file_name);
    copy_string(files[slot].content, FILE_CONTENT_MAX, filesystem_write_buffer);
    files[slot].used = 1;
    files[slot].is_directory = 0;
    files[slot].parent = current_directory;
    files[slot].first_cluster = FILESYSTEM_CLUSTER_FREE;
    files[slot].cluster_count = 0U;
    if (!file_entry_backup.used) {
        file_set_default_permissions(&files[slot], 0);
    }
    files[slot].mode |= 0111U;
    int result = filesystem_save_change((unsigned int)slot, &file_entry_backup);
    if (result < 0) {
        put_string("App install failed: ");
        put_string(file_store_error_message(result));
        put_char('\n');
        return;
    }
    put_string("Installed ");
    put_string(file_name);
    put_string(" in the persistent file store (hex-encoded ");
    put_unsigned(image_size);
    put_string("-byte ELF).\n");
}

static void run_syscall_demo(void)
{
    if (paging_enabled == 0) {
        put_string("Paging must be enabled before syscalldemo.\n");
        return;
    }
    if (!prepare_user_demo_memory()) {
        put_string("Could not allocate/map the temporary user pages.\n");
        return;
    }

    syscall_demo_write_seen = 0;
    syscall_demo_yield_seen = 0;
    syscall_demo_exit_seen = 0;
    syscall_demo_bad_pointer_seen = 0;
    syscall_demo_large_buffer_seen = 0;
    syscall_demo_cross_page_seen = 0;
    syscall_demo_unknown_number_seen = 0;
    syscall_demo_exit_status = 0xFFFFFFFFU;
    syscall_demo_active = 1;
    enter_user_mode(USER_CODE_ADDRESS +
                        ((unsigned int)ring3_syscall_demo_user -
                         (unsigned int)user_blob_start),
                    USER_STACK_ADDRESS + PAGE_SIZE - 16U);
    syscall_demo_active = 0;
    cleanup_user_demo_memory();
    __asm__ volatile ("sti");

    if (syscall_demo_write_seen != 0 && syscall_demo_yield_seen == 1U &&
        syscall_demo_exit_seen != 0 && syscall_demo_exit_status == 0U &&
        syscall_demo_bad_pointer_seen != 0 &&
        syscall_demo_large_buffer_seen != 0 &&
        syscall_demo_cross_page_seen != 0 &&
        syscall_demo_unknown_number_seen != 0) {
        put_string("System-call checks passed: write/yield/exit work; bad pointer, cross-page buffer, oversized buffer, and unknown number were rejected.\n");
    } else {
        put_string("System-call checks incomplete: write=");
        put_unsigned((unsigned int)syscall_demo_write_seen);
        put_string(" yield=");
        put_unsigned((unsigned int)syscall_demo_yield_seen);
        put_string(" exit=");
        put_unsigned((unsigned int)syscall_demo_exit_seen);
        put_string(" status=");
        put_unsigned((unsigned int)syscall_demo_exit_status);
        put_string(" badptr=");
        put_unsigned((unsigned int)syscall_demo_bad_pointer_seen);
        put_string(" large=");
        put_unsigned((unsigned int)syscall_demo_large_buffer_seen);
        put_string(" crosspage=");
        put_unsigned((unsigned int)syscall_demo_cross_page_seen);
        put_string(" badnum=");
        put_unsigned((unsigned int)syscall_demo_unknown_number_seen);
        put_char('\n');
    }
}

static void run_user_protection_demo(void)
{
    if (paging_enabled == 0) {
        put_string("Paging must be enabled before usermemdemo.\n");
        return;
    }
    if (!prepare_user_demo_memory()) {
        put_string("Could not allocate/map the temporary user pages.\n");
        return;
    }

    unsigned int code_flags = vm_page_flags(USER_CODE_ADDRESS);
    unsigned int stack_flags = vm_page_flags(USER_STACK_ADDRESS);
    unsigned int kernel_flags = kernel_page_flags(0x000B8000U);
    put_string("User code page: ");
    put_string((code_flags & 0x05U) == 0x05U &&
                       (code_flags & 0x02U) == 0U
                   ? "user/read-only\n" : "permission check failed\n");
    put_string("User stack page: ");
    put_string((stack_flags & 0x07U) == 0x07U
                   ? "user/read-write\n" : "permission check failed\n");
    put_string("Kernel VGA page: ");
    put_string((kernel_flags & 0x05U) == 0x01U
                   ? "supervisor-only\n" : "permission check failed\n");

    user_protection_fault_seen = 0;
    user_demo_active = 1;
    enter_user_mode(USER_CODE_ADDRESS +
                        ((unsigned int)ring3_protection_demo_user -
                         (unsigned int)user_blob_start),
                    USER_STACK_ADDRESS + PAGE_SIZE - 16U);
    user_demo_active = 0;
    cleanup_user_demo_memory();
    __asm__ volatile ("sti");
    put_string(user_protection_fault_seen != 0
        ? "Protection demo passed: user write to the kernel VGA page was blocked.\n"
        : "Protection demo failed: expected kernel-page write fault was not observed.\n");
}

static void run_elf_validation_demo(void)
{
    if (elf32_validation_demo()) {
        put_string("ELF32 validation passed: valid image accepted; malformed headers and loadable segments rejected.\n");
    } else {
        put_string("ELF32 validation demo failed.\n");
    }
}

static void run_command(void)
{
    if (file_store_ready && filesystem_command_needs_audit() &&
        !filesystem_preflight_audit()) {
        command_length = 0U;
        command[0] = '\0';
        show_prompt();
        return;
    }

    if (command_is("help")) {
        put_string("Commands: help, about, users, whoami, passwd [root|guest], login, logout, lock, shutdown, reboot, powerinfo, audioinfo, sounddemo, smpinfo, stat <entry>, permcheck <entry>, chmod <mode> <entry>, chown <root|guest> <entry>, taskinfo, taskdemo, sleepdemo, preemptdemo, meminfo, mmap, pages, paging, vminfo, vmtest, pfdemo, heapinfo, heapcheck, heapdemo, alloc, free [address], uptime, pci, netinfo, dhcp, arp, dns <name>, ping <IPv4|name>, netdemo, mouseinfo, fbinfo, gfxdemo, uidemo, desktop, diskinfo, fsinfo, disktest, df, fscheck <file>, fsck, fsbounds, clear, echo <text>, ring3demo, syscalldemo, usermemdemo, elfdemo, addrspacedemo, install hello|filedemo, run <app>\n");
        put_string("Apps: install hello or install filedemo saves a sample ELF; run <name> loads <name>.elf from the current directory.\n");
        put_string("App file syscalls: open(name, flags), read(handle, buffer, count), write(handle, buffer, count), close(handle). Flags: read=1, write=2, create=4, truncate=8. Each I/O call is limited to 128 bytes.\n");
        put_string("Files: ls, mkdir <name>, cd <name|..|/>, pwd, rmdir <name>, rename <old> <new>\n");
        put_string("       touch <name>, write <name> <text>, cat <name>, rm <name>, cp <source> <destination>, df\n");
        put_string("       chmod <mode> <entry> changes permissions (root only); mode is octal, e.g. 0640.\n");
        put_string("       chown <root|guest> <entry> changes owner and primary group (root only).\n");
        put_string("       permcheck <entry> shows which owner/group/other permissions the guest account would receive.\n");
        put_string("       File access uses owner/group/other rwx permissions; new files use 0644, directories 0755.\n");
        put_string("Accounts: passwd [root|guest] sets a password; login authenticates after logout or reboot.\n");
        put_string("       lock clears the display until the current account password is entered.\n");
        put_string("       fscheck <file> validates disk metadata, cluster links, and file data.\n");
        put_string("       fsck checks the full filesystem; fsck repair previews orphan cleanup; fsbounds checks full-disk and invalid-bound handling without disk writes.\n");
        put_string("Files persist on disk; 16 entries, 15-char names, up to 32768 chars per file.\n");
        put_string("Disk space is shared dynamically; remove or shrink files to free clusters.\n");
        put_string("Type a command and press Enter.\n");
    } else if (command_is("ring3demo")) {
        run_ring3_demo();
    } else if (command_is("syscalldemo")) {
        run_syscall_demo();
    } else if (command_is("usermemdemo")) {
        run_user_protection_demo();
    } else if (command_is("elfdemo")) {
        run_elf_validation_demo();
    } else if (command_is("addrspacedemo")) {
        run_address_space_demo();
    } else if (command_is("install hello")) {
        install_sample_application("hello");
    } else if (command_is("install filedemo")) {
        install_sample_application("filedemo");
    } else if (command_starts_with("install ")) {
        put_string("Usage: install hello|filedemo\n");
    } else if (command_is("run")) {
        put_string("Usage: run <app>\n");
    } else if (command_starts_with("run ")) {
        const char *app_name = command_args_after("run ");
        if (app_name != 0) {
            run_stored_application(app_name);
        } else {
            put_string("Usage: run <app>\n");
        }
    } else if (command_is("taskinfo")) {
        show_task_info();
    } else if (command_is("taskdemo")) {
        run_task_demo();
    } else if (command_is("sleepdemo")) {
        run_sleep_demo();
    } else if (command_is("preemptdemo")) {
        run_preempt_demo();
    } else if (command_is("uptime")) {
        put_string("Uptime: ");
        put_unsigned(timer_uptime_seconds());
        put_string(" seconds\n");
    } else if (command_is("about")) {
        put_string("TinyOS is a small educational operating system.\n");
    } else if (command_is("powerinfo")) {
        show_power_status();
    } else if (command_is("shutdown")) {
        request_shutdown();
    } else if (command_is("reboot")) {
        request_reboot();
    } else if (command_is("audioinfo")) {
        show_audio_info();
    } else if (command_is("sounddemo")) {
        run_audio_demo();
    } else if (command_is("smpinfo")) {
        show_smp_info();
    } else if (command_is("passwd")) {
        auth_begin_password_change(0);
    } else if (command_starts_with("passwd ")) {
        auth_begin_password_change(command_args_after("passwd "));
    } else if (command_is("login")) {
        if (login_required) auth_begin_login();
        else put_string("Already logged in; use logout first.\n");
    } else if (command_is("logout")) {
        if (login_required) {
            put_string("No account is logged in.\n");
        } else if (!account_password_is_set((unsigned int)account_index_by_uid(
                       ACCOUNT_UID_ROOT))) {
            put_string("Set the root password before logging out.\n");
        } else {
            auth_logout();
        }
    } else if (command_is("lock")) {
        auth_begin_lock();
    } else if (command_is("users")) {
        put_string("Accounts:\n");
        for (unsigned int i = 0U; i < ACCOUNT_COUNT; ++i) {
            put_string(user_accounts[i].name);
            put_string(" uid=");
            put_unsigned(user_accounts[i].uid);
            put_string(" gid=");
            put_unsigned(user_accounts[i].gid);
            put_string(user_accounts[i].administrator ? " administrator" : " standard");
            put_string(account_password_is_set(i) ? " password=set\n" :
                                                    " password=unset\n");
        }
    } else if (command_is("whoami")) {
        const struct user_account *account = account_by_uid(session_uid);
        if (account == 0) {
            put_string("Current session has an unknown account.\n");
        } else {
            put_string(account->name);
            put_string(" uid=");
            put_unsigned(session_uid);
            put_string(" gid=");
            put_unsigned(session_gid);
            put_char('\n');
        }
    } else if (command_starts_with("stat ")) {
        const char *name = command_args_after("stat ");
        if (!file_store_ready) {
            report_file_store_unavailable();
        } else if (name == 0 || !file_name_valid(name)) {
            put_string("Usage: stat <entry-name>\n");
        } else if (!file_parent_allows(current_directory, session_uid,
                                       session_gid, FILE_ACCESS_EXECUTE)) {
            put_string("Permission denied: cannot search this directory.\n");
        } else {
            int idx = entry_find(name, current_directory);
            if (idx < 0) {
                put_string("Entry not found: ");
                put_string(name);
                put_char('\n');
            } else {
                put_string(files[idx].is_directory ? "directory " : "file ");
                put_string(files[idx].name);
                put_string(" owner uid=");
                put_unsigned(files[idx].owner_uid);
                put_string(" gid=");
                put_unsigned(files[idx].owner_gid);
                put_string(" mode=");
                put_file_mode(files[idx].mode);
                put_char('\n');
            }
        }
    } else if (command_starts_with("permcheck ")) {
        const char *name = command_args_after("permcheck ");
        if (!file_store_ready) {
            report_file_store_unavailable();
        } else if (name == 0 || !file_name_valid(name)) {
            put_string("Usage: permcheck <entry-name>\n");
        } else if (!file_parent_allows(current_directory, session_uid,
                                       session_gid, FILE_ACCESS_EXECUTE)) {
            put_string("Permission denied: cannot search this directory.\n");
        } else {
            int idx = entry_find(name, current_directory);
            if (idx < 0) {
                put_string("Entry not found: ");
                put_string(name);
                put_char('\n');
            } else {
                put_string("guest uid=");
                put_unsigned(ACCOUNT_UID_GUEST);
                put_string(" access to ");
                put_string(name);
                put_string(": ");
                put_file_mode(files[idx].mode);
                put_string("; read=");
                put_string(file_access_allowed(&files[idx], ACCOUNT_UID_GUEST,
                                               ACCOUNT_GID_GUEST,
                                               FILE_ACCESS_READ) ? "yes" : "no");
                put_string(" write=");
                put_string(file_access_allowed(&files[idx], ACCOUNT_UID_GUEST,
                                               ACCOUNT_GID_GUEST,
                                               FILE_ACCESS_WRITE) ? "yes" : "no");
                put_string(" execute=");
                put_string(file_access_allowed(&files[idx], ACCOUNT_UID_GUEST,
                                               ACCOUNT_GID_GUEST,
                                               FILE_ACCESS_EXECUTE) ? "yes\n" : "no\n");
            }
        }
    } else if (command_starts_with("chmod ")) {
        const char *args = command_args_after("chmod ");
        char mode_text[5];
        char name[FILENAME_MAX_LEN + 1U];
        unsigned int mode_length = 0U;
        unsigned int name_length = 0U;
        unsigned short mode_value;
        if (session_uid != ACCOUNT_UID_ROOT) {
            put_string("Permission denied: chmod requires root.\n");
        } else if (!file_store_ready) {
            report_file_store_unavailable();
        } else if (args == 0) {
            put_string("Usage: chmod <octal-mode> <entry-name>\n");
        } else {
            while (args[mode_length] != '\0' && args[mode_length] != ' ') {
                ++mode_length;
            }
            const char *name_start = args + mode_length;
            while (*name_start == ' ') ++name_start;
            while (name_start[name_length] != '\0' &&
                   name_start[name_length] != ' ') ++name_length;
            const char *extra = name_start + name_length;
            while (*extra == ' ') ++extra;
            if (mode_length == 0U || mode_length > 4U ||
                name_length == 0U || name_length > FILENAME_MAX_LEN ||
                *extra != '\0') {
                put_string("Usage: chmod <octal-mode> <entry-name>\n");
            } else {
                for (unsigned int i = 0U; i < mode_length; ++i) {
                    mode_text[i] = args[i];
                }
                mode_text[mode_length] = '\0';
                for (unsigned int i = 0U; i < name_length; ++i) {
                    name[i] = name_start[i];
                }
                name[name_length] = '\0';
                if (!file_parse_octal_mode(mode_text, &mode_value) ||
                    !file_name_valid(name)) {
                    put_string("Invalid mode or entry name. Use octal 0000-0777.\n");
                } else {
                    int idx = entry_find(name, current_directory);
                    if (idx < 0) {
                        put_string("Entry not found: ");
                        put_string(name);
                        put_char('\n');
                    } else {
                        file_entry_copy(&file_entry_backup, &files[idx]);
                        files[idx].mode = mode_value;
                        int result = filesystem_save_metadata_change(
                            (unsigned int)idx, &file_entry_backup);
                        if (result < 0) {
                            put_string("chmod failed: ");
                            put_string(file_store_error_message(result));
                            put_char('\n');
                        } else {
                            put_string("Permissions updated: ");
                            put_string(name);
                            put_string(" ");
                            put_file_mode(mode_value);
                            put_char('\n');
                        }
                    }
                }
            }
        }
    } else if (command_starts_with("chown ")) {
        const char *args = command_args_after("chown ");
        char owner_name[6];
        char entry_name[FILENAME_MAX_LEN + 1U];
        unsigned int owner_length = 0U;
        unsigned int entry_length = 0U;
        if (session_uid != ACCOUNT_UID_ROOT) {
            put_string("Permission denied: chown requires root.\n");
        } else if (!file_store_ready) {
            report_file_store_unavailable();
        } else if (args == 0) {
            put_string("Usage: chown <root|guest> <entry-name>\n");
        } else {
            while (args[owner_length] != '\0' && args[owner_length] != ' ') {
                ++owner_length;
            }
            const char *entry_start = args + owner_length;
            while (*entry_start == ' ') ++entry_start;
            while (entry_start[entry_length] != '\0' &&
                   entry_start[entry_length] != ' ') ++entry_length;
            const char *extra = entry_start + entry_length;
            while (*extra == ' ') ++extra;
            if (owner_length == 0U || owner_length >= sizeof(owner_name) ||
                entry_length == 0U || entry_length > FILENAME_MAX_LEN ||
                *extra != '\0') {
                put_string("Usage: chown <root|guest> <entry-name>\n");
            } else {
                for (unsigned int i = 0U; i < owner_length; ++i) {
                    owner_name[i] = args[i];
                }
                owner_name[owner_length] = '\0';
                for (unsigned int i = 0U; i < entry_length; ++i) {
                    entry_name[i] = entry_start[i];
                }
                entry_name[entry_length] = '\0';
                const struct user_account *owner = account_by_name(owner_name);
                if (owner == 0 || !file_name_valid(entry_name)) {
                    put_string("Invalid owner or entry name. Use root or guest.\n");
                } else {
                    int idx = entry_find(entry_name, current_directory);
                    if (idx < 0) {
                        put_string("Entry not found: ");
                        put_string(entry_name);
                        put_char('\n');
                    } else {
                        file_entry_copy(&file_entry_backup, &files[idx]);
                        files[idx].owner_uid = owner->uid;
                        files[idx].owner_gid = owner->gid;
                        int result = filesystem_save_metadata_change(
                            (unsigned int)idx, &file_entry_backup);
                        if (result < 0) {
                            put_string("chown failed: ");
                            put_string(file_store_error_message(result));
                            put_char('\n');
                        } else {
                            put_string("Ownership updated: ");
                            put_string(entry_name);
                            put_string(" uid=");
                            put_unsigned(owner->uid);
                            put_string(" gid=");
                            put_unsigned(owner->gid);
                            put_char('\n');
                        }
                    }
                }
            }
        }
    } else if (command_is("pci")) {
        show_pci_devices();
    } else if (command_is("netinfo")) {
        show_network_info();
    } else if (command_is("netdemo")) {
        show_network_demo();
    } else if (command_is("dhcp")) {
        show_dhcp();
    } else if (command_is("arp")) {
        show_arp_gateway();
    } else if (command_starts_with("dns ")) {
        show_dns_lookup(command + 4U);
    } else if (command_starts_with("ping ")) {
        show_ping(command + 5U);
    } else if (command_is("mouseinfo")) {
        show_mouse_info();
    } else if (command_is("fbinfo")) {
        show_framebuffer_info();
    } else if (command_is("gfxdemo")) {
        run_graphics_demo();
    } else if (command_is("uidemo")) {
        run_color_picker_demo();
    } else if (command_is("desktop")) {
        run_desktop_demo();
    } else if (command_is("meminfo")) {
        show_memory_info();
    } else if (command_is("mmap")) {
        show_memory_map();
    } else if (command_is("pages")) {
        show_pages();
    } else if (command_is("paging")) {
        show_paging();
    } else if (command_is("vminfo")) {
        show_vm_info();
    } else if (command_is("vmtest")) {
        run_vm_test();
    } else if (command_is("pfdemo")) {
        show_page_fault_demo();
    } else if (command_is("heapinfo")) {
        show_heap_info();
    } else if (command_is("heapcheck")) {
        show_heap_check();
    } else if (command_is("heapdemo")) {
        run_heap_demo();
    } else if (command_is("diskinfo")) {
        show_disk_info();
    } else if (command_is("fsinfo")) {
        show_filesystem_info();
    } else if (command_is("disktest")) {
        run_disk_test();
    } else if (command_is("fsbounds")) {
        run_filesystem_bounds_demo();
    } else if (command_is("df")) {
        if (!file_store_ready) {
            report_file_store_unavailable();
        } else {
            show_filesystem_space();
        }
    } else if (command_starts_with("fscheck ")) {
        const char *name = command_args_after("fscheck ");
        if (!file_store_ready) {
            report_file_store_unavailable();
        } else if (name == 0) {
            put_string("Usage: fscheck <file>\n");
        } else if (!file_name_valid(name)) {
            put_string("Invalid name (max 15 chars, no spaces).\n");
        } else if (!file_parent_allows(current_directory, session_uid,
                                       session_gid, FILE_ACCESS_EXECUTE)) {
            put_string("Permission denied: cannot search this directory.\n");
        } else {
            int idx = entry_find(name, current_directory);
            if (idx < 0) {
                put_string("File not found: ");
                put_string(name);
                put_char('\n');
            } else if (!file_access_allowed(&files[idx], session_uid,
                                           session_gid, FILE_ACCESS_READ)) {
                put_string("Permission denied: file is not readable.\n");
            } else {
                inspect_file_chain((unsigned int)idx);
            }
        }
    } else if (command_is("fsck repair confirm") ||
               command_is("fsck confirm")) {
        run_filesystem_repair_preview(1);
    } else if (command_is("fsck repair")) {
        run_filesystem_repair_preview(0);
    } else if (command_is("fsck")) {
        run_filesystem_check();
    } else if (command_starts_with("fsck ")) {
        put_string("Usage: fsck, fsck repair, fsck repair confirm, or fsck confirm\n");
    } else if (command_is("alloc")) {
        unsigned int page = allocate_page();
        if (page == 0U) {
            put_string("No page could be allocated.\n");
        } else {
            put_string("Allocated a 4 KiB page at 0x");
            put_hex32(page);
            put_char('\n');
        }
    } else if (command_is("free")) {
        if (active_page_count == 0U) {
            put_string("No allocated pages to free.\n");
        } else {
            unsigned int address = active_pages[active_page_count - 1U];
            if (release_page(address)) {
                put_string("Freed most recent page at 0x");
                put_hex32(address);
                put_char('\n');
            } else {
                put_string("Could not release the most recent page.\n");
            }
        }
    } else if (command_starts_with("free ")) {
        unsigned int address;
        if (parse_hex_address(command + 5, &address) && release_page(address)) {
            put_string("Freed page at 0x");
            put_hex32(address);
            put_char('\n');
        } else {
            put_string("Address must be an aligned hex page address currently allocated by alloc.\n");
        }
    } else if (command_is("clear")) {
        clear_screen();
        put_string("TinyOS shell. Type help for commands.\n");
    } else if (command_is("pwd")) {
        if (!file_store_ready) {
            report_file_store_unavailable();
        } else if (!file_parent_allows(current_directory, session_uid,
                                       session_gid, FILE_ACCESS_EXECUTE)) {
            put_string("Permission denied: cannot search this path.\n");
        } else {
            show_current_path();
        }
    } else if (command_is("ls")) {
        if (!file_store_ready) {
            report_file_store_unavailable();
        } else if (!file_parent_allows(current_directory, session_uid,
                                       session_gid,
                                       FILE_ACCESS_READ | FILE_ACCESS_EXECUTE)) {
            put_string("Permission denied: cannot list this directory.\n");
        } else {
            unsigned int count = entries_in_directory(current_directory);
            if (count == 0U) {
                put_string("No files or directories.\n");
            }
            for (unsigned int i = 0; i < MAX_FILES; ++i) {
                if (files[i].used && files[i].parent == current_directory) {
                    put_string(files[i].name);
                    if (files[i].is_directory) {
                        put_char('/');
                    }
                    put_string("  ");
                    put_file_mode(files[i].mode);
                    put_string("  uid=");
                    put_unsigned(files[i].owner_uid);
                    put_char('\n');
                }
            }
        }
    } else if (command_is("rename") || command_starts_with("rename ")) {
        if (!file_store_ready) {
            report_file_store_unavailable();
        } else {
            const char *args = command_args_after("rename ");
            char old_name[FILENAME_MAX_LEN + 1U];
            char new_name[FILENAME_MAX_LEN + 1U];
            unsigned int old_length = 0U;
            unsigned int new_length = 0U;

            if (args == 0) {
                put_string("Usage: rename <old-name> <new-name>\n");
            } else {
                while (args[old_length] != '\0' && args[old_length] != ' ') {
                    ++old_length;
                }
                const char *new_start = args + old_length;
                while (*new_start == ' ') {
                    ++new_start;
                }
                while (new_start[new_length] != '\0' &&
                       new_start[new_length] != ' ') {
                    ++new_length;
                }
                const char *extra = new_start + new_length;
                while (*extra == ' ') {
                    ++extra;
                }

                if (old_length == 0U || old_length > FILENAME_MAX_LEN ||
                    new_length == 0U || new_length > FILENAME_MAX_LEN ||
                    *extra != '\0') {
                    put_string("Usage: rename <old-name> <new-name>\n");
                } else {
                    for (unsigned int i = 0; i < old_length; ++i) {
                        old_name[i] = args[i];
                    }
                    old_name[old_length] = '\0';
                    for (unsigned int i = 0; i < new_length; ++i) {
                        new_name[i] = new_start[i];
                    }
                    new_name[new_length] = '\0';

                    if (!file_name_valid(old_name) ||
                        !file_name_valid(new_name)) {
                        put_string("Invalid name (max 15 chars; no spaces or slashes).\n");
                    } else {
                        int idx = entry_find(old_name, current_directory);
                        if (idx < 0) {
                            put_string("Entry not found: ");
                            put_string(old_name);
                            put_char('\n');
                        } else if (strings_equal(old_name, new_name)) {
                            put_string("Name unchanged: ");
                            put_string(old_name);
                            put_char('\n');
                        } else if (entry_find(new_name, current_directory) >= 0) {
                            put_string("Name already exists: ");
                            put_string(new_name);
                            put_char('\n');
                        } else {
                        if (!file_parent_allows(current_directory, session_uid,
                                                session_gid,
                                                FILE_ACCESS_WRITE |
                                                FILE_ACCESS_EXECUTE)) {
                            put_string("Permission denied: cannot rename entries here.\n");
                            goto rename_done;
                        }
                            file_entry_copy(&file_entry_backup, &files[idx]);
                            copy_string(files[idx].name, FILENAME_MAX_LEN,
                                        new_name);
                            int result = filesystem_save_metadata_change(
                                (unsigned int)idx, &file_entry_backup);
                            if (result < 0) {
                                put_string("Rename failed: ");
                                put_string(file_store_error_message(result));
                                put_char('\n');
                            } else {
                                put_string("Renamed ");
                                put_string(old_name);
                                put_string(" to ");
                                put_string(new_name);
                                put_char('\n');
                            }
                        }
                    }
                }
            }
rename_done:;
        }
    } else if (command_is("cp") || command_starts_with("cp ")) {
        if (!file_store_ready) {
            report_file_store_unavailable();
        } else {
            const char *args = command_args_after("cp ");
            char source_name[FILENAME_MAX_LEN + 1U];
            char destination_name[FILENAME_MAX_LEN + 1U];
            unsigned int source_length = 0U;
            unsigned int destination_length = 0U;

            if (args == 0) {
                put_string("Usage: cp <source> <destination>\n");
            } else {
                while (args[source_length] != '\0' && args[source_length] != ' ') {
                    ++source_length;
                }
                const char *destination_start = args + source_length;
                while (*destination_start == ' ') {
                    ++destination_start;
                }
                while (destination_start[destination_length] != '\0' &&
                       destination_start[destination_length] != ' ') {
                    ++destination_length;
                }
                const char *extra = destination_start + destination_length;
                while (*extra == ' ') {
                    ++extra;
                }

                if (source_length == 0U || source_length > FILENAME_MAX_LEN ||
                    destination_length == 0U ||
                    destination_length > FILENAME_MAX_LEN || *extra != '\0') {
                    put_string("Usage: cp <source> <destination>\n");
                } else {
                    for (unsigned int i = 0; i < source_length; ++i) {
                        source_name[i] = args[i];
                    }
                    source_name[source_length] = '\0';
                    for (unsigned int i = 0; i < destination_length; ++i) {
                        destination_name[i] = destination_start[i];
                    }
                    destination_name[destination_length] = '\0';

                    if (!file_name_valid(source_name) ||
                        !file_name_valid(destination_name)) {
                        put_string("Invalid name (max 15 chars; no spaces or slashes).\n");
                    } else {
                        int source_idx = entry_find(source_name, current_directory);
                        if (source_idx < 0) {
                            put_string("Source file not found: ");
                            put_string(source_name);
                            put_char('\n');
                        } else if (files[source_idx].is_directory) {
                            put_string("Cannot copy a directory: ");
                            put_string(source_name);
                            put_char('\n');
                        } else if (!file_access_allowed(&files[source_idx],
                                                       session_uid, session_gid,
                                                       FILE_ACCESS_READ)) {
                            put_string("Permission denied: source is not readable.\n");
                        } else if (!file_parent_allows(current_directory,
                                                       session_uid, session_gid,
                                                       FILE_ACCESS_WRITE |
                                                       FILE_ACCESS_EXECUTE)) {
                            put_string("Permission denied: cannot create entries here.\n");
                        } else if (entry_find(destination_name,
                                              current_directory) >= 0) {
                            put_string("Name already exists: ");
                            put_string(destination_name);
                            put_char('\n');
                        } else {
                            int slot = file_free_slot();
                            if (slot < 0) {
                                put_string("Entry store is full (max 16 total entries).\n");
                            } else {
                                file_entry_copy(&file_entry_backup, &files[slot]);
                                copy_string(files[slot].name, FILENAME_MAX_LEN,
                                            destination_name);
                                copy_string(files[slot].content,
                                            FILE_CONTENT_MAX,
                                            files[source_idx].content);
                                files[slot].used = 1;
                                files[slot].is_directory = 0;
                                files[slot].parent = current_directory;
                                files[slot].first_cluster =
                                    FILESYSTEM_CLUSTER_FREE;
                                files[slot].cluster_count = 0U;
                                file_set_default_permissions(&files[slot], 0);
                                int result = filesystem_save_change(
                                    (unsigned int)slot, &file_entry_backup);
                                if (result < 0) {
                                    put_string("Copy failed: ");
                                    put_string(file_store_error_message(result));
                                    put_char('\n');
                                } else {
                                    put_string("Copied ");
                                    put_string(source_name);
                                    put_string(" to ");
                                    put_string(destination_name);
                                    put_string(" (");
                                    put_unsigned(string_length(
                                        files[slot].content));
                                    put_string(" bytes).\n");
                                }
                            }
                        }
                    }
                }
            }
        }
    } else if (command_starts_with("mkdir ")) {
        if (!file_store_ready) {
            report_file_store_unavailable();
        } else {
            const char *name = command_args_after("mkdir ");
            if (name == 0) {
                put_string("Usage: mkdir <name>\n");
            } else if (!file_name_valid(name)) {
                put_string("Invalid name (max 15 chars; no spaces or slashes).\n");
            } else if (!file_parent_allows(current_directory, session_uid,
                                           session_gid,
                                           FILE_ACCESS_WRITE |
                                           FILE_ACCESS_EXECUTE)) {
                put_string("Permission denied: cannot create entries here.\n");
            } else if (entry_find(name, current_directory) >= 0) {
                put_string("Name already exists: ");
                put_string(name);
                put_char('\n');
            } else {
                int slot = file_free_slot();
                if (slot < 0) {
                    put_string("Entry store is full (max 16 total entries).\n");
                } else {
                    file_entry_copy(&file_entry_backup, &files[slot]);
                    copy_string(files[slot].name, FILENAME_MAX_LEN, name);
                    files[slot].content[0] = '\0';
                    files[slot].used = 1;
                    files[slot].is_directory = 1;
                    files[slot].parent = current_directory;
                    files[slot].first_cluster = FILESYSTEM_CLUSTER_FREE;
                    files[slot].cluster_count = 0U;
                    file_set_default_permissions(&files[slot], 1);
                    int result = filesystem_save_change((unsigned int)slot,
                                                        &file_entry_backup);
                    if (result < 0) {
                        put_string("Create directory failed: ");
                        put_string(file_store_error_message(result));
                        put_char('\n');
                    } else {
                        put_string("Created directory: ");
                        put_string(files[slot].name);
                        put_char('\n');
                    }
                }
            }
        }
    } else if (command_is("cd /")) {
        if (!file_store_ready) {
            report_file_store_unavailable();
        } else {
            current_directory = FILE_PARENT_ROOT;
        }
    } else if (command_is("cd ..")) {
        if (!file_store_ready) {
            report_file_store_unavailable();
        } else if (current_directory == FILE_PARENT_ROOT) {
            put_string("Already at root.\n");
        } else if (!file_parent_allows(current_directory, session_uid,
                                       session_gid, FILE_ACCESS_EXECUTE)) {
            put_string("Permission denied: cannot search this path.\n");
        } else {
            current_directory = files[current_directory].parent;
        }
    } else if (command_starts_with("cd ")) {
        if (!file_store_ready) {
            report_file_store_unavailable();
        } else {
            const char *name = command_args_after("cd ");
            if (name == 0) {
                put_string("Usage: cd <directory|..|/>\n");
            } else if (!file_parent_allows(current_directory, session_uid,
                                           session_gid,
                                           FILE_ACCESS_EXECUTE)) {
                put_string("Permission denied: cannot search this directory.\n");
            } else if (!file_name_valid(name)) {
                put_string("Invalid directory name.\n");
            } else {
                int idx = entry_find(name, current_directory);
                if (idx < 0) {
                    put_string("Directory not found: ");
                    put_string(name);
                    put_char('\n');
                } else if (!files[idx].is_directory) {
                    put_string("Not a directory: ");
                    put_string(name);
                    put_char('\n');
                } else if (!file_access_allowed(&files[idx], session_uid,
                                               session_gid,
                                               FILE_ACCESS_EXECUTE)) {
                    put_string("Permission denied: cannot enter directory.\n");
                } else {
                    current_directory = (unsigned char)idx;
                }
            }
        }
    } else if (command_starts_with("rmdir ")) {
        if (!file_store_ready) {
            report_file_store_unavailable();
        } else {
            const char *name = command_args_after("rmdir ");
            if (name == 0) {
                put_string("Usage: rmdir <name>\n");
            } else if (!file_name_valid(name)) {
                put_string("Invalid name (max 15 chars; no spaces or slashes).\n");
            } else {
                int idx = entry_find(name, current_directory);
                if (idx < 0) {
                    put_string("Directory not found: ");
                    put_string(name);
                    put_char('\n');
                } else if (!files[idx].is_directory) {
                    put_string("Not a directory: ");
                    put_string(name);
                    put_char('\n');
                } else if (entries_in_directory((unsigned char)idx) != 0U) {
                    put_string("Directory is not empty: ");
                    put_string(name);
                    put_char('\n');
                } else if (!file_parent_allows(current_directory, session_uid,
                                               session_gid,
                                               FILE_ACCESS_WRITE |
                                               FILE_ACCESS_EXECUTE)) {
                    put_string("Permission denied: cannot remove entries here.\n");
                } else {
                    file_entry_copy(&file_entry_backup, &files[idx]);
                    files[idx].used = 0;
                    files[idx].name[0] = '\0';
                    files[idx].content[0] = '\0';
                    files[idx].is_directory = 0;
                    files[idx].parent = FILE_PARENT_ROOT;
                    files[idx].first_cluster = FILESYSTEM_CLUSTER_FREE;
                    files[idx].cluster_count = 0U;
                    int result = filesystem_save_change((unsigned int)idx,
                                                        &file_entry_backup);
                    if (result < 0) {
                        put_string("Remove directory failed: ");
                        put_string(file_store_error_message(result));
                        put_char('\n');
                    } else {
                        put_string("Removed directory: ");
                        put_string(name);
                        put_char('\n');
                    }
                }
            }
        }
    } else if (command_starts_with("touch ")) {
        if (!file_store_ready) {
            report_file_store_unavailable();
        } else {
            const char *name = command_args_after("touch ");
            if (name == 0) {
                put_string("Usage: touch <name>\n");
            } else if (!file_name_valid(name)) {
                put_string("Invalid name (max 15 chars, no spaces).\n");
            } else if (!file_parent_allows(current_directory, session_uid,
                                           session_gid,
                                           FILE_ACCESS_WRITE |
                                           FILE_ACCESS_EXECUTE)) {
                put_string("Permission denied: cannot create entries here.\n");
            } else if (entry_find(name, current_directory) >= 0) {
                put_string("Name already exists: ");
                put_string(name);
                put_char('\n');
            } else {
                int slot = file_free_slot();
                if (slot < 0) {
                    put_string("Entry store is full (max 16 total entries).\n");
                } else {
                    file_entry_copy(&file_entry_backup, &files[slot]);
                    copy_string(files[slot].name, FILENAME_MAX_LEN, name);
                    files[slot].content[0] = '\0';
                    files[slot].used = 1;
                    files[slot].is_directory = 0;
                    files[slot].parent = current_directory;
                    files[slot].first_cluster = FILESYSTEM_CLUSTER_FREE;
                    files[slot].cluster_count = 0U;
                    file_set_default_permissions(&files[slot], 0);
                    int result = filesystem_save_change((unsigned int)slot,
                                                        &file_entry_backup);
                    if (result < 0) {
                        put_string("Create failed: ");
                        put_string(file_store_error_message(result));
                        put_char('\n');
                    } else {
                        put_string("Created: ");
                        put_string(files[slot].name);
                        put_char('\n');
                    }
                }
            }
        }
    } else if (command_starts_with("write ")) {
        if (!file_store_ready) {
            report_file_store_unavailable();
        } else {
            const char *name = command_args_after("write ");
            if (name == 0) {
                put_string("Usage: write <name> <text>\n");
            } else {
                const char *text = name;
                while (*text != '\0' && *text != ' ') {
                    ++text;
                }
                char name_buf[FILENAME_MAX_LEN + 1U];
                unsigned int name_len = (unsigned int)(text - name);
                if (name_len == 0U || name_len > FILENAME_MAX_LEN) {
                    put_string("Invalid name (max 15 chars, no spaces).\n");
                } else {
                    for (unsigned int i = 0; i < name_len; ++i) {
                        name_buf[i] = name[i];
                    }
                    name_buf[name_len] = '\0';
                    if (!file_name_valid(name_buf)) {
                        put_string("Invalid name (max 15 chars, no spaces).\n");
                    } else {
                        while (*text == ' ') {
                            ++text;
                        }
                        if (*text == '\0') {
                            put_string("No text given.\n");
                        } else {
                            if (!copy_string(filesystem_write_buffer,
                                             FILE_CONTENT_MAX, text)) {
                                put_string("Content too long (max ");
                                put_unsigned(FILE_CONTENT_MAX);
                                put_string(" chars).\n");
                            } else {
                                if (!file_parent_allows(current_directory,
                                                        session_uid, session_gid,
                                                        FILE_ACCESS_EXECUTE)) {
                                    put_string("Permission denied: cannot search this directory.\n");
                                    goto write_done;
                                }
                                int idx = entry_find(name_buf, current_directory);
                                if (idx >= 0 && files[idx].is_directory) {
                                    put_string("Name is a directory: ");
                                    put_string(name_buf);
                                    put_char('\n');
                                    idx = -2;
                                }
                                if (idx >= 0 &&
                                    !file_access_allowed(&files[idx],
                                                         session_uid,
                                                         session_gid,
                                                         FILE_ACCESS_WRITE)) {
                                    put_string("Permission denied: file is not writable.\n");
                                    idx = -2;
                                }
                                if (idx == -1 &&
                                    !file_parent_allows(current_directory,
                                                        session_uid, session_gid,
                                                        FILE_ACCESS_WRITE |
                                                        FILE_ACCESS_EXECUTE)) {
                                    put_string("Permission denied: cannot create entries here.\n");
                                    idx = -2;
                                }
                                if (idx == -1) {
                                    idx = file_free_slot();
                                }
                                if (idx == -2) {
                                    /* Already reported above. */
                                } else if (idx < 0) {
                                    put_string("Entry store is full (max 16 total entries).\n");
                                } else {
                                    file_entry_copy(&file_entry_backup, &files[idx]);
                                    copy_string(files[idx].name, FILENAME_MAX_LEN, name_buf);
                                    copy_string(files[idx].content, FILE_CONTENT_MAX,
                                                filesystem_write_buffer);
                                    files[idx].used = 1;
                                    files[idx].is_directory = 0;
                                    files[idx].parent = current_directory;
                                    files[idx].first_cluster = FILESYSTEM_CLUSTER_FREE;
                                    files[idx].cluster_count = 0U;
                                    if (!file_entry_backup.used) {
                                        file_set_default_permissions(&files[idx], 0);
                                    }
                                    int result = filesystem_save_change(
                                        (unsigned int)idx, &file_entry_backup);
                                    if (result < 0) {
                                        put_string("Write failed: ");
                                        put_string(file_store_error_message(result));
                                        put_char('\n');
                                    } else {
                                        put_string("Wrote ");
                                        put_unsigned(string_length(filesystem_write_buffer));
                                        put_string(" bytes to ");
                                        put_string(files[idx].name);
                                        put_char('\n');
                                    }
                                }
write_done:;
                            }
                        }
                    }
                }
            }
        }
    } else if (command_starts_with("cat ")) {
        const char *name = command_args_after("cat ");
        if (!file_store_ready) {
            report_file_store_unavailable();
        } else if (name == 0) {
            put_string("Usage: cat <name>\n");
        } else if (!file_name_valid(name)) {
            put_string("Invalid name (max 15 chars, no spaces).\n");
        } else {
            int idx = entry_find(name, current_directory);
            if (idx < 0) {
                put_string("File not found: ");
                put_string(name);
                put_char('\n');
            } else if (files[idx].is_directory) {
                put_string("Is a directory: ");
                put_string(name);
                put_char('\n');
            } else if (!file_parent_allows(current_directory, session_uid,
                                           session_gid, FILE_ACCESS_EXECUTE) ||
                       !file_access_allowed(&files[idx], session_uid,
                                            session_gid, FILE_ACCESS_READ)) {
                put_string("Permission denied: file is not readable.\n");
            } else {
                put_string(files[idx].content);
                put_char('\n');
            }
        }
    } else if (command_starts_with("rm ")) {
        const char *name = command_args_after("rm ");
        if (!file_store_ready) {
            report_file_store_unavailable();
        } else if (name == 0) {
            put_string("Usage: rm <name>\n");
        } else if (!file_name_valid(name)) {
            put_string("Invalid name (max 15 chars, no spaces).\n");
        } else {
            int idx = entry_find(name, current_directory);
            if (idx < 0) {
                put_string("File not found: ");
                put_string(name);
                put_char('\n');
            } else if (!file_parent_allows(current_directory, session_uid,
                                           session_gid,
                                           FILE_ACCESS_WRITE |
                                           FILE_ACCESS_EXECUTE)) {
                put_string("Permission denied: cannot remove entries here.\n");
            } else {
                if (files[idx].is_directory) {
                    put_string("Use rmdir for directories: ");
                    put_string(name);
                    put_char('\n');
                } else {
                    file_entry_copy(&file_entry_backup, &files[idx]);
                    files[idx].used = 0;
                    files[idx].name[0] = '\0';
                    files[idx].content[0] = '\0';
                    files[idx].is_directory = 0;
                    files[idx].parent = FILE_PARENT_ROOT;
                    files[idx].first_cluster = FILESYSTEM_CLUSTER_FREE;
                    files[idx].cluster_count = 0U;
                    int result = filesystem_save_change((unsigned int)idx,
                                                        &file_entry_backup);
                    if (result < 0) {
                        put_string("Remove failed: ");
                        put_string(file_store_error_message(result));
                        put_char('\n');
                    } else {
                        put_string("Removed: ");
                        put_string(name);
                        put_char('\n');
                    }
                }
            }
        }
    } else if (command_starts_with("echo ")) {
        put_string(command + 5);
        put_char('\n');
    } else if (command[0] != '\0') {
        put_string("Unknown command: ");
        put_string(command);
        put_char('\n');
    }

    command_length = 0;
    command[0] = '\0';
    if (auth_flow == AUTH_FLOW_NONE) show_prompt();
}

/* Returns the next buffered keyboard character, or '\0' if the buffer is
   empty. Called by the shell loop (with interrupts enabled). */


void kernel_main(unsigned int boot_magic, unsigned int info_address)
{
    serial_initialize();

    if (boot_magic == MULTIBOOT_BOOTLOADER_MAGIC && info_address != 0U) {
        const struct multiboot_info *info =
            (const struct multiboot_info *)info_address;
        if ((info->flags & MULTIBOOT_INFO_MODULES) != 0U &&
            info->mods_count != 0U && info->mods_addr != 0U) {
            const struct multiboot_module *module =
                (const struct multiboot_module *)info->mods_addr;
            for (unsigned int index = 0U; index < info->mods_count; ++index) {
                unsigned int module_size = module[index].end -
                                           module[index].start;
                if (module[index].end < module[index].start ||
                    module_size > BOOT_APP_MAX_SIZE) {
                    continue;
                }
                const char *module_name =
                    (const char *)module[index].string;
                int is_filedemo = module_name != 0 &&
                    module_name[0] == 'f' && module_name[1] == 'i' &&
                    module_name[2] == 'l' && module_name[3] == 'e' &&
                    module_name[4] == 'd' && module_name[5] == 'e' &&
                    module_name[6] == 'm' && module_name[7] == 'o' &&
                    module_name[8] == '\0';
                unsigned char *destination = is_filedemo
                    ? boot_filedemo_image : boot_app_image;
                if (is_filedemo) {
                    boot_filedemo_image_size = module_size;
                } else if (boot_app_image_size == 0U) {
                    boot_app_image_size = module_size;
                } else {
                    continue;
                }
                const unsigned char *source =
                    (const unsigned char *)module[index].start;
                for (unsigned int i = 0U; i < module_size; ++i) {
                    destination[i] = source[i];
                }
            }
        }
        if ((info->flags & MULTIBOOT_INFO_MEMORY) != 0U) {
            memory_lower_kib = info->mem_lower;
            memory_upper_kib = info->mem_upper;
            memory_info_available = 1;
        }
        if ((info->flags & MULTIBOOT_INFO_MEMORY_MAP) != 0U &&
            info->mmap_addr != 0U && info->mmap_length != 0U) {
            capture_memory_map(info->mmap_addr, info->mmap_length);
        }
        if ((info->flags & MULTIBOOT_INFO_FRAMEBUFFER) != 0U) {
            boot_framebuffer.address_low = info->framebuffer_addr_low;
            boot_framebuffer.address_high = info->framebuffer_addr_high;
            boot_framebuffer.pitch = info->framebuffer_pitch;
            boot_framebuffer.width = info->framebuffer_width;
            boot_framebuffer.height = info->framebuffer_height;
            boot_framebuffer.bits_per_pixel =
                info->framebuffer_bits_per_pixel;
            boot_framebuffer.memory_model = info->framebuffer_type;
            boot_framebuffer.red_position = info->framebuffer_red_position;
            boot_framebuffer.red_size = info->framebuffer_red_size;
            boot_framebuffer.green_position =
                info->framebuffer_green_position;
            boot_framebuffer.green_size = info->framebuffer_green_size;
            boot_framebuffer.blue_position = info->framebuffer_blue_position;
            boot_framebuffer.blue_size = info->framebuffer_blue_size;
            boot_framebuffer.available = 1U;
        }
    }
    boot_framebuffer.status = framebuffer_validate(&boot_framebuffer);

    initialize_page_allocator();
    gdt_initialize();
    keyboard_initialize();
    /* Install the IDT first so a page fault during paging setup is
       reported cleanly instead of triple-faulting. */
    initialize_idt();
    int mouse_result = mouse_initialize();
    initialize_paging();
    power_initialize(read_physical_bytes);
    audio_initialize();
    (void)rtl8139_initialize();
    initialize_task_model();
    (void)heap_initialize();
    int file_store_result = initialize_file_store();
    display_initialize(&boot_framebuffer, framebuffer_virtual_address);
    mouse_pointer_x = boot_framebuffer.width / 2U;
    mouse_pointer_y = boot_framebuffer.height / 2U;
    last_mouse_relative_x = 0;
    last_mouse_relative_y = 0;
    if (mouse_result && display_is_graphical()) {
        display_pointer_move(mouse_pointer_x, mouse_pointer_y);
    }
    put_string("TinyOS shell. Type help for commands.\n");
    if (file_store_result == 0) {
        put_string("Persistent file store ready.\n");
    } else {
        put_string("Persistent file store unavailable: ");
        put_string(file_store_error_message(file_store_result));
        put_string(".\n");
    }
    put_string(mouse_result ? "PS/2 mouse ready on IRQ 12.\n"
                            : "PS/2 mouse unavailable.\n");
    show_framebuffer_info();
    if (any_account_password_is_set()) {
        auth_begin_login();
    } else {
        session_uid = ACCOUNT_UID_ROOT;
        session_gid = ACCOUNT_GID_ROOT;
        login_required = 0;
        put_string("First boot: set an account password with passwd.\n");
        show_prompt();
    }

    /* Enable interrupts so timer, keyboard, and mouse drivers can run. */
    __asm__ volatile ("sti");

    for (;;) {
        /* Block until the keyboard IRQ1 handler has buffered a character. */
        while (!keyboard_has_input()) {
            poll_mouse_pointer(mouse_result, &last_mouse_relative_x,
                               &last_mouse_relative_y, &mouse_pointer_x,
                               &mouse_pointer_y);
            __asm__ volatile ("hlt");
        }
        poll_mouse_pointer(mouse_result, &last_mouse_relative_x,
                           &last_mouse_relative_y, &mouse_pointer_x,
                           &mouse_pointer_y);

        char character = keyboard_read_char();

        if (login_required || auth_flow != AUTH_FLOW_NONE) {
            auth_handle_character(character);
            continue;
        }

        if (character == '\n') {
            put_char('\n');
            run_command();
            continue;
        }

        if (character == '\b') {
            if (command_length > 0U) {
                --command_length;
                command[command_length] = '\0';
                put_char('\b');
            }
            continue;
        }

        if (character != '\0' && command_length < COMMAND_MAX - 1U) {
            command[command_length++] = character;
            command[command_length] = '\0';
            put_char(character);
        }
    }
}
