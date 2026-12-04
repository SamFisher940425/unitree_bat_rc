#include "socket_address.h"
#include <arpa/inet.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(void)
{
    const uint32_t ap = 0xc0a80401, sta = 0xc0a80832;
    struct sockaddr_in v4 = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(ap)};
    assert(socket_address_matches_ipv4((struct sockaddr *)&v4, sizeof(v4), ap));
    assert(!socket_address_matches_ipv4((struct sockaddr *)&v4, sizeof(v4), sta));
    assert(!socket_address_matches_ipv4((struct sockaddr *)&v4, sizeof(v4) - 1, ap));
    assert(!socket_address_matches_ipv4(NULL, sizeof(v4), ap));
    assert(!socket_address_matches_ipv4((struct sockaddr *)&v4, 0, ap));
    assert(!socket_address_matches_ipv4((struct sockaddr *)&v4, sizeof(v4), 0));
    struct sockaddr_in6 v6 = {.sin6_family = AF_INET6};
    assert(inet_pton(AF_INET6, "::ffff:192.168.4.1", &v6.sin6_addr) == 1);
    assert(socket_address_matches_ipv4((struct sockaddr *)&v6, sizeof(v6), ap));
    assert(!socket_address_matches_ipv4((struct sockaddr *)&v6, sizeof(v6), sta));
    assert(!socket_address_matches_ipv4((struct sockaddr *)&v6, sizeof(v4), ap));
    assert(inet_pton(AF_INET6, "::ffff:192.168.8.50", &v6.sin6_addr) == 1);
    assert(!socket_address_matches_ipv4((struct sockaddr *)&v6, sizeof(v6), ap));
    assert(inet_pton(AF_INET6, "fe80::1", &v6.sin6_addr) == 1);
    assert(!socket_address_matches_ipv4((struct sockaddr *)&v6, sizeof(v6), ap));
    assert(inet_pton(AF_INET6, "::192.168.4.1", &v6.sin6_addr) == 1);
    assert(!socket_address_matches_ipv4((struct sockaddr *)&v6, sizeof(v6), ap));
    struct sockaddr unknown = {.sa_family = AF_UNSPEC};
    assert(!socket_address_matches_ipv4(&unknown, sizeof(unknown), ap));

    /* Reproduce a real dual-stack server accepting an IPv4 client, loopback only. */
    int listener = socket(AF_INET6, SOCK_STREAM, 0), only_v6 = 0;
    assert(listener >= 0);
    assert(setsockopt(listener, IPPROTO_IPV6, IPV6_V6ONLY, &only_v6, sizeof(only_v6)) == 0);
    struct sockaddr_in6 bind_address = {.sin6_family = AF_INET6};
    assert(inet_pton(AF_INET6, "::ffff:127.0.0.1", &bind_address.sin6_addr) == 1);
    assert(bind(listener, (struct sockaddr *)&bind_address, sizeof(bind_address)) == 0);
    assert(listen(listener, 1) == 0);
    socklen_t size = sizeof(bind_address);
    assert(getsockname(listener, (struct sockaddr *)&bind_address, &size) == 0);
    int client = socket(AF_INET, SOCK_STREAM, 0);
    assert(client >= 0);
    struct sockaddr_in peer = {.sin_family = AF_INET, .sin_port = bind_address.sin6_port,
                              .sin_addr.s_addr = htonl(0x7f000001)};
    assert(connect(client, (struct sockaddr *)&peer, sizeof(peer)) == 0);
    int accepted = accept(listener, NULL, NULL);
    assert(accepted >= 0);
    struct sockaddr_storage actual = {0};
    size = sizeof(actual);
    assert(getsockname(accepted, (struct sockaddr *)&actual, &size) == 0);
    assert(actual.ss_family == AF_INET6); /* The old AF_INET-only guard would reject this. */
    assert(socket_address_matches_ipv4((struct sockaddr *)&actual, size, 0x7f000001));
    assert(!socket_address_matches_ipv4((struct sockaddr *)&actual, size, ap));
    close(accepted); close(client); close(listener);
    puts("PASS: IPv4 and IPv4-mapped IPv6 endpoints, STA/wrong-family/short-buffer rejection, real loopback dual-stack acceptance");
    return 0;
}
