#include "repo.h"
#include "crypto.h"
#include "sfo.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

/* ------------------------------------------------------------------ tree */

void tree_init(tree_t *tree) { memset(tree, 0, sizeof(*tree)); }

void tree_free(tree_t *tree) {
    free(tree->files);
    for (int i = 0; i < tree->n_dirs; i++) free(tree->dirs[i]);
    free(tree->dirs);
    memset(tree, 0, sizeof(*tree));
}

static void tree_add_file(tree_t *tree, const tree_file_t *f) {
    tree->files = xrealloc(tree->files, (size_t)(tree->n_files + 1) * sizeof(tree_file_t));
    tree->files[tree->n_files++] = *f;
}

static void tree_add_dir(tree_t *tree, const char *dir) {
    tree->dirs = xrealloc(tree->dirs, (size_t)(tree->n_dirs + 1) * sizeof(char *));
    tree->dirs[tree->n_dirs++] = xstrdup(dir);
}

static int cmp_tree_file(const void *a, const void *b) {
    return strcmp(((const tree_file_t *)a)->path, ((const tree_file_t *)b)->path);
}

static int cmp_strp(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static int tree_scan_dir(const char *root, const char *rel, tree_t *tree, int depth) {
    if (depth > 64) return -1;
    char dirpath[PS5SYNC_PATH_MAX];
    if (rel[0]) path_join(dirpath, sizeof(dirpath), root, rel);
    else snprintf(dirpath, sizeof(dirpath), "%s", root);
    strlist_t names; strlist_init(&names);
    if (list_dir(dirpath, &names, 1) != 0) { strlist_free(&names); return -1; }
    for (int i = 0; i < names.count; i++) {
        const char *name = names.items[i];
        if (str_startswith(name, ".ps5sync-")) continue;
        char full[PS5SYNC_PATH_MAX];
        path_join(full, sizeof(full), dirpath, name);
        char child_rel[512];
        if (rel[0]) snprintf(child_rel, sizeof(child_rel), "%s/%s", rel, name);
        else snprintf(child_rel, sizeof(child_rel), "%s", name);
        struct stat st;
        if (lstat(full, &st) != 0) continue;
        if (S_ISLNK(st.st_mode)) continue;
        if (S_ISDIR(st.st_mode)) {
            tree_add_dir(tree, child_rel);
            if (tree_scan_dir(root, child_rel, tree, depth + 1) != 0) {
                strlist_free(&names);
                return -1;
            }
        } else if (S_ISREG(st.st_mode)) {
            tree_file_t f;
            memset(&f, 0, sizeof(f));
            snprintf(f.path, sizeof(f.path), "%s", child_rel);
            f.size = (uint64_t)st.st_size;
            f.mtime_ns = (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
            f.mode = (unsigned)(st.st_mode & 0777);
            if (sha256_file_hex(full, f.sha256) != 0) { strlist_free(&names); return -1; }
            tree_add_file(tree, &f);
        }
    }
    strlist_free(&names);
    return 0;
}

int tree_build(const char *root, tree_t *out) {
    memset(out, 0, sizeof(*out));
    if (!is_dir(root)) return -1;
    if (tree_scan_dir(root, "", out, 0) != 0) { tree_free(out); return -1; }
    if (out->n_files > 1) qsort(out->files, (size_t)out->n_files, sizeof(tree_file_t), cmp_tree_file);
    if (out->n_dirs > 1) qsort(out->dirs, (size_t)out->n_dirs, sizeof(char *), cmp_strp);
    sha256_ctx_t ctx; sha256_init(&ctx);
    out->total_size = 0;
    out->content_mtime_ns = 0;
    for (int i = 0; i < out->n_dirs; i++) {
        sha256_update(&ctx, "D\0", 2);
        sha256_update(&ctx, out->dirs[i], strlen(out->dirs[i]));
        sha256_update(&ctx, "\n", 1);
    }
    for (int i = 0; i < out->n_files; i++) {
        tree_file_t *f = &out->files[i];
        char sz[32];
        int n = snprintf(sz, sizeof(sz), "%llu", (unsigned long long)f->size);
        sha256_update(&ctx, "F\0", 2);
        sha256_update(&ctx, f->path, strlen(f->path));
        sha256_update(&ctx, "\0", 1);
        sha256_update(&ctx, sz, (size_t)n);
        sha256_update(&ctx, "\0", 1);
        sha256_update(&ctx, f->sha256, 64);
        sha256_update(&ctx, "\n", 1);
        out->total_size += f->size;
        if (f->mtime_ns > out->content_mtime_ns) out->content_mtime_ns = f->mtime_ns;
    }
    unsigned char digest[32];
    sha256_final(&ctx, digest);
    hex_encode(digest, 32, out->tree_hash);
    return 0;
}

/* -------------------------------------------------------------- manifest */

void manifest_init(manifest_t *m) { memset(m, 0, sizeof(*m)); }

void manifest_free(manifest_t *m) {
    free(m->files);
    for (int i = 0; i < m->n_dirs; i++) free(m->dirs[i]);
    free(m->dirs);
    memset(m, 0, sizeof(*m));
}

void manifest_copy(manifest_t *dst, const manifest_t *src) {
    memset(dst, 0, sizeof(*dst));
    *dst = *src;
    dst->files = NULL;
    dst->dirs = NULL;
    if (src->n_files > 0) {
        dst->files = xmalloc((size_t)src->n_files * sizeof(tree_file_t));
        memcpy(dst->files, src->files, (size_t)src->n_files * sizeof(tree_file_t));
    }
    if (src->n_dirs > 0) {
        dst->dirs = xcalloc((size_t)src->n_dirs, sizeof(char *));
        for (int i = 0; i < src->n_dirs; i++) dst->dirs[i] = xstrdup(src->dirs[i]);
    }
}

void manifest_add_file(manifest_t *m, const tree_file_t *file) {
    m->files = xrealloc(m->files, (size_t)(m->n_files + 1) * sizeof(tree_file_t));
    m->files[m->n_files++] = *file;
}

void manifest_add_dir(manifest_t *m, const char *dir) {
    m->dirs = xrealloc(m->dirs, (size_t)(m->n_dirs + 1) * sizeof(char *));
    m->dirs[m->n_dirs++] = xstrdup(dir);
}

int manifest_body_text(const manifest_t *m, sb_t *out) {
    sb_t enc; sb_init(&enc);
    sb_printf(out, "PS5SYNC1\n");
    percent_encode(m->title_id, &enc); sb_printf(out, "title_id=%s\n", enc.data ? enc.data : ""); sb_clear(&enc);
    sb_printf(out, "tree_hash=%s\n", m->tree_hash);
    percent_encode(m->parent, &enc); sb_printf(out, "parent=%s\n", enc.data ? enc.data : ""); sb_clear(&enc);
    sb_printf(out, "created_at=%lld\n", m->created_at);
    percent_encode(m->origin, &enc); sb_printf(out, "origin=%s\n", enc.data ? enc.data : ""); sb_clear(&enc);
    percent_encode(m->label, &enc); sb_printf(out, "label=%s\n", enc.data ? enc.data : ""); sb_clear(&enc);
    sb_printf(out, "content_mtime_ns=%lld\n", m->content_mtime_ns);
    sb_printf(out, "total_size=%llu\n", (unsigned long long)m->total_size);
    percent_encode(m->meta_title, &enc); sb_printf(out, "meta_title=%s\n", enc.data ? enc.data : ""); sb_clear(&enc);
    percent_encode(m->meta_app_ver, &enc); sb_printf(out, "meta_app_ver=%s\n", enc.data ? enc.data : ""); sb_clear(&enc);
    percent_encode(m->meta_category, &enc); sb_printf(out, "meta_category=%s\n", enc.data ? enc.data : ""); sb_clear(&enc);
    percent_encode(m->meta_content_id, &enc); sb_printf(out, "meta_content_id=%s\n", enc.data ? enc.data : ""); sb_clear(&enc);
    percent_encode(m->meta_title_id, &enc); sb_printf(out, "meta_title_id=%s\n", enc.data ? enc.data : ""); sb_clear(&enc);
    for (int i = 0; i < m->n_dirs; i++) {
        percent_encode(m->dirs[i], &enc);
        sb_printf(out, "dir=%s\n", enc.data ? enc.data : "");
        sb_clear(&enc);
    }
    for (int i = 0; i < m->n_files; i++) {
        const tree_file_t *f = &m->files[i];
        percent_encode(f->path, &enc);
        sb_printf(out, "file=%s|%llu|%lld|%u|%s\n", f->sha256, (unsigned long long)f->size,
                  f->mtime_ns, f->mode, enc.data ? enc.data : "");
        sb_clear(&enc);
    }
    sb_free(&enc);
    return 0;
}

void manifest_compute_id(manifest_t *m) {
    sb_t body; sb_init(&body);
    manifest_body_text(m, &body);
    sha256_hex(body.data, body.len, m->snapshot_id);
    sb_free(&body);
}

int manifest_write_file(const char *path, const manifest_t *m) {
    sb_t body; sb_init(&body);
    manifest_body_text(m, &body);
    sb_t full; sb_init(&full);
    sb_printf(&full, "snapshot_id=%s\n", m->snapshot_id);
    sb_append(&full, body.data, body.len);
    int r = write_file_atomic(path, full.data, full.len, 0644);
    sb_free(&body); sb_free(&full);
    return r;
}

static int parse_hex64(const char *s) {
    if (!s || strlen(s) != 64) return 0;
    for (int i = 0; i < 64; i++) if (!isxdigit((unsigned char)s[i])) return 0;
    return 1;
}

static void parse_kv_line(manifest_t *m, const char *line) {
    const char *eq = strchr(line, '=');
    if (!eq) return;
    char key[64];
    size_t klen = (size_t)(eq - line);
    if (klen >= sizeof(key)) return;
    memcpy(key, line, klen); key[klen] = 0;
    const char *val = eq + 1;
    char dec[1024];
    if (strcmp(key, "title_id") == 0) { percent_decode(val, dec, sizeof(dec)); snprintf(m->title_id, sizeof(m->title_id), "%s", dec); }
    else if (strcmp(key, "tree_hash") == 0) snprintf(m->tree_hash, sizeof(m->tree_hash), "%s", val);
    else if (strcmp(key, "parent") == 0) { percent_decode(val, dec, sizeof(dec)); snprintf(m->parent, sizeof(m->parent), "%s", dec); }
    else if (strcmp(key, "created_at") == 0) m->created_at = atoll(val);
    else if (strcmp(key, "origin") == 0) { percent_decode(val, dec, sizeof(dec)); snprintf(m->origin, sizeof(m->origin), "%s", dec); }
    else if (strcmp(key, "label") == 0) { percent_decode(val, dec, sizeof(dec)); snprintf(m->label, sizeof(m->label), "%s", dec); }
    else if (strcmp(key, "content_mtime_ns") == 0) m->content_mtime_ns = atoll(val);
    else if (strcmp(key, "total_size") == 0) m->total_size = strtoull(val, NULL, 10);
    else if (strcmp(key, "meta_title") == 0) { percent_decode(val, dec, sizeof(dec)); snprintf(m->meta_title, sizeof(m->meta_title), "%s", dec); }
    else if (strcmp(key, "meta_app_ver") == 0) { percent_decode(val, dec, sizeof(dec)); snprintf(m->meta_app_ver, sizeof(m->meta_app_ver), "%s", dec); }
    else if (strcmp(key, "meta_category") == 0) { percent_decode(val, dec, sizeof(dec)); snprintf(m->meta_category, sizeof(m->meta_category), "%s", dec); }
    else if (strcmp(key, "meta_content_id") == 0) { percent_decode(val, dec, sizeof(dec)); snprintf(m->meta_content_id, sizeof(m->meta_content_id), "%s", dec); }
    else if (strcmp(key, "meta_title_id") == 0) { percent_decode(val, dec, sizeof(dec)); snprintf(m->meta_title_id, sizeof(m->meta_title_id), "%s", dec); }
    else if (strcmp(key, "dir") == 0) { percent_decode(val, dec, sizeof(dec)); if (dec[0]) manifest_add_dir(m, dec); }
}

static int parse_file_line(manifest_t *m, const char *val) {
    /* sha|size|mtime|mode|encoded_path */
    const char *p1 = strchr(val, '|');
    if (!p1) return -1;
    const char *p2 = strchr(p1 + 1, '|');
    if (!p2) return -1;
    const char *p3 = strchr(p2 + 1, '|');
    if (!p3) return -1;
    const char *p4 = strchr(p3 + 1, '|');
    if (!p4) return -1;
    tree_file_t f;
    memset(&f, 0, sizeof(f));
    size_t sl = (size_t)(p1 - val);
    if (sl != 64) return -1;
    memcpy(f.sha256, val, 64); f.sha256[64] = 0;
    if (!parse_hex64(f.sha256)) return -1;
    f.size = strtoull(p1 + 1, NULL, 10);
    f.mtime_ns = strtoll(p2 + 1, NULL, 10);
    f.mode = (unsigned)strtoul(p3 + 1, NULL, 10);
    char dec[512];
    percent_decode(p4 + 1, dec, sizeof(dec));
    if (!dec[0] || dec[0] == '/' || strchr(dec, '\\')) return -1;
    const char *seg = dec;
    while (*seg) {
        const char *slash = strchr(seg, '/');
        size_t sl = slash ? (size_t)(slash - seg) : strlen(seg);
        if (sl == 0 || (sl == 2 && seg[0] == '.' && seg[1] == '.')) return -1;
        if (!slash) break;
        seg = slash + 1;
    }
    snprintf(f.path, sizeof(f.path), "%s", dec);
    manifest_add_file(m, &f);
    return 0;
}

int manifest_parse_text(const char *text, size_t len, manifest_t *out) {
    manifest_init(out);
    const char *p = text;
    const char *end = text + len;
    char claimed[65] = "";
    /* premiere ligne snapshot_id=... optionnelle */
    const char *nl = memchr(p, '\n', (size_t)(end - p));
    const char *body_start = p;
    if (nl && str_startswith(p, "snapshot_id=") && (size_t)(nl - p) > 12) {
        size_t sl = (size_t)(nl - p - 12);
        if (sl == 64) {
            memcpy(claimed, p + 12, 64); claimed[64] = 0;
            body_start = nl + 1;
        }
    }
    if (claimed[0]) {
        char computed[65];
        sha256_hex(body_start, (size_t)(end - body_start), computed);
        if (strcmp(computed, claimed) != 0) { manifest_free(out); return -1; }
    }
    p = body_start;
    int first = 1;
    while (p < end) {
        const char *eol = memchr(p, '\n', (size_t)(end - p));
        size_t ll = eol ? (size_t)(eol - p) : (size_t)(end - p);
        char line[2048];
        if (ll >= sizeof(line)) { manifest_free(out); return -1; }
        memcpy(line, p, ll);
        line[ll] = 0;
        if (ll > 0 && line[ll - 1] == '\r') line[ll - 1] = 0;
        p = eol ? eol + 1 : end;
        if (first) {
            first = 0;
            if (strcmp(line, "PS5SYNC1") != 0) { manifest_free(out); return -1; }
            continue;
        }
        if (!line[0]) continue;
        if (str_startswith(line, "file=")) {
            if (parse_file_line(out, line + 5) != 0) { manifest_free(out); return -1; }
        } else if (str_startswith(line, "dir=")) {
            char dec[1024];
            percent_decode(line + 4, dec, sizeof(dec));
            if (dec[0]) manifest_add_dir(out, dec);
        } else {
            parse_kv_line(out, line);
        }
    }
    if (!title_id_valid(out->title_id) || !parse_hex64(out->tree_hash)) { manifest_free(out); return -1; }
    if (out->parent[0] && !parse_hex64(out->parent)) { manifest_free(out); return -1; }
    if (out->n_files > 1) qsort(out->files, (size_t)out->n_files, sizeof(tree_file_t), cmp_tree_file);
    if (out->n_dirs > 1) qsort(out->dirs, (size_t)out->n_dirs, sizeof(char *), cmp_strp);
    if (claimed[0]) snprintf(out->snapshot_id, sizeof(out->snapshot_id), "%s", claimed);
    else manifest_compute_id(out);
    return 0;
}

int manifest_is_local_only_label(const manifest_t *m) {
    return strstr(m->label, "conflict") != NULL;
}

void manifest_list_init(manifest_list_t *list) { memset(list, 0, sizeof(*list)); }

void manifest_list_clear(manifest_list_t *list) {
    for (int i = 0; i < list->count; i++) manifest_free(&list->items[i]);
    list->count = 0;
}

void manifest_list_free(manifest_list_t *list) {
    manifest_list_clear(list);
    free(list->items);
    memset(list, 0, sizeof(*list));
}

void manifest_list_add(manifest_list_t *list, const manifest_t *m) {
    if (list->count >= list->cap) {
        list->cap = list->cap ? list->cap * 2 : 8;
        list->items = xrealloc(list->items, (size_t)list->cap * sizeof(manifest_t));
    }
    manifest_copy(&list->items[list->count++], m);
}

static int cmp_manifest(const void *a, const void *b) {
    const manifest_t *ma = (const manifest_t *)a, *mb = (const manifest_t *)b;
    if (ma->created_at != mb->created_at) return ma->created_at < mb->created_at ? -1 : 1;
    return strcmp(ma->snapshot_id, mb->snapshot_id);
}

void manifest_list_sort(manifest_list_t *list) {
    if (list->count > 1) qsort(list->items, (size_t)list->count, sizeof(manifest_t), cmp_manifest);
}

/* ------------------------------------------------------------------ repo */

int repo_init(repo_t *repo, const char *root) {
    snprintf(repo->root, sizeof(repo->root), "%s", root);
    char dir[PS5SYNC_PATH_MAX];
    path_join(dir, sizeof(dir), root, "objects"); if (mkdir_p(dir, 0755) != 0) return -1;
    path_join(dir, sizeof(dir), root, "snapshots"); if (mkdir_p(dir, 0755) != 0) return -1;
    path_join(dir, sizeof(dir), root, "tmp"); if (mkdir_p(dir, 0755) != 0) return -1;
    char marker[PS5SYNC_PATH_MAX];
    path_join(marker, sizeof(marker), root, "repo.marker");
    if (!is_file(marker)) {
        const char *txt = "ps5sync-repo-v1\n";
        if (write_file_atomic(marker, txt, strlen(txt), 0644) != 0) return -1;
    }
    return 0;
}

void repo_object_path(repo_t *repo, const char *sha, char *out, size_t outsz) {
    char rel[128];
    snprintf(rel, sizeof(rel), "objects/%.2s/%s", sha, sha);
    path_join(out, outsz, repo->root, rel);
}

int repo_has_object(repo_t *repo, const char *sha) {
    char path[PS5SYNC_PATH_MAX];
    repo_object_path(repo, sha, path, sizeof(path));
    return is_file(path);
}

int repo_verify_object(repo_t *repo, const char *sha) {
    char path[PS5SYNC_PATH_MAX];
    repo_object_path(repo, sha, path, sizeof(path));
    if (!is_file(path)) return 0;
    char check[65];
    if (sha256_file_hex(path, check) != 0) return 0;
    return strcmp(check, sha) == 0;
}

int repo_put_object_bytes(repo_t *repo, const void *data, size_t len, char sha_out[65]) {
    char sha[65];
    sha256_hex(data, len, sha);
    if (!repo_has_object(repo, sha)) {
        char path[PS5SYNC_PATH_MAX];
        repo_object_path(repo, sha, path, sizeof(path));
        if (write_file_atomic(path, data, len, 0644) != 0) return -1;
    }
    if (sha_out) memcpy(sha_out, sha, 65);
    return 0;
}

static char g_repo_error[192] = "";
const char *repo_last_error(void) { return g_repo_error; }

static void repo_fail(const char *fmt, const char *detail, int code) {
    snprintf(g_repo_error, sizeof(g_repo_error), fmt, detail ? detail : "?", code);
}

int repo_put_object_file(repo_t *repo, const char *src_path, const char *expected_sha) {
    g_repo_error[0] = 0;
    char sha[65];
    if (sha256_file_hex(src_path, sha) != 0) {
        repo_fail("lecture source impossible: %s (%d)", src_path, errno);
        return -1;
    }
    if (expected_sha && strcmp(expected_sha, sha) != 0) {
        snprintf(g_repo_error, sizeof(g_repo_error), "source modifiee pendant la lecture");
        return -1;
    }
    if (!repo_has_object(repo, sha)) {
        char path[PS5SYNC_PATH_MAX];
        repo_object_path(repo, sha, path, sizeof(path));
        if (mkdir_parents(path) != 0) {
            repo_fail("creation dossier objet impossible: %s (%d)", path, errno);
            return -1;
        }
        char tmp[PS5SYNC_PATH_MAX];
        static unsigned long ctr = 0;
        snprintf(tmp, sizeof(tmp), "%s.part.%d.%ld", path, (int)getpid(), (long)(now_ms() + (long)(ctr++)));
        FILE *in = fopen(src_path, "rb");
        if (!in) {
            repo_fail("ouverture source impossible: %s (%d)", src_path, errno);
            return -1;
        }
        FILE *out = fopen(tmp, "wb");
        if (!out) {
            int e = errno;
            fclose(in);
            repo_fail("creation temporaire impossible: %s (%d)", tmp, e);
            return -1;
        }
        unsigned char buf[8192]; size_t n; int err = 0;
        sha256_ctx_t ctx; sha256_init(&ctx);
        while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
            sha256_update(&ctx, buf, n);
            if (fwrite(buf, 1, n, out) != n) { err = 1; break; }
        }
        if (ferror(in)) err = 1;
        fclose(in);
        if (fflush(out) != 0 || ferror(out)) err = 1;
        fclose(out);
        unsigned char d[32]; char check[65];
        sha256_final(&ctx, d); hex_encode(d, 32, check);
        if (err || strcmp(check, sha) != 0) {
            repo_fail("ecriture objet impossible: %s (%d)", tmp, errno);
            unlink(tmp);
            return -1;
        }
        if (rename(tmp, path) != 0) {
            int e = errno;
            unlink(tmp);
            repo_fail("renommage objet impossible: %s (%d)", path, e);
            return -1;
        }
    }
    return 0;
}

int repo_get_object_bytes(repo_t *repo, const char *sha, bytebuf_t *out) {
    char path[PS5SYNC_PATH_MAX];
    repo_object_path(repo, sha, path, sizeof(path));
    if (read_file(path, out) != 0) return -1;
    char check[65];
    sha256_hex(out->data, out->len, check);
    if (strcmp(check, sha) != 0) return -1;
    return 0;
}

int repo_export_object_to_file(repo_t *repo, const char *sha, const char *dest, unsigned mode, long long mtime_ns) {
    char src[PS5SYNC_PATH_MAX];
    repo_object_path(repo, sha, src, sizeof(src));
    FILE *in = fopen(src, "rb");
    if (!in) return -1;
    if (mkdir_parents(dest) != 0) { fclose(in); return -1; }
    char tmp[PS5SYNC_PATH_MAX];
    static unsigned long ctr = 0;
    snprintf(tmp, sizeof(tmp), "%s.part.%d.%ld", dest, (int)getpid(), (long)(now_ms() + (long)(ctr++)));
    FILE *out = fopen(tmp, "wb");
    if (!out) { fclose(in); return -1; }
    unsigned char buf[8192]; size_t n; int err = 0;
    sha256_ctx_t ctx; sha256_init(&ctx);
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        sha256_update(&ctx, buf, n);
        if (fwrite(buf, 1, n, out) != n) { err = 1; break; }
    }
    if (ferror(in)) err = 1;
    fclose(in);
    if (fflush(out) != 0 || ferror(out)) err = 1;
    fclose(out);
    char check[65];
    if (!err) {
        unsigned char d[32]; sha256_final(&ctx, d); hex_encode(d, 32, check);
        if (strcmp(check, sha) != 0) err = 1;
    }
    if (err) { unlink(tmp); return -1; }
    chmod(tmp, mode ? (mode & 0777) : 0644);
    if (rename(tmp, dest) != 0) { unlink(tmp); return -1; }
    if (mtime_ns > 0) {
        struct timeval tv[2];
        tv[0].tv_sec = tv[1].tv_sec = (time_t)(mtime_ns / 1000000000LL);
        tv[0].tv_usec = tv[1].tv_usec = (suseconds_t)((mtime_ns % 1000000000LL) / 1000);
        utimes(dest, tv);
    }
    return 0;
}

