#include "power.h"

#define ACPI_RSDP_SIZE 20U
#define ACPI_TABLE_HEADER_SIZE 36U
#define ACPI_TABLE_CAPACITY 4096U
#define ACPI_DSDT_CAPACITY 65536U
#define ACPI_SMI_CMD_OFFSET 48U
#define ACPI_ENABLE_OFFSET 52U
#define ACPI_DSDT_OFFSET 40U
#define ACPI_PM1A_CONTROL_OFFSET 64U
#define ACPI_PM1B_CONTROL_OFFSET 68U
#define ACPI_PM1_CONTROL_LENGTH_OFFSET 89U
#define ACPI_RESET_GAS_OFFSET 116U
#define ACPI_RESET_VALUE_OFFSET 128U
#define ACPI_EXT_DSDT_OFFSET 140U
#define ACPI_EXT_PM1A_CONTROL_OFFSET 172U
#define ACPI_IO_ADDRESS_SPACE 1U
#define ACPI_SCI_ENABLE 0x0001U
#define ACPI_SLEEP_TYPE_MASK 0x1C00U
#define ACPI_SLEEP_ENABLE 0x2000U
#define ACPI_S5_FALLBACK_TYPE 5U
#define ACPI_QEMU_PM1A_CONTROL_PORT 0x0604U
#define ACPI_CHIPSET_RESET_PORT 0x0CF9U
#define ACPI_KEYBOARD_CONTROL_PORT 0x0064U
#define ACPI_RESET_VALUE 0x06U
#define ACPI_WAIT_LIMIT 1000000U

static power_physical_reader physical_reader;
static struct power_status current_status;
static unsigned short smi_command_port;
static unsigned char acpi_enable_value;
static unsigned char pm1_control_length;
static unsigned char dsdt_buffer[ACPI_DSDT_CAPACITY];
static unsigned char table_buffer[ACPI_TABLE_CAPACITY];
static unsigned char root_table_buffer[ACPI_TABLE_CAPACITY];

static unsigned short read_le16(const unsigned char *data)
{
    return (unsigned short)((unsigned short)data[0] |
                            ((unsigned short)data[1] << 8));
}

static unsigned int read_le32(const unsigned char *data)
{
    return (unsigned int)data[0] |
           ((unsigned int)data[1] << 8) |
           ((unsigned int)data[2] << 16) |
           ((unsigned int)data[3] << 24);
}

static unsigned long long read_le64(const unsigned char *data)
{
    return (unsigned long long)read_le32(data) |
           ((unsigned long long)read_le32(data + 4U) << 32);
}

static int signature_is(const unsigned char *data, const char *signature,
                        unsigned int length)
{
    for (unsigned int i = 0U; i < length; ++i) {
        if (data[i] != (unsigned char)signature[i]) return 0;
    }
    return 1;
}

static int checksum_is_valid(const unsigned char *data, unsigned int length)
{
    unsigned char sum = 0U;
    for (unsigned int i = 0U; i < length; ++i) {
        sum = (unsigned char)(sum + data[i]);
    }
    return sum == 0U;
}

static int read_table(unsigned int address, unsigned int capacity,
                      unsigned char *buffer, unsigned int *length)
{
    unsigned int table_length;
    if (physical_reader == 0 || address == 0U ||
        !physical_reader(address, buffer, ACPI_TABLE_HEADER_SIZE)) return 0;
    table_length = read_le32(buffer + 4U);
    if (table_length < ACPI_TABLE_HEADER_SIZE || table_length > capacity ||
        !physical_reader(address, buffer, table_length) ||
        !checksum_is_valid(buffer, table_length)) return 0;
    *length = table_length;
    return 1;
}

static int rsdp_at(unsigned int address, unsigned int *root_address)
{
    unsigned char rsdp[ACPI_RSDP_SIZE];
    static const char rsdp_signature[] = "RSD PTR ";
    if (physical_reader == 0 ||
        !physical_reader(address, rsdp, sizeof(rsdp)) ||
        !signature_is(rsdp, rsdp_signature, 8U) ||
        !checksum_is_valid(rsdp, sizeof(rsdp))) return 0;
    *root_address = read_le32(rsdp + 16U);
    return *root_address != 0U;
}

static unsigned int find_rsdp(void)
{
    unsigned char ebda_segment[2];
    unsigned int ebda_address = 0U;
    unsigned int root_address;
    if (physical_reader != 0 &&
        physical_reader(0x040EU, ebda_segment, sizeof(ebda_segment))) {
        ebda_address = (unsigned int)read_le16(ebda_segment) << 4;
    }
    if (ebda_address >= 0x00080000U && ebda_address < 0x000A0000U) {
        for (unsigned int address = ebda_address;
             address + 1024U <= 0x000A0000U &&
             address < ebda_address + 1024U; address += 16U) {
            if (rsdp_at(address, &root_address)) return root_address;
        }
    }
    for (unsigned int address = 0x000E0000U; address < 0x00100000U;
         address += 16U) {
        if (rsdp_at(address, &root_address)) return root_address;
    }
    return 0U;
}

