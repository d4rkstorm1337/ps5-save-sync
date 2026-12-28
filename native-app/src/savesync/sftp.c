#include "sftp.h"
#include "net_sock.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void sftp_set_err(remote_t *r, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r->cfg.last_error, sizeof(r->cfg.last_error), fmt, ap);
    va_end(ap);
}

#ifdef PS5SYNC_LIBSSH2

#include <libssh2.h>
#include <libssh2_sftp.h>
#include <pthread.h>
#include <sys/time.h>

/* Entropie pour mbedTLS sur PS5 : /dev/urandom si disponible, sinon melange
 * horloge/pid/compteur/adresse (pas d'import libScePosixForWebKit). */
int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen) {
    (void)data;
    if (!output) len = 0;
    size_t got = 0;
    FILE *f = fopen("/dev/urandom", "rb");
    if (f) {
        got = fread(output, 1, len, f);
        fclose(f);
    }
    if (got < len) {
        static volatile unsigned long long counter = 0x9e3779b97f4a7c15ULL;
        struct timeval tv;
        gettimeofday(&tv, NULL);
        unsigned long long x = (unsigned long long)tv.tv_sec * 1000003ULL ^
                               (unsigned long long)tv.tv_usec ^
                               ((unsigned long long)getpid() << 32) ^
                               (unsigned long long)(uintptr_t)&tv ^
                               __sync_fetch_and_add(&counter, 0x9e3779b97f4a7c15ULL);
        for (size_t i = got; i < len; i++) {
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            output[i] = (unsigned char)(x >> 24);
        }
    }
    if (olen) *olen = len;
    return 0;
}

typedef struct {
    int fd;
    LIBSSH2_SESSION *session;
    LIBSSH2_SFTP *sftp;
    char base[1024];
} sftp_session_t;

static pthread_once_t g_ssh_once = PTHREAD_ONCE_INIT;
static void sftp_global_init_once(void) {
    (void)libssh2_init(0);
}

static void sftp_drop(remote_t *r) {
    sftp_session_t *s = (sftp_session_t *)r->session;
    if (!s) return;
    if (s->sftp) {
        (void)libssh2_sftp_shutdown(s->sftp);
        s->sftp = NULL;
    }
    if (s->session) {
        (void)libssh2_session_disconnect(s->session, "bye");
        (void)libssh2_session_free(s->session);
        s->session = NULL;
    }
    if (s->fd >= 0) close(s->fd);
    free(s);
    r->session = NULL;
}

static void sftp_lib_error(remote_t *r, const char *what, LIBSSH2_SESSION *session) {
    char *msg = NULL;
    int len = 0;
    int code = session ? libssh2_session_last_error(session, &msg, &len, 0) : -1;
    sftp_set_err(r, "%s : %s (%d)", what, msg && len > 0 ? msg : "erreur SSH", code);
}

static void sftp_path(const char *base, const char *key, char *out, size_t outsz) {
    const char *b = base && base[0] ? base : "/";
    const char *k = key ? key : "";
    if (strcmp(b, "/") == 0) snprintf(out, outsz, "/%s", k);
    else if (k[0]) snprintf(out, outsz, "%s/%s", b, k);
    else snprintf(out, outsz, "%s", b);
}

static void sftp_mkdirs(remote_t *r, sftp_session_t *s, const char *path) {
    (void)r;
    char tmp[1024];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    if (len == 0) return;
    for (size_t i = 1; i < len; i++) {
        if (tmp[i] != '/' && i + 1 != len) continue;
        if (i + 1 == len && tmp[i] != '/') {
            /* dernier composant : traite apres la boucle */
            break;
        }
        tmp[i] = 0;
        if (tmp[0] && strcmp(tmp, "/") != 0) (void)libssh2_sftp_mkdir(s->sftp, tmp, 0755);
        tmp[i] = '/';
    }
    if (len > 0 && strcmp(tmp, "/") != 0) {
        (void)libssh2_sftp_mkdir(s->sftp, tmp, 0755);
    }
}