int repo_write_manifest(repo_t *repo, manifest_t *m) {
    g_repo_error[0] = 0;
    if (!title_id_valid(m->title_id)) return -1;
    manifest_compute_id(m);
    char dir[PS5SYNC_PATH_MAX], path[PS5SYNC_PATH_MAX];
    char rel[128];
    snprintf(rel, sizeof(rel), "snapshots/%s", m->title_id);
    path_join(dir, sizeof(dir), repo->root, rel);
    if (mkdir_p(dir, 0755) != 0) {
        repo_fail("creation dossier snapshots impossible: %s (%d)", dir, errno);
        return -1;
    }
    snprintf(rel, sizeof(rel), "snapshots/%s/%s.manifest", m->title_id, m->snapshot_id);
    path_join(path, sizeof(path), repo->root, rel);
    if (manifest_write_file(path, m) != 0) {
        repo_fail("ecriture manifeste impossible: %s (%d)", path, errno);
        return -1;
    }
    return 0;
}

int repo_load_manifest_path(const char *path, manifest_t *out) {
    bytebuf_t buf;
    bytebuf_init(&buf);
    if (read_file(path, &buf) != 0) { bytebuf_free(&buf); return -1; }
    int r = manifest_parse_text((const char *)buf.data, buf.len, out);
    bytebuf_free(&buf);
    return r;
}

