#include "socket_address.h"
#include <arpa/inet.h>
#include <string.h>

bool socket_address_matches_ipv4(const struct sockaddr *local, size_t length, uint32_t expected)
{
    if (!local || !expected || length < offsetof(struct sockaddr, sa_family) + sizeof(local->sa_family)) return false;
    if (local->sa_family == AF_INET && length >= sizeof(struct sockaddr_in)) {
        struct sockaddr_in address;
        memcpy(&address, local, sizeof(address));
        return ntohl(address.sin_addr.s_addr) == expected;
    }
#if !defined(LWIP_IPV6) || LWIP_IPV6
    if (local->sa_family == AF_INET6 && length >= sizeof(struct sockaddr_in6)) {
        struct sockaddr_in6 address;
        memcpy(&address, local, sizeof(address));
        /* lwIP's dual-stack HTTP listener reports IPv4 endpoints as ::ffff:a.b.c.d. */
        static const uint8_t mapped_prefix[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
        const uint8_t *bytes = address.sin6_addr.s6_addr;
        if (memcmp(bytes, mapped_prefix, sizeof(mapped_prefix)) != 0) return false;
        uint32_t ipv4;
        memcpy(&ipv4, bytes + 12, sizeof(ipv4));
        return ntohl(ipv4) == expected;
    }
#endif
    return false;
}