static unsigned int aml_integer(const unsigned char *aml,
                                unsigned int offset, unsigned int limit,
                                unsigned int *value)
{
    if (offset >= limit) return 0U;
    unsigned char opcode = aml[offset++];
    if (opcode == 0x00U) {
        *value = 0U;
        return offset;
    }
    if (opcode == 0x01U) {
        *value = 1U;
        return offset;
    }
    if (opcode == 0xFFU) {
        *value = 0xFFFFFFFFU;
        return offset;
    }
    unsigned int width;
    if (opcode == 0x0AU) width = 1U;
    else if (opcode == 0x0BU) width = 2U;
    else if (opcode == 0x0CU) width = 4U;
    else return 0U;
    if (width > limit - offset) return 0U;
    *value = 0U;
    for (unsigned int i = 0U; i < width; ++i) {
        *value |= (unsigned int)aml[offset + i] << (i * 8U);
    }
    return offset + width;
}

static int find_s5_sleep_types(const unsigned char *aml,
                               unsigned int length,
                               unsigned char *sleep_type_a,
                               unsigned char *sleep_type_b)
{
    for (unsigned int i = ACPI_TABLE_HEADER_SIZE;
         i + 9U < length; ++i) {
        if (aml[i] != 0x08U ||
            !signature_is(aml + i + 1U, "_S5_", 4U) ||
            aml[i + 5U] != 0x12U) continue;

        unsigned int package_length_offset = i + 6U;
        unsigned int package_offset = package_length_offset;
        if (package_offset >= length) continue;
        unsigned char package_lead = aml[package_offset++];
        unsigned int following_bytes = package_lead >> 6;
        unsigned int package_length = package_lead &
            (following_bytes == 0U ? 0x3FU : 0x0FU);
        if (following_bytes > 3U || following_bytes > length - package_offset) {
            continue;
        }
        for (unsigned int b = 0U; b < following_bytes; ++b) {
            package_length |= (unsigned int)aml[package_offset++] <<
                              (4U + b * 8U);
        }
        if (package_length < following_bytes + 3U ||
            package_length > length - package_length_offset) {
            continue;
        }
        unsigned int package_end = package_length_offset + package_length;
        if (aml[package_offset++] < 2U) continue;
        unsigned int value_a;
        unsigned int value_b;
        unsigned int next = aml_integer(aml, package_offset, package_end,
                                        &value_a);
        if (next == 0U) continue;
        next = aml_integer(aml, next, package_end, &value_b);
        if (next == 0U || value_a > 7U || value_b > 7U) continue;
        *sleep_type_a = (unsigned char)value_a;
        *sleep_type_b = (unsigned char)value_b;
        return 1;
    }
    return 0;
}

static void parse_fadt(const unsigned char *fadt, unsigned int length)
{
    unsigned int dsdt_address = 0U;
    current_status.acpi_tables_found = 1U;
    if (length >= ACPI_PM1B_CONTROL_OFFSET + 4U) {
        unsigned int pm1a = read_le32(fadt + ACPI_PM1A_CONTROL_OFFSET);
        unsigned int pm1b = read_le32(fadt + ACPI_PM1B_CONTROL_OFFSET);
        if (pm1a != 0U && pm1a <= 0xFFFFU) {
            current_status.pm1a_control_port = (unsigned short)pm1a;
        }
        if (pm1b != 0U && pm1b <= 0xFFFFU) {
            current_status.pm1b_control_port = (unsigned short)pm1b;
        }
    }
    if (length > ACPI_PM1_CONTROL_LENGTH_OFFSET) {
        pm1_control_length = fadt[ACPI_PM1_CONTROL_LENGTH_OFFSET];
    }
    if (length >= ACPI_SMI_CMD_OFFSET + 5U) {
        unsigned int smi_port = read_le32(fadt + ACPI_SMI_CMD_OFFSET);
        if (smi_port != 0U && smi_port <= 0xFFFFU) {
            smi_command_port = (unsigned short)smi_port;
            acpi_enable_value = fadt[ACPI_ENABLE_OFFSET];
        }
    }
    if (length >= ACPI_RESET_VALUE_OFFSET + 1U) {
        const unsigned char *gas = fadt + ACPI_RESET_GAS_OFFSET;
        unsigned long long reset_address = read_le64(gas + 4U);
        if (gas[0U] == ACPI_IO_ADDRESS_SPACE && gas[1U] >= 8U &&
            reset_address <= 0xFFFFU) {
            current_status.reset_port = (unsigned short)reset_address;
            current_status.reset_value = fadt[ACPI_RESET_VALUE_OFFSET];
        }
    }
    if (length >= ACPI_DSDT_OFFSET + 4U) {
        dsdt_address = read_le32(fadt + ACPI_DSDT_OFFSET);
    }
    if (dsdt_address == 0U && length >= ACPI_EXT_DSDT_OFFSET + 8U) {
        unsigned long long extended = read_le64(fadt + ACPI_EXT_DSDT_OFFSET);
        if (extended <= 0xFFFFFFFFULL) dsdt_address = (unsigned int)extended;
    }
    if (dsdt_address != 0U) {
        unsigned int dsdt_length;
        if (read_table(dsdt_address, sizeof(dsdt_buffer), dsdt_buffer,
                       &dsdt_length)) {
            current_status.s5_supported =
                (unsigned char)find_s5_sleep_types(
                    dsdt_buffer, dsdt_length,
                    &current_status.sleep_type_a,
                    &current_status.sleep_type_b);
        }
    }
}

