#include "sfo.h"
#include "util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t rd32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t rd16(const unsigned char *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static void copy_field(char *dst, size_t dstsz, const unsigned char *raw, size_t len) {
    if (!dstsz) return;
    size_t n = 0;
    while (n < len && raw[n] != 0 && n + 1 < dstsz) n++;
    memcpy(dst, raw, n);
    dst[n] = 0;
}

int sfo_parse_buffer(const unsigned char *data, size_t len, sfo_meta_t *out) {
    memset(out, 0, sizeof(*out));
    if (len < 20) return -1;
    if (memcmp(data, "\0PSF", 4) != 0) return -1;
    uint32_t key_off = rd32(data + 8);
    uint32_t data_off = rd32(data + 12);
    uint32_t count = rd32(data + 16);
    if (key_off > len || data_off > len || count > 4096) return -1;
    if (20 + (uint64_t)count * 16 > len) return -1;
    for (uint32_t i = 0; i < count; i++) {
        const unsigned char *e = data + 20 + i * 16;
        uint16_t key_ofs = rd16(e);
        uint16_t fmt = rd16(e + 2);
        uint32_t vlen = rd32(e + 4);
        uint32_t voff = rd32(e + 12);
        uint64_t ks = (uint64_t)key_off + key_ofs;
        if (ks >= len) continue;
        size_t klen = 0;
        while (ks + klen < len && data[ks + klen] != 0) klen++;
        if (ks + klen >= len || klen > 64) continue;
        char key[65];
        memcpy(key, data + ks, klen);
        key[klen] = 0;
        uint64_t vs = (uint64_t)data_off + voff;
        if (vs + vlen > len) continue;
        const unsigned char *raw = data + vs;
        if (strcmp(key, "TITLE") == 0 && fmt == 0x0204) {
            copy_field(out->title, sizeof(out->title), raw, vlen);
        } else if (strcmp(key, "TITLE_ID") == 0 && fmt == 0x0204) {
            copy_field(out->title_id, sizeof(out->title_id), raw, vlen);
            out->has_title_id = out->title_id[0] != 0;
        } else if (strcmp(key, "APP_VER") == 0 && fmt == 0x0204) {
            copy_field(out->app_ver, sizeof(out->app_ver), raw, vlen);
        } else if (strcmp(key, "CONTENT_ID") == 0 && fmt == 0x0204) {
            copy_field(out->content_id, sizeof(out->content_id), raw, vlen);
        } else if (strcmp(key, "CATEGORY") == 0 && fmt == 0x0204) {
            copy_field(out->category, sizeof(out->category), raw, vlen);
        } else if (strcmp(key, "ATTRIBUTE") == 0 && fmt == 0x0404 && vlen >= 4) {
            out->attribute = rd32(raw);
        }
    }
    return 0;
}

int sfo_read_file(const char *path, sfo_meta_t *out) {
    bytebuf_t buf;
    bytebuf_init(&buf);
    if (read_file(path, &buf) != 0) {
        bytebuf_free(&buf);
        memset(out, 0, sizeof(*out));
        return -1;
    }
    int r = sfo_parse_buffer(buf.data, buf.len, out);
    bytebuf_free(&buf);
    return r;
}

typedef struct { char key[32]; uint16_t fmt; const void *data; uint32_t len; } enc_entry_t;

