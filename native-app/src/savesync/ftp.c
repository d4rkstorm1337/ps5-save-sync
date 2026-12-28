#include "ftp.h"
#include "net_sock.h"
#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

typedef struct {
    int fd;
    char host[256];
    int port;
    char base[1024];
    char rbuf[4096];
    size_t rpos;
    size_t rlen;
} ftp_session_t;

static void ftp_set_err(remote_t *r, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r->cfg.last_error, sizeof(r->cfg.last_error), fmt, ap);
    va_end(ap);
}

static void ftp_drop(remote_t *r) {
    ftp_session_t *s = (ftp_session_t *)r->session;
    if (!s) return;
    if (s->fd >= 0) close(s->fd);
    free(s);
    r->session = NULL;
}

static int ftp_read_byte(ftp_session_t *s, char *c) {
    if (s->rpos >= s->rlen) {
        ssize_t n = recv(s->fd, s->rbuf, sizeof(s->rbuf), 0);
        if (n <= 0) return -1;
        s->rlen = (size_t)n;
        s->rpos = 0;
    }
    *c = s->rbuf[s->rpos++];
    return 0;
}

static int ftp_read_line(ftp_session_t *s, char *line, size_t line_sz) {
    size_t o = 0;
    for (;;) {
        char c;
        if (ftp_read_byte(s, &c) != 0) return -1;
        if (c == '\n') break;
        if (c == '\r') continue;
        if (o + 1 < line_sz) line[o++] = c;
    }
    line[o] = 0;
    return 0;
}

static int ftp_read_reply(ftp_session_t *s, char *text, size_t text_sz) {
    char line[1024];
    if (ftp_read_line(s, line, sizeof(line)) != 0) return -1;
    int code = -1;
    if (isdigit((unsigned char)line[0]) && isdigit((unsigned char)line[1]) &&
        isdigit((unsigned char)line[2]))
        code = (line[0] - '0') * 100 + (line[1] - '0') * 10 + (line[2] - '0');
    if (text && text_sz) snprintf(text, text_sz, "%s", line);
    if (code < 0) return -1;
    if (line[3] == '-') {
        for (;;) {
            if (ftp_read_line(s, line, sizeof(line)) != 0) return -1;
            if (text && text_sz) snprintf(text, text_sz, "%s", line);
            if (isdigit((unsigned char)line[0]) && isdigit((unsigned char)line[1]) &&
                isdigit((unsigned char)line[2]) &&
                ((line[0] - '0') * 100 + (line[1] - '0') * 10 + (line[2] - '0')) == code &&
                line[3] == ' ')
                break;
        }
    }
    return code;
}

static int ftp_send_line(ftp_session_t *s, const char *line) {
    char buf[1400];
    int n = snprintf(buf, sizeof(buf), "%s\r\n", line);
    if (n <= 0 || (size_t)n >= sizeof(buf)) return -1;
    return net_send_all(s->fd, buf, (size_t)n);
}

