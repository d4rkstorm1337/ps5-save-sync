#include "http.h"
#include "version.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#if defined(__PROSPERO__) && !defined(NATIVE_APP) && !defined(PS5SYNC_UI)

int sceNetInit(void);
int sceNetPoolCreate(const char *, int, int);
int sceNetPoolDestroy(int);
int sceSslInit(size_t);
int sceSslTerm(int);
int sceHttp2Init(int, int, size_t, int);
int sceHttp2Term(int);
int sceHttp2CreateTemplate(int, const char *, int, int);
int sceHttp2DeleteTemplate(int);
int sceHttp2CreateRequestWithURL(int, const char *, const char *, uint64_t);
int sceHttp2DeleteRequest(int);
int sceHttp2SendRequest(int, const void *, size_t);
int sceHttp2SetRequestContentLength(int, uint64_t);
int sceHttp2AddRequestHeader(int, const char *, const char *, uint32_t);
int sceHttp2GetStatusCode(int, int *);
int sceHttp2ReadData(int, void *, size_t);

static int g_net_pool = -1;
static int g_ssl_ctx = -1;
static int g_http_ctx = -1;
static int g_tmpl = -1;

void http_response_init(http_response_t *resp) {
    memset(resp, 0, sizeof(*resp));
    bytebuf_init(&resp->body);
}

void http_response_free(http_response_t *resp) {
    bytebuf_free(&resp->body);
    memset(resp, 0, sizeof(*resp));
}

int http_global_init(void) {
    if (g_tmpl >= 0) return 0;
    int r = sceNetInit();
    if (r != 0 && r != (int)0x80410108) log_line("http: sceNetInit -> 0x%08x", (unsigned)r);
    g_net_pool = sceNetPoolCreate("ps5sync", 64 * 1024, 0);
    if (g_net_pool < 0) { log_line("http: sceNetPoolCreate -> 0x%08x", (unsigned)g_net_pool); return -1; }
    g_ssl_ctx = sceSslInit(256 * 1024);
    if (g_ssl_ctx < 0) { log_line("http: sceSslInit -> 0x%08x", (unsigned)g_ssl_ctx); return -1; }
    g_http_ctx = sceHttp2Init(g_net_pool, g_ssl_ctx, 256 * 1024, 4);
    if (g_http_ctx < 0) { log_line("http: sceHttp2Init -> 0x%08x", (unsigned)g_http_ctx); return -1; }
    g_tmpl = sceHttp2CreateTemplate(g_http_ctx, "ps5sync/" PS5SYNC_VERSION_STR, 3, 1);
    if (g_tmpl < 0) { log_line("http: sceHttp2CreateTemplate -> 0x%08x", (unsigned)g_tmpl); return -1; }
    return 0;
}

void http_global_shutdown(void) {
    if (g_tmpl >= 0) { sceHttp2DeleteTemplate(g_tmpl); g_tmpl = -1; }
    if (g_http_ctx >= 0) { sceHttp2Term(g_http_ctx); g_http_ctx = -1; }
    if (g_ssl_ctx >= 0) { sceSslTerm(g_ssl_ctx); g_ssl_ctx = -1; }
    if (g_net_pool >= 0) { sceNetPoolDestroy(g_net_pool); g_net_pool = -1; }
}

int http_request(const char *method, const char *url, const http_header_t *headers, int n_headers,
                 const void *body, size_t body_len, http_response_t *resp) {
    memset(resp, 0, sizeof(*resp));
    bytebuf_init(&resp->body);
    resp->status = 0;
    if (g_tmpl < 0) {
        snprintf(resp->error, sizeof(resp->error), "HTTP non initialise");
        return -1;
    }
    int req = sceHttp2CreateRequestWithURL(g_tmpl, method, url, (uint64_t)body_len);
    if (req < 0) {
        snprintf(resp->error, sizeof(resp->error), "creation requete HTTP impossible (0x%08x)", (unsigned)req);
        return -1;
    }
    for (int i = 0; i < n_headers; i++) {
        if (strcasecmp(headers[i].name, "connection") == 0) continue;
        if (strcasecmp(headers[i].name, "content-length") == 0) continue;
        int hr = sceHttp2AddRequestHeader(req, headers[i].name, headers[i].value, 0);
        if (hr != 0) log_line("http: header %s refuse (0x%08x)", headers[i].name, (unsigned)hr);
    }
    if (body_len > 0) sceHttp2SetRequestContentLength(req, (uint64_t)body_len);
    int sr = sceHttp2SendRequest(req, body_len ? body : NULL, body_len);
    if (sr != 0) {
        snprintf(resp->error, sizeof(resp->error), "%s %s : envoi impossible (0x%08x)", method, url, (unsigned)sr);
        sceHttp2DeleteRequest(req);
        return -1;
    }
    int status = 0;
    int gr = sceHttp2GetStatusCode(req, &status);
    if (gr != 0) {
        snprintf(resp->error, sizeof(resp->error), "statut HTTP illisible (0x%08x)", (unsigned)gr);
        sceHttp2DeleteRequest(req);
        return -1;
    }
    resp->status = status;
    if (strcasecmp(method, "HEAD") != 0) {
        unsigned char buf[8192];
        for (;;) {
            int n = sceHttp2ReadData(req, buf, sizeof(buf));
            if (n > 0) bytebuf_append(&resp->body, buf, (size_t)n);
            else break;
        }
    }
    sceHttp2DeleteRequest(req);
    return 0;
}