static int sftp_connect_session(remote_t *r) {
    if (r->session) return 0;
    (void)pthread_once(&g_ssh_once, sftp_global_init_once);
    sftp_session_t *s = xcalloc(1, sizeof(*s));
    s->fd = -1;
    char host[256];
    char base[1024];
    int port = 22;
    remote_parse_endpoint(r->cfg.url, r->cfg.port > 0 ? r->cfg.port : 22, r->cfg.prefix, host, sizeof(host), &port,
                          base, sizeof(base));
    if (!host[0]) {
        sftp_set_err(r, "serveur SFTP requis");
        free(s);
        return -1;
    }
    snprintf(s->base, sizeof(s->base), "%s", base);
    s->fd = net_tcp_connect(host, port);
    if (s->fd < 0) {
        sftp_set_err(r, "connexion SFTP a %s:%d impossible", host, port);
        free(s);
        return -1;
    }
    s->session = libssh2_session_init();
    if (!s->session) {
        sftp_set_err(r, "initialisation SSH impossible");
        close(s->fd);
        free(s);
        return -1;
    }
    libssh2_session_set_blocking(s->session, 1);
    libssh2_session_set_timeout(s->session, 20000);
    if (libssh2_session_handshake(s->session, s->fd) != 0) {
        sftp_lib_error(r, "handshake SSH", s->session);
        libssh2_session_free(s->session);
        close(s->fd);
        free(s);
        return -1;
    }
    const char *user = r->cfg.username[0] ? r->cfg.username : "anonymous";
    const char *pass = r->cfg.password;
    if (libssh2_userauth_password(s->session, user, pass) != 0) {
        sftp_lib_error(r, "authentification SFTP", s->session);
        libssh2_session_disconnect(s->session, "auth failed");
        libssh2_session_free(s->session);
        close(s->fd);
        free(s);
        return -1;
    }
    s->sftp = libssh2_sftp_init(s->session);
    if (!s->sftp) {
        sftp_lib_error(r, "ouverture SFTP", s->session);
        libssh2_session_disconnect(s->session, "sftp failed");
        libssh2_session_free(s->session);
        close(s->fd);
        free(s);
        return -1;
    }
    r->session = s;
    return 0;
}

static int sftp_walk(remote_t *r, sftp_session_t *s, const char *rel, const char *prefix,
                     strlist_t *keys, int depth) {
    if (depth > 32) return -1;
    char dir[1400];
    sftp_path(s->base, rel, dir, sizeof(dir));
    LIBSSH2_SFTP_HANDLE *handle = libssh2_sftp_opendir(s->sftp, dir);
    if (!handle) {
        unsigned long code = libssh2_sftp_last_error(s->sftp);
        if (code == LIBSSH2_FX_NO_SUCH_FILE) return 0;
        sftp_lib_error(r, "SFTP ouverture dossier", s->session);
        return -1;
    }
    strlist_t subdirs;
    strlist_init(&subdirs);
    char name[1024];
    LIBSSH2_SFTP_ATTRIBUTES attrs;
    int rc = 0;
    for (;;) {
        ssize_t n = libssh2_sftp_readdir_ex(handle, name, sizeof(name), NULL, 0, &attrs);
        if (n == 0) break;
        if (n < 0) {
            sftp_lib_error(r, "SFTP lecture dossier", s->session);
            rc = -1;
            break;
        }
        name[n < (ssize_t)sizeof(name) ? n : (ssize_t)sizeof(name) - 1] = 0;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
        char child[1200];
        if (rel[0]) snprintf(child, sizeof(child), "%s/%s", rel, name);
        else snprintf(child, sizeof(child), "%s", name);
        int is_dir = 0;
        if (attrs.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS) {
            is_dir = LIBSSH2_SFTP_S_ISDIR(attrs.permissions);
        } else {
            char full[1400];
            sftp_path(s->base, child, full, sizeof(full));
            LIBSSH2_SFTP_ATTRIBUTES st;
            memset(&st, 0, sizeof(st));
            if (libssh2_sftp_stat(s->sftp, full, &st) == 0) {
                is_dir = (st.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS) &&
                         LIBSSH2_SFTP_S_ISDIR(st.permissions);
            }
        }
        if (is_dir) {
            strlist_add(&subdirs, child);
        } else if (!prefix || !prefix[0] || str_startswith(child, prefix)) {
            strlist_add(keys, child);
        }
    }
    (void)libssh2_sftp_closedir(handle);
    for (int i = 0; rc == 0 && i < subdirs.count; i++)
        rc = sftp_walk(r, s, subdirs.items[i], prefix, keys, depth + 1);
    strlist_free(&subdirs);
    return rc;
}

int sftp_list(remote_t *r, const char *prefix, strlist_t *keys) {
    if (sftp_connect_session(r) != 0) return -1;
    sftp_session_t *s = (sftp_session_t *)r->session;
    int rc = sftp_walk(r, s, "", prefix, keys, 0);
    if (rc != 0) sftp_drop(r);
    return rc;
}

int sftp_exists(remote_t *r, const char *key) {
    if (sftp_connect_session(r) != 0) return 0;
    sftp_session_t *s = (sftp_session_t *)r->session;
    char full[1400];
    sftp_path(s->base, key, full, sizeof(full));
    LIBSSH2_SFTP_ATTRIBUTES attrs;
    memset(&attrs, 0, sizeof(attrs));
    return libssh2_sftp_stat(s->sftp, full, &attrs) == 0;
}