static int ftp_cmd(ftp_session_t *s, char *text, size_t text_sz, const char *fmt, ...) {
    char cmd[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(cmd, sizeof(cmd), fmt, ap);
    va_end(ap);
    if (n <= 0 || (size_t)n >= sizeof(cmd)) return -1;
    if (ftp_send_line(s, cmd) != 0) return -1;
    return ftp_read_reply(s, text, text_sz);
}

static int ftp_connect_session(remote_t *r) {
    if (r->session) return 0;
    ftp_session_t *s = xcalloc(1, sizeof(*s));
    s->fd = -1;
    remote_parse_endpoint(r->cfg.url, r->cfg.port > 0 ? r->cfg.port : 21, r->cfg.prefix, s->host, sizeof(s->host),
                          &s->port, s->base, sizeof(s->base));
    if (!s->host[0]) {
        ftp_set_err(r, "serveur FTP requis");
        free(s);
        return -1;
    }
    s->fd = net_tcp_connect(s->host, s->port);
    if (s->fd < 0) {
        ftp_set_err(r, "connexion FTP a %s:%d impossible", s->host, s->port);
        free(s);
        return -1;
    }
    char text[256];
    int code = ftp_read_reply(s, text, sizeof(text));
    if (code != 220) {
        ftp_set_err(r, "FTP accueil invalide (%d)", code);
        close(s->fd);
        free(s);
        return -1;
    }
    const char *user = r->cfg.username[0] ? r->cfg.username : "anonymous";
    const char *pass = r->cfg.username[0] ? r->cfg.password : "anonymous";
    code = ftp_cmd(s, text, sizeof(text), "USER %s", user);
    if (code == 331 || code == 332) code = ftp_cmd(s, text, sizeof(text), "PASS %s", pass);
    if (code != 230 && code != 202) {
        ftp_set_err(r, "FTP authentification refusee (%d) %s", code, text);
        close(s->fd);
        free(s);
        return -1;
    }
    code = ftp_cmd(s, text, sizeof(text), "TYPE I");
    if (code / 100 != 2) {
        ftp_set_err(r, "FTP TYPE I refuse (%d)", code);
        close(s->fd);
        free(s);
        return -1;
    }
    r->session = s;
    return 0;
}

static int ftp_passive(remote_t *r, ftp_session_t *s) {
    char text[512];
    int code = ftp_cmd(s, text, sizeof(text), "EPSV");
    if (code == 229) {
        const char *p = strstr(text, "|||");
        int port = 0;
        if (p) {
            p += 3;
            while (*p >= '0' && *p <= '9') {
                port = port * 10 + (*p - '0');
                p++;
            }
        }
        if (port > 0 && port <= 65535) {
            int fd = net_tcp_connect(s->host, port);
            if (fd >= 0) return fd;
        }
    }
    code = ftp_cmd(s, text, sizeof(text), "PASV");
    if (code != 227) {
        ftp_set_err(r, "FTP PASV refuse (%d)", code);
        return -1;
    }
    int nums[6];
    int got = 0;
    const char *p = strchr(text, '(');
    if (p) p++;
    else p = text;
    while (*p && got < 6) {
        while (*p && !isdigit((unsigned char)*p)) p++;
        if (!*p || !isdigit((unsigned char)*p)) break;
        int v = 0;
        while (*p >= '0' && *p <= '9') {
            v = v * 10 + (*p - '0');
            p++;
        }
        nums[got++] = v;
    }
    if (got < 6) {
        ftp_set_err(r, "FTP reponse PASV illisible");
        return -1;
    }
    int port = nums[4] * 256 + nums[5];
    int fd = net_tcp_connect(s->host, port);
    if (fd < 0) ftp_set_err(r, "FTP connexion donnees impossible");
    return fd;
}

static int ftp_accept_data(int lfd) {
    if (lfd < 0) return -1;
    fd_set rf;
    FD_ZERO(&rf);
    FD_SET(lfd, &rf);
    struct timeval tv = { .tv_sec = 20, .tv_usec = 0 };
    int sr = select(lfd + 1, &rf, NULL, NULL, &tv);
    if (sr <= 0) return -1;
    return accept(lfd, NULL, NULL);
}

/* Prepare la connexion de donnees : passive (connect immediate) ou active
 * (socket d'ecoute + PORT/EPRT, le serveur se connecte apres la commande). */
static int ftp_data_begin(remote_t *r, ftp_session_t *s, int *listening) {
    *listening = 0;
    if (!r->cfg.ftp_active) return ftp_passive(r, s);
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) {
        ftp_set_err(r, "FTP socket actif impossible");
        return -1;
    }
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = 0;
    if (bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(lfd, 1) != 0) {
        ftp_set_err(r, "FTP mode actif : ecoute impossible");
        close(lfd);
        return -1;
    }
    socklen_t al = sizeof(addr);
    getsockname(lfd, (struct sockaddr *)&addr, &al);
    int lport = ntohs(addr.sin_port);
    struct sockaddr_in ctl;
    socklen_t cl = sizeof(ctl);
    memset(&ctl, 0, sizeof(ctl));
    if (getsockname(s->fd, (struct sockaddr *)&ctl, &cl) != 0 || ctl.sin_family != AF_INET) {
        ftp_set_err(r, "FTP mode actif : adresse locale inconnue");
        close(lfd);
        return -1;
    }
    const unsigned char *ip = (const unsigned char *)&ctl.sin_addr;
    char text[256];
    int code = ftp_cmd(s, text, sizeof(text), "EPRT |1|%u.%u.%u.%u|%d|",
                       ip[0], ip[1], ip[2], ip[3], lport);
    if (code / 100 != 2) {
        code = ftp_cmd(s, text, sizeof(text), "PORT %u,%u,%u,%u,%d,%d",
                       ip[0], ip[1], ip[2], ip[3], lport / 256, lport % 256);
    }
    if (code / 100 != 2) {
        ftp_set_err(r, "FTP mode actif refuse (%d) %s", code, text);
        close(lfd);
        return -1;
    }
    *listening = 1;
    return lfd;
}

