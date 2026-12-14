#include "net.h"

#include "rtl8139.h"
#include "timer.h"

#define ETHERNET_HEADER_SIZE 14U
#define ETHERNET_TYPE_IPV4 0x0800U
#define ETHERNET_TYPE_ARP 0x0806U
#define IPV4_HEADER_SIZE 20U
#define ICMP_ECHO_SIZE 8U
#define NET_FRAME_CAPACITY 1518U
#define NET_TIMEOUT_TICKS 184U
#define NET_POLL_BUDGET 16U
#define ARP_OPERATION_REQUEST 1U
#define ARP_OPERATION_REPLY 2U
#define IPV4_PROTOCOL_ICMP 1U
#define IPV4_PROTOCOL_UDP 17U
#define ICMP_ECHO_REPLY 0U
#define ICMP_ECHO_REQUEST 8U
#define UDP_HEADER_SIZE 8U
#define DHCP_CLIENT_PORT 68U
#define DHCP_SERVER_PORT 67U
#define DHCP_FIXED_SIZE 236U
#define DHCP_COOKIE_SIZE 4U
#define DHCP_COOKIE 0x63825363U
#define DHCP_TIMEOUT_TICKS (NET_TIMEOUT_TICKS * 3U)
#define DHCP_WAIT_NONE 0
#define DHCP_WAIT_OFFER 1
#define DHCP_WAIT_ACK 2
#define DHCP_MESSAGE_OFFER 2U
#define DHCP_MESSAGE_DISCOVER 1U
#define DHCP_MESSAGE_REQUEST 3U
#define DHCP_MESSAGE_ACK 5U
#define DHCP_MESSAGE_NAK 6U
#define DHCP_OPTION_SUBNET 1U
#define DHCP_OPTION_ROUTER 3U
#define DHCP_OPTION_DNS 6U
#define DHCP_OPTION_REQUESTED_IP 50U
#define DHCP_OPTION_LEASE 51U
#define DHCP_OPTION_MESSAGE_TYPE 53U
#define DHCP_OPTION_SERVER_ID 54U
#define DHCP_OPTION_PARAMETER_LIST 55U
#define DNS_SERVER_PORT 53U
#define DNS_LOCAL_PORT 53000U
#define DNS_HEADER_SIZE 12U
#define DNS_TYPE_A 1U
#define DNS_CLASS_IN 1U

static unsigned char local_ip[4] = {10U, 0U, 2U, 15U};
static unsigned char netmask[4] = {255U, 255U, 255U, 0U};
static unsigned char gateway_ip[4] = {10U, 0U, 2U, 2U};
static unsigned char dns_server_ip[4] = {10U, 0U, 2U, 3U};
static unsigned char dhcp_lease_active;
static unsigned int dhcp_lease_seconds;
static unsigned char neighbor_ip[4];
static unsigned char neighbor_mac[6];
static int neighbor_valid;
static unsigned short next_ip_id = 1U;
static unsigned short next_icmp_sequence = 1U;
static unsigned short active_icmp_id = 0x544FU;
static unsigned short active_icmp_sequence;
static unsigned char active_ping_ip[4];
static int active_ping;
static int active_ping_reply;
static unsigned char receive_frame[NET_FRAME_CAPACITY];
static unsigned char transmit_frame[NET_FRAME_CAPACITY];
static unsigned char transport_packet[NETWORK_SOCKET_MAX_PAYLOAD + UDP_HEADER_SIZE];
static unsigned char dhcp_packet[NETWORK_SOCKET_MAX_PAYLOAD];
static unsigned char dns_packet[NETWORK_SOCKET_MAX_PAYLOAD];
static unsigned int dhcp_transaction_id;
static int dhcp_wait_state;
static int dhcp_offer_ready;
static int dhcp_ack_ready;
static int dhcp_nak_received;
static unsigned char dhcp_offered_ip[4];
static unsigned char dhcp_server_ip[4];
static unsigned char dhcp_offered_mask[4];
static unsigned char dhcp_offered_gateway[4];
static unsigned char dhcp_offered_dns[4];
static unsigned int dhcp_offered_lease;
static unsigned short dns_query_id = 0xA001U;

struct udp_socket_state {
    int open;
    int connected;
    int receive_ready;
    unsigned short local_port;
    unsigned short remote_port;
    unsigned char remote_ip[4];
    unsigned int receive_length;
};

static struct udp_socket_state udp_socket;
static unsigned char udp_receive_data[NETWORK_SOCKET_MAX_PAYLOAD];

static unsigned short read_be16(const unsigned char *data)
{
    return (unsigned short)(((unsigned short)data[0] << 8) | data[1]);
}