static void scan_root_table(unsigned int root_address)
{
    unsigned int root_length;
    if (!read_table(root_address, sizeof(root_table_buffer), root_table_buffer,
                    &root_length) ||
        !signature_is(root_table_buffer, "RSDT", 4U) ||
        (root_length - ACPI_TABLE_HEADER_SIZE) % 4U != 0U) return;
    unsigned int entries =
        (root_length - ACPI_TABLE_HEADER_SIZE) / 4U;
    for (unsigned int i = 0U; i < entries; ++i) {
        unsigned int table_address =
            read_le32(root_table_buffer + ACPI_TABLE_HEADER_SIZE + i * 4U);
        unsigned char header[ACPI_TABLE_HEADER_SIZE];
        if (table_address == 0U || physical_reader == 0 ||
            !physical_reader(table_address, header, sizeof(header)) ||
            !signature_is(header, "FACP", 4U)) continue;
        unsigned int fadt_length;
        if (read_table(table_address, sizeof(table_buffer), table_buffer,
                       &fadt_length)) {
            parse_fadt(table_buffer, fadt_length);
            return;
        }
    }
}

void power_initialize(power_physical_reader reader)
{
    unsigned int root_address;
    physical_reader = reader;
    current_status.pm1a_control_port = 0U;
    current_status.pm1b_control_port = 0U;
    current_status.reset_port = 0U;
    current_status.reset_value = 0U;
    current_status.acpi_tables_found = 0U;
    current_status.s5_supported = 0U;
    current_status.sleep_type_a = 0U;
    current_status.sleep_type_b = 0U;
    smi_command_port = 0U;
    acpi_enable_value = 0U;
    pm1_control_length = 0U;
    root_address = find_rsdp();
    if (root_address != 0U) scan_root_table(root_address);
}

void power_get_status(struct power_status *status)
{
    if (status == 0) return;
    *status = current_status;
}

static unsigned short inw(unsigned short port)
{
    unsigned short value;
    __asm__ volatile ("inw %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static void outb(unsigned short port, unsigned char value)
{
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static void outw(unsigned short port, unsigned short value)
{
    __asm__ volatile ("outw %0, %1" : : "a"(value), "Nd"(port));
}

static int enable_acpi(void)
{
    if (current_status.pm1a_control_port == 0U) return 0;
    if ((inw(current_status.pm1a_control_port) & ACPI_SCI_ENABLE) != 0U) {
        return 1;
    }
    if (smi_command_port == 0U || acpi_enable_value == 0U) return 0;
    outb(smi_command_port, acpi_enable_value);
    for (unsigned int wait = 0U; wait < ACPI_WAIT_LIMIT; ++wait) {
        if ((inw(current_status.pm1a_control_port) & ACPI_SCI_ENABLE) != 0U) {
            return 1;
        }
        __asm__ volatile ("pause");
    }
    return 0;
}

int power_shutdown(void)
{
    unsigned short pm1a = current_status.pm1a_control_port;
    unsigned short pm1b = current_status.pm1b_control_port;
    unsigned char type_a = ACPI_S5_FALLBACK_TYPE;
    unsigned char type_b = ACPI_S5_FALLBACK_TYPE;
    if (pm1a == 0U) pm1a = ACPI_QEMU_PM1A_CONTROL_PORT;
    if (current_status.s5_supported) {
        type_a = current_status.sleep_type_a;
        type_b = current_status.sleep_type_b;
    }
    if (current_status.acpi_tables_found && !enable_acpi()) return 0;
    if (pm1_control_length != 0U && pm1_control_length < 2U) return 0;
    unsigned short control = inw(pm1a);
    control = (unsigned short)((control & ~ACPI_SLEEP_TYPE_MASK) |
                               ((unsigned short)type_a << 10) |
                               ACPI_SLEEP_ENABLE);
    outw(pm1a, control);
    if (pm1b != 0U) {
        control = inw(pm1b);
        control = (unsigned short)((control & ~ACPI_SLEEP_TYPE_MASK) |
                                   ((unsigned short)type_b << 10) |
                                   ACPI_SLEEP_ENABLE);
        outw(pm1b, control);
    }
    return 1;
}

int power_reboot(void)
{
    if (current_status.reset_port != 0U) {
        outb(current_status.reset_port, current_status.reset_value);
        for (unsigned int wait = 0U; wait < ACPI_WAIT_LIMIT; ++wait) {
            __asm__ volatile ("pause");
        }
    }
    outb(ACPI_CHIPSET_RESET_PORT, ACPI_RESET_VALUE);
    for (unsigned int wait = 0U; wait < ACPI_WAIT_LIMIT; ++wait) {
        __asm__ volatile ("pause");
    }
    outb(ACPI_KEYBOARD_CONTROL_PORT, 0xFEU);
    return 1;
}