int repo_manifest_exists(repo_t *repo, const char *title_id, const char *sid) {
    char rel[256], path[PS5SYNC_PATH_MAX];
    snprintf(rel, sizeof(rel), "snapshots/%s/%s.manifest", title_id, sid);
    path_join(path, sizeof(path), repo->root, rel);
    return is_file(path);
}

int repo_load_manifest_exact(repo_t *repo, const char *title_id, const char *sid, manifest_t *out) {
    char rel[256], path[PS5SYNC_PATH_MAX];
    snprintf(rel, sizeof(rel), "snapshots/%s/%s.manifest", title_id, sid);
    path_join(path, sizeof(path), repo->root, rel);
    if (repo_load_manifest_path(path, out) != 0) return -1;
    if (strcmp(out->title_id, title_id) != 0 || strcmp(out->snapshot_id, sid) != 0) {
        manifest_free(out); return -1;
    }
    return 0;
}

int repo_list_manifests(repo_t *repo, const char *title_id, manifest_list_t *out) {
    manifest_list_init(out);
    char base[PS5SYNC_PATH_MAX];
    path_join(base, sizeof(base), repo->root, "snapshots");
    strlist_t titles; strlist_init(&titles);
    if (list_dir(base, &titles, 0) != 0) { strlist_free(&titles); return 0; }
    for (int i = 0; i < titles.count; i++) {
        if (title_id && strcmp(titles.items[i], title_id) != 0) continue;
        char tdir[PS5SYNC_PATH_MAX];
        path_join(tdir, sizeof(tdir), base, titles.items[i]);
        if (!is_dir(tdir)) continue;
        strlist_t files; strlist_init(&files);
        if (list_dir(tdir, &files, 0) != 0) { strlist_free(&files); continue; }
        for (int j = 0; j < files.count; j++) {
            if (!str_endswith(files.items[j], ".manifest")) continue;
            char path[PS5SYNC_PATH_MAX];
            path_join(path, sizeof(path), tdir, files.items[j]);
            manifest_t m;
            if (repo_load_manifest_path(path, &m) == 0) {
                if (!title_id || strcmp(m.title_id, title_id) == 0) manifest_list_add(out, &m);
                manifest_free(&m);
            }
        }
        strlist_free(&files);
    }
    strlist_free(&titles);
    manifest_list_sort(out);
    return 0;
}