static unsigned int read_be32(const unsigned char *data)
{
    return ((unsigned int)data[0] << 24) |
           ((unsigned int)data[1] << 16) |
           ((unsigned int)data[2] << 8) | data[3];
}

static void write_be16(unsigned char *data, unsigned short value)
{
    data[0] = (unsigned char)(value >> 8);
    data[1] = (unsigned char)value;
}

static void write_be32(unsigned char *data, unsigned int value)
{
    data[0] = (unsigned char)(value >> 24);
    data[1] = (unsigned char)(value >> 16);
    data[2] = (unsigned char)(value >> 8);
    data[3] = (unsigned char)value;
}

static int bytes_equal(const unsigned char *left, const unsigned char *right,
                       unsigned int count)
{
    for (unsigned int i = 0U; i < count; ++i) {
        if (left[i] != right[i]) return 0;
    }
    return 1;
}

static void bytes_copy(unsigned char *destination,
                       const unsigned char *source, unsigned int count)
{
    for (unsigned int i = 0U; i < count; ++i) destination[i] = source[i];
}

static void bytes_clear(unsigned char *destination, unsigned int count)
{
    for (unsigned int i = 0U; i < count; ++i) destination[i] = 0U;
}

static unsigned short checksum(const unsigned char *data, unsigned int length)
{
    unsigned int sum = 0U;
    unsigned int i = 0U;
    while (i + 1U < length) {
        sum += ((unsigned int)data[i] << 8) | data[i + 1U];
        i += 2U;
    }
    if (i < length) sum += (unsigned int)data[i] << 8;
    while ((sum >> 16) != 0U) sum = (sum & 0xFFFFU) + (sum >> 16);
    return (unsigned short)~sum;
}

static int parse_ipv4(const char *text, unsigned char address[4])
{
    unsigned int part = 0U;
    unsigned int digits = 0U;
    unsigned int value = 0U;
    if (text == 0 || text[0] == '\0') return 0;

    for (unsigned int i = 0U; ; ++i) {
        char character = text[i];
        if (character >= '0' && character <= '9') {
            value = value * 10U + (unsigned int)(character - '0');
            if (value > 255U) return 0;
            ++digits;
            if (digits > 3U) return 0;
        } else if (character == '.' || character == '\0') {
            if (digits == 0U || part >= 4U) return 0;
            address[part++] = (unsigned char)value;
            value = 0U;
            digits = 0U;
            if (character == '\0') break;
        } else {
            return 0;
        }
    }
    return part == 4U;
}

static int same_subnet(const unsigned char address[4])
{
    for (unsigned int i = 0U; i < 4U; ++i) {
        if ((address[i] & netmask[i]) != (local_ip[i] & netmask[i])) return 0;
    }
    return 1;
}

static void set_ethernet_header(unsigned char *frame,
                                const unsigned char destination[6],
                                unsigned short type,
                                const unsigned char source[6])
{
    bytes_copy(frame, destination, 6U);
    bytes_copy(frame + 6U, source, 6U);
    write_be16(frame + 12U, type);
}

static int send_arp_request(const unsigned char target_ip[4])
{
    struct rtl8139_status status;
    unsigned char frame[42];
    static const unsigned char broadcast[6] =
        {0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU};
    rtl8139_get_status(&status);
    if (!status.initialized) return 0;

    set_ethernet_header(frame, broadcast, ETHERNET_TYPE_ARP, status.mac);
    write_be16(frame + 14U, 1U);
    write_be16(frame + 16U, ETHERNET_TYPE_IPV4);
    frame[18U] = 6U;
    frame[19U] = 4U;
    write_be16(frame + 20U, ARP_OPERATION_REQUEST);
    bytes_copy(frame + 22U, status.mac, 6U);
    bytes_copy(frame + 28U, local_ip, 4U);
    for (unsigned int i = 0U; i < 6U; ++i) frame[32U + i] = 0U;
    bytes_copy(frame + 38U, target_ip, 4U);
    return rtl8139_transmit(frame, sizeof(frame));
}

static int send_arp_reply(const unsigned char target_mac[6],
                          const unsigned char target_ip[4])
{
    struct rtl8139_status status;
    unsigned char frame[42];
    rtl8139_get_status(&status);
    if (!status.initialized) return 0;

    set_ethernet_header(frame, target_mac, ETHERNET_TYPE_ARP, status.mac);
    write_be16(frame + 14U, 1U);
    write_be16(frame + 16U, ETHERNET_TYPE_IPV4);
    frame[18U] = 6U;
    frame[19U] = 4U;
    write_be16(frame + 20U, ARP_OPERATION_REPLY);
    bytes_copy(frame + 22U, status.mac, 6U);
    bytes_copy(frame + 28U, local_ip, 4U);
    bytes_copy(frame + 32U, target_mac, 6U);
    bytes_copy(frame + 38U, target_ip, 4U);
    return rtl8139_transmit(frame, sizeof(frame));
}

