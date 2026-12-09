#ifndef TINYOS_RTL8139_H
#define TINYOS_RTL8139_H

struct rtl8139_status {
    unsigned char discovered;
    unsigned char initialized;
    unsigned char link_up;
    unsigned char bus;
    unsigned char device;
    unsigned char function;
    unsigned short io_base;
    unsigned char mac[6];
    int error;
};

/* Finds the QEMU RTL8139, enables PCI I/O and bus mastering, resets it, and
   reads its link and hardware address. Packet I/O is added in the next
   networking milestone. */
int rtl8139_initialize(void);
void rtl8139_get_status(struct rtl8139_status *status);
const char *rtl8139_error_string(int error);

#endif
