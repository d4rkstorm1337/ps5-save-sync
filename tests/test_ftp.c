#include "config.h"
#include "remote.h"
#include "net_sock.h"
#include <stdarg.h>
#include "util.h"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

static int g_failed = 0, g_checks = 0;
#define CHECK(cond) do { g_checks++; if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); g_failed++; } } while (0)

typedef struct { char path[512]; bytebuf_t data; int used; } ftp_file_t;
typedef struct { char path[512]; int used; } ftp_dir_t;
typedef struct {
    int listen_fd;
    int port;
    volatile int stop;
    ftp_file_t files[128];
    ftp_dir_t dirs[128];
    pthread_t thread;
} ftp_srv_t;

static ftp_file_t *file_find(ftp_srv_t *s, const char *p) {
    for (int i = 0; i < 128; i++)
        if (s->files[i].used && strcmp(s->files[i].path, p) == 0) return &s->files[i];
    return NULL;
}
static void file_put(ftp_srv_t *s, const char *p, const void *d, size_t n) {
    ftp_file_t *f = file_find(s, p);
    if (!f) {
        for (int i = 0; i < 128; i++) if (!s->files[i].used) { f = &s->files[i]; break; }
        if (!f) return;
        f->used = 1;
        snprintf(f->path, sizeof(f->path), "%s", p);
        bytebuf_init(&f->data);
    }
    bytebuf_clear(&f->data);
    bytebuf_append(&f->data, d, n);
}
static void dir_add(ftp_srv_t *s, const char *p) {
    if (strcmp(p, "/") == 0) return;
    for (int i = 0; i < 128; i++)
        if (s->dirs[i].used && strcmp(s->dirs[i].path, p) == 0) return;
    for (int i = 0; i < 128; i++) if (!s->dirs[i].used) {
        s->dirs[i].used = 1;
        snprintf(s->dirs[i].path, sizeof(s->dirs[i].path), "%s", p);
        return;
    }
}
static int dir_exists(ftp_srv_t *s, const char *p) {
    if (strcmp(p, "/") == 0) return 1;
    for (int i = 0; i < 128; i++)
        if (s->dirs[i].used && strcmp(s->dirs[i].path, p) == 0) return 1;
    return 0;
}

static void sendf(int fd, const char *fmt, ...) {
    char buf[4096];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) net_send_all(fd, buf, (size_t)n);
}

static int read_cmd(int fd, char *line, size_t sz) {
    size_t o = 0;
    for (;;) {
        char c;
        ssize_t n = recv(fd, &c, 1, 0);
        if (n <= 0) return -1;
        if (c == '\n') break;
        if (c == '\r') continue;
        if (o + 1 < sz) line[o++] = c;
    }
    line[o] = 0;
    return 0;
}

static int open_data_listener(int *port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sin.sin_port = 0;
    if (bind(fd, (struct sockaddr *)&sin, sizeof(sin)) != 0) { close(fd); return -1; }
    socklen_t sl = sizeof(sin);
    getsockname(fd, (struct sockaddr *)&sin, &sl);
    *port = ntohs(sin.sin_port);
    listen(fd, 1);
    return fd;
}