static void handle_arp(const unsigned char *frame, unsigned int length)
{
    if (length < ETHERNET_HEADER_SIZE + 28U) return;
    const unsigned char *arp = frame + ETHERNET_HEADER_SIZE;
    if (read_be16(arp) != 1U || read_be16(arp + 2U) != ETHERNET_TYPE_IPV4 ||
        arp[4U] != 6U || arp[5U] != 4U) return;

    unsigned short operation = read_be16(arp + 6U);
    const unsigned char *sender_mac = arp + 8U;
    const unsigned char *sender_ip = arp + 14U;
    const unsigned char *target_ip = arp + 24U;
    if (operation == ARP_OPERATION_REPLY &&
        bytes_equal(target_ip, local_ip, 4U)) {
        bytes_copy(neighbor_ip, sender_ip, 4U);
        bytes_copy(neighbor_mac, sender_mac, 6U);
        neighbor_valid = 1;
    } else if (operation == ARP_OPERATION_REQUEST &&
               bytes_equal(target_ip, local_ip, 4U)) {
        (void)send_arp_reply(sender_mac, sender_ip);
    }
}

static int send_ipv4_packet(const unsigned char source_ip[4],
                            const unsigned char destination[4],
                            const unsigned char destination_mac[6],
                            unsigned char protocol,
                            const unsigned char *payload,
                            unsigned int payload_length)
{
    struct rtl8139_status status;
    unsigned int total_length = IPV4_HEADER_SIZE + payload_length;
    if (total_length > NET_FRAME_CAPACITY - ETHERNET_HEADER_SIZE ||
        payload == 0) return 0;
    rtl8139_get_status(&status);
    if (!status.initialized) return 0;

    set_ethernet_header(transmit_frame, destination_mac, ETHERNET_TYPE_IPV4,
                        status.mac);
    unsigned char *ip = transmit_frame + ETHERNET_HEADER_SIZE;
    ip[0U] = 0x45U;
    ip[1U] = 0U;
    write_be16(ip + 2U, (unsigned short)total_length);
    write_be16(ip + 4U, next_ip_id++);
    write_be16(ip + 6U, 0U);
    ip[8U] = 64U;
    ip[9U] = protocol;
    write_be16(ip + 10U, 0U);
    bytes_copy(ip + 12U, source_ip, 4U);
    bytes_copy(ip + 16U, destination, 4U);
    write_be16(ip + 10U, checksum(ip, IPV4_HEADER_SIZE));
    bytes_copy(ip + IPV4_HEADER_SIZE, payload, payload_length);
    return rtl8139_transmit(transmit_frame,
                            ETHERNET_HEADER_SIZE + total_length);
}

static int send_ipv4_icmp(const unsigned char destination[4],
                          const unsigned char destination_mac[6],
                          unsigned char icmp_type,
                          const unsigned char *icmp_payload,
                          unsigned int icmp_length)
{
    if (icmp_payload == 0 || icmp_length < ICMP_ECHO_SIZE ||
        icmp_length > sizeof(transport_packet)) return 0;
    bytes_copy(transport_packet, icmp_payload, icmp_length);
    unsigned char *icmp = transport_packet;
    icmp[0U] = icmp_type;
    icmp[1U] = 0U;
    write_be16(icmp + 2U, 0U);
    write_be16(icmp + 2U, checksum(icmp, icmp_length));
    return send_ipv4_packet(local_ip, destination, destination_mac,
                            IPV4_PROTOCOL_ICMP, icmp, icmp_length);
}

static int send_udp_packet(const unsigned char source_ip[4],
                           const unsigned char destination[4],
                           const unsigned char destination_mac[6],
                           unsigned short source_port,
                           unsigned short destination_port,
                           const unsigned char *payload,
                           unsigned int payload_length)
{
    unsigned int udp_length = UDP_HEADER_SIZE + payload_length;
    if (udp_length > sizeof(transport_packet) ||
        (payload_length != 0U && payload == 0)) return 0;
    write_be16(transport_packet, source_port);
    write_be16(transport_packet + 2U, destination_port);
    write_be16(transport_packet + 4U, (unsigned short)udp_length);
    write_be16(transport_packet + 6U, 0U);
    if (payload_length != 0U) {
        bytes_copy(transport_packet + UDP_HEADER_SIZE, payload, payload_length);
    }
    return send_ipv4_packet(source_ip, destination, destination_mac,
                            IPV4_PROTOCOL_UDP, transport_packet, udp_length);
}

