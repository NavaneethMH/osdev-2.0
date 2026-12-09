#include "rtl8139.h"

#include "pci.h"

#define RTL8139_VENDOR_ID 0x10ECU
#define RTL8139_DEVICE_ID 0x8139U
#define RTL8139_BAR0_OFFSET 0x10U
#define RTL8139_PCI_COMMAND_OFFSET 0x04U
#define RTL8139_PCI_COMMAND_IO 0x0001U
#define RTL8139_PCI_COMMAND_BUS_MASTER 0x0004U
#define RTL8139_COMMAND_REGISTER 0x37U
#define RTL8139_INTERRUPT_MASK_REGISTER 0x3CU
#define RTL8139_MEDIA_STATUS_REGISTER 0x58U
#define RTL8139_COMMAND_RESET 0x10U
#define RTL8139_COMMAND_RX_ENABLE 0x08U
#define RTL8139_COMMAND_TX_ENABLE 0x04U
#define RTL8139_RESET_WAIT_LIMIT 1000000U

#define RTL8139_ERROR_NONE 0
#define RTL8139_ERROR_NOT_FOUND 1
#define RTL8139_ERROR_INVALID_BAR 2
#define RTL8139_ERROR_RESET_TIMEOUT 3
#define RTL8139_ERROR_INVALID_MAC 4

static struct rtl8139_status adapter_status;

static void outb(unsigned short port, unsigned char value)
{
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static void outw(unsigned short port, unsigned short value)
{
    __asm__ volatile ("outw %0, %1" : : "a"(value), "Nd"(port));
}

static unsigned char inb(unsigned short port)
{
    unsigned char value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static void clear_status(void)
{
    adapter_status.discovered = 0U;
    adapter_status.initialized = 0U;
    adapter_status.link_up = 0U;
    adapter_status.bus = 0U;
    adapter_status.device = 0U;
    adapter_status.function = 0U;
    adapter_status.io_base = 0U;
    adapter_status.error = RTL8139_ERROR_NONE;
    for (unsigned int i = 0U; i < sizeof(adapter_status.mac); ++i) {
        adapter_status.mac[i] = 0U;
    }
}

int rtl8139_initialize(void)
{
    struct pci_device_info devices[PCI_DEVICE_LIST_CAPACITY];
    unsigned int count;
    const struct pci_device_info *adapter = 0;

    clear_status();
    count = pci_discover(devices, PCI_DEVICE_LIST_CAPACITY);
    unsigned int shown = count < PCI_DEVICE_LIST_CAPACITY
        ? count : PCI_DEVICE_LIST_CAPACITY;
    for (unsigned int i = 0U; i < shown; ++i) {
        if (devices[i].vendor_id == RTL8139_VENDOR_ID &&
            devices[i].device_id == RTL8139_DEVICE_ID) {
            adapter = &devices[i];
            break;
        }
    }
    if (adapter == 0) {
        adapter_status.error = RTL8139_ERROR_NOT_FOUND;
        return 0;
    }

    adapter_status.discovered = 1U;
    adapter_status.bus = adapter->bus;
    adapter_status.device = adapter->device;
    adapter_status.function = adapter->function;

    unsigned int bar0 = pci_read_config32(adapter, RTL8139_BAR0_OFFSET);
    if ((bar0 & 1U) == 0U) {
        adapter_status.error = RTL8139_ERROR_INVALID_BAR;
        return 0;
    }
    unsigned int io_base = bar0 & 0xFFFFFFFCU;
    if (io_base == 0U || io_base > 0xFFA0U) {
        adapter_status.error = RTL8139_ERROR_INVALID_BAR;
        return 0;
    }
    adapter_status.io_base = (unsigned short)io_base;

    unsigned short command = pci_read_config16(
        adapter, RTL8139_PCI_COMMAND_OFFSET);
    command |= RTL8139_PCI_COMMAND_IO | RTL8139_PCI_COMMAND_BUS_MASTER;
    pci_write_config16(adapter, RTL8139_PCI_COMMAND_OFFSET, command);
    command = pci_read_config16(adapter, RTL8139_PCI_COMMAND_OFFSET);
    if ((command & (RTL8139_PCI_COMMAND_IO |
                    RTL8139_PCI_COMMAND_BUS_MASTER)) !=
        (RTL8139_PCI_COMMAND_IO | RTL8139_PCI_COMMAND_BUS_MASTER)) {
        adapter_status.error = RTL8139_ERROR_INVALID_BAR;
        return 0;
    }

    unsigned short port = adapter_status.io_base;
    outb((unsigned short)(port + RTL8139_COMMAND_REGISTER),
         RTL8139_COMMAND_RESET);
    unsigned int wait = 0U;
    while ((inb((unsigned short)(port + RTL8139_COMMAND_REGISTER)) &
             RTL8139_COMMAND_RESET) != 0U &&
           wait < RTL8139_RESET_WAIT_LIMIT) {
        __asm__ volatile ("pause");
        ++wait;
    }
    if ((inb((unsigned short)(port + RTL8139_COMMAND_REGISTER)) &
         RTL8139_COMMAND_RESET) != 0U) {
        adapter_status.error = RTL8139_ERROR_RESET_TIMEOUT;
        return 0;
    }

    outw((unsigned short)(port + RTL8139_INTERRUPT_MASK_REGISTER), 0U);
    outb((unsigned short)(port + RTL8139_COMMAND_REGISTER),
         (unsigned char)(inb((unsigned short)(port +
             RTL8139_COMMAND_REGISTER)) &
             (unsigned char)~(RTL8139_COMMAND_RX_ENABLE |
                              RTL8139_COMMAND_TX_ENABLE)));

    unsigned int nonzero = 0U;
    unsigned int not_broadcast = 0U;
    for (unsigned int i = 0U; i < sizeof(adapter_status.mac); ++i) {
        adapter_status.mac[i] = inb((unsigned short)(port + i));
        if (adapter_status.mac[i] != 0U) ++nonzero;
        if (adapter_status.mac[i] != 0xFFU) ++not_broadcast;
    }
    if (nonzero == 0U || not_broadcast == 0U) {
        adapter_status.error = RTL8139_ERROR_INVALID_MAC;
        return 0;
    }

    /* RTL8139 Media Status bit 2 is LINKB: zero means link present. */
    adapter_status.link_up =
        (inb((unsigned short)(port + RTL8139_MEDIA_STATUS_REGISTER)) &
         0x04U) == 0U;
    adapter_status.initialized = 1U;
    return 1;
}

void rtl8139_get_status(struct rtl8139_status *status)
{
    if (status == 0) return;
    status->discovered = adapter_status.discovered;
    status->initialized = adapter_status.initialized;
    status->link_up = adapter_status.link_up;
    status->bus = adapter_status.bus;
    status->device = adapter_status.device;
    status->function = adapter_status.function;
    status->io_base = adapter_status.io_base;
    status->error = adapter_status.error;
    for (unsigned int i = 0U; i < sizeof(status->mac); ++i) {
        status->mac[i] = adapter_status.mac[i];
    }
}

const char *rtl8139_error_string(int error)
{
    switch (error) {
    case RTL8139_ERROR_NONE: return "none";
    case RTL8139_ERROR_NOT_FOUND: return "RTL8139 PCI device not found";
    case RTL8139_ERROR_INVALID_BAR: return "RTL8139 has no usable I/O BAR";
    case RTL8139_ERROR_RESET_TIMEOUT: return "RTL8139 reset timed out";
    case RTL8139_ERROR_INVALID_MAC: return "RTL8139 returned an invalid MAC";
    default: return "unknown RTL8139 error";
    }
}