int repo_find_manifest_prefix(repo_t *repo, const char *title_id, const char *prefix, manifest_t *out, int *ambiguous) {
    if (ambiguous) *ambiguous = 0;
    manifest_list_t list;
    repo_list_manifests(repo, title_id, &list);
    int found = 0;
    for (int i = 0; i < list.count; i++) {
        if (str_startswith(list.items[i].snapshot_id, prefix)) {
            if (found) {
                if (ambiguous) *ambiguous = 1;
                break;
            }
            manifest_copy(out, &list.items[i]);
            found = 1;
        }
    }
    manifest_list_free(&list);
    return found ? 0 : -1;
}

int repo_list_titles(repo_t *repo, strlist_t *titles) {
    char base[PS5SYNC_PATH_MAX];
    path_join(base, sizeof(base), repo->root, "snapshots");
    char rel[64];
    (void)rel;
    if (list_dir(base, titles, 0) == 0) {
        for (int i = titles->count - 1; i >= 0; i--) {
            char p[PS5SYNC_PATH_MAX];
            path_join(p, sizeof(p), base, titles->items[i]);
            if (!is_dir(p)) {
                free(titles->items[i]);
                for (int j = i; j + 1 < titles->count; j++) titles->items[j] = titles->items[j + 1];
                titles->count--;
            }
        }
    }
    return 0;
}