int sftp_get(remote_t *r, const char *key, bytebuf_t *out) {
    if (sftp_connect_session(r) != 0) return -1;
    sftp_session_t *s = (sftp_session_t *)r->session;
    char full[1400];
    sftp_path(s->base, key, full, sizeof(full));
    LIBSSH2_SFTP_HANDLE *handle = libssh2_sftp_open(s->sftp, full, LIBSSH2_FXF_READ, 0);
    if (!handle) {
        sftp_lib_error(r, "SFTP ouverture fichier", s->session);
        return -1;
    }
    char buf[16384];
    int rc = 0;
    for (;;) {
        ssize_t n = libssh2_sftp_read(handle, buf, sizeof(buf));
        if (n > 0) bytebuf_append(out, buf, (size_t)n);
        else if (n == 0) break;
        else {
            sftp_lib_error(r, "SFTP lecture fichier", s->session);
            rc = -1;
            break;
        }
    }
    (void)libssh2_sftp_close(handle);
    return rc;
}

int sftp_put(remote_t *r, const char *key, const void *data, size_t len) {
    if (sftp_connect_session(r) != 0) return -1;
    sftp_session_t *s = (sftp_session_t *)r->session;
    char full[1400], parent[1400];
    sftp_path(s->base, key, full, sizeof(full));
    snprintf(parent, sizeof(parent), "%s", full);
    char *slash = strrchr(parent, '/');
    if (slash && slash != parent) *slash = 0;
    else snprintf(parent, sizeof(parent), "/");
    sftp_mkdirs(r, s, parent);
    LIBSSH2_SFTP_HANDLE *handle = libssh2_sftp_open(
        s->sftp, full,
        LIBSSH2_FXF_WRITE | LIBSSH2_FXF_CREAT | LIBSSH2_FXF_TRUNC, 0644);
    if (!handle) {
        sftp_lib_error(r, "SFTP creation fichier", s->session);
        return -1;
    }
    const char *p = (const char *)data;
    size_t left = len;
    int rc = 0;
    while (left > 0) {
        ssize_t n = libssh2_sftp_write(handle, p, left);
        if (n <= 0) {
            sftp_lib_error(r, "SFTP ecriture fichier", s->session);
            rc = -1;
            break;
        }
        p += n;
        left -= (size_t)n;
    }
    if (libssh2_sftp_close(handle) != 0 && rc == 0) {
        sftp_lib_error(r, "SFTP fermeture fichier", s->session);
        rc = -1;
    }
    return rc;
}

int sftp_delete(remote_t *r, const char *key) {
    if (sftp_connect_session(r) != 0) return -1;
    sftp_session_t *s = (sftp_session_t *)r->session;
    char full[1400];
    sftp_path(s->base, key, full, sizeof(full));
    if (libssh2_sftp_unlink(s->sftp, full) == 0) return 0;
    if (libssh2_sftp_last_error(s->sftp) == LIBSSH2_FX_NO_SUCH_FILE) return 0;
    sftp_lib_error(r, "SFTP suppression fichier", s->session);
    return -1;
}

int sftp_test(remote_t *r) {
    if (sftp_connect_session(r) != 0) return -1;
    sftp_session_t *s = (sftp_session_t *)r->session;
    sftp_mkdirs(r, s, s->base);
    char key[128];
    snprintf(key, sizeof(key), "tmp/.probe-%d", (int)getpid());
    if (sftp_put(r, key, "ok", 2) != 0) return -1;
    return sftp_delete(r, key);
}

void sftp_close(remote_t *r) {
    sftp_drop(r);
}

#else /* build hote sans libssh2 : SFTP non embarque */

int sftp_test(remote_t *r) {
    sftp_set_err(r, "SFTP indisponible dans ce build");
    return -1;
}
int sftp_list(remote_t *r, const char *prefix, strlist_t *keys) {
    (void)prefix;
    (void)keys;
    sftp_set_err(r, "SFTP indisponible dans ce build");
    return -1;
}
int sftp_exists(remote_t *r, const char *key) {
    (void)r;
    (void)key;
    return 0;
}
int sftp_get(remote_t *r, const char *key, bytebuf_t *out) {
    (void)key;
    (void)out;
    sftp_set_err(r, "SFTP indisponible dans ce build");
    return -1;
}
int sftp_put(remote_t *r, const char *key, const void *data, size_t len) {
    (void)key;
    (void)data;
    (void)len;
    sftp_set_err(r, "SFTP indisponible dans ce build");
    return -1;
}
int sftp_delete(remote_t *r, const char *key) {
    (void)key;
    sftp_set_err(r, "SFTP indisponible dans ce build");
    return -1;
}
void sftp_close(remote_t *r) { (void)r; }

#endif