static void handle_dhcp_response(const unsigned char *payload,
                                 unsigned int length,
                                 const unsigned char source_ip[4]);

static void handle_udp(const unsigned char *ip,
                       const unsigned char *udp,
                       unsigned int ip_payload_length)
{
    if (ip_payload_length < UDP_HEADER_SIZE) return;
    unsigned short source_port = read_be16(udp);
    unsigned short destination_port = read_be16(udp + 2U);
    unsigned int udp_length = read_be16(udp + 4U);
    if (udp_length < UDP_HEADER_SIZE || udp_length > ip_payload_length) return;
    const unsigned char *payload = udp + UDP_HEADER_SIZE;
    unsigned int payload_length = udp_length - UDP_HEADER_SIZE;

    if (destination_port == DHCP_CLIENT_PORT &&
        dhcp_wait_state != DHCP_WAIT_NONE) {
        handle_dhcp_response(payload, payload_length, ip + 12U);
    }

    if (!udp_socket.open || udp_socket.receive_ready ||
        destination_port != udp_socket.local_port ||
        (udp_socket.connected &&
         (source_port != udp_socket.remote_port ||
          !bytes_equal(ip + 12U, udp_socket.remote_ip, 4U))) ||
        payload_length > sizeof(udp_receive_data)) return;
    bytes_copy(udp_receive_data, payload, payload_length);
    udp_socket.receive_length = payload_length;
    udp_socket.receive_ready = 1;
}

static void handle_ipv4(const unsigned char *frame, unsigned int length)
{
    if (length < ETHERNET_HEADER_SIZE + IPV4_HEADER_SIZE) return;
    const unsigned char *ip = frame + ETHERNET_HEADER_SIZE;
    unsigned int ihl = (unsigned int)(ip[0U] & 0x0FU) * 4U;
    unsigned int total_length = read_be16(ip + 2U);
    if ((ip[0U] >> 4) != 4U || ihl < IPV4_HEADER_SIZE ||
        total_length < ihl ||
        total_length > length - ETHERNET_HEADER_SIZE ||
        checksum(ip, ihl) != 0U) return;

    unsigned int ip_payload_length = total_length - ihl;
    if (ip[9U] == IPV4_PROTOCOL_UDP) {
        if (bytes_equal(ip + 16U, local_ip, 4U) ||
            (dhcp_wait_state != DHCP_WAIT_NONE && ip_payload_length >= 4U &&
             read_be16(ip + ihl + 2U) == DHCP_CLIENT_PORT)) {
            handle_udp(ip, ip + ihl, ip_payload_length);
        }
        return;
    }
    if (ip[9U] != IPV4_PROTOCOL_ICMP ||
        !bytes_equal(ip + 16U, local_ip, 4U) ||
        ip_payload_length < ICMP_ECHO_SIZE) return;

    const unsigned char *icmp = ip + ihl;
    unsigned int icmp_length = ip_payload_length;
    if (checksum(icmp, icmp_length) != 0U || icmp[1U] != 0U) return;
    if (icmp[0U] == ICMP_ECHO_REPLY && active_ping &&
        bytes_equal(ip + 12U, active_ping_ip, 4U) &&
        read_be16(icmp + 4U) == active_icmp_id &&
        read_be16(icmp + 6U) == active_icmp_sequence) {
        active_ping_reply = 1;
    } else if (icmp[0U] == ICMP_ECHO_REQUEST) {
        (void)send_ipv4_icmp(ip + 12U, frame + 6U, ICMP_ECHO_REPLY,
                             icmp, icmp_length);
    }
}

static void network_poll(void)
{
    for (unsigned int i = 0U; i < NET_POLL_BUDGET; ++i) {
        int received = rtl8139_receive(receive_frame, sizeof(receive_frame));
        if (received <= 0) break;
        if (read_be16(receive_frame + 12U) == ETHERNET_TYPE_ARP) {
            handle_arp(receive_frame, (unsigned int)received);
        } else if (read_be16(receive_frame + 12U) == ETHERNET_TYPE_IPV4) {
            handle_ipv4(receive_frame, (unsigned int)received);
        }
    }
}

static int dhcp_find_option(const unsigned char *packet, unsigned int length,
                            unsigned char code,
                            const unsigned char **value,
                            unsigned int *value_length)
{
    if (length < DHCP_FIXED_SIZE + DHCP_COOKIE_SIZE ||
        read_be32(packet + DHCP_FIXED_SIZE) != DHCP_COOKIE) return 0;
    unsigned int offset = DHCP_FIXED_SIZE + DHCP_COOKIE_SIZE;
    while (offset < length) {
        unsigned char option = packet[offset++];
        if (option == 0U) continue;
        if (option == 255U) break;
        if (offset >= length) return 0;
        unsigned int option_length = packet[offset++];
        if (option_length > length - offset) return 0;
        if (option == code) {
            *value = packet + offset;
            *value_length = option_length;
            return 1;
        }
        offset += option_length;
    }
    return 0;
}

