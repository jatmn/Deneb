// SPDX-License-Identifier: MPL-2.0
#define _GNU_SOURCE /* memmem */
#define main deneb_mdns_main
#include "../src/mdns_advertiser.c"
#undef main

#include "../../common/tests/fixture_host.h"

#define FIXTURE_SOCKET 9

static const uint8_t cura_query[] = {
    0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0,
    10, '_', 'u', 'l', 't', 'i', 'm', 'a', 'k', 'e', 'r',
    4, '_', 't', 'c', 'p', 5, 'l', 'o', 'c', 'a', 'l', 0, 0, 12, 0, 1,
};
static const uint64_t query_times[] = {
    1250, 1300, 11250, 21250, 27250, 57500, 58250, 67250, 77250, 87250, 146000,
    147250,
};
static uint64_t now;
static size_t query_index;
static bool pending_query;
static int route_reads, address_reads, builds, interface_sets, joins, drops;
static int joined, name_reads;
static struct in_addr outgoing;
static packet_t announced;

static const struct {
    uint64_t when;
    const char *address;
    uint16_t port;
    const char *goodbye; /* The address that is taken back. */
} expected_sends[] = {
    {1000, "192.0.2.1", 5353, NULL},
    {1250, "192.0.2.1", 50321, NULL},
    /* The printer keeps 192.0.2.1, so Cura may still use it: no goodbye. */
    {11000, "198.51.100.1", 5353, NULL},
    {11250, "198.51.100.1", 5353, NULL},
    /* 198.51.100.1 is last seen at 16000. Two other addresses follow. Nothing
     * is sent, not even an answer, until Cura has dropped its connection. */
    {56000, "192.0.2.9", 5353, "198.51.100.1"},
    {58000, "192.0.2.9", 5353, NULL}, /* Not at 57000, when the new name is found. */
    {58250, "192.0.2.9", 50321, NULL},
    {62000, "192.0.2.9", 5353, NULL}, /* Renamed again: at once. */
    /* 192.0.2.10 at 67000, but the known address is back at 77000. */
    {77000, "192.0.2.9", 5353, NULL},
    {77250, "192.0.2.9", 50321, NULL},
    /* 192.0.2.10 again at 82000. The known address comes back at 87000, but on
     * the second interface. */
    {87000, "192.0.2.10", 5353, NULL},
    {87250, "192.0.2.10", 50321, NULL},
    /* No network from 92000 to 145000: Cura dropped the connection long ago. */
    {145000, "192.0.2.20", 5353, "192.0.2.10"},
    {147000, "192.0.2.20", 5353, NULL},
    {147250, "192.0.2.20", 50321, NULL},
};
static size_t sent;

FILE *__wrap_popen(const char *command, const char *mode)
{
    (void)command;
    (void)mode;
    name_reads++;
    return NULL;
}

FILE *__wrap_fopen(const char *path, const char *mode)
{
    static char hostname[] = "Fixture\n", renamed[] = "Renamed\n";
    static char mac[] = "00:11:22:33:44:55\n";
    static char eth_route[] = "Iface Destination Gateway Flags\neth0 00000000 00000000 0001\n";
    static char wifi_route[] = "Iface Destination Gateway Flags\nwlan0 00000000 00000000 0001\n";

    if (strcmp(path, "/proc/net/route") == 0) {
        route_reads++;
        return now < 11000 || now >= 27000 ? fmemopen(eth_route, sizeof(eth_route) - 1, mode) :
                                             fmemopen(wifi_route, sizeof(wifi_route) - 1, mode);
    }
    if (strcmp(path, "/sys/class/net/eth0/address") == 0)
        return fmemopen(mac, sizeof(mac) - 1, mode);
    assert(strcmp(path, "/proc/sys/kernel/hostname") == 0);
    if (now >= 56500 && now < 58500)
        return fmemopen(renamed, sizeof(renamed) - 1, mode);
    return fmemopen(hostname, sizeof(hostname) - 1, mode);
}

