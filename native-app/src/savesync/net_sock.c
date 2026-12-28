#include "net_sock.h"
#include "version.h"
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#if defined(NATIVE_APP) || defined(PS5SYNC_UI)
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#if defined(__PROSPERO__)
int sceNetPoolCreate(const char *, int, int);
int sceNetPoolDestroy(int);
int sceNetResolverCreate(const char *, int, int);
int sceNetResolverDestroy(int);
int sceNetResolverStartNtoa(int, const char *, void *, int, int, int);
#endif
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#endif

int net_tcp_connect(const char *host, int port) {
#if defined(NATIVE_APP) || defined(PS5SYNC_UI)
    struct in_addr addr;
    if (inet_pton(AF_INET, host, &addr) != 1) {
#if defined(__PROSPERO__)
        int pool = sceNetPoolCreate("ps5sync_dns", 16 * 1024, 0);
        if (pool < 0) return -1;
        int ok = -1;
        int resolver = sceNetResolverCreate("ps5sync_dns", pool, 0);
        if (resolver >= 0) {
            if (sceNetResolverStartNtoa(resolver, host, &addr, 5000000, 2, 0) >= 0) ok = 0;
            sceNetResolverDestroy(resolver);
        }
        sceNetPoolDestroy(pool);
        if (ok != 0) return -1;
#else
        return -1;
#endif
    }
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_len = (uint8_t)sizeof(sin);
    sin.sin_family = AF_INET;
    sin.sin_port = htons((uint16_t)port);
    sin.sin_addr = addr;
    if (connect(fd, (struct sockaddr *)&sin, sizeof(sin)) != 0) {
        close(fd);
        return -1;
    }
    struct timeval tv = { .tv_sec = 20, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    return fd;
#else
    char portstr[16];
    snprintf(portstr, sizeof(portstr), "%d", port);
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, portstr, &hints, &res) != 0) return -1;
    int fd = -1;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) continue;
        int flags = fcntl(fd, F_GETFL, 0);
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        int cr = connect(fd, ai->ai_addr, ai->ai_addrlen);
        if (cr != 0 && errno == EINPROGRESS) {
            struct pollfd pfd = { .fd = fd, .events = POLLOUT };
            if (poll(&pfd, 1, 10000) > 0) {
                int soerr = 0;
                socklen_t sl = sizeof(soerr);
                getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &sl);
                if (soerr == 0) cr = 0;
            }
        }
        if (cr == 0) {
            fcntl(fd, F_SETFL, flags);
            struct timeval tv = { .tv_sec = 20, .tv_usec = 0 };
            setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            break;
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    return fd;
#endif
}

int net_send_all(int fd, const void *data, size_t len) {
    const unsigned char *p = (const unsigned char *)data;
    while (len > 0) {
        ssize_t n = send(fd, p, len, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

void remote_parse_endpoint(const char *url, int default_port, const char *prefix,
                           char *host, size_t hostsz, int *port, char *base, size_t basesz) {
    if (host && hostsz) host[0] = 0;
    if (base && basesz) base[0] = '/';
    if (port) *port = default_port;
    if (!url) url = "";
    const char *p = strstr(url, "://");
    if (p) p += 3;
    else p = url;
    while (*p == '/') p++;
    const char *host_start = p;
    while (*p && *p != ':' && *p != '/') p++;
    size_t hlen = (size_t)(p - host_start);
    if (host && hostsz) {
        if (hlen >= hostsz) hlen = hostsz - 1;
        memcpy(host, host_start, hlen);
        host[hlen] = 0;
    }
    if (port && *p == ':') {
        p++;
        int v = 0;
        int any = 0;
        while (*p >= '0' && *p <= '9') {
            v = v * 10 + (*p - '0');
            p++;
            any = 1;
        }
        if (any && v > 0 && v <= 65535) *port = v;
    }
    if (base && basesz) {
        if (*p == '/') {
            snprintf(base, basesz, "%s", p);
        } else if (prefix && prefix[0]) {
            if (prefix[0] == '/') snprintf(base, basesz, "%s", prefix);
            else snprintf(base, basesz, "/%s", prefix);
        } else {
            snprintf(base, basesz, "/");
        }
        size_t bl = strlen(base);
        while (bl > 1 && base[bl - 1] == '/') base[--bl] = 0;
    }
}