static int ftp_data_ready(int fd, int listening) {
    if (!listening) return fd;
    int d = ftp_accept_data(fd);
    close(fd);
    return d;
}

static int ftp_mkdirs(remote_t *r, ftp_session_t *s, const char *path) {
    (void)r;
    char tmp[1024];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    if (len == 0) return 0;
    for (size_t i = 1; i < len; i++) {
        if (tmp[i] != '/') continue;
        tmp[i] = 0;
        if (tmp[0]) {
            char text[128];
            (void)ftp_cmd(s, text, sizeof(text), "MKD %s", tmp);
        }
        tmp[i] = '/';
    }
    if (tmp[0] && strcmp(tmp, "/") != 0) {
        char text[128];
        (void)ftp_cmd(s, text, sizeof(text), "MKD %s", tmp);
    }
    return 0;
}

static void ftp_full_path(ftp_session_t *s, const char *key, char *out, size_t outsz) {
    const char *base = s->base[0] ? s->base : "/";
    const char *k = key ? key : "";
    while (base[0] && base[strlen(base) - 1] == '/' && strcmp(base, "/") != 0) {
        /* base deja normalisee */
        break;
    }
    if (strcmp(base, "/") == 0) snprintf(out, outsz, "/%s", k);
    else snprintf(out, outsz, "%s/%s", base, k);
}

/* Tente MLSD puis LIST dans le repertoire courant. Retourne 1 si absent. */
static int ftp_fetch_listing(remote_t *r, ftp_session_t *s, const char *dir,
                             bytebuf_t *out, int *used_mlsd) {
    char text[256];
    int code = ftp_cmd(s, text, sizeof(text), "CWD %s", dir);
    if (code == 550 || code == 450 || code == 530) return 1;
    if (code / 100 != 2) {
        ftp_set_err(r, "FTP CWD %s refuse (%d)", dir, code);
        return -1;
    }
    for (int attempt = 0; attempt < 2; attempt++) {
        int listening = 0;
        int dfd = ftp_data_begin(r, s, &listening);
        if (dfd < 0) return -1;
        const char *cmd = attempt == 0 ? "MLSD" : "LIST";
        if (ftp_send_line(s, cmd) != 0) {
            close(dfd);
            return -1;
        }
        code = ftp_read_reply(s, text, sizeof(text));
        if (code >= 400) {
            close(dfd);
            if (attempt == 0 && (code == 500 || code == 501 || code == 502 || code == 504))
                continue;
            ftp_set_err(r, "FTP %s refuse (%d)", cmd, code);
            return -1;
        }
        if (code != 125 && code != 150) {
            close(dfd);
            ftp_set_err(r, "FTP %s : reponse %d", cmd, code);
            return -1;
        }
        dfd = ftp_data_ready(dfd, listening);
        if (dfd < 0) {
            ftp_set_err(r, "FTP %s : connexion de donnees impossible", cmd);
            return -1;
        }
        bytebuf_clear(out);
        char buf[4096];
        int rerr = 0;
        for (;;) {
            ssize_t n = recv(dfd, buf, sizeof(buf), 0);
            if (n > 0) {
                bytebuf_append(out, buf, (size_t)n);
            } else if (n == 0) {
                break;
            } else {
                if (errno == EINTR) continue;
                rerr = 1;
                break;
            }
        }
        close(dfd);
        code = ftp_read_reply(s, text, sizeof(text));
        if (rerr || code / 100 != 2) {
            ftp_set_err(r, "FTP %s interrompu (%d)", cmd, code);
            return -1;
        }
        *used_mlsd = attempt == 0;
        return 0;
    }
    return -1;
}

