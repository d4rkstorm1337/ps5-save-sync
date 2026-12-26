#ifndef PS5SYNC_UTIL_H
#define PS5SYNC_UTIL_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#define PS5SYNC_PATH_MAX 1024

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} sb_t;

typedef struct {
    char **items;
    int count;
    int cap;
} strlist_t;

typedef struct {
    unsigned char *data;
    size_t len;
    size_t cap;
} bytebuf_t;

void sb_init(sb_t *sb);
void sb_free(sb_t *sb);
void sb_clear(sb_t *sb);
int sb_append(sb_t *sb, const void *data, size_t len);
int sb_puts(sb_t *sb, const char *s);
int sb_printf(sb_t *sb, const char *fmt, ...);

void strlist_init(strlist_t *list);
void strlist_free(strlist_t *list);
void strlist_clear(strlist_t *list);
int strlist_add(strlist_t *list, const char *value);
int strlist_contains(const strlist_t *list, const char *value);
void strlist_sort(strlist_t *list);

void bytebuf_init(bytebuf_t *buf);
void bytebuf_free(bytebuf_t *buf);
void bytebuf_clear(bytebuf_t *buf);
int bytebuf_append(bytebuf_t *buf, const void *data, size_t len);

void *xmalloc(size_t size);
void *xcalloc(size_t n, size_t size);
void *xrealloc(void *ptr, size_t size);
char *xstrdup(const char *s);

long long now_sec(void);
long long now_ms(void);
long long now_us(void);
void format_iso(long long epoch, char *out, size_t outsz);
void format_local_hhmm(long long epoch, char *out, size_t outsz);
void format_amz_dates(long long epoch, char *amz, size_t amzsz, char *datestamp, size_t dssz);

void log_init(const char *path);
void log_line(const char *fmt, ...);
void log_close(void);
void ps5_notify(const char *fmt, ...);

int mkdir_p(const char *path, int mode);
int mkdir_parents(const char *filepath);
int path_exists(const char *path);
int is_dir(const char *path);
int is_file(const char *path);
void path_join(char *out, size_t outsz, const char *a, const char *b);
const char *path_basename(const char *path);
int read_file(const char *path, bytebuf_t *out);
int write_file_atomic(const char *path, const void *data, size_t len, int mode);
int copy_file_atomic(const char *src, const char *dst);
int rm_rf(const char *path);
int list_dir(const char *path, strlist_t *out, int include_hidden);
int write_all(int fd, const void *data, size_t len);

void str_trim(char *s);
int str_startswith(const char *s, const char *prefix);
int str_endswith(const char *s, const char *suffix);
void title_id_normalize(const char *in, char *out, size_t outsz);
int title_id_valid(const char *s);

void percent_encode(const char *in, sb_t *out);
int percent_decode(const char *in, char *out, size_t outsz);
void url_encode(const char *in, int keep_slash, sb_t *out);
void json_escape(sb_t *out, const char *s);

#endif
