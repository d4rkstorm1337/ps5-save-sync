#include "source.h"
#include "titles_db.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void source_list_init(source_list_t *list) { memset(list, 0, sizeof(*list)); }

void source_list_free(source_list_t *list) {
    free(list->items);
    memset(list, 0, sizeof(*list));
}

static void source_list_add(source_list_t *list, const char *id, const char *root) {
    if (list->count >= list->cap) {
        list->cap = list->cap ? list->cap * 2 : 4;
        list->items = xrealloc(list->items, (size_t)list->cap * sizeof(source_entry_t));
    }
    source_entry_t *s = &list->items[list->count++];
    memset(s, 0, sizeof(*s));
    snprintf(s->id, sizeof(s->id), "%s", id);
    snprintf(s->root, sizeof(s->root), "%s", root);
}

static int dir_has_titles(const char *root) {
    strlist_t names; strlist_init(&names);
    int found = 0;
    if (list_dir(root, &names, 0) == 0) {
        for (int i = 0; i < names.count; i++) {
            char full[PS5SYNC_PATH_MAX];
            path_join(full, sizeof(full), root, names.items[i]);
            if (is_dir(full) && title_id_valid(names.items[i])) { found = 1; break; }
        }
    }
    strlist_free(&names);
    return found;
}

/* Sur PS5 les sauvegardes PS4 sont dans <uid>/savedata/CUSA... et les
 * sauvegardes PS5 dans <uid>/savedata_prospero/PPSA.... On accepte aussi une
 * racine qui pointe directement sur l'un des deux dossiers. */
static int has_subdir(const char *base, const char *sub) {
    char path[PS5SYNC_PATH_MAX];
    path_join(path, sizeof(path), base, sub);
    return is_dir(path);
}

static void add_savedata_source(const char *base, const char *label, const char *sub,
                                const char *kind, source_list_t *out) {
    char path[PS5SYNC_PATH_MAX];
    if (sub && sub[0]) path_join(path, sizeof(path), base, sub);
    else snprintf(path, sizeof(path), "%s", base);
    if (!is_dir(path)) return;
    char id[96];
    if (label && label[0]) snprintf(id, sizeof(id), "%s-%s", kind, label);
    else snprintf(id, sizeof(id), "%s", kind);
    source_list_add(out, id, path);
}

int source_discover(const char *saves_root, source_list_t *out) {
    source_list_init(out);
    if (!saves_root || !saves_root[0]) return -1;
    if (!is_dir(saves_root)) {
        if (mkdir_p(saves_root, 0755) != 0) return -1;
    }
    if (dir_has_titles(saves_root)) {
        source_list_add(out, "ps5", saves_root);
        return 0;
    }
    /* Racine = dossier d'un utilisateur (contient savedata / savedata_prospero). */
    if (has_subdir(saves_root, "savedata") || has_subdir(saves_root, "savedata_prospero")) {
        const char *base = strrchr(saves_root, '/');
        char label[64] = "";
        if (base && base[1]) snprintf(label, sizeof(label), "%s", base + 1);
        add_savedata_source(saves_root, label, "savedata", "ps4", out);
        add_savedata_source(saves_root, label, "savedata_prospero", "ps5", out);
        return 0;
    }
    strlist_t names; strlist_init(&names);
    if (list_dir(saves_root, &names, 0) == 0) {
        for (int i = 0; i < names.count; i++) {
            char child[PS5SYNC_PATH_MAX];
            path_join(child, sizeof(child), saves_root, names.items[i]);
            if (!is_dir(child)) continue;
            add_savedata_source(child, names.items[i], "savedata", "ps4", out);
            add_savedata_source(child, names.items[i], "savedata_prospero", "ps5", out);
        }
    }
    strlist_free(&names);
    if (out->count == 0) source_list_add(out, "ps5", saves_root);
    return 0;
}

void found_list_init(found_list_t *list) { memset(list, 0, sizeof(*list)); }

void found_list_free(found_list_t *list) {
    free(list->items);
    memset(list, 0, sizeof(*list));
}