static int accept_data(int lfd) {
    if (lfd < 0) return -1;
    struct timeval tv = { .tv_sec = 5, .tv_usec = 0 };
    setsockopt(lfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    int fd = accept(lfd, NULL, NULL);
    return fd;
}

static int mock_data_channel(int *pasv_fd, int *active_valid,
                             struct sockaddr_in *active_addr) {
    if (*active_valid) {
        int dfd = socket(AF_INET, SOCK_STREAM, 0);
        if (dfd >= 0 && connect(dfd, (struct sockaddr *)active_addr, sizeof(*active_addr)) != 0) {
            close(dfd);
            dfd = -1;
        }
        *active_valid = 0;
        return dfd;
    }
    int dfd = accept_data(*pasv_fd);
    if (*pasv_fd >= 0) { close(*pasv_fd); *pasv_fd = -1; }
    return dfd;
}

static void handle_ftp_client(ftp_srv_t *s, int fd) {
    char cwd[512] = "/";
    int pasv_fd = -1;
    struct sockaddr_in active_addr;
    memset(&active_addr, 0, sizeof(active_addr));
    int active_valid = 0;
    char line[1200];
    sendf(fd, "220 mock ftp\r\n");
    while (read_cmd(fd, line, sizeof(line)) == 0) {
        char *sp = strchr(line, ' ');
        char arg[1024] = "";
        if (sp) { *sp = 0; snprintf(arg, sizeof(arg), "%s", sp + 1); }
        if (strcasecmp(line, "USER") == 0) sendf(fd, "331 password\r\n");
        else if (strcasecmp(line, "PASS") == 0) sendf(fd, "230 ok\r\n");
        else if (strcasecmp(line, "TYPE") == 0) sendf(fd, "200 ok\r\n");
        else if (strcasecmp(line, "EPSV") == 0) {
            if (pasv_fd >= 0) close(pasv_fd);
            int port = 0;
            pasv_fd = open_data_listener(&port);
            if (pasv_fd < 0) sendf(fd, "425 no data\r\n");
            else sendf(fd, "229 Entering Extended Passive Mode (|||%d|)\r\n", port);
        } else if (strcasecmp(line, "EPRT") == 0) {
            if (strncmp(arg, "|1|", 3) == 0) {
                const char *p = arg + 3;
                const char *end = strchr(p, '|');
                if (end) {
                    char host[64];
                    size_t hl = (size_t)(end - p);
                    if (hl >= sizeof(host)) hl = sizeof(host) - 1;
                    memcpy(host, p, hl);
                    host[hl] = 0;
                    int port = atoi(end + 1);
                    memset(&active_addr, 0, sizeof(active_addr));
                    active_addr.sin_family = AF_INET;
                    active_addr.sin_port = htons((uint16_t)port);
                    if (inet_pton(AF_INET, host, &active_addr.sin_addr) == 1 && port > 0) {
                        active_valid = 1;
                        sendf(fd, "200 EPRT ok\r\n");
                        continue;
                    }
                }
            }
            sendf(fd, "501 bad EPRT\r\n");
        } else if (strcasecmp(line, "PORT") == 0) {
            int a, b, c, d, p1, p2;
            if (sscanf(arg, "%d,%d,%d,%d,%d,%d", &a, &b, &c, &d, &p1, &p2) == 6) {
                char host[64];
                snprintf(host, sizeof(host), "%d.%d.%d.%d", a & 255, b & 255, c & 255, d & 255);
                memset(&active_addr, 0, sizeof(active_addr));
                active_addr.sin_family = AF_INET;
                active_addr.sin_port = htons((uint16_t)((p1 & 255) * 256 + (p2 & 255)));
                inet_pton(AF_INET, host, &active_addr.sin_addr);
                active_valid = 1;
                sendf(fd, "200 PORT ok\r\n");
            } else {
                sendf(fd, "501 bad PORT\r\n");
            }
        } else if (strcasecmp(line, "MKD") == 0) {
            dir_add(s, arg);
            sendf(fd, "257 created\r\n");
        } else if (strcasecmp(line, "CWD") == 0) {
            if (dir_exists(s, arg)) { snprintf(cwd, sizeof(cwd), "%s", arg); sendf(fd, "250 ok\r\n"); }
            else sendf(fd, "550 no such dir\r\n");
        } else if (strcasecmp(line, "SIZE") == 0) {
            ftp_file_t *f = file_find(s, arg);
            if (f) sendf(fd, "213 %zu\r\n", f->data.len);
            else sendf(fd, "550 not found\r\n");
        } else if (strcasecmp(line, "MLSD") == 0 || strcasecmp(line, "LIST") == 0) {
            sb_t out; sb_init(&out);
            size_t cl = strlen(cwd);
            for (int i = 0; i < 128; i++) {
                ftp_dir_t *d = &s->dirs[i];
                if (!d->used) continue;
                if (strncmp(d->path, cwd, cl) != 0) continue;
                const char *rest = d->path + cl;
                if (*rest == '/') rest++;
                if (!*rest || strchr(rest, '/')) continue;
                if (strcasecmp(line, "MLSD") == 0) sb_printf(&out, "type=dir; %s\r\n", rest);
                else sb_printf(&out, "drwxr-xr-x 1 u g 0 Jan 01 00:00 %s\r\n", rest);
            }
            for (int i = 0; i < 128; i++) {
                ftp_file_t *f = &s->files[i];
                if (!f->used) continue;
                if (cl == 1) {
                    if (f->path[0] != '/') continue;
                } else if (strncmp(f->path, cwd, cl) != 0 || f->path[cl] != '/') continue;
                const char *rest = f->path + (cl == 1 ? 1 : cl + 1);
                if (!*rest || strchr(rest, '/')) continue;
                if (strcasecmp(line, "MLSD") == 0)
                    sb_printf(&out, "type=file;size=%zu; %s\r\n", f->data.len, rest);
                else sb_printf(&out, "-rw-r--r-- 1 u g %zu Jan 01 00:00 %s\r\n", f->data.len, rest);
            }
            int dfd = mock_data_channel(&pasv_fd, &active_valid, &active_addr);
            if (dfd < 0) { sendf(fd, "425 no data\r\n"); sb_free(&out); continue; }
            sendf(fd, "150 listing\r\n");
            if (out.len) net_send_all(dfd, out.data, out.len);
            close(dfd);
            sendf(fd, "226 done\r\n");
            sb_free(&out);
        } else if (strcasecmp(line, "STOR") == 0) {
            int dfd = mock_data_channel(&pasv_fd, &active_valid, &active_addr);
            if (dfd < 0) { sendf(fd, "425 no data\r\n"); continue; }
            sendf(fd, "150 storing\r\n");
            bytebuf_t b; bytebuf_init(&b);
            char buf[4096]; ssize_t n;
            while ((n = recv(dfd, buf, sizeof(buf), 0)) > 0) bytebuf_append(&b, buf, (size_t)n);
            close(dfd);
            file_put(s, arg, b.data, b.len);
            bytebuf_free(&b);
            sendf(fd, "226 done\r\n");
        } else if (strcasecmp(line, "RETR") == 0) {
            ftp_file_t *f = file_find(s, arg);
            if (!f) { sendf(fd, "550 not found\r\n"); continue; }
            int dfd = mock_data_channel(&pasv_fd, &active_valid, &active_addr);
            if (dfd < 0) { sendf(fd, "425 no data\r\n"); continue; }
            sendf(fd, "150 sending\r\n");
            if (f->data.len) net_send_all(dfd, f->data.data, f->data.len);
            close(dfd);
            sendf(fd, "226 done\r\n");
        } else if (strcasecmp(line, "DELE") == 0) {
            ftp_file_t *f = file_find(s, arg);
            if (f) { f->used = 0; bytebuf_free(&f->data); sendf(fd, "250 deleted\r\n"); }
            else sendf(fd, "550 not found\r\n");
        } else if (strcasecmp(line, "QUIT") == 0) {
            sendf(fd, "221 bye\r\n");
            break;
        } else {
            sendf(fd, "502 unsupported\r\n");
        }
    }
    if (pasv_fd >= 0) close(pasv_fd);
    close(fd);
}

static void *ftp_thread(void *arg) {
    ftp_srv_t *s = (ftp_srv_t *)arg;
    while (!s->stop) {
        struct timeval tv = { .tv_sec = 0, .tv_usec = 100000 };
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(s->listen_fd, &rf);
        if (select(s->listen_fd + 1, &rf, NULL, NULL, &tv) > 0) {
            int cfd = accept(s->listen_fd, NULL, NULL);
            if (cfd >= 0) handle_ftp_client(s, cfd);
        }
    }
    return NULL;
}

static void ftp_srv_start(ftp_srv_t *s) {
    memset(s, 0, sizeof(*s));
    s->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(s->listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sin.sin_port = 0;
    bind(s->listen_fd, (struct sockaddr *)&sin, sizeof(sin));
    socklen_t sl = sizeof(sin);
    getsockname(s->listen_fd, (struct sockaddr *)&sin, &sl);
    s->port = ntohs(sin.sin_port);
    listen(s->listen_fd, 1);
    s->stop = 0;
    pthread_create(&s->thread, NULL, ftp_thread, s);
}
static void ftp_srv_stop(ftp_srv_t *s) {
    s->stop = 1;
    pthread_join(s->thread, NULL);
    close(s->listen_fd);
}

static void test_ftp(int active) {
    ftp_srv_t srv;
    ftp_srv_start(&srv);
    remote_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.kind = REMOTE_FTP;
    snprintf(cfg.name, sizeof(cfg.name), "ftp-test");
    snprintf(cfg.url, sizeof(cfg.url), "127.0.0.1");
    cfg.port = srv.port;
    cfg.ftp_active = active;
    snprintf(cfg.username, sizeof(cfg.username), "user");
    snprintf(cfg.password, sizeof(cfg.password), "pass");
    snprintf(cfg.prefix, sizeof(cfg.prefix), "ps5sync");
    remote_t r;
    remote_init(&r, &cfg);
    CHECK(remote_test(&r) == 0);
    const char *data = "contenu-de-test-ftp";
    CHECK(remote_put_bytes(&r, "snapshots/PPSA00001/a.manifest", data, strlen(data)) == 0);
    CHECK(remote_exists(&r, "snapshots/PPSA00001/a.manifest"));
    bytebuf_t out;
    bytebuf_init(&out);
    CHECK(remote_get_bytes(&r, "snapshots/PPSA00001/a.manifest", &out) == 0);
    CHECK(out.len == strlen(data) && memcmp(out.data, data, out.len) == 0);
    bytebuf_free(&out);
    strlist_t keys;
    strlist_init(&keys);
    CHECK(remote_list(&r, "snapshots/", &keys) == 0);
    int found = 0;
    for (int i = 0; i < keys.count; i++)
        if (strcmp(keys.items[i], "snapshots/PPSA00001/a.manifest") == 0) found = 1;
    CHECK(found);
    strlist_free(&keys);
    CHECK(remote_delete(&r, "snapshots/PPSA00001/a.manifest") == 0);
    CHECK(!remote_exists(&r, "snapshots/PPSA00001/a.manifest"));
    remote_close(&r);
    /* mauvais mot de passe non gere par le mock : on verifie surtout le cycle complet */
    ftp_srv_stop(&srv);
}

int main(void) {
    test_ftp(0);
    test_ftp(1);
    printf("test_ftp: %d checks, %d echecs\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