static int ftp_walk(remote_t *r, ftp_session_t *s, const char *rel, const char *prefix,
                    strlist_t *keys, int depth) {
    if (depth > 32) return -1;
    char base[1024];
    snprintf(base, sizeof(base), "%s", s->base[0] ? s->base : "/");
    char dir[1300];
    if (rel[0]) {
        if (strcmp(base, "/") == 0) snprintf(dir, sizeof(dir), "/%s", rel);
        else snprintf(dir, sizeof(dir), "%s/%s", base, rel);
    } else {
        snprintf(dir, sizeof(dir), "%s", base);
    }
    bytebuf_t data;
    bytebuf_init(&data);
    int mlsd = 0;
    int rc = ftp_fetch_listing(r, s, dir, &data, &mlsd);
    if (rc == 1) {
        bytebuf_free(&data);
        return 0; /* repertoire absent : liste vide */
    }
    if (rc != 0) {
        bytebuf_free(&data);
        return -1;
    }
    strlist_t subdirs;
    strlist_init(&subdirs);
    char *text = (char *)data.data;
    size_t tlen = data.len;
    size_t pos = 0;
    while (pos < tlen) {
        size_t end = pos;
        while (end < tlen && text[end] != '\n') end++;
        size_t len = end - pos;
        if (len > 0 && text[pos + len - 1] == '\r') len--;
        if (len >= sizeof(char) * 2048) len = 2047;
        char line[2048];
        memcpy(line, text + pos, len);
        line[len] = 0;
        pos = end + 1;
        if (!line[0]) continue;
        int is_dir = 0;
        const char *name = NULL;
        if (mlsd) {
            if (strstr(line, "type=cdir;") || strstr(line, "type=pdir;")) continue;
            is_dir = strstr(line, "type=dir;") != NULL;
            char *semi = strrchr(line, ';');
            if (!semi) continue;
            name = semi + 1;
            while (*name == ' ') name++;
        } else {
            if (line[0] == 'd') is_dir = 1;
            else if (line[0] != '-') {
                if (strncasecmp(line, "total", 5) == 0) continue;
                continue;
            }
            char *p = line;
            for (int tok = 0; tok < 8; tok++) {
                while (*p == ' ') p++;
                if (!*p) break;
                while (*p && *p != ' ') p++;
            }
            while (*p == ' ') p++;
            name = p;
        }
        if (!name || !name[0]) continue;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
        char child[1200];
        if (rel[0]) snprintf(child, sizeof(child), "%s/%s", rel, name);
        else snprintf(child, sizeof(child), "%s", name);
        if (is_dir) {
            strlist_add(&subdirs, child);
        } else if (!prefix || !prefix[0] || str_startswith(child, prefix)) {
            strlist_add(keys, child);
        }
    }
    for (int i = 0; i < subdirs.count; i++) {
        if (ftp_walk(r, s, subdirs.items[i], prefix, keys, depth + 1) != 0) {
            strlist_free(&subdirs);
            bytebuf_free(&data);
            return -1;
        }
    }
    strlist_free(&subdirs);
    bytebuf_free(&data);
    return 0;
}

int ftp_list(remote_t *r, const char *prefix, strlist_t *keys) {
    if (ftp_connect_session(r) != 0) return -1;
    ftp_session_t *s = (ftp_session_t *)r->session;
    int rc = ftp_walk(r, s, "", prefix, keys, 0);
    if (rc != 0) ftp_drop(r);
    return rc;
}

int ftp_exists(remote_t *r, const char *key) {
    if (ftp_connect_session(r) != 0) return 0;
    ftp_session_t *s = (ftp_session_t *)r->session;
    char full[1400], text[256];
    ftp_full_path(s, key, full, sizeof(full));
    int code = ftp_cmd(s, text, sizeof(text), "SIZE %s", full);
    if (code < 0) {
        ftp_drop(r);
        return 0;
    }
    return code == 213;
}

