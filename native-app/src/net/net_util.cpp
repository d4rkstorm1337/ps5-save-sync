// PS5 File Explorer - LAN networking helpers.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/net_util.hpp"
#include "core/lang.hpp"
#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#ifdef __PROSPERO__
extern "C"
{
    int sceNetInit(void);
    int sceNetPoolCreate(const char *name, int size, int flags);
}
#endif

namespace hui::net
{
namespace
{
#ifdef __PROSPERO__
bool g_net_ready = false;
#endif

std::string socket_error(const char *prefix)
{
    return std::string(prefix) + (lang::french() ? " : " : ": ") + std::strerror(errno);
}
} // namespace

void ensure_network()
{
#ifdef __PROSPERO__
    if (g_net_ready)
        return;
    (void)sceNetInit();
    (void)sceNetPoolCreate("dark-explorer", 64 * 1024, 0);
    g_net_ready = true;
#endif
}

bool parse_ipv4(const std::string &host, std::uint32_t &address)
{
    struct in_addr parsed
    {
    };
    if (inet_pton(AF_INET, host.c_str(), &parsed) != 1)
        return false;
    address = parsed.s_addr;
    return true;
}

void set_timeouts(int fd, int seconds)
{
    struct timeval timeout
    {
    };
    timeout.tv_sec = seconds;
    timeout.tv_usec = 0;
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
}

std::string errno_message(const char *prefix)
{
    return socket_error(prefix);
}

int connect_tcp(const std::string &host, int port, int timeout_seconds, std::string &error)
{
    error.clear();
    ensure_network();
    std::uint32_t address = 0;
    if (!parse_ipv4(host, address))
    {
        error = lang::ts("Adresse IP invalide : ", "Invalid IP address: ") + host;
        return -1;
    }
    if (port <= 0 || port > 65535)
    {
        error = lang::t("Port invalide", "Invalid port");
        return -1;
    }
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
    {
        error = socket_error("socket");
        return -1;
    }
    struct sockaddr_in endpoint
    {
    };
#ifdef __PROSPERO__
    endpoint.sin_len = static_cast<unsigned char>(sizeof(endpoint));
#endif
    endpoint.sin_family = AF_INET;
    endpoint.sin_port = htons(static_cast<std::uint16_t>(port));
    endpoint.sin_addr.s_addr = address;

    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0)
        (void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    int result = ::connect(fd, reinterpret_cast<const struct sockaddr *>(&endpoint),
                           sizeof(endpoint));
    if (result != 0 && errno != EINPROGRESS)
    {
        error = socket_error(lang::t("connexion", "connection"));
        ::close(fd);
        return -1;
    }
    if (result != 0)
    {
        struct pollfd item
        {
        };
        item.fd = fd;
        item.events = POLLOUT;
        const int timeout_ms = (timeout_seconds > 0 ? timeout_seconds : 8) * 1000;
        int ready = 0;
        do
        {
            ready = ::poll(&item, 1, timeout_ms);
        } while (ready < 0 && errno == EINTR);
        if (ready <= 0)
        {
            error = ready == 0 ? lang::t("délai de connexion dépassé", "connection timed out")
                               : socket_error(lang::t("connexion", "connection"));
            ::close(fd);
            return -1;
        }
        int pending = 0;
        socklen_t length = sizeof(pending);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &pending, &length) != 0 || pending != 0)
        {
            error = pending != 0 ? std::strerror(pending) : socket_error(lang::t("connexion", "connection"));
            ::close(fd);
            return -1;
        }
    }
    if (flags >= 0)
        (void)fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
    set_timeouts(fd, timeout_seconds > 0 ? timeout_seconds : 15);
    return fd;
}

bool send_all(int fd, const void *data, std::size_t size, std::string &error)
{
    const char *cursor = static_cast<const char *>(data);
    while (size > 0)
    {
        const ssize_t sent = ::send(fd, cursor, size, 0);
        if (sent < 0)
        {
            if (errno == EINTR)
                continue;
            error = socket_error(lang::t("envoi", "send"));
            return false;
        }
        if (sent == 0)
        {
            error = lang::t("connexion fermée", "connection closed");
            return false;
        }
        cursor += sent;
        size -= static_cast<std::size_t>(sent);
    }
    return true;
}

long recv_some(int fd, void *buffer, std::size_t size, std::string &error)
{
    for (;;)
    {
        const ssize_t got = ::recv(fd, buffer, size, 0);
        if (got < 0)
        {
            if (errno == EINTR)
                continue;
            error = socket_error(lang::t("réception", "receive"));
            return -1;
        }
        return static_cast<long>(got);
    }
}
} // namespace hui::net
