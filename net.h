#ifndef TINYOS_NET_H
#define TINYOS_NET_H

/* Resolve the default QEMU user-network gateway (10.0.2.2). */
int network_arp_gateway(unsigned char mac[6]);

/* Send one ICMP echo request. Returns 1 on reply, 0 on timeout, -1 on error. */
int network_ping(const char *destination, unsigned int *elapsed_ticks);

#endif