int ftp_get(remote_t *r, const char *key, bytebuf_t *out) {
    if (ftp_connect_session(r) != 0) return -1;
    ftp_session_t *s = (ftp_session_t *)r->session;
    char full[1400], text[256];
    ftp_full_path(s, key, full, sizeof(full));
    int listening = 0;
    int dfd = ftp_data_begin(r, s, &listening);
    if (dfd < 0) {
        ftp_drop(r);
        return -1;
    }
    int code = ftp_cmd(s, text, sizeof(text), "RETR %s", full);
    if (code != 125 && code != 150) {
        close(dfd);
        ftp_set_err(r, "FTP RETR %s refuse (%d)", full, code);
        return -1;
    }
    dfd = ftp_data_ready(dfd, listening);
    if (dfd < 0) {
        ftp_set_err(r, "FTP RETR %s : donnees indisponibles", full);
        ftp_drop(r);
        return -1;
    }
    char buf[8192];
    int err = 0;
    for (;;) {
        ssize_t n = recv(dfd, buf, sizeof(buf), 0);
        if (n > 0) {
            bytebuf_append(out, buf, (size_t)n);
        } else if (n == 0) {
            break;
        } else {
            if (errno == EINTR) continue;
            err = 1;
            break;
        }
    }
    close(dfd);
    code = ftp_read_reply(s, text, sizeof(text));
    if (err || code / 100 != 2) {
        ftp_set_err(r, "FTP RETR %s interrompu (%d)", full, code);
        ftp_drop(r);
        return -1;
    }
    return 0;
}

int ftp_put(remote_t *r, const char *key, const void *data, size_t len) {
    if (ftp_connect_session(r) != 0) return -1;
    ftp_session_t *s = (ftp_session_t *)r->session;
    char full[1400], parent[1400], text[256];
    ftp_full_path(s, key, full, sizeof(full));
    snprintf(parent, sizeof(parent), "%s", full);
    char *slash = strrchr(parent, '/');
    if (slash && slash != parent) *slash = 0;
    else snprintf(parent, sizeof(parent), "/");
    ftp_mkdirs(r, s, parent);
    int listening = 0;
    int dfd = ftp_data_begin(r, s, &listening);
    if (dfd < 0) {
        ftp_drop(r);
        return -1;
    }
    int code = ftp_cmd(s, text, sizeof(text), "STOR %s", full);
    if (code != 125 && code != 150) {
        close(dfd);
        ftp_set_err(r, "FTP STOR %s refuse (%d)", full, code);
        return -1;
    }
    dfd = ftp_data_ready(dfd, listening);
    if (dfd < 0) {
        ftp_set_err(r, "FTP STOR %s : donnees indisponibles", full);
        ftp_drop(r);
        return -1;
    }
    int err = net_send_all(dfd, data, len);
    close(dfd);
    code = ftp_read_reply(s, text, sizeof(text));
    if (err != 0 || code / 100 != 2) {
        ftp_set_err(r, "FTP STOR %s interrompu (%d)", full, code);
        ftp_drop(r);
        return -1;
    }
    return 0;
}

int ftp_delete(remote_t *r, const char *key) {
    if (ftp_connect_session(r) != 0) return -1;
    ftp_session_t *s = (ftp_session_t *)r->session;
    char full[1400], text[256];
    ftp_full_path(s, key, full, sizeof(full));
    int code = ftp_cmd(s, text, sizeof(text), "DELE %s", full);
    if (code == 250 || code == 200 || code == 550) return 0;
    ftp_set_err(r, "FTP DELE %s refuse (%d)", full, code);
    return -1;
}

int ftp_test(remote_t *r) {
    if (ftp_connect_session(r) != 0) return -1;
    ftp_session_t *s = (ftp_session_t *)r->session;
    ftp_mkdirs(r, s, s->base[0] ? s->base : "/");
    char key[128];
    snprintf(key, sizeof(key), "tmp/.probe-%d", (int)getpid());
    if (ftp_put(r, key, "ok", 2) != 0) return -1;
    ftp_delete(r, key);
    return 0;
}

void ftp_close(remote_t *r) {
    ftp_session_t *s = (ftp_session_t *)r->session;
    if (!s) return;
    if (s->fd >= 0) {
        (void)net_send_all(s->fd, "QUIT\r\n", 6);
        close(s->fd);
    }
    free(s);
    r->session = NULL;
}
