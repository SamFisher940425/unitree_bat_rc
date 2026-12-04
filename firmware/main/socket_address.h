#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/socket.h>

/* expected_address is an IPv4 address in host byte order, not a peer/source address. */
bool socket_address_matches_ipv4(const struct sockaddr *local, size_t length, uint32_t expected_address);
