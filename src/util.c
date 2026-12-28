#include "util.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#if defined(__PROSPERO__) && !defined(NATIVE_APP) && !defined(PS5SYNC_UI)
#include <ps5/klog.h>
#endif

static pthread_mutex_t g_log_mutex = PTHREAD_MUTEX_INITIALIZER;
#if defined(NATIVE_APP) || defined(PS5SYNC_UI)
static pthread_mutex_t g_time_mutex = PTHREAD_MUTEX_INITIALIZER;
#endif
static FILE *g_log_file = NULL;

static void safe_gmtime(time_t t, struct tm *out) {
#if defined(NATIVE_APP) || defined(PS5SYNC_UI)
    pthread_mutex_lock(&g_time_mutex);
    struct tm *p = gmtime(&t);
    if (p) *out = *p; else memset(out, 0, sizeof(*out));
    pthread_mutex_unlock(&g_time_mutex);
#else
    gmtime_r(&t, out);
#endif
}

static void safe_localtime(time_t t, struct tm *out) {
#if defined(NATIVE_APP) || defined(PS5SYNC_UI)
    pthread_mutex_lock(&g_time_mutex);
    struct tm *p = localtime(&t);
    if (p) *out = *p; else memset(out, 0, sizeof(*out));
    pthread_mutex_unlock(&g_time_mutex);
#else
    localtime_r(&t, out);
#endif
}

void *xmalloc(size_t size) {
    void *p = malloc(size ? size : 1);
    if (!p) { fprintf(stderr, "ps5sync: out of memory\n"); abort(); }
    return p;
}

void *xcalloc(size_t n, size_t size) {
    void *p = calloc(n ? n : 1, size ? size : 1);
    if (!p) { fprintf(stderr, "ps5sync: out of memory\n"); abort(); }
    return p;
}

void *xrealloc(void *ptr, size_t size) {
    void *p = realloc(ptr, size ? size : 1);
    if (!p) { fprintf(stderr, "ps5sync: out of memory\n"); abort(); }
    return p;
}

char *xstrdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char *p = xmalloc(n);
    memcpy(p, s, n);
    return p;
}

void sb_init(sb_t *sb) { memset(sb, 0, sizeof(*sb)); }

void sb_free(sb_t *sb) {
    free(sb->data);
    memset(sb, 0, sizeof(*sb));
}

void sb_clear(sb_t *sb) {
    sb->len = 0;
    if (sb->data) sb->data[0] = 0;
}

static int sb_reserve(sb_t *sb, size_t extra) {
    if (sb->len + extra + 1 <= sb->cap) return 0;
    size_t cap = sb->cap ? sb->cap * 2 : 256;
    while (cap < sb->len + extra + 1) cap *= 2;
    sb->data = xrealloc(sb->data, cap);
    sb->cap = cap;
    return 0;
}

int sb_append(sb_t *sb, const void *data, size_t len) {
    sb_reserve(sb, len);
    memcpy(sb->data + sb->len, data, len);
    sb->len += len;
    sb->data[sb->len] = 0;
    return 0;
}

int sb_puts(sb_t *sb, const char *s) {
    return sb_append(sb, s, strlen(s));
}

int sb_printf(sb_t *sb, const char *fmt, ...) {
    /* Evite vsnprintf(NULL, 0, ...) : certains libc PS5 n'aiment pas s=NULL. */
    char tmp[1024];
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n < 0) { va_end(ap2); return -1; }
    if ((size_t)n < sizeof(tmp)) {
        sb_append(sb, tmp, (size_t)n);
        va_end(ap2);
        return 0;
    }
    sb_reserve(sb, (size_t)n);
    vsnprintf(sb->data + sb->len, (size_t)n + 1, fmt, ap2);
    va_end(ap2);
    sb->len += (size_t)n;
    return 0;
}

void strlist_init(strlist_t *list) { memset(list, 0, sizeof(*list)); }

void strlist_free(strlist_t *list) {
    for (int i = 0; i < list->count; i++) free(list->items[i]);
    free(list->items);
    memset(list, 0, sizeof(*list));
}

void strlist_clear(strlist_t *list) {
    for (int i = 0; i < list->count; i++) free(list->items[i]);
    list->count = 0;
}