static void dhcp_read_address_option(const unsigned char *packet,
                                    unsigned int length,
                                    unsigned char option,
                                    unsigned char address[4])
{
    const unsigned char *value;
    unsigned int value_length;
    if (dhcp_find_option(packet, length, option, &value, &value_length) &&
        value_length >= 4U) bytes_copy(address, value, 4U);
}

static void handle_dhcp_response(const unsigned char *payload,
                                 unsigned int length,
                                 const unsigned char source_ip[4])
{
    struct rtl8139_status status;
    const unsigned char *value;
    unsigned int value_length;
    if (length < DHCP_FIXED_SIZE + DHCP_COOKIE_SIZE || payload[0U] != 2U ||
        payload[1U] != 1U || payload[2U] != 6U ||
        read_be32(payload + 4U) != dhcp_transaction_id ||
        read_be32(payload + DHCP_FIXED_SIZE) != DHCP_COOKIE) return;
    rtl8139_get_status(&status);
    if (!bytes_equal(payload + 28U, status.mac, 6U) ||
        !dhcp_find_option(payload, length, DHCP_OPTION_MESSAGE_TYPE,
                          &value, &value_length) || value_length != 1U) return;

    unsigned char message_type = value[0U];
    if (dhcp_wait_state == DHCP_WAIT_OFFER &&
        message_type == DHCP_MESSAGE_OFFER) {
        bytes_copy(dhcp_offered_ip, payload + 16U, 4U);
        bytes_copy(dhcp_server_ip, source_ip, 4U);
        dhcp_read_address_option(payload, length, DHCP_OPTION_SERVER_ID,
                                 dhcp_server_ip);
        bytes_copy(dhcp_offered_mask, netmask, 4U);
        bytes_copy(dhcp_offered_gateway, gateway_ip, 4U);
        bytes_copy(dhcp_offered_dns, dns_server_ip, 4U);
        dhcp_read_address_option(payload, length, DHCP_OPTION_SUBNET,
                                 dhcp_offered_mask);
        dhcp_read_address_option(payload, length, DHCP_OPTION_ROUTER,
                                 dhcp_offered_gateway);
        dhcp_read_address_option(payload, length, DHCP_OPTION_DNS,
                                 dhcp_offered_dns);
        dhcp_offered_lease = 0U;
        if (dhcp_find_option(payload, length, DHCP_OPTION_LEASE,
                             &value, &value_length) && value_length == 4U) {
            dhcp_offered_lease = read_be32(value);
        }
        dhcp_offer_ready = 1;
    } else if (dhcp_wait_state == DHCP_WAIT_ACK &&
               message_type == DHCP_MESSAGE_ACK) {
        if (payload[16U] != 0U || payload[17U] != 0U ||
            payload[18U] != 0U || payload[19U] != 0U) {
            bytes_copy(local_ip, payload + 16U, 4U);
        } else {
            bytes_copy(local_ip, dhcp_offered_ip, 4U);
        }
        bytes_copy(netmask, dhcp_offered_mask, 4U);
        bytes_copy(gateway_ip, dhcp_offered_gateway, 4U);
        bytes_copy(dns_server_ip, dhcp_offered_dns, 4U);
        dhcp_lease_seconds = dhcp_offered_lease;
        if (dhcp_find_option(payload, length, DHCP_OPTION_SUBNET,
                             &value, &value_length) && value_length >= 4U) {
            bytes_copy(netmask, value, 4U);
        }
        if (dhcp_find_option(payload, length, DHCP_OPTION_ROUTER,
                             &value, &value_length) && value_length >= 4U) {
            bytes_copy(gateway_ip, value, 4U);
        }
        if (dhcp_find_option(payload, length, DHCP_OPTION_DNS,
                             &value, &value_length) && value_length >= 4U) {
            bytes_copy(dns_server_ip, value, 4U);
        }
        if (dhcp_find_option(payload, length, DHCP_OPTION_LEASE,
                             &value, &value_length) && value_length == 4U) {
            dhcp_lease_seconds = read_be32(value);
        }
        dhcp_lease_active = 1U;
        neighbor_valid = 0;
        dhcp_ack_ready = 1;
    } else if (dhcp_wait_state == DHCP_WAIT_ACK &&
               message_type == DHCP_MESSAGE_NAK) {
        dhcp_nak_received = 1;
    }
}