int __wrap_getifaddrs(struct ifaddrs **result)
{
    static struct sockaddr_in eth, wifi;
    static struct ifaddrs interfaces[2];
    address_reads++;
    *result = NULL;
    if (now < 1000 || (now >= 26000 && now < 27000) || (now >= 92000 && now < 145000))
        return 0;
    eth.sin_family = wifi.sin_family = AF_INET;
    eth.sin_addr.s_addr = inet_addr(now < 27000 ? "192.0.2.1" :
                                    now >= 67000 && now < 77000 ? "192.0.2.10" :
                                    now >= 82000 && now < 145000 ? "192.0.2.10" :
                                    now < 145000 ? "192.0.2.9" : "192.0.2.20");
    wifi.sin_addr.s_addr = inet_addr(now < 21000 ? "198.51.100.1" :
                                     now < 87000 ? "198.51.100.8" : "192.0.2.9");
    interfaces[1] = (struct ifaddrs){
        .ifa_name = "wlan0", .ifa_flags = IFF_UP, .ifa_addr = (struct sockaddr *)&wifi,
    };
    interfaces[0] = (struct ifaddrs){
        .ifa_next = (now >= 11000 && now < 26000) || now >= 87000 ? &interfaces[1] : NULL,
        .ifa_name = "eth0", .ifa_flags = IFF_UP, .ifa_addr = (struct sockaddr *)&eth,
    };
    *result = &interfaces[0];
    return 0;
}

void __wrap_freeifaddrs(struct ifaddrs *list) { (void)list; }

unsigned int __wrap_if_nametoindex(const char *name)
{
    return strcmp(name, "eth0") == 0 ? 2 : 3;
}

const char *__real_inet_ntop(int family, const void *addr, char *text, socklen_t size);
const char *__wrap_inet_ntop(int family, const void *addr, char *text, socklen_t size)
{
    builds++;
    return __real_inet_ntop(family, addr, text, size);
}

int __wrap_socket(int domain, int type, int protocol)
{
    assert(domain == AF_INET && type == SOCK_DGRAM && protocol == 0);
    return FIXTURE_SOCKET;
}

int __wrap_bind(int fd, const struct sockaddr *addr, socklen_t size)
{
    assert(fd == FIXTURE_SOCKET && size == sizeof(struct sockaddr_in));
    assert(ntohs(((const struct sockaddr_in *)addr)->sin_port) == 5353);
    return 0;
}

int __wrap_fcntl(int fd, int command, ...)
{
    assert(fd == FIXTURE_SOCKET && (command == F_GETFL || command == F_SETFL));
    return 0;
}

int __wrap_close(int fd)
{
    assert(fd == FIXTURE_SOCKET);
    return 0;
}

int __wrap_setsockopt(int fd, int level, int option, const void *value, socklen_t size)
{
    assert(fd == FIXTURE_SOCKET);
    if (level != IPPROTO_IP ||
        (option != IP_ADD_MEMBERSHIP && option != IP_DROP_MEMBERSHIP && option != IP_MULTICAST_IF))
        return 0;

    assert(size == sizeof(struct ip_mreqn));
    const struct ip_mreqn *request = value;
    if (option == IP_ADD_MEMBERSHIP) {
        assert(!joined && request->imr_multiaddr.s_addr == inet_addr("224.0.0.251"));
        assert(request->imr_ifindex == (now >= 11000 && now < 26000 ? 3 : 2));
        joined = request->imr_ifindex;
        joins++;
    } else if (option == IP_DROP_MEMBERSHIP) {
        assert(joined == request->imr_ifindex);
        joined = 0;
        drops++;
    } else {
        assert(joined == request->imr_ifindex && joined > 0);
        outgoing = request->imr_address;
        interface_sets++;
    }
    return 0;
}

int __wrap_clock_gettime(clockid_t clock_id, struct timespec *time)
{
    assert(clock_id == CLOCK_MONOTONIC);
    *time = (struct timespec){now / 1000, (now % 1000) * 1000000};
    return 0;
}

int __wrap_select(int nfds, fd_set *readfds, fd_set *writefds,
                  fd_set *exceptfds, struct timeval *timeout)
{
    assert(writefds == NULL && exceptfds == NULL);
    assert(nfds == (joined ? FIXTURE_SOCKET + 1 : 0));
    uint64_t deadline = now + timeout->tv_sec * 1000 + timeout->tv_usec / 1000;
    assert(deadline > now && deadline - now <= (joined ? 5000 : 1000));
    if (query_index < sizeof(query_times) / sizeof(query_times[0]) &&
        query_times[query_index] <= deadline) {
        assert(readfds && FD_ISSET(FIXTURE_SOCKET, readfds));
        now = query_times[query_index];
        pending_query = true;
        return 1;
    }
    now = deadline;
    if (now >= 149000)
        on_signal(SIGTERM);
    return 0;
}