int repo_depth(repo_t *repo, const char *title_id, const char *sid) {
    int depth = 0;
    char cur[65];
    snprintf(cur, sizeof(cur), "%s", sid);
    while (cur[0] && depth < 1024) {
        manifest_t m;
        if (repo_load_manifest_exact(repo, title_id, cur, &m) != 0) break;
        char parent[65];
        snprintf(parent, sizeof(parent), "%s", m.parent);
        manifest_free(&m);
        depth++;
        snprintf(cur, sizeof(cur), "%s", parent);
    }
    return depth;
}

int manifest_matches_filter(const char *path, int (*filter)(const char *, void *), void *ctx) {
    return !filter || filter(path, ctx);
}

int repo_export_manifest_to_dir(repo_t *repo, const manifest_t *m, const char *dest_dir,
                                int (*filter)(const char *, void *), void *filter_ctx,
                                int *created, int *skipped) {
    if (created) *created = 0;
    if (skipped) *skipped = 0;
    if (mkdir_p(dest_dir, 0755) != 0) return -1;
    for (int i = 0; i < m->n_dirs; i++) {
        char d[PS5SYNC_PATH_MAX];
        path_join(d, sizeof(d), dest_dir, m->dirs[i]);
        if (!m->n_files && filter) continue;
        if (mkdir_p(d, 0755) != 0) return -1;
    }
    for (int i = 0; i < m->n_files; i++) {
        const tree_file_t *f = &m->files[i];
        if (!manifest_matches_filter(f->path, filter, filter_ctx)) { if (skipped) (*skipped)++; continue; }
        char dest[PS5SYNC_PATH_MAX];
        path_join(dest, sizeof(dest), dest_dir, f->path);
        if (repo_export_object_to_file(repo, f->sha256, dest, f->mode, f->mtime_ns) != 0) return -1;
        if (created) (*created)++;
    }
    return 0;
}

