#ifndef TINYOS_POWER_H
#define TINYOS_POWER_H

typedef int (*power_physical_reader)(unsigned int address,
                                     unsigned char *destination,
                                     unsigned int length);

struct power_status {
    unsigned short pm1a_control_port;
    unsigned short pm1b_control_port;
    unsigned short reset_port;
    unsigned char reset_value;
    unsigned char acpi_tables_found;
    unsigned char s5_supported;
    unsigned char sleep_type_a;
    unsigned char sleep_type_b;
};

void power_initialize(power_physical_reader reader);
void power_get_status(struct power_status *status);
int power_shutdown(void);
int power_reboot(void);

#endif