static int send_dhcp_message(unsigned char message_type)
{
    struct rtl8139_status status;
    static const unsigned char zero_ip[4] = {0U, 0U, 0U, 0U};
    static const unsigned char broadcast_ip[4] =
        {255U, 255U, 255U, 255U};
    static const unsigned char broadcast_mac[6] =
        {0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU};
    unsigned int offset = DHCP_FIXED_SIZE + DHCP_COOKIE_SIZE;
    rtl8139_get_status(&status);
    if (!status.initialized) return 0;

    bytes_clear(dhcp_packet, sizeof(dhcp_packet));
    dhcp_packet[0U] = 1U;
    dhcp_packet[1U] = 1U;
    dhcp_packet[2U] = 6U;
    write_be32(dhcp_packet + 4U, dhcp_transaction_id);
    write_be16(dhcp_packet + 10U, 0x8000U);
    bytes_copy(dhcp_packet + 28U, status.mac, 6U);
    write_be32(dhcp_packet + DHCP_FIXED_SIZE, DHCP_COOKIE);

    dhcp_packet[offset++] = DHCP_OPTION_MESSAGE_TYPE;
    dhcp_packet[offset++] = 1U;
    dhcp_packet[offset++] = message_type;
    if (message_type == DHCP_MESSAGE_REQUEST) {
        dhcp_packet[offset++] = DHCP_OPTION_REQUESTED_IP;
        dhcp_packet[offset++] = 4U;
        bytes_copy(dhcp_packet + offset, dhcp_offered_ip, 4U);
        offset += 4U;
        dhcp_packet[offset++] = DHCP_OPTION_SERVER_ID;
        dhcp_packet[offset++] = 4U;
        bytes_copy(dhcp_packet + offset, dhcp_server_ip, 4U);
        offset += 4U;
        dhcp_packet[offset++] = DHCP_OPTION_PARAMETER_LIST;
        dhcp_packet[offset++] = 4U;
        dhcp_packet[offset++] = DHCP_OPTION_SUBNET;
        dhcp_packet[offset++] = DHCP_OPTION_ROUTER;
        dhcp_packet[offset++] = DHCP_OPTION_DNS;
        dhcp_packet[offset++] = DHCP_OPTION_LEASE;
    } else {
        dhcp_packet[offset++] = DHCP_OPTION_PARAMETER_LIST;
        dhcp_packet[offset++] = 5U;
        dhcp_packet[offset++] = DHCP_OPTION_SUBNET;
        dhcp_packet[offset++] = DHCP_OPTION_ROUTER;
        dhcp_packet[offset++] = DHCP_OPTION_DNS;
        dhcp_packet[offset++] = DHCP_OPTION_LEASE;
        dhcp_packet[offset++] = DHCP_OPTION_SERVER_ID;
    }
    dhcp_packet[offset++] = 255U;

    return send_udp_packet(zero_ip, broadcast_ip, broadcast_mac,
                           DHCP_CLIENT_PORT, DHCP_SERVER_PORT,
                           dhcp_packet, offset);
}

static int resolve_neighbor(const unsigned char address[4],
                            unsigned char mac[6])
{
    if (neighbor_valid && bytes_equal(address, neighbor_ip, 4U)) {
        bytes_copy(mac, neighbor_mac, 6U);
        return 1;
    }
    if (!send_arp_request(address)) return 0;
    unsigned int start = timer_ticks();
    while ((unsigned int)(timer_ticks() - start) < NET_TIMEOUT_TICKS) {
        network_poll();
        if (neighbor_valid && bytes_equal(address, neighbor_ip, 4U)) {
            bytes_copy(mac, neighbor_mac, 6U);
            return 1;
        }
        __asm__ volatile ("pause");
    }
    return 0;
}

int network_arp_gateway(unsigned char mac[6])
{
    if (mac == 0) return 0;
    return resolve_neighbor(gateway_ip, mac);
}

int network_dhcp(void)
{
    unsigned int start;
    struct rtl8139_status status;
    rtl8139_get_status(&status);
    if (!status.initialized) return 0;
    dhcp_transaction_id = 0x544F0000U ^ timer_ticks();
    dhcp_offer_ready = 0;
    dhcp_ack_ready = 0;
    dhcp_nak_received = 0;
    dhcp_wait_state = DHCP_WAIT_OFFER;
    if (!send_dhcp_message(DHCP_MESSAGE_DISCOVER)) {
        dhcp_wait_state = DHCP_WAIT_NONE;
        return 0;
    }
    start = timer_ticks();
    while ((unsigned int)(timer_ticks() - start) < DHCP_TIMEOUT_TICKS &&
           !dhcp_offer_ready) {
        network_poll();
        __asm__ volatile ("pause");
    }
    if (!dhcp_offer_ready) {
        dhcp_wait_state = DHCP_WAIT_NONE;
        return 0;
    }

    dhcp_ack_ready = 0;
    dhcp_nak_received = 0;
    dhcp_wait_state = DHCP_WAIT_ACK;
    if (!send_dhcp_message(DHCP_MESSAGE_REQUEST)) {
        dhcp_wait_state = DHCP_WAIT_NONE;
        return 0;
    }
    start = timer_ticks();
    while ((unsigned int)(timer_ticks() - start) < DHCP_TIMEOUT_TICKS &&
           !dhcp_ack_ready && !dhcp_nak_received) {
        network_poll();
        __asm__ volatile ("pause");
    }
    dhcp_wait_state = DHCP_WAIT_NONE;
    return dhcp_ack_ready;
}

