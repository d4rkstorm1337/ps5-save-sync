#ifndef PS5SYNC_SFO_H
#define PS5SYNC_SFO_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    char title[160];
    char title_id[16];
    char app_ver[32];
    char content_id[160];
    char category[16];
    uint32_t attribute;
    int has_title_id;
} sfo_meta_t;

int sfo_parse_buffer(const unsigned char *data, size_t len, sfo_meta_t *out);
int sfo_read_file(const char *path, sfo_meta_t *out);
int sfo_write_file(const char *path, const sfo_meta_t *meta);

#endif