int strlist_add(strlist_t *list, const char *value) {
    if (list->count >= list->cap) {
        list->cap = list->cap ? list->cap * 2 : 16;
        list->items = xrealloc(list->items, (size_t)list->cap * sizeof(char *));
    }
    list->items[list->count++] = xstrdup(value);
    return 0;
}

int strlist_contains(const strlist_t *list, const char *value) {
    for (int i = 0; i < list->count; i++) {
        if (strcmp(list->items[i], value) == 0) return 1;
    }
    return 0;
}

static int cmp_strptr(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

void strlist_sort(strlist_t *list) {
    if (list->count > 1) qsort(list->items, (size_t)list->count, sizeof(char *), cmp_strptr);
}

void bytebuf_init(bytebuf_t *buf) { memset(buf, 0, sizeof(*buf)); }

void bytebuf_free(bytebuf_t *buf) {
    free(buf->data);
    memset(buf, 0, sizeof(*buf));
}

void bytebuf_clear(bytebuf_t *buf) { buf->len = 0; }

int bytebuf_append(bytebuf_t *buf, const void *data, size_t len) {
    if (buf->len + len + 1 > buf->cap) {
        size_t cap = buf->cap ? buf->cap * 2 : 1024;
        while (cap < buf->len + len + 1) cap *= 2;
        buf->data = xrealloc(buf->data, cap);
        buf->cap = cap;
    }
    if (len) memcpy(buf->data + buf->len, data, len);
    buf->len += len;
    buf->data[buf->len] = 0;
    return 0;
}

long long now_sec(void) { return (long long)time(NULL); }

long long now_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (long long)tv.tv_sec * 1000LL + tv.tv_usec / 1000;
}

long long now_us(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (long long)tv.tv_sec * 1000000LL + tv.tv_usec;
}

void format_iso(long long epoch, char *out, size_t outsz) {
    time_t t = (time_t)epoch;
    struct tm tm;
    safe_gmtime(t, &tm);
    strftime(out, outsz, "%Y-%m-%dT%H:%M:%SZ", &tm);
}

void format_local_hhmm(long long epoch, char *out, size_t outsz) {
    time_t t = (time_t)epoch;
    struct tm tm;
    safe_localtime(t, &tm);
    snprintf(out, outsz, "%02d/%02d %02d:%02d", tm.tm_mday, tm.tm_mon + 1, tm.tm_hour, tm.tm_min);
}

void format_amz_dates(long long epoch, char *amz, size_t amzsz, char *datestamp, size_t dssz) {
    time_t t = (time_t)epoch;
    struct tm tm;
    safe_gmtime(t, &tm);
    strftime(amz, amzsz, "%Y%m%dT%H%M%SZ", &tm);
    strftime(datestamp, dssz, "%Y%m%d", &tm);
}

void log_init(const char *path) {
    pthread_mutex_lock(&g_log_mutex);
    if (g_log_file) { fclose(g_log_file); g_log_file = NULL; }
    if (path) {
        char dir[PS5SYNC_PATH_MAX];
        snprintf(dir, sizeof(dir), "%s", path);
        char *slash = strrchr(dir, '/');
        if (slash) { *slash = 0; if (dir[0]) mkdir_p(dir, 0755); }
        g_log_file = fopen(path, "a");
    }
    pthread_mutex_unlock(&g_log_mutex);
}

void log_line(const char *fmt, ...) {
    char buf[2048];
    va_list ap;
    struct timeval tv;
    struct tm tm;
    gettimeofday(&tv, NULL);
    safe_localtime(tv.tv_sec, &tm);
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    pthread_mutex_lock(&g_log_mutex);
    fprintf(stdout, "[%02d:%02d:%02d.%03d] %s\n", tm.tm_hour, tm.tm_min, tm.tm_sec,
            (int)(tv.tv_usec / 1000), buf);
    fflush(stdout);
    if (g_log_file) {
        fprintf(g_log_file, "[%02d:%02d:%02d.%03d] %s\n", tm.tm_hour, tm.tm_min, tm.tm_sec,
                (int)(tv.tv_usec / 1000), buf);
        fflush(g_log_file);
    }
    pthread_mutex_unlock(&g_log_mutex);
#if defined(__PROSPERO__) && !defined(NATIVE_APP) && !defined(PS5SYNC_UI)
    klog_printf("[PS5SaveSync] %s\n", buf);
#endif
}

