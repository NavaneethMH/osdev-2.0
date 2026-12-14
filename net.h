#ifndef TINYOS_NET_H
#define TINYOS_NET_H

#define NETWORK_SOCKET_MAX_PAYLOAD 512U

struct network_config {
    unsigned char address[4];
    unsigned char netmask[4];
    unsigned char gateway[4];
    unsigned char dns_server[4];
    unsigned char dhcp_lease;
    unsigned int lease_seconds;
};

/* Resolve the default QEMU user-network gateway (10.0.2.2). */
int network_arp_gateway(unsigned char mac[6]);

/* Send one ICMP echo request. Returns 1 on reply, 0 on timeout, -1 on error. */
int network_ping(const char *destination, unsigned int *elapsed_ticks);

/* Obtain and install a DHCP lease. Returns 1 on success, 0 on timeout. */
int network_dhcp(void);
void network_get_config(struct network_config *config);

/* A single connected UDP endpoint used by DNS and later network demos. */
int network_socket_open(unsigned short local_port);
int network_socket_connect(int socket_id, const unsigned char address[4],
                           unsigned short remote_port);
int network_socket_send(int socket_id, const unsigned char *data,
                        unsigned int length);
int network_socket_receive(int socket_id, unsigned char *data,
                           unsigned int capacity, unsigned int timeout_ticks);
void network_socket_close(int socket_id);

/* Resolve an IPv4 A record via the configured DNS server. */
int network_dns_lookup(const char *name, unsigned char address[4]);

#endif