int sfo_write_file(const char *path, const sfo_meta_t *meta) {
    enc_entry_t entries[8];
    char title_buf[161], title_id_buf[16], app_buf[32], content_buf[160], cat_buf[16];
    uint32_t attr = meta->attribute;
    int n = 0;
    if (meta->title[0]) {
        snprintf(title_buf, sizeof(title_buf), "%s", meta->title);
        snprintf(entries[n].key, sizeof(entries[n].key), "TITLE");
        entries[n].fmt = 0x0204; entries[n].data = title_buf; entries[n].len = (uint32_t)strlen(title_buf) + 1; n++;
    }
    if (meta->title_id[0]) {
        snprintf(title_id_buf, sizeof(title_id_buf), "%s", meta->title_id);
        snprintf(entries[n].key, sizeof(entries[n].key), "TITLE_ID");
        entries[n].fmt = 0x0204; entries[n].data = title_id_buf; entries[n].len = (uint32_t)strlen(title_id_buf) + 1; n++;
    }
    if (meta->app_ver[0]) {
        snprintf(app_buf, sizeof(app_buf), "%s", meta->app_ver);
        snprintf(entries[n].key, sizeof(entries[n].key), "APP_VER");
        entries[n].fmt = 0x0204; entries[n].data = app_buf; entries[n].len = (uint32_t)strlen(app_buf) + 1; n++;
    }
    if (meta->content_id[0]) {
        snprintf(content_buf, sizeof(content_buf), "%s", meta->content_id);
        snprintf(entries[n].key, sizeof(entries[n].key), "CONTENT_ID");
        entries[n].fmt = 0x0204; entries[n].data = content_buf; entries[n].len = (uint32_t)strlen(content_buf) + 1; n++;
    }
    if (meta->category[0]) {
        snprintf(cat_buf, sizeof(cat_buf), "%s", meta->category);
        snprintf(entries[n].key, sizeof(entries[n].key), "CATEGORY");
        entries[n].fmt = 0x0204; entries[n].data = cat_buf; entries[n].len = (uint32_t)strlen(cat_buf) + 1; n++;
    }
    snprintf(entries[n].key, sizeof(entries[n].key), "ATTRIBUTE");
    entries[n].fmt = 0x0404; entries[n].data = &attr; entries[n].len = 4; n++;

    sb_t keys, data, ents;
    sb_init(&keys); sb_init(&data); sb_init(&ents);
    uint32_t key_off = 20 + (uint32_t)n * 16;
    for (int i = 0; i < n; i++) {
        uint32_t kofs = (uint32_t)keys.len;
        sb_append(&keys, entries[i].key, strlen(entries[i].key) + 1);
        while (keys.len % 4) sb_append(&keys, "\0", 1);
        while (data.len % 4) sb_append(&data, "\0", 1);
        uint32_t dofs = (uint32_t)data.len;
        sb_append(&data, entries[i].data, entries[i].len);
        unsigned char e[16];
        e[0] = (unsigned char)(kofs & 0xff); e[1] = (unsigned char)(kofs >> 8);
        e[2] = (unsigned char)(entries[i].fmt & 0xff); e[3] = (unsigned char)(entries[i].fmt >> 8);
        for (int j = 0; j < 4; j++) { e[4+j] = (unsigned char)(entries[i].len >> (j*8)); e[8+j] = e[4+j]; e[12+j] = (unsigned char)(dofs >> (j*8)); }
        sb_append(&ents, e, 16);
    }
    uint32_t data_off = key_off + (uint32_t)keys.len;
    unsigned char hdr[20];
    memcpy(hdr, "\0PSF", 4);
    uint32_t version = 0x00000101;
    for (int j = 0; j < 4; j++) {
        hdr[4+j] = (unsigned char)(version >> (j*8));
        hdr[8+j] = (unsigned char)(key_off >> (j*8));
        hdr[12+j] = (unsigned char)(data_off >> (j*8));
        hdr[16+j] = (unsigned char)(n >> (j*8));
    }
    bytebuf_t out;
    bytebuf_init(&out);
    bytebuf_append(&out, hdr, 20);
    bytebuf_append(&out, ents.data, ents.len);
    bytebuf_append(&out, keys.data, keys.len);
    bytebuf_append(&out, data.data, data.len);
    int r = write_file_atomic(path, out.data, out.len, 0644);
    bytebuf_free(&out); sb_free(&keys); sb_free(&data); sb_free(&ents);
    return r;
}