void log_close(void) {
    pthread_mutex_lock(&g_log_mutex);
    if (g_log_file) { fclose(g_log_file); g_log_file = NULL; }
    pthread_mutex_unlock(&g_log_mutex);
}

typedef struct { char reserved[45]; char message[3075]; } notify_request_t;

void ps5_notify(const char *fmt, ...) {
#if defined(__PROSPERO__) && !defined(PS5SYNC_UI)
    notify_request_t req;
    va_list ap;
    memset(&req, 0, sizeof(req));
    va_start(ap, fmt);
    vsnprintf(req.message, sizeof(req.message), fmt, ap);
    va_end(ap);
    extern int sceKernelSendNotificationRequest(int, notify_request_t *, size_t, int);
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
#else
    (void)fmt;
#endif
}

int path_exists(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0;
}

int is_dir(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

int is_file(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

void path_join(char *out, size_t outsz, const char *a, const char *b) {
    if (!a || !a[0]) { snprintf(out, outsz, "%s", b ? b : ""); return; }
    if (!b || !b[0]) { snprintf(out, outsz, "%s", a); return; }
    size_t la = strlen(a);
    if (a[la - 1] == '/') snprintf(out, outsz, "%s%s", a, b[0] == '/' ? b + 1 : b);
    else snprintf(out, outsz, "%s/%s", a, b[0] == '/' ? b + 1 : b);
}

const char *path_basename(const char *path) {
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

int mkdir_p(const char *path, int mode) {
    if (!path || !path[0]) return 0;
    char tmp[PS5SYNC_PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    if (len && tmp[len - 1] == '/') tmp[len - 1] = 0;
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            if (mkdir(tmp, mode) != 0 && errno != EEXIST) {
                /* peut etre /data non existant mais cree au tour precedent */
                if (!is_dir(tmp)) return -1;
            }
            *p = '/';
        }
    }
    if (mkdir(tmp, mode) != 0 && errno != EEXIST) return -1;
    return is_dir(tmp) ? 0 : -1;
}

int mkdir_parents(const char *filepath) {
    char tmp[PS5SYNC_PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", filepath);
    char *slash = strrchr(tmp, '/');
    if (!slash) return 0;
    *slash = 0;
    if (!tmp[0]) return 0;
    return mkdir_p(tmp, 0755);
}

int write_all(int fd, const void *data, size_t len) {
    const unsigned char *p = (const unsigned char *)data;
    while (len > 0) {
        ssize_t n = write(fd, p, len);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        p += n; len -= (size_t)n;
    }
    return 0;
}

int read_file(const char *path, bytebuf_t *out) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    bytebuf_clear(out);
    unsigned char buf[8192];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) bytebuf_append(out, buf, n);
    int err = ferror(f);
    fclose(f);
    if (err) return -1;
    if (!out->data) bytebuf_append(out, "", 0);
    return 0;
}

int write_file_atomic(const char *path, const void *data, size_t len, int mode) {
    if (mkdir_parents(path) != 0) return -1;
    char tmp[PS5SYNC_PATH_MAX];
    static unsigned long counter = 0;
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d.%ld", path, (int)getpid(), (long)(now_ms() + (long)(counter++)));
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, mode);
    if (fd < 0) return -1;
    if (write_all(fd, data, len) != 0) { close(fd); unlink(tmp); return -1; }
    close(fd);
    chmod(tmp, mode);
    if (rename(tmp, path) != 0) { unlink(tmp); return -1; }
    return 0;
}

int copy_file_atomic(const char *src, const char *dst) {
    FILE *in = fopen(src, "rb");
    if (!in) return -1;
    if (mkdir_parents(dst) != 0) { fclose(in); return -1; }
    char tmp[PS5SYNC_PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d.%ld", dst, (int)getpid(), (long)now_ms());
    FILE *out = fopen(tmp, "wb");
    if (!out) { fclose(in); return -1; }
    unsigned char buf[8192];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) { fclose(in); fclose(out); unlink(tmp); return -1; }
    }
    int err = ferror(in);
    fclose(in);
    if (fflush(out) != 0 || ferror(out)) err = 1;
    fclose(out);
    if (err || rename(tmp, dst) != 0) { unlink(tmp); return -1; }
    return 0;
}