int repo_delete_manifest_file(repo_t *repo, const manifest_t *m) {
    char rel[256], path[PS5SYNC_PATH_MAX];
    snprintf(rel, sizeof(rel), "snapshots/%s/%s.manifest", m->title_id, m->snapshot_id);
    path_join(path, sizeof(path), repo->root, rel);
    return unlink(path);
}

int repo_gc(repo_t *repo, int keep, const strlist_t *protected_sids, int apply,
            int *deleted_snapshots, int *deleted_objects) {
    if (deleted_snapshots) *deleted_snapshots = 0;
    if (deleted_objects) *deleted_objects = 0;
    if (keep <= 0) return 0;
    manifest_list_t all;
    repo_list_manifests(repo, NULL, &all);
    /* determine kept snapshot ids */
    strlist_t kept; strlist_init(&kept);
    strlist_t deleted; strlist_init(&deleted);
    strlist_t titles; strlist_init(&titles);
    for (int i = 0; i < all.count; i++) {
        const char *t = all.items[i].title_id;
        if (!strlist_contains(&titles, t)) strlist_add(&titles, t);
    }
    for (int ti = 0; ti < titles.count; ti++) {
        manifest_list_t per; manifest_list_init(&per);
        for (int i = 0; i < all.count; i++) {
            if (strcmp(all.items[i].title_id, titles.items[ti]) == 0) manifest_list_add(&per, &all.items[i]);
        }
        manifest_list_sort(&per);
        for (int i = 0; i < per.count; i++) {
            int is_newest = (i >= per.count - keep);
            int is_protected = protected_sids && strlist_contains(protected_sids, per.items[i].snapshot_id);
            if (is_newest || is_protected) {
                strlist_add(&kept, per.items[i].snapshot_id);
            } else {
                strlist_add(&deleted, per.items[i].snapshot_id);
            }
        }
        manifest_list_free(&per);
    }
    if (deleted_snapshots) *deleted_snapshots = deleted.count;
    if (apply) {
        for (int i = 0; i < all.count; i++) {
            if (strlist_contains(&deleted, all.items[i].snapshot_id)) {
                repo_delete_manifest_file(repo, &all.items[i]);
            }
        }
    }
    /* objets references par les snapshots conserves */
    strlist_t referenced; strlist_init(&referenced);
    for (int i = 0; i < all.count; i++) {
        if (!strlist_contains(&kept, all.items[i].snapshot_id)) continue;
        for (int j = 0; j < all.items[i].n_files; j++) {
            if (!strlist_contains(&referenced, all.items[i].files[j].sha256))
                strlist_add(&referenced, all.items[i].files[j].sha256);
        }
    }
    char objdir[PS5SYNC_PATH_MAX];
    path_join(objdir, sizeof(objdir), repo->root, "objects");
    strlist_t buckets; strlist_init(&buckets);
    if (list_dir(objdir, &buckets, 0) == 0) {
        for (int b = 0; b < buckets.count; b++) {
            char bdir[PS5SYNC_PATH_MAX];
            path_join(bdir, sizeof(bdir), objdir, buckets.items[b]);
            if (!is_dir(bdir)) continue;
            strlist_t objs; strlist_init(&objs);
            if (list_dir(bdir, &objs, 0) == 0) {
                for (int o = 0; o < objs.count; o++) {
                    if (strlist_contains(&referenced, objs.items[o])) continue;
                    if (deleted_objects) (*deleted_objects)++;
                    if (apply) {
                        char opath[PS5SYNC_PATH_MAX];
                        path_join(opath, sizeof(opath), bdir, objs.items[o]);
                        unlink(opath);
                    }
                }
            }
            strlist_free(&objs);
            if (apply) rmdir(bdir);
        }
    }
    strlist_free(&buckets);
    strlist_free(&referenced);
    strlist_free(&deleted);
    strlist_free(&kept);
    strlist_free(&titles);
    manifest_list_free(&all);
    return 0;
}
