// PS5 File Explorer - LAN networking helpers shared by FTP and Samba clients.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace hui::net
{
// Initializes sceNet once on the console (no-op on the host).
void ensure_network();

// Parses a dotted IPv4 address; returns false when it is not numeric.
bool parse_ipv4(const std::string &host, std::uint32_t &address);

// Opens a TCP connection with bounded connect/read/write timeouts.
// Returns the socket descriptor or -1 (with a French error message).
int connect_tcp(const std::string &host, int port, int timeout_seconds, std::string &error);

// Set or update socket send/receive timeouts.
void set_timeouts(int fd, int seconds);

bool send_all(int fd, const void *data, std::size_t size, std::string &error);

// Returns bytes read (>0), 0 on orderly EOF, or -1 on error/timeout.
long recv_some(int fd, void *buffer, std::size_t size, std::string &error);

std::string errno_message(const char *prefix);
} // namespace hui::net