int rm_rf(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return errno == ENOENT ? 0 : -1;
    if (S_ISDIR(st.st_mode)) {
        strlist_t names;
        strlist_init(&names);
        if (list_dir(path, &names, 1) == 0) {
            for (int i = 0; i < names.count; i++) {
                char child[PS5SYNC_PATH_MAX];
                path_join(child, sizeof(child), path, names.items[i]);
                rm_rf(child);
            }
        }
        strlist_free(&names);
        return rmdir(path);
    }
    return unlink(path);
}

int list_dir(const char *path, strlist_t *out, int include_hidden) {
    DIR *d = opendir(path);
    if (!d) return -1;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        if (!include_hidden && e->d_name[0] == '.') continue;
        strlist_add(out, e->d_name);
    }
    closedir(d);
    strlist_sort(out);
    return 0;
}

void str_trim(char *s) {
    char *start = s;
    while (*start && isspace((unsigned char)*start)) start++;
    if (start != s) memmove(s, start, strlen(start) + 1);
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) s[--len] = 0;
}

int str_startswith(const char *s, const char *prefix) {
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

int str_endswith(const char *s, const char *suffix) {
    size_t ls = strlen(s), lf = strlen(suffix);
    return ls >= lf && strcmp(s + ls - lf, suffix) == 0;
}

void title_id_normalize(const char *in, char *out, size_t outsz) {
    size_t i = 0;
    for (; in && in[i] && i + 1 < outsz; i++) out[i] = (char)toupper((unsigned char)in[i]);
    out[i] = 0;
}

int title_id_valid(const char *s) {
    if (!s || strlen(s) != 9) return 0;
    char prefix[5];
    for (int i = 0; i < 4; i++) prefix[i] = (char)toupper((unsigned char)s[i]);
    prefix[4] = 0;
    if (strcmp(prefix, "CUSA") != 0 && strcmp(prefix, "PPSA") != 0) return 0;
    for (int i = 4; i < 9; i++) {
        if (!isalnum((unsigned char)s[i])) return 0;
    }
    return 1;
}

void percent_encode(const char *in, sb_t *out) {
    static const char hx[] = "0123456789ABCDEF";
    for (const unsigned char *p = (const unsigned char *)in; *p; p++) {
        if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
            (*p >= '0' && *p <= '9') || *p == '_' || *p == '-' || *p == '.' || *p == '/') {
            sb_append(out, p, 1);
        } else {
            char esc[3] = {'%', hx[*p >> 4], hx[*p & 15]};
            sb_append(out, esc, 3);
        }
    }
}

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int percent_decode(const char *in, char *out, size_t outsz) {
    size_t o = 0;
    for (size_t i = 0; in[i] && o + 1 < outsz; i++) {
        if (in[i] == '%' && in[i+1] && in[i+2]) {
            int a = hexval(in[i+1]), b = hexval(in[i+2]);
            if (a >= 0 && b >= 0) {
                out[o++] = (char)((a << 4) | b);
                i += 2;
                continue;
            }
        }
        out[o++] = in[i];
    }
    out[o] = 0;
    return 0;
}

void json_escape(sb_t *out, const char *s) {
    if (!s) return;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        switch (*p) {
            case '"': sb_puts(out, "\\\""); break;
            case '\\': sb_puts(out, "\\\\"); break;
            case '\n': sb_puts(out, "\\n"); break;
            case '\r': sb_puts(out, "\\r"); break;
            case '\t': sb_puts(out, "\\t"); break;
            default:
                if (*p < 0x20) sb_printf(out, "\\u%04x", *p);
                else sb_append(out, p, 1);
        }
    }
}

void url_encode(const char *in, int keep_slash, sb_t *out) {
    static const char hx[] = "0123456789ABCDEF";
    for (const unsigned char *p = (const unsigned char *)in; *p; p++) {
        if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
            (*p >= '0' && *p <= '9') || *p == '_' || *p == '-' || *p == '.' || *p == '~' ||
            (keep_slash && *p == '/')) {
            sb_append(out, p, 1);
        } else {
            char esc[3] = {'%', hx[*p >> 4], hx[*p & 15]};
            sb_append(out, esc, 3);
        }
    }
}