void network_get_config(struct network_config *config)
{
    if (config == 0) return;
    bytes_copy(config->address, local_ip, 4U);
    bytes_copy(config->netmask, netmask, 4U);
    bytes_copy(config->gateway, gateway_ip, 4U);
    bytes_copy(config->dns_server, dns_server_ip, 4U);
    config->dhcp_lease = dhcp_lease_active;
    config->lease_seconds = dhcp_lease_seconds;
}

int network_socket_open(unsigned short local_port)
{
    if (udp_socket.open || local_port == 0U) return 0;
    udp_socket.open = 1;
    udp_socket.connected = 0;
    udp_socket.receive_ready = 0;
    udp_socket.local_port = local_port;
    udp_socket.remote_port = 0U;
    udp_socket.receive_length = 0U;
    return 1;
}

int network_socket_connect(int socket_id, const unsigned char address[4],
                           unsigned short remote_port)
{
    if (socket_id != 1 || !udp_socket.open || address == 0 ||
        remote_port == 0U) return 0;
    bytes_copy(udp_socket.remote_ip, address, 4U);
    udp_socket.remote_port = remote_port;
    udp_socket.connected = 1;
    udp_socket.receive_ready = 0;
    return 1;
}

int network_socket_send(int socket_id, const unsigned char *data,
                        unsigned int length)
{
    unsigned char hardware[6];
    if (socket_id != 1 || !udp_socket.open || !udp_socket.connected ||
        (length != 0U && data == 0) ||
        length > NETWORK_SOCKET_MAX_PAYLOAD) return -1;
    const unsigned char *next_hop = same_subnet(udp_socket.remote_ip)
        ? udp_socket.remote_ip : gateway_ip;
    if (!resolve_neighbor(next_hop, hardware)) return 0;
    return send_udp_packet(local_ip, udp_socket.remote_ip, hardware,
                           udp_socket.local_port, udp_socket.remote_port,
                           data, length);
}

int network_socket_receive(int socket_id, unsigned char *data,
                           unsigned int capacity, unsigned int timeout_ticks)
{
    if (socket_id != 1 || !udp_socket.open || data == 0 || capacity == 0U) {
        return -1;
    }
    unsigned int start = timer_ticks();
    while (!udp_socket.receive_ready &&
           (unsigned int)(timer_ticks() - start) < timeout_ticks) {
        network_poll();
        __asm__ volatile ("pause");
    }
    if (!udp_socket.receive_ready) return 0;
    if (udp_socket.receive_length > capacity) return -1;
    bytes_copy(data, udp_receive_data, udp_socket.receive_length);
    unsigned int received = udp_socket.receive_length;
    udp_socket.receive_ready = 0;
    udp_socket.receive_length = 0U;
    return (int)received;
}

void network_socket_close(int socket_id)
{
    if (socket_id != 1) return;
    udp_socket.open = 0;
    udp_socket.connected = 0;
    udp_socket.receive_ready = 0;
    udp_socket.local_port = 0U;
    udp_socket.remote_port = 0U;
    udp_socket.receive_length = 0U;
}

static int dns_skip_name(const unsigned char *packet, unsigned int length,
                         unsigned int *offset)
{
    while (*offset < length) {
        unsigned char label = packet[(*offset)++];
        if ((label & 0xC0U) == 0xC0U) {
            if (*offset >= length) return 0;
            ++*offset;
            return 1;
        }
        if ((label & 0xC0U) != 0U) return 0;
        if (label == 0U) return 1;
        if (label > 63U || label > length - *offset) return 0;
        *offset += label;
    }
    return 0;
}

