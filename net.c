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
#define ICMP_ECHO_REPLY 0U
#define ICMP_ECHO_REQUEST 8U

static const unsigned char local_ip[4] = {10U, 0U, 2U, 15U};
static const unsigned char netmask[4] = {255U, 255U, 255U, 0U};
static const unsigned char gateway_ip[4] = {10U, 0U, 2U, 2U};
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

static unsigned short read_be16(const unsigned char *data)
{
    return (unsigned short)(((unsigned short)data[0] << 8) | data[1]);
}

static void write_be16(unsigned char *data, unsigned short value)
{
    data[0] = (unsigned char)(value >> 8);
    data[1] = (unsigned char)value;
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

static int send_ipv4_icmp(const unsigned char destination[4],
                          const unsigned char destination_mac[6],
                          unsigned char icmp_type,
                          const unsigned char *icmp_payload,
                          unsigned int icmp_length)
{
    struct rtl8139_status status;
    unsigned int total_length = IPV4_HEADER_SIZE + icmp_length;
    if (total_length > NET_FRAME_CAPACITY - ETHERNET_HEADER_SIZE ||
        icmp_length < ICMP_ECHO_SIZE) return 0;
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
    ip[9U] = IPV4_PROTOCOL_ICMP;
    write_be16(ip + 10U, 0U);
    bytes_copy(ip + 12U, local_ip, 4U);
    bytes_copy(ip + 16U, destination, 4U);
    write_be16(ip + 10U, checksum(ip, IPV4_HEADER_SIZE));

    unsigned char *icmp = ip + IPV4_HEADER_SIZE;
    bytes_copy(icmp, icmp_payload, icmp_length);
    icmp[0U] = icmp_type;
    icmp[1U] = 0U;
    write_be16(icmp + 2U, 0U);
    write_be16(icmp + 2U, checksum(icmp, icmp_length));
    return rtl8139_transmit(transmit_frame,
                            ETHERNET_HEADER_SIZE + total_length);
}

static void handle_ipv4(const unsigned char *frame, unsigned int length)
{
    if (length < ETHERNET_HEADER_SIZE + IPV4_HEADER_SIZE) return;
    const unsigned char *ip = frame + ETHERNET_HEADER_SIZE;
    unsigned int ihl = (unsigned int)(ip[0U] & 0x0FU) * 4U;
    unsigned int total_length = read_be16(ip + 2U);
    if ((ip[0U] >> 4) != 4U || ihl < IPV4_HEADER_SIZE ||
        total_length < ihl + ICMP_ECHO_SIZE ||
        total_length > length - ETHERNET_HEADER_SIZE ||
        checksum(ip, ihl) != 0U || ip[9U] != IPV4_PROTOCOL_ICMP ||
        !bytes_equal(ip + 16U, local_ip, 4U)) return;

    const unsigned char *icmp = ip + ihl;
    unsigned int icmp_length = total_length - ihl;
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

int network_ping(const char *destination, unsigned int *elapsed_ticks)
{
    unsigned char target[4];
    unsigned char hardware[6];
    unsigned char icmp[ICMP_ECHO_SIZE];
    if (!parse_ipv4(destination, target)) return -1;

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