ssize_t __wrap_recvfrom(int fd, void *data, size_t size, int flags,
                        struct sockaddr *src, socklen_t *srclen)
{
    assert(fd == FIXTURE_SOCKET && size >= sizeof(cura_query) && flags == 0);
    if (!pending_query)
        return -1;

    struct sockaddr_in *address = (struct sockaddr_in *)src;
    *address = (struct sockaddr_in){.sin_family = AF_INET,
        .sin_port = htons(now == 11250 ? 5353 : 50321),
        .sin_addr.s_addr = inet_addr("192.0.2.2")};
    *srclen = sizeof(*address);
    if (now == 1300) {
        memcpy(data, announced.data, announced.len);  /* A response receives no reply. */
        size = announced.len;
    } else {
        memcpy(data, cura_query, sizeof(cura_query));
        size = sizeof(cura_query);
    }
    pending_query = false;
    query_index++;
    return (ssize_t)size;
}

/* All four records must have this lifetime. */
static void check_ttl(const uint8_t *data, size_t size, uint32_t ttl)
{
    size_t at = 12;
    for (int record = 0; record < 4; record++) {
        while (data[at])
            at += data[at] + 1u;
        at += 5; /* The end of the name, the type and the class. */
        assert(at + 6 <= size);
        assert(((uint32_t)data[at] << 24 | (uint32_t)data[at + 1] << 16 |
                (uint32_t)data[at + 2] << 8 | data[at + 3]) == ttl);
        at += 6u + ((size_t)data[at + 4] << 8 | data[at + 5]);
    }
    assert(at == size);
}

ssize_t __wrap_sendto(int fd, const void *data, size_t size, int flags,
                      const struct sockaddr *dst, socklen_t dstlen)
{
    assert(fd == FIXTURE_SOCKET && flags == 0 && dstlen == sizeof(struct sockaddr_in));
    assert(sent < sizeof(expected_sends) / sizeof(expected_sends[0]));
    const struct sockaddr_in *address = (const struct sockaddr_in *)dst;
    assert(now == expected_sends[sent].when && ntohs(address->sin_port) == expected_sends[sent].port);
    assert(address->sin_addr.s_addr == inet_addr(ntohs(address->sin_port) == 5353 ?
                                                 "224.0.0.251" : "192.0.2.2"));
    assert(outgoing.s_addr == inet_addr(expected_sends[sent].address));
    assert(size > 12 && size <= sizeof(announced.data));
    FIXTURE_RESULT(const uint8_t *bytes, data, bytes[2] == 0x84 && bytes[7] == 4);
    const char *goodbye = expected_sends[sent].goodbye;
    in_addr_t told = goodbye ? inet_addr(goodbye) : outgoing.s_addr;
    assert(memcmp(bytes + size - 4, &told, 4) == 0);
    check_ttl(bytes, size, goodbye ? 0 : 120);
    const char *name = now >= 58000 && now < 62000 ? "\x19name=Renamed (Deneb UM2C)" :
                                                   "\x19name=Fixture (Deneb UM2C)";
    assert(memmem(bytes, size, name, strlen(name)));
    assert(memmem(bytes, size, "\x12machine=deneb_um2c", 19));
    assert(memmem(bytes, size, "\x16" "firmware_version=4.0.0", 23));
    if (now % 1000 == 0) {
        memcpy(announced.data, data, size);
        announced.len = size;
    } else {
        assert(size == announced.len && memcmp(data, announced.data, size) == 0);
    }
    sent++;
    return (ssize_t)size;
}

int main(void)
{
    /* What deneb-mdns.init passes while neither setting is saved. */
    assert(setenv("DENEB_MDNS_MACHINE", "", 1) == 0);
    assert(setenv("DENEB_MDNS_FIRMWARE", "", 1) == 0);
    assert(deneb_mdns_main() == 0);
    assert(sent == sizeof(expected_sends) / sizeof(expected_sends[0]));
    assert(address_reads == route_reads);
    assert(route_reads == 74 && joins == 4 && drops == 3);
    assert(interface_sets == 10 && builds == interface_sets + 2); /* Two goodbyes. */
    /* Polling for a new name starts no process. */
    assert(name_reads == 3);
    return 0;
}