int network_dns_lookup(const char *name, unsigned char address[4])
{
    unsigned int offset = DNS_HEADER_SIZE;
    unsigned int label_start = 0U;
    unsigned int name_length = 0U;
    if (name == 0 || address == 0 || name[0] == '\0') return -1;
    bytes_clear(dns_packet, sizeof(dns_packet));
    dns_query_id = (unsigned short)(dns_query_id + 1U);
    write_be16(dns_packet, dns_query_id);
    write_be16(dns_packet + 2U, 0x0100U);
    write_be16(dns_packet + 4U, 1U);
    for (unsigned int i = 0U; ; ++i) {
        char character = name[i];
        if (character == '.' || character == '\0') {
            unsigned int label_length = i - label_start;
            if (label_length == 0U || label_length > 63U ||
                offset + label_length + 6U > sizeof(dns_packet)) return -1;
            dns_packet[offset++] = (unsigned char)label_length;
            for (unsigned int j = label_start; j < i; ++j) {
                dns_packet[offset++] = (unsigned char)name[j];
            }
            label_start = i + 1U;
            name_length += label_length + 1U;
            if (character == '\0') break;
        }
    }
    if (name_length > 254U) return -1;
    dns_packet[offset++] = 0U;
    write_be16(dns_packet + offset, DNS_TYPE_A);
    offset += 2U;
    write_be16(dns_packet + offset, DNS_CLASS_IN);
    offset += 2U;

    if (!network_socket_open(DNS_LOCAL_PORT) ||
        !network_socket_connect(1, dns_server_ip, DNS_SERVER_PORT)) {
        network_socket_close(1);
        return -1;
    }
    if (network_socket_send(1, dns_packet, offset) <= 0) {
        network_socket_close(1);
        return 0;
    }
    int response_length = network_socket_receive(
        1, dns_packet, sizeof(dns_packet), NET_TIMEOUT_TICKS);
    network_socket_close(1);
    if (response_length < (int)DNS_HEADER_SIZE ||
        read_be16(dns_packet) != dns_query_id ||
        (read_be16(dns_packet + 2U) & 0x8000U) == 0U ||
        (read_be16(dns_packet + 2U) & 0x000FU) != 0U) return 0;

    unsigned int questions = read_be16(dns_packet + 4U);
    unsigned int answers = read_be16(dns_packet + 6U);
    unsigned int packet_size = (unsigned int)response_length;
    offset = DNS_HEADER_SIZE;
    for (unsigned int i = 0U; i < questions; ++i) {
        if (!dns_skip_name(dns_packet, packet_size, &offset) ||
            packet_size - offset < 4U) return -1;
        offset += 4U;
    }
    for (unsigned int i = 0U; i < answers; ++i) {
        if (!dns_skip_name(dns_packet, packet_size, &offset) ||
            packet_size - offset < 10U) return -1;
        unsigned short type = read_be16(dns_packet + offset);
        unsigned short record_class = read_be16(dns_packet + offset + 2U);
        unsigned int data_length = read_be16(dns_packet + offset + 8U);
        offset += 10U;
        if (data_length > packet_size - offset) return -1;
        if (type == DNS_TYPE_A && record_class == DNS_CLASS_IN &&
            data_length == 4U) {
            bytes_copy(address, dns_packet + offset, 4U);
            return 1;
        }
        offset += data_length;
    }
    return 0;
}

int network_ping(const char *destination, unsigned int *elapsed_ticks)
{
    unsigned char target[4];
    unsigned char hardware[6];
    unsigned char icmp[ICMP_ECHO_SIZE];
    if (!parse_ipv4(destination, target) &&
        network_dns_lookup(destination, target) != 1) return -1;

    const unsigned char *next_hop = same_subnet(target) ? target : gateway_ip;
    if (!resolve_neighbor(next_hop, hardware)) return 0;

    icmp[0U] = ICMP_ECHO_REQUEST;
    icmp[1U] = 0U;
    write_be16(icmp + 2U, 0U);
    write_be16(icmp + 4U, active_icmp_id);
    active_icmp_sequence = next_icmp_sequence++;
    write_be16(icmp + 6U, active_icmp_sequence);
    write_be16(icmp + 2U, checksum(icmp, sizeof(icmp)));
    bytes_copy(active_ping_ip, target, 4U);
    active_ping_reply = 0;
    active_ping = 1;
    unsigned int start = timer_ticks();
    int sent = send_ipv4_icmp(target, hardware, ICMP_ECHO_REQUEST, icmp,
                              sizeof(icmp));
    if (!sent) {
        active_ping = 0;
        return -1;
    }
    while ((unsigned int)(timer_ticks() - start) < NET_TIMEOUT_TICKS) {
        network_poll();
        if (active_ping_reply) {
            if (elapsed_ticks != 0) *elapsed_ticks = timer_ticks() - start;
            active_ping = 0;
            return 1;
        }
        __asm__ volatile ("pause");
    }
    active_ping = 0;
    return 0;
}