#else /* client HTTP/1.1 simple pour les tests hotes (http://) */

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>

#if defined(NATIVE_APP) || defined(PS5SYNC_UI)
/* En app native PS5, getaddrinfo/fnmatch viennent de libScePosixForWebKit (module non
 * charge -> crash a l'adresse 0). On resout en IPv4 via sceNetResolver (libSceNet). */
extern int sceNetPoolCreate(const char *, int, int);
extern int sceNetPoolDestroy(int);
extern int sceNetResolverCreate(const char *, int, int);
extern int sceNetResolverDestroy(int);
extern int sceNetResolverStartNtoa(int, const char *, struct in_addr *, int, int, int);
#endif

void http_response_init(http_response_t *resp) {
    memset(resp, 0, sizeof(*resp));
    bytebuf_init(&resp->body);
}

void http_response_free(http_response_t *resp) {
    bytebuf_free(&resp->body);
    memset(resp, 0, sizeof(*resp));
}

int http_global_init(void) { return 0; }
void http_global_shutdown(void) {}

static int parse_url(const char *url, char *host, size_t hostsz, int *port, char *path, size_t pathsz) {
    const char *p = strstr(url, "://");
    if (!p) return -1;
    size_t scheme_len = (size_t)(p - url);
    if (scheme_len != 4 || strncasecmp(url, "http", 4) != 0) return -1;
    p += 3;
    const char *slash = strchr(p, '/');
    const char *host_end = slash ? slash : p + strlen(p);
    const char *colon = memchr(p, ':', (size_t)(host_end - p));
    size_t hlen;
    if (colon) {
        hlen = (size_t)(colon - p);
        *port = atoi(colon + 1);
    } else {
        hlen = (size_t)(host_end - p);
        *port = 80;
    }
    if (hlen >= hostsz || *port <= 0) return -1;
    memcpy(host, p, hlen); host[hlen] = 0;
    if (slash) snprintf(path, pathsz, "%s", slash);
    else snprintf(path, pathsz, "/");
    return 0;
}

