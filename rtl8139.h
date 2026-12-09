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

/* Finds and initializes the QEMU RTL8139, including its polling RX/TX rings. */
int rtl8139_initialize(void);
void rtl8139_get_status(struct rtl8139_status *status);
const char *rtl8139_error_string(int error);
int rtl8139_transmit(const unsigned char *frame, unsigned int length);
int rtl8139_receive(unsigned char *frame, unsigned int capacity);

#endif