void found_list_add(found_list_t *list, const found_title_t *item) {
    if (list->count >= list->cap) {
        list->cap = list->cap ? list->cap * 2 : 16;
        list->items = xrealloc(list->items, (size_t)list->cap * sizeof(found_title_t));
    }
    list->items[list->count++] = *item;
}

static int json_append_utf8(char *out, size_t outsz, size_t *pos, unsigned cp) {
    if (cp == 0) return 0;
    if (cp < 0x80) {
        if (*pos + 1 < outsz) out[(*pos)++] = (char)cp;
    } else if (cp < 0x800) {
        if (*pos + 2 < outsz) {
            out[(*pos)++] = (char)(0xc0 | (cp >> 6));
            out[(*pos)++] = (char)(0x80 | (cp & 0x3f));
        }
    } else {
        if (*pos + 3 < outsz) {
            out[(*pos)++] = (char)(0xe0 | (cp >> 12));
            out[(*pos)++] = (char)(0x80 | ((cp >> 6) & 0x3f));
            out[(*pos)++] = (char)(0x80 | (cp & 0x3f));
        }
    }
    return 1;
}

int source_param_json_title(const char *json, char *out, size_t outsz) {
    if (!json || !out || outsz == 0) return -1;
    out[0] = 0;
    const char *p = json;
    while ((p = strstr(p, "\"titleName\"")) != NULL) {
        p += 11;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (*p != ':') continue;
        p++;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (*p != '"') continue;
        p++;
        size_t o = 0;
        while (*p && *p != '"') {
            if (*p == '\\' && p[1]) {
                p++;
                char c = *p++;
                if (c == 'n') c = '\n';
                else if (c == 'r') c = '\r';
                else if (c == 't') c = '\t';
                else if (c == 'b') c = '\b';
                else if (c == 'f') c = '\f';
                else if (c == 'u') {
                    unsigned cp = 0;
                    for (int i = 0; i < 4; i++) {
                        char h = p[i];
                        if (!h) break;
                        cp <<= 4;
                        if (h >= '0' && h <= '9') cp |= (unsigned)(h - '0');
                        else if (h >= 'a' && h <= 'f') cp |= (unsigned)(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') cp |= (unsigned)(h - 'A' + 10);
                    }
                    p += 4;
                    if (cp >= 0xd800 && cp <= 0xdbff && p[0] == '\\' && p[1] == 'u') {
                        unsigned lo = 0;
                        for (int i = 0; i < 4 && p[2 + i]; i++) {
                            char h = p[2 + i];
                            lo <<= 4;
                            if (h >= '0' && h <= '9') lo |= (unsigned)(h - '0');
                            else if (h >= 'a' && h <= 'f') lo |= (unsigned)(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') lo |= (unsigned)(h - 'A' + 10);
                        }
                        if (lo >= 0xdc00 && lo <= 0xdfff) {
                            cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
                            p += 6;
                        }
                    }
                    if (!json_append_utf8(out, outsz, &o, cp)) continue;
                    continue;
                }
                if (o + 1 < outsz) out[o++] = c;
            } else {
                if (o + 1 < outsz) out[o++] = *p;
                p++;
            }
        }
        out[o] = 0;
        if (out[0]) return 0;
    }
    return -1;
}

static int lookup_name_in_file(const char *path, const char *title_id, char *out, size_t outsz) {
    if (strstr(path, ".json")) {
        bytebuf_t buf;
        bytebuf_init(&buf);
        if (read_file(path, &buf) != 0) { bytebuf_free(&buf); return -1; }
        char *text = xmalloc(buf.len + 1);
        if (buf.len && buf.data) memcpy(text, buf.data, buf.len);
        text[buf.len] = 0;
        int rc = source_param_json_title(text, out, outsz);
        free(text);
        bytebuf_free(&buf);
        if (rc == 0 && strcmp(out, title_id) != 0) return 0;
        return -1;
    }
    sfo_meta_t meta;
    if (sfo_read_file(path, &meta) != 0) return -1;
    if (meta.title[0] && strcmp(meta.title, title_id) != 0) {
        snprintf(out, outsz, "%s", meta.title);
        return 0;
    }
    return -1;
}

int source_lookup_title_name(const char *title_id, char *out, size_t outsz) {
    if (!title_id || !title_id[0] || !out || outsz == 0) return -1;
    char norm[16];
    title_id_normalize(title_id, norm, sizeof(norm));
    static const char *const patterns[] = {
        "/user/appmeta/%s/param.json",
        "/user/appmeta/%s/sce_sys/param.json",
        "/user/appmeta/%s/param.sfo",
        "/user/appmeta/%s/sce_sys/param.sfo",
        "/user/appmeta/external/%s/param.json",
        "/user/appmeta/external/%s/param.sfo",
        "/system_data/priv/appmeta/%s/param.json",
        "/system_data/priv/appmeta/%s/sce_sys/param.json",
        "/system_data/priv/appmeta/%s/param.sfo",
        "/system_data/priv/appmeta/%s/sce_sys/param.sfo",
        "/system_data/priv/appmeta/external/%s/param.json",
        "/system_data/priv/appmeta/external/%s/param.sfo",
        "/user/app/%s/sce_sys/param.json",
        "/user/app/%s/sce_sys/param.sfo",
        "/mnt/ext1/user/appmeta/%s/param.json",
        "/mnt/ext2/user/appmeta/%s/param.json",
        NULL
    };
    for (int i = 0; patterns[i]; i++) {
        char path[PS5SYNC_PATH_MAX];
        snprintf(path, sizeof(path), patterns[i], norm);
        if (!is_file(path)) continue;
        if (lookup_name_in_file(path, norm, out, outsz) == 0) return 0;
    }
    if (titles_db_lookup(norm, out, outsz) == 0) return 0;
    return -1;
}

static int read_title_sfo(const char *title_dir, const char *title_id, sfo_meta_t *meta) {
    memset(meta, 0, sizeof(*meta));
    char p1[PS5SYNC_PATH_MAX], p2[PS5SYNC_PATH_MAX];
    path_join(p1, sizeof(p1), title_dir, "sce_sys/param.sfo");
    path_join(p2, sizeof(p2), title_dir, "param.sfo");
    if (sfo_read_file(p1, meta) != 0) sfo_read_file(p2, meta);
    if (!meta->title_id[0]) {
        snprintf(meta->title_id, sizeof(meta->title_id), "%s", title_id);
        meta->has_title_id = 1;
    }
    if (!meta->title[0] || strcmp(meta->title, title_id) == 0) {
        char lookup[160];
        if (source_lookup_title_name(title_id, lookup, sizeof(lookup)) == 0)
            snprintf(meta->title, sizeof(meta->title), "%s", lookup);
    }
    if (!meta->title[0]) snprintf(meta->title, sizeof(meta->title), "%s", title_id);
    return 0;
}

int source_scan(const source_entry_t *src, found_list_t *out) {
    found_list_init(out);
    if (!is_dir(src->root)) return 0;
    strlist_t names; strlist_init(&names);
    if (list_dir(src->root, &names, 0) != 0) { strlist_free(&names); return -1; }
    for (int i = 0; i < names.count; i++) {
        if (!title_id_valid(names.items[i])) continue;
        char full[PS5SYNC_PATH_MAX];
        path_join(full, sizeof(full), src->root, names.items[i]);
        if (!is_dir(full)) continue;
        found_title_t item;
        memset(&item, 0, sizeof(item));
        title_id_normalize(names.items[i], item.title_id, sizeof(item.title_id));
        snprintf(item.dir, sizeof(item.dir), "%s", full);
        snprintf(item.source_id, sizeof(item.source_id), "%s", src->id);
        read_title_sfo(full, item.title_id, &item.meta);
        /* evite les doublons de titre dans une meme source (casse differente) */
        int dup = 0;
        for (int j = 0; j < out->count; j++) {
            if (strcmp(out->items[j].title_id, item.title_id) == 0) { dup = 1; break; }
        }
        if (!dup) found_list_add(out, &item);
    }
    strlist_free(&names);
    return 0;
}

static int find_existing_title_dir(const char *source_root, const char *title_id, char *out, size_t outsz) {
    char norm[16];
    title_id_normalize(title_id, norm, sizeof(norm));
    strlist_t names; strlist_init(&names);
    if (list_dir(source_root, &names, 0) == 0) {
        for (int i = 0; i < names.count; i++) {
            if (!title_id_valid(names.items[i])) continue;
            char n2[16];
            title_id_normalize(names.items[i], n2, sizeof(n2));
            if (strcmp(n2, norm) == 0) {
                path_join(out, outsz, source_root, names.items[i]);
                strlist_free(&names);
                return 1;
            }
        }
    }
    strlist_free(&names);
    snprintf(out, outsz, "%s/%s", source_root, norm);
    return 0;
}

int source_apply_manifest(repo_t *repo, const manifest_t *m, const char *source_root,
                          const char *title_id, int (*filter)(const char *, void *), void *ctx,
                          char *err, size_t errsz) {
    char title[16];
    title_id_normalize(title_id, title, sizeof(title));
    if (!is_dir(source_root) && mkdir_p(source_root, 0755) != 0) {
        if (err) snprintf(err, errsz, "source introuvable : %s", source_root);
        return -1;
    }
    char target[PS5SYNC_PATH_MAX];
    find_existing_title_dir(source_root, title, target, sizeof(target));

    if (filter) {
        /* restauration selective : fusion de fichiers dans le dossier existant */
        if (mkdir_p(target, 0755) != 0) {
            if (err) snprintf(err, errsz, "creation de %s impossible", target);
            return -1;
        }
        int selected = 0;
        for (int i = 0; i < m->n_files; i++) {
            const tree_file_t *f = &m->files[i];
            if (!filter(f->path, ctx)) continue;
            char dest[PS5SYNC_PATH_MAX];
            path_join(dest, sizeof(dest), target, f->path);
            if (repo_export_object_to_file(repo, f->sha256, dest, f->mode, f->mtime_ns) != 0) {
                if (err) snprintf(err, errsz, "restauration de %s impossible (objet manquant ?)", f->path);
                return -1;
            }
            selected++;
        }
        if (selected == 0) {
            if (err) snprintf(err, errsz, "aucun fichier ne correspond au filtre");
            return -1;
        }
        return 0;
    }

    static unsigned long ctr = 0;
    char token[48];
    snprintf(token, sizeof(token), "%d-%ld-%lu", (int)getpid(), (long)now_ms(), ctr++);
    char staging[PS5SYNC_PATH_MAX], old[PS5SYNC_PATH_MAX];
    snprintf(staging, sizeof(staging), "%s/.ps5sync-%s-tmp-%s", source_root, title, token);
    snprintf(old, sizeof(old), "%s/.ps5sync-%s-old-%s", source_root, title, token);
    if (mkdir_p(staging, 0755) != 0) {
        if (err) snprintf(err, errsz, "staging impossible : %s", staging);
        return -1;
    }
    int created = 0, skipped = 0;
    if (repo_export_manifest_to_dir(repo, m, staging, NULL, NULL, &created, &skipped) != 0) {
        rm_rf(staging);
        if (err) snprintf(err, errsz, "objets manquants pour restaurer %s", title);
        return -1;
    }
    int had_existing = path_exists(target);
    if (had_existing && rename(target, old) != 0) {
        rm_rf(staging);
        if (err) snprintf(err, errsz, "renommage de %s impossible", target);
        return -1;
    }
    if (rename(staging, target) != 0) {
        if (had_existing && !path_exists(target)) rename(old, target);
        rm_rf(staging);
        if (err) snprintf(err, errsz, "installation de %s impossible", target);
        return -1;
    }
    if (had_existing) rm_rf(old);
    return 0;
}