static int connect_host(const char *host, int port) {
#if defined(NATIVE_APP) || defined(PS5SYNC_UI)
    struct in_addr addr;
    if (inet_pton(AF_INET, host, &addr) != 1) {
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
    struct timeval tv = { .tv_sec = 15, .tv_usec = 0 };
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
                int soerr = 0; socklen_t sl = sizeof(soerr);
                getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &sl);
                if (soerr == 0) cr = 0;
            }
        }
        if (cr == 0) {
            fcntl(fd, F_SETFL, flags);
            struct timeval tv = { .tv_sec = 15, .tv_usec = 0 };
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

static int send_all(int fd, const void *data, size_t len) {
    const unsigned char *p = (const unsigned char *)data;
    while (len > 0) {
        ssize_t n = send(fd, p, len, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        p += n; len -= (size_t)n;
    }
    return 0;
}

int http_request(const char *method, const char *url, const http_header_t *headers, int n_headers,
                 const void *body, size_t body_len, http_response_t *resp) {
    memset(resp, 0, sizeof(*resp));
    bytebuf_init(&resp->body);
    char host[256], path[2048];
    int port = 80;
    if (parse_url(url, host, sizeof(host), &port, path, sizeof(path)) != 0) {
        snprintf(resp->error, sizeof(resp->error), "URL non supportee par le client hote (http:// requis) : %s", url);
        return -1;
    }
    int fd = connect_host(host, port);
    if (fd < 0) {
        snprintf(resp->error, sizeof(resp->error), "connexion a %s:%d impossible", host, port);
        return -1;
    }
    sb_t req; sb_init(&req);
    sb_printf(&req, "%s %s HTTP/1.1\r\n", method, path);
    int has_host = 0, has_conn = 0, has_len = 0;
    for (int i = 0; i < n_headers; i++) {
        if (strcasecmp(headers[i].name, "host") == 0) has_host = 1;
        if (strcasecmp(headers[i].name, "connection") == 0) has_conn = 1;
        if (strcasecmp(headers[i].name, "content-length") == 0) has_len = 1;
        sb_printf(&req, "%s: %s\r\n", headers[i].name, headers[i].value);
    }
    if (!has_host) {
        if (port == 80) sb_printf(&req, "Host: %s\r\n", host);
        else sb_printf(&req, "Host: %s:%d\r\n", host, port);
    }
    if (!has_conn) sb_puts(&req, "Connection: close\r\n");
    if (!has_len && (body_len > 0 || strcmp(method, "PUT") == 0 || strcmp(method, "POST") == 0))
        sb_printf(&req, "Content-Length: %zu\r\n", body_len);
    sb_puts(&req, "\r\n");
    if (send_all(fd, req.data, req.len) != 0 ||
        (body_len > 0 && send_all(fd, body, body_len) != 0)) {
        snprintf(resp->error, sizeof(resp->error), "envoi HTTP impossible");
        sb_free(&req); close(fd);
        return -1;
    }
    sb_free(&req);
    bytebuf_t raw; bytebuf_init(&raw);
    unsigned char buf[8192];
    for (;;) {
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n > 0) bytebuf_append(&raw, buf, (size_t)n);
        else if (n == 0) break;
        else if (errno == EINTR) continue;
        else break;
    }
    close(fd);
    if (raw.len == 0) {
        snprintf(resp->error, sizeof(resp->error), "reponse vide de %s:%d", host, port);
        bytebuf_free(&raw);
        return -1;
    }
    char *sep = strstr((char *)raw.data, "\r\n\r\n");
    if (!sep) {
        snprintf(resp->error, sizeof(resp->error), "reponse HTTP malformee");
        bytebuf_free(&raw);
        return -1;
    }
    size_t hdr_len = (size_t)(sep - (char *)raw.data);
    char *body_start = sep + 4;
    size_t body_avail = raw.len - (hdr_len + 4);
    int status = 0;
    if (sscanf((const char *)raw.data, "HTTP/%*s %d", &status) != 1) {
        snprintf(resp->error, sizeof(resp->error), "ligne de statut HTTP invalide");
        bytebuf_free(&raw);
        return -1;
    }
    resp->status = status;
    int chunked = 0;
    long content_len = -1;
    char *hdr_copy = xmalloc(hdr_len + 1);
    memcpy(hdr_copy, raw.data, hdr_len);
    hdr_copy[hdr_len] = 0;
    char *saveptr = NULL;
    for (char *line = strtok_r(hdr_copy, "\r\n", &saveptr); line; line = strtok_r(NULL, "\r\n", &saveptr)) {
        if (strncasecmp(line, "Transfer-Encoding:", 18) == 0) {
            for (char *c = line + 18; *c; c++) {
                if (strncasecmp(c, "chunked", 7) == 0) { chunked = 1; break; }
            }
        } else if (strncasecmp(line, "Content-Length:", 15) == 0) {
            content_len = atol(line + 15);
        }
    }
    free(hdr_copy);
    if (chunked) {
        char *p = body_start;
        char *end = (char *)raw.data + raw.len;
        while (p < end) {
            char *cl_end = strstr(p, "\r\n");
            if (!cl_end) break;
            long sz = strtol(p, NULL, 16);
            p = cl_end + 2;
            if (sz <= 0) break;
            if (p + sz > end) sz = (long)(end - p);
            bytebuf_append(&resp->body, p, (size_t)sz);
            p += sz;
            if (p + 2 <= end && p[0] == '\r' && p[1] == '\n') p += 2;
        }
    } else {
        size_t take = body_avail;
        if (content_len >= 0 && (size_t)content_len < take) take = (size_t)content_len;
        bytebuf_append(&resp->body, body_start, take);
    }
    bytebuf_free(&raw);
    return 0;
}

#endif
