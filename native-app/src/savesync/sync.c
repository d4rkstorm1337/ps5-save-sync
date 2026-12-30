#include "sync.h"
#include "crypto.h"
#include "remote.h"
#include "source.h"
#include "version.h"
#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_REMOTES CFG_MAX_REMOTES

typedef struct {
    remote_t remotes[MAX_REMOTES];
    int n_remotes;
    int remote_ok[MAX_REMOTES];
    strlist_t *pruned;
    strlist_t snaps[MAX_REMOTES];
    strlist_t remote_titles; /* titres presents sur au moins un remote (via manifests) */
    strlist_t title_snaps;   /* paires "title|sid" pour eviter doublons */
    repo_t *repo;
    state_t *state;
    app_config_t *cfg;
    sync_summary_t *summary;
} syncc_t;

void save_status_list_init(save_status_list_t *list) { memset(list, 0, sizeof(*list)); }

void save_status_list_free(save_status_list_t *list) {
    free(list->items);
    memset(list, 0, sizeof(*list));
}

void save_status_list_add(save_status_list_t *list, const save_status_t *item) {
    if (list->count >= list->cap) {
        list->cap = list->cap ? list->cap * 2 : 16;
        list->items = xrealloc(list->items, (size_t)list->cap * sizeof(save_status_t));
    }
    list->items[list->count++] = *item;
}

static void summary_error(syncc_t *ctx, const char *fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (ctx->summary) {
        ctx->summary->errors++;
        snprintf(ctx->summary->last_error, sizeof(ctx->summary->last_error), "%s", buf);
    }
    log_line("sync: ERREUR %s", buf);
    if (ctx->state) state_add_log(ctx->state, "error", "", "", buf);
}

static void summary_warn(syncc_t *ctx, const char *fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (ctx->summary) ctx->summary->warnings++;
    log_line("sync: %s", buf);
    if (ctx->state) state_add_log(ctx->state, "warn", "", "", buf);
}

static void remote_cfg_sync_back(syncc_t *ctx, int idx) {
    if (idx >= 0 && idx < ctx->cfg->n_remotes && idx < ctx->n_remotes) {
        ctx->cfg->remotes[idx].last_ok = ctx->remotes[idx].cfg.last_ok;
        snprintf(ctx->cfg->remotes[idx].last_error, sizeof(ctx->cfg->remotes[idx].last_error),
                 "%s", ctx->remotes[idx].cfg.last_error);
        ctx->cfg->remotes[idx].last_sync = ctx->remotes[idx].cfg.last_sync;
    }
}

static int remotes_any_ok(syncc_t *ctx) {
    for (int i = 0; i < ctx->n_remotes; i++) if (ctx->remote_ok[i]) return 1;
    return 0;
}

/* ------------------------------------------------------- objects / remotes */

int sync_fetch_object(repo_t *repo, const app_config_t *cfg, const char *sha,
                      bytebuf_t *out, char *err, size_t errsz) {
    if (repo_get_object_bytes(repo, sha, out) == 0) return 0;
    bytebuf_clear(out);
    char key[128];
    snprintf(key, sizeof(key), "objects/%.2s/%s", sha, sha);
    for (int i = 0; i < cfg->n_remotes; i++) {
        remote_t r;
        remote_init(&r, &cfg->remotes[i]);
        bytebuf_t tmp;
        bytebuf_init(&tmp);
        if (remote_get_bytes(&r, key, &tmp) == 0) {
            char check[65];
            sha256_hex(tmp.data, tmp.len, check);
            if (strcmp(check, sha) == 0) {
                if (repo_put_object_bytes(repo, tmp.data, tmp.len, NULL) == 0) {
                    bytebuf_append(out, tmp.data, tmp.len);
                    bytebuf_free(&tmp);
                    remote_close(&r);
                    return 0;
                }
            }
        }
        bytebuf_free(&tmp);
        remote_close(&r);
    }
    if (err) snprintf(err, errsz, "objet manquant ou corrompu : %s", sha);
    return -1;
}

int sync_ensure_objects(repo_t *repo, const app_config_t *cfg, const manifest_t *m,
                        char *err, size_t errsz) {
    for (int i = 0; i < m->n_files; i++) {
        const char *sha = m->files[i].sha256;
        if (repo_has_object(repo, sha)) continue;
        bytebuf_t buf;
        bytebuf_init(&buf);
        if (sync_fetch_object(repo, cfg, sha, &buf, err, errsz) != 0) {
            bytebuf_free(&buf);
            return -1;
        }
        bytebuf_free(&buf);
    }
    return 0;
}

static int manifest_render_file_text(const manifest_t *m, sb_t *out) {
    sb_t body; sb_init(&body);
    manifest_body_text(m, &body);
    sb_printf(out, "snapshot_id=%s\n", m->snapshot_id);
    sb_append(out, body.data, body.len);
    sb_free(&body);
    return 0;
}

static int pull_manifests(syncc_t *ctx) {
    ctx->pruned = xcalloc((size_t)(ctx->n_remotes ? ctx->n_remotes : 1), sizeof(strlist_t));
    for (int i = 0; i < ctx->n_remotes; i++) {
        strlist_init(&ctx->snaps[i]);
        strlist_init(&ctx->pruned[i]);
        remote_t *r = &ctx->remotes[i];
        strlist_t keys;
        strlist_init(&keys);
        if (remote_list(r, "snapshots/", &keys) != 0) {
            ctx->remote_ok[i] = 0;
            remote_cfg_sync_back(ctx, i);
            summary_warn(ctx, "remote %s injoignable : %s", r->cfg.name, r->cfg.last_error);
            strlist_free(&keys);
            continue;
        }
        ctx->remote_ok[i] = 1;
        r->cfg.last_ok = 1;
        r->cfg.last_error[0] = 0;
        r->cfg.last_sync = now_sec();
        for (int k = 0; k < keys.count; k++) {
            const char *key = keys.items[k];
            if (!str_endswith(key, ".manifest")) continue;
            /* snapshots/<title>/<sid>.manifest */
            const char *p = key;
            if (!str_startswith(p, "snapshots/")) continue;
            p += 10;
            const char *slash = strchr(p, '/');
            if (!slash) continue;
            char title[16];
            size_t tl = (size_t)(slash - p);
            if (tl >= sizeof(title)) continue;
            memcpy(title, p, tl); title[tl] = 0;
            if (!title_id_valid(title)) continue;
            char tup[16]; title_id_normalize(title, tup, sizeof(tup));
            const char *file = slash + 1;
            if (strlen(file) != 64 + 9 || !str_endswith(file, ".manifest")) continue;
            char sid[65];
            memcpy(sid, file, 64); sid[64] = 0;
            int hexok = 1;
            for (int c = 0; c < 64; c++) if (!isxdigit((unsigned char)sid[c])) { hexok = 0; break; }
            if (!hexok) continue;
            if (!repo_manifest_exists(ctx->repo, tup, sid)) {
                bytebuf_t raw;
                bytebuf_init(&raw);
                if (remote_get_bytes(r, key, &raw) != 0) {
                    summary_warn(ctx, "manifeste %s/%s illisible sur %s", tup, sid, r->cfg.name);
                    bytebuf_free(&raw);
                    continue;
                }
                manifest_t m;
                if (manifest_parse_text((const char *)raw.data, raw.len, &m) != 0 ||
                    strcmp(m.title_id, tup) != 0 || strcmp(m.snapshot_id, sid) != 0) {
                    summary_warn(ctx, "manifeste distant invalide (%s/%s)", tup, sid);
                    if (m.snapshot_id[0]) manifest_free(&m);
                    bytebuf_free(&raw);
                    continue;
                }
                if (repo_write_manifest(ctx->repo, &m) != 0) {
                    manifest_free(&m);
                    bytebuf_free(&raw);
                    continue;
                }
                manifest_free(&m);
                bytebuf_free(&raw);
            }
            if (!strlist_contains(&ctx->snaps[i], sid)) strlist_add(&ctx->snaps[i], sid);
            if (!strlist_contains(&ctx->remote_titles, tup)) strlist_add(&ctx->remote_titles, tup);
        }
        strlist_free(&keys);
        /* tombstones de retention distante */
        strlist_t pkeys;
        strlist_init(&pkeys);
        if (remote_list(r, "pruned/", &pkeys) == 0) {
            for (int k = 0; k < pkeys.count; k++) {
                const char *key = pkeys.items[k];
                const char *base = path_basename(key);
                if (strlen(base) == 64 + 9 && str_endswith(base, ".manifest")) {
                    char sid[65];
                    memcpy(sid, base, 64); sid[64] = 0;
                    int hexok = 1;
                    for (int c = 0; c < 64; c++) if (!isxdigit((unsigned char)sid[c])) { hexok = 0; break; }
                    if (hexok && !strlist_contains(&ctx->pruned[i], sid)) strlist_add(&ctx->pruned[i], sid);
                }
            }
        }
        strlist_free(&pkeys);
        remote_cfg_sync_back(ctx, i);
    }
    return 0;
}

static int head_for(syncc_t *ctx, const char *title_id, manifest_t *out) {
    int found = 0;
    int best_depth = -1;
    long long best_ts = -1;
    char best_sid[65] = "";
    for (int i = 0; i < ctx->n_remotes; i++) {
        if (!ctx->remote_ok[i]) continue;
        for (int k = 0; k < ctx->snaps[i].count; k++) {
            const char *sid = ctx->snaps[i].items[k];
            manifest_t m;
            if (repo_load_manifest_exact(ctx->repo, title_id, sid, &m) != 0) continue;
            int depth = repo_depth(ctx->repo, title_id, sid);
            int better = !found || depth > best_depth ||
                         (depth == best_depth && (m.created_at > best_ts ||
                          (m.created_at == best_ts && strcmp(sid, best_sid) > 0)));
            if (better) {
                found = 1;
                best_depth = depth;
                best_ts = m.created_at;
                snprintf(best_sid, sizeof(best_sid), "%s", sid);
                manifest_free(out);
                manifest_copy(out, &m);
            }
            manifest_free(&m);
        }
    }
    return found ? 0 : -1;
}

static int snapshot_on_remote(syncc_t *ctx, int ri, const char *sid) {
    return strlist_contains(&ctx->snaps[ri], sid);
}

static int push_snapshot(syncc_t *ctx, const manifest_t *m, int *remotes_ok_count) {
    if (remotes_ok_count) *remotes_ok_count = 0;
    int successes = 0;
    for (int i = 0; i < ctx->n_remotes; i++) {
        if (!ctx->remote_ok[i]) continue;
        if (snapshot_on_remote(ctx, i, m->snapshot_id)) {
            if (remotes_ok_count) (*remotes_ok_count)++;
            continue;
        }
        if (strlist_contains(&ctx->pruned[i], m->snapshot_id)) {
            if (remotes_ok_count) (*remotes_ok_count)++;
            continue;
        }
        remote_t *r = &ctx->remotes[i];
        int failed = 0;
        for (int f = 0; f < m->n_files && !failed; f++) {
            const char *sha = m->files[f].sha256;
            char okey[128];
            snprintf(okey, sizeof(okey), "objects/%.2s/%s", sha, sha);
            if (remote_exists(r, okey)) continue;
            char opath[PS5SYNC_PATH_MAX];
            repo_object_path(ctx->repo, sha, opath, sizeof(opath));
            if (remote_put_file(r, okey, opath, sha) != 0) {
                summary_warn(ctx, "push %s -> %s echoue : %s", m->title_id, r->cfg.name, r->cfg.last_error);
                failed = 1;
            }
        }
        if (!failed) {
            sb_t text; sb_init(&text);
            manifest_render_file_text(m, &text);
            char skey[256];
            snprintf(skey, sizeof(skey), "snapshots/%s/%s.manifest", m->title_id, m->snapshot_id);
            if (remote_put_bytes(r, skey, text.data, text.len) != 0) {
                summary_warn(ctx, "push manifeste %s -> %s echoue : %s", m->title_id, r->cfg.name, r->cfg.last_error);
                failed = 1;
            }
            sb_free(&text);
        }
        if (!failed) {
            r->cfg.last_ok = 1;
            r->cfg.last_sync = now_sec();
            r->cfg.last_error[0] = 0;
            strlist_add(&ctx->snaps[i], m->snapshot_id);
            successes++;
            if (remotes_ok_count) (*remotes_ok_count)++;
        }
        remote_cfg_sync_back(ctx, i);
    }
    return successes;
}

static void set_status_error(save_status_list_t *list, const char *error) {
    if (list->count <= 0) return;
    snprintf(list->items[list->count - 1].error,
             sizeof(list->items[list->count - 1].error), "%s", error ? error : "");
}

static void add_status(save_status_list_t *list, const found_title_t *found, const tree_t *tree,
                       const char *source_id, const char *state) {
    save_status_t s;
    memset(&s, 0, sizeof(s));
    snprintf(s.title_id, sizeof(s.title_id), "%s", found->title_id);
    snprintf(s.name, sizeof(s.name), "%s", found->meta.title[0] ? found->meta.title : found->title_id);
    snprintf(s.app_ver, sizeof(s.app_ver), "%s", found->meta.app_ver);
    snprintf(s.category, sizeof(s.category), "%s", found->meta.category);
    snprintf(s.source, sizeof(s.source), "%s", source_id);
    snprintf(s.state, sizeof(s.state), "%s", state);
    s.size = tree ? tree->total_size : 0;
    s.files = tree ? tree->n_files : 0;
    s.updated_at = tree ? tree->content_mtime_ns / 1000000000LL : 0;
    save_status_list_add(list, &s);
}

static const char *title_display_name(const char *title_id, const char *stored,
                                      char *buf, size_t bufsz) {
    if (stored && stored[0] && strcmp(stored, title_id) != 0) return stored;
    if (source_lookup_title_name(title_id, buf, bufsz) == 0) return buf;
    return (stored && stored[0]) ? stored : title_id;
}

/* ------------------------------------------------------- snapshot creation */

static int create_or_reuse_snapshot(syncc_t *ctx, const source_entry_t *src, const found_title_t *found,
                                    const tree_t *tree, const char *parent, const char *label,
                                    int local_only, manifest_t *out, char *err, size_t errsz) {
    manifest_list_t list;
    repo_list_manifests(ctx->repo, found->title_id, &list);
    for (int i = list.count - 1; i >= 0; i--) {
        manifest_t *m = &list.items[i];
        if ((parent ? strcmp(m->parent, parent) : m->parent[0]) != 0) continue;
        if (strcmp(m->tree_hash, tree->tree_hash) != 0) continue;
        int is_lo = state_is_local_only(ctx->state, m->snapshot_id);
        if (local_only && !is_lo) continue;
        if (!local_only && is_lo) continue;
        manifest_copy(out, m);
        manifest_list_free(&list);
        return 0;
    }
    manifest_list_free(&list);
    for (int i = 0; i < tree->n_files; i++) {
        const tree_file_t *f = &tree->files[i];
        char full[PS5SYNC_PATH_MAX];
        path_join(full, sizeof(full), found->dir, f->path);
        if (repo_put_object_file(ctx->repo, full, f->sha256) != 0) {
            const char *why = repo_last_error();
            if (err) snprintf(err, errsz, "objet %s : %s", f->path,
                              why[0] ? why : "ecriture CAS impossible");
            return -1;
        }
    }
    manifest_t m;
    manifest_init(&m);
    snprintf(m.title_id, sizeof(m.title_id), "%s", found->title_id);
    snprintf(m.tree_hash, sizeof(m.tree_hash), "%s", tree->tree_hash);
    if (parent) snprintf(m.parent, sizeof(m.parent), "%s", parent);
    m.created_at = now_us();
    snprintf(m.origin, sizeof(m.origin), "%s:%s", ctx->cfg->device_id, src->id);
    snprintf(m.label, sizeof(m.label), "%s", label);
    m.content_mtime_ns = tree->content_mtime_ns;
    m.total_size = tree->total_size;
    if (tree->n_files > 0) {
        m.files = xmalloc((size_t)tree->n_files * sizeof(tree_file_t));
        memcpy(m.files, tree->files, (size_t)tree->n_files * sizeof(tree_file_t));
        m.n_files = tree->n_files;
    }
    if (tree->n_dirs > 0) {
        m.dirs = xcalloc((size_t)tree->n_dirs, sizeof(char *));
        for (int i = 0; i < tree->n_dirs; i++) m.dirs[i] = xstrdup(tree->dirs[i]);
        m.n_dirs = tree->n_dirs;
    }
    snprintf(m.meta_title, sizeof(m.meta_title), "%s", found->meta.title);
    snprintf(m.meta_app_ver, sizeof(m.meta_app_ver), "%s", found->meta.app_ver);
    snprintf(m.meta_category, sizeof(m.meta_category), "%s", found->meta.category);
    snprintf(m.meta_content_id, sizeof(m.meta_content_id), "%s", found->meta.content_id);
    snprintf(m.meta_title_id, sizeof(m.meta_title_id), "%s", found->meta.title_id);
    manifest_compute_id(&m);
    if (repo_write_manifest(ctx->repo, &m) != 0) {
        const char *why = repo_last_error();
        manifest_free(&m);
        if (err) snprintf(err, errsz, "manifeste : %s",
                          why[0] ? why : "ecriture impossible");
        return -1;
    }
    if (local_only) state_mark_local_only(ctx->state, m.snapshot_id, label);
    manifest_copy(out, &m);
    manifest_free(&m);
    return 0;
}

/* ------------------------------------------------------------ sync one */

static void sync_one(syncc_t *ctx, const source_entry_t *src, const found_title_t *found,
                     save_status_list_t *status_out) {
    const char *title = found->title_id;
    tree_t tree;
    if (tree_build(found->dir, &tree) != 0) {
        summary_error(ctx, "scan de %s (%s) impossible", title, found->dir);
        return;
    }
    manifest_t base_snap, head;
    manifest_init(&base_snap);
    manifest_init(&head);
    const char *base_id = state_get_base(ctx->state, src->id, title);
    int have_base = 0;
    if (base_id && repo_load_manifest_exact(ctx->repo, title, base_id, &base_snap) == 0) {
        have_base = 1;
    } else if (base_id) {
        summary_warn(ctx, "base introuvable pour %s/%s", src->id, title);
        base_id = NULL;
    }
    int have_head = (head_for(ctx, title, &head) == 0);
    if (have_head && strcmp(head.tree_hash, tree.tree_hash) == 0) {
        if (!have_base || strcmp(base_id ? base_id : "", head.snapshot_id) != 0) {
            state_set_base(ctx->state, src->id, title, head.snapshot_id);
        }
        if (ctx->summary) ctx->summary->up_to_date++;
        add_status(status_out, found, &tree, src->id, "synced");
        goto done;
    }
    int local_changed = !have_base || strcmp(tree.tree_hash, base_snap.tree_hash) != 0;
    int remote_changed = have_head && (!have_base || strcmp(head.snapshot_id, base_id ? base_id : "") != 0);
    if (!local_changed && !remote_changed) {
        if (ctx->summary) ctx->summary->up_to_date++;
        add_status(status_out, found, &tree, src->id, "synced");
        goto done;
    }

    if (local_changed && !remote_changed) {
        manifest_t snap;
        manifest_init(&snap);
        char err[256] = "";
        if (create_or_reuse_snapshot(ctx, src, found, &tree, have_base ? base_snap.snapshot_id : NULL,
                                     "auto", 0, &snap, err, sizeof(err)) != 0) {
            summary_error(ctx, "snapshot %s impossible : %s", title, err);
            add_status(status_out, found, &tree, src->id, "error");
            set_status_error(status_out, err);
            goto done;
        }
        int ok_count = 0;
        push_snapshot(ctx, &snap, &ok_count);
        int push_ok = (ctx->n_remotes == 0) || ok_count > 0;
        if (push_ok) {
            state_set_base(ctx->state, src->id, title, snap.snapshot_id);
            state_add_logf(ctx->state, "push", src->id, title, "nouvelle version %s", snap.snapshot_id);
            log_line("sync: push %s [%s] -> %.12s", title, src->id, snap.snapshot_id);
            if (ctx->summary) ctx->summary->pushed++;
            add_status(status_out, found, &tree, src->id, "synced");
        } else {
            state_add_logf(ctx->state, "pending", src->id, title, "push differe %s", snap.snapshot_id);
            summary_warn(ctx, "push differe pour %s (%s)", title, src->id);
            add_status(status_out, found, &tree, src->id, "pending");
        }
        manifest_free(&snap);
        goto done;
    }

    if (!local_changed && remote_changed) {
        if (ctx->cfg->read_only) {
            char err[256] = "";
            sync_ensure_objects(ctx->repo, ctx->cfg, &head, err, sizeof(err));
            summary_warn(ctx, "source en lecture seule : MAJ distante de %s en attente", title);
            add_status(status_out, found, &tree, src->id, "pending");
            goto done;
        }
        char err[256] = "";
        if (sync_ensure_objects(ctx->repo, ctx->cfg, &head, err, sizeof(err)) != 0) {
            summary_error(ctx, "objets distants de %s indisponibles : %s", title, err);
            add_status(status_out, found, &tree, src->id, "error");
            set_status_error(status_out, err);
            goto done;
        }
        if (source_apply_manifest(ctx->repo, &head, src->root, title, NULL, NULL, err, sizeof(err)) != 0) {
            summary_error(ctx, "application de %s sur %s impossible : %s", title, src->id, err);
            add_status(status_out, found, &tree, src->id, "error");
            set_status_error(status_out, err);
            goto done;
        }
        state_set_base(ctx->state, src->id, title, head.snapshot_id);
        state_add_logf(ctx->state, "pull", src->id, title, "version distante %s appliquee", head.snapshot_id);
        log_line("sync: pull %s [%s] <- %.12s", title, src->id, head.snapshot_id);
        if (ctx->summary) ctx->summary->pulled++;
        tree_t tree2;
        if (tree_build(found->dir, &tree2) == 0) {
            add_status(status_out, found, &tree2, src->id, "synced");
            tree_free(&tree2);
        } else add_status(status_out, found, &tree, src->id, "synced");
        goto done;
    }

    /* conflit */
    {
        const char *policy = ctx->cfg->policy;
        if (strcmp(policy, "manual") == 0) {
            manifest_t snap;
            manifest_init(&snap);
            char err[256] = "";
            if (create_or_reuse_snapshot(ctx, src, found, &tree, head.snapshot_id, "conflict-local",
                                         1, &snap, err, sizeof(err)) != 0) {
                summary_error(ctx, "snapshot conflit %s impossible : %s", title, err);
                goto done;
            }
            state_upsert_conflict(ctx->state, src->id, title, snap.snapshot_id, head.snapshot_id, policy);
            state_add_logf(ctx->state, "conflict", src->id, title,
                           "local %.12s vs remote %.12s — resolution manuelle",
                           snap.snapshot_id, head.snapshot_id);
            log_line("sync: CONFLIT %s [%s] local %.12s vs remote %.12s (manuel)",
                     title, src->id, snap.snapshot_id, head.snapshot_id);
            if (ctx->summary) {
                ctx->summary->conflicts++;
                ctx->summary->unresolved_conflicts++;
            }
            add_status(status_out, found, &tree, src->id, "conflict");
            manifest_free(&snap);
            goto done;
        }
        int winner_local = 1;
        char resolution[32] = "keep-both";
        char label[48] = "conflict-keep-both";
        if (strcmp(policy, "keep-both") == 0) {
            winner_local = 1; snprintf(resolution, sizeof(resolution), "keep-both");
            snprintf(label, sizeof(label), "conflict-keep-both");
        } else if (strcmp(policy, "local") == 0) {
            winner_local = 1; snprintf(resolution, sizeof(resolution), "local");
            snprintf(label, sizeof(label), "conflict-local-win");
        } else if (strcmp(policy, "remote") == 0) {
            winner_local = 0; snprintf(resolution, sizeof(resolution), "remote");
            snprintf(label, sizeof(label), "conflict-local-loser");
        } else { /* newest */
            if (tree.content_mtime_ns > head.content_mtime_ns) {
                winner_local = 1; snprintf(resolution, sizeof(resolution), "newest-local");
                snprintf(label, sizeof(label), "conflict-newest-local");
            } else if (head.content_mtime_ns > tree.content_mtime_ns) {
                winner_local = 0; snprintf(resolution, sizeof(resolution), "newest-remote");
                snprintf(label, sizeof(label), "conflict-newest-loser");
            } else {
                winner_local = 1; snprintf(resolution, sizeof(resolution), "keep-both");
                snprintf(label, sizeof(label), "conflict-keep-both");
            }
        }
        if (winner_local) {
            manifest_t snap;
            manifest_init(&snap);
            char err[256] = "";
            if (create_or_reuse_snapshot(ctx, src, found, &tree, head.snapshot_id, label,
                                         0, &snap, err, sizeof(err)) != 0) {
                summary_error(ctx, "snapshot conflit %s impossible : %s", title, err);
                goto done;
            }
            int ok_count = 0;
            push_snapshot(ctx, &snap, &ok_count);
            int push_ok = (ctx->n_remotes == 0) || ok_count > 0;
            if (ctx->summary) ctx->summary->conflicts++;
            if (push_ok) {
                state_set_base(ctx->state, src->id, title, snap.snapshot_id);
                state_resolve_conflicts(ctx->state, src->id, title);
                state_add_logf(ctx->state, "conflict", src->id, title,
                               "resolu %s : local %.12s (remote %.12s conserve)",
                               resolution, snap.snapshot_id, head.snapshot_id);
                log_line("sync: CONFLIT %s [%s] resolu %s -> local %.12s",
                         title, src->id, resolution, snap.snapshot_id);
                if (ctx->summary) ctx->summary->pushed++;
                add_status(status_out, found, &tree, src->id, "synced");
            } else {
                state_upsert_conflict(ctx->state, src->id, title, snap.snapshot_id, head.snapshot_id, policy);
                summary_warn(ctx, "conflit %s : push differe", title);
                if (ctx->summary) ctx->summary->unresolved_conflicts++;
                add_status(status_out, found, &tree, src->id, "conflict");
            }
            manifest_free(&snap);
            goto done;
        } else {
            if (ctx->cfg->read_only) {
                manifest_t snap;
                manifest_init(&snap);
                char err[256] = "";
                create_or_reuse_snapshot(ctx, src, found, &tree, head.snapshot_id, "conflict-local",
                                         1, &snap, err, sizeof(err));
                state_upsert_conflict(ctx->state, src->id, title, snap.snapshot_id, head.snapshot_id, policy);
                summary_warn(ctx, "source en lecture seule : conflit %s non applique", title);
                if (ctx->summary) { ctx->summary->conflicts++; ctx->summary->unresolved_conflicts++; }
                add_status(status_out, found, &tree, src->id, "conflict");
                manifest_free(&snap);
                goto done;
            }
            manifest_t loser;
            manifest_init(&loser);
            char err[256] = "";
            if (create_or_reuse_snapshot(ctx, src, found, &tree, head.snapshot_id, label,
                                         1, &loser, err, sizeof(err)) == 0) {
                state_mark_local_only(ctx->state, loser.snapshot_id, label);
            }
            if (sync_ensure_objects(ctx->repo, ctx->cfg, &head, err, sizeof(err)) != 0 ||
                source_apply_manifest(ctx->repo, &head, src->root, title, NULL, NULL, err, sizeof(err)) != 0) {
                summary_error(ctx, "application distante apres conflit %s impossible : %s", title, err);
                state_upsert_conflict(ctx->state, src->id, title, loser.snapshot_id, head.snapshot_id, policy);
                if (ctx->summary) { ctx->summary->conflicts++; ctx->summary->unresolved_conflicts++; }
                add_status(status_out, found, &tree, src->id, "conflict");
                manifest_free(&loser);
                goto done;
            }
            state_set_base(ctx->state, src->id, title, head.snapshot_id);
            state_resolve_conflicts(ctx->state, src->id, title);
            state_add_logf(ctx->state, "conflict", src->id, title,
                           "resolu %s : remote %.12s applique, version locale %.12s conservee localement",
                           resolution, head.snapshot_id, loser.snapshot_id);
            log_line("sync: CONFLIT %s [%s] resolu %s -> remote %.12s",
                     title, src->id, resolution, head.snapshot_id);
            if (ctx->summary) { ctx->summary->conflicts++; ctx->summary->pulled++; }
            tree_t tree2;
            if (tree_build(found->dir, &tree2) == 0) {
                add_status(status_out, found, &tree2, src->id, "synced");
                tree_free(&tree2);
            } else add_status(status_out, found, &tree, src->id, "synced");
            manifest_free(&loser);
            goto done;
        }
    }

done:
    manifest_free(&base_snap);
    manifest_free(&head);
    tree_free(&tree);
}

static void push_missing(syncc_t *ctx) {
    if (ctx->n_remotes == 0) return;
    manifest_list_t all;
    repo_list_manifests(ctx->repo, NULL, &all);
    for (int i = 0; i < all.count; i++) {
        manifest_t *m = &all.items[i];
        if (state_is_local_only(ctx->state, m->snapshot_id)) continue;
        int needed = 0;
        for (int ri = 0; ri < ctx->n_remotes; ri++) {
            if (!ctx->remote_ok[ri]) continue;
            if (snapshot_on_remote(ctx, ri, m->snapshot_id)) continue;
            if (strlist_contains(&ctx->pruned[ri], m->snapshot_id)) continue;
            needed = 1;
        }
        if (needed) push_snapshot(ctx, m, NULL);
    }
    manifest_list_free(&all);
}

static void ctx_init(syncc_t *ctx, repo_t *repo, state_t *state, app_config_t *cfg, sync_summary_t *summary) {
    memset(ctx, 0, sizeof(*ctx));
    ctx->repo = repo;
    ctx->state = state;
    ctx->cfg = cfg;
    ctx->summary = summary;
    ctx->n_remotes = cfg->n_remotes;
    strlist_init(&ctx->remote_titles);
    strlist_init(&ctx->title_snaps);
    for (int i = 0; i < cfg->n_remotes && i < MAX_REMOTES; i++) {
        remote_init(&ctx->remotes[i], &cfg->remotes[i]);
    }
}

static void ctx_free(syncc_t *ctx) {
    for (int i = 0; i < ctx->n_remotes; i++) {
        remote_close(&ctx->remotes[i]);
        strlist_free(&ctx->snaps[i]);
        if (ctx->pruned) strlist_free(&ctx->pruned[i]);
    }
    free(ctx->pruned);
    strlist_free(&ctx->remote_titles);
    strlist_free(&ctx->title_snaps);
}

int sync_run(repo_t *repo, state_t *state, app_config_t *cfg,
             sync_summary_t *summary, save_status_list_t *status_out) {
    memset(summary, 0, sizeof(*summary));
    summary->ok = 1;
    save_status_list_init(status_out);
    syncc_t *ctx = xcalloc(1, sizeof(*ctx));
    ctx_init(ctx, repo, state, cfg, summary);
    pull_manifests(ctx);
    int remote_blocked = 0;
    if (ctx->n_remotes > 0 && !remotes_any_ok(ctx)) {
        summary_error(ctx, "aucun remote joignable — sauvegardes locales affichees, synchro distante reportee");
        summary->ok = 0;
        remote_blocked = 1;
    }

    source_list_t sources;
    source_discover(cfg->saves_root, &sources);
    found_list_t *found = xcalloc((size_t)(sources.count ? sources.count : 1), sizeof(found_list_t));
    strlist_t local_titles;
    strlist_init(&local_titles);
    for (int si = 0; si < sources.count; si++) {
        if (source_scan(&sources.items[si], &found[si]) != 0) {
            summary_warn(ctx, "scan de la source %s impossible", sources.items[si].id);
        }
        for (int t = 0; t < found[si].count; t++) {
            if (!strlist_contains(&local_titles, found[si].items[t].title_id))
                strlist_add(&local_titles, found[si].items[t].title_id);
        }
    }
    for (int si = 0; si < sources.count; si++) {
        for (int t = 0; t < found[si].count; t++) {
            if (remote_blocked) {
                tree_t tree;
                if (tree_build(found[si].items[t].dir, &tree) == 0) {
                    add_status(status_out, &found[si].items[t], &tree,
                               sources.items[si].id, "pending");
                    tree_free(&tree);
                } else {
                    summary_error(ctx, "scan de %s (%s) impossible",
                                  found[si].items[t].title_id, found[si].items[t].dir);
                }
            } else {
                sync_one(ctx, &sources.items[si], &found[si].items[t], status_out);
            }
        }
    }

    if (!remote_blocked) {
    /* titres presents uniquement a distance */
    for (int i = 0; i < ctx->remote_titles.count; i++) {
        const char *title = ctx->remote_titles.items[i];
        if (strlist_contains(&local_titles, title)) continue;
        /* Une base existante pour ce titre signifie que le dossier a ete supprime
         * volontairement sur cet appareil : on ne le reinstalle pas. */
        int had_base = 0;
        for (int bi = 0; bi < state->n_bases; bi++) {
            if (strcmp(state->bases[bi].title_id, title) == 0) { had_base = 1; break; }
        }
        if (had_base) {
            log_line("sync: %s absent localement (suppression non propagee), non reinstalle", title);
            continue;
        }
        manifest_t head;
        manifest_init(&head);
        if (head_for(ctx, title, &head) != 0) { manifest_free(&head); continue; }
        if (cfg->read_only || sources.count == 0) {
            char err[256] = "";
            sync_ensure_objects(repo, cfg, &head, err, sizeof(err));
            summary_warn(ctx, "nouveau titre distant %s : source non inscriptible", title);
            save_status_t s;
            memset(&s, 0, sizeof(s));
            snprintf(s.title_id, sizeof(s.title_id), "%s", title);
            char display[160];
            snprintf(s.name, sizeof(s.name), "%s",
                     title_display_name(title, head.meta_title, display, sizeof(display)));
            snprintf(s.app_ver, sizeof(s.app_ver), "%s", head.meta_app_ver);
            snprintf(s.category, sizeof(s.category), "%s", head.meta_category);
            snprintf(s.state, sizeof(s.state), "pending");
            s.size = head.total_size;
            s.files = head.n_files;
            s.updated_at = head.created_at;
            save_status_list_add(status_out, &s);
            manifest_free(&head);
            continue;
        }
        source_entry_t *target = &sources.items[0];
        char err[256] = "";
        if (sync_ensure_objects(repo, cfg, &head, err, sizeof(err)) == 0 &&
            source_apply_manifest(repo, &head, target->root, title, NULL, NULL, err, sizeof(err)) == 0) {
            state_set_base(state, target->id, title, head.snapshot_id);
            state_add_logf(state, "pull-new", target->id, title, "titre distant %s installe", head.snapshot_id);
            log_line("sync: pull-new %s [%s] <- %.12s", title, target->id, head.snapshot_id);
            summary->pulled++;
            save_status_t s;
            memset(&s, 0, sizeof(s));
            snprintf(s.title_id, sizeof(s.title_id), "%s", title);
            char display[160];
            snprintf(s.name, sizeof(s.name), "%s",
                     title_display_name(title, head.meta_title, display, sizeof(display)));
            snprintf(s.app_ver, sizeof(s.app_ver), "%s", head.meta_app_ver);
            snprintf(s.category, sizeof(s.category), "%s", head.meta_category);
            snprintf(s.source, sizeof(s.source), "%s", target->id);
            snprintf(s.state, sizeof(s.state), "synced");
            s.size = head.total_size;
            s.files = head.n_files;
            s.updated_at = head.created_at;
            save_status_list_add(status_out, &s);
        } else {
            summary_error(ctx, "installation de %s impossible : %s", title, err);
        }
        manifest_free(&head);
    }

    push_missing(ctx);
    state_set_last_sync(state, now_sec());
    }
    state_add_logf(state, "sync", "", "", "push=%d pull=%d conflits=%d non_resolus=%d erreurs=%d",
                   summary->pushed, summary->pulled, summary->conflicts,
                   summary->unresolved_conflicts, summary->errors);
    log_line("sync: termine push=%d pull=%d a_jour=%d conflits=%d non_resolus=%d erreurs=%d",
             summary->pushed, summary->pulled, summary->up_to_date, summary->conflicts,
             summary->unresolved_conflicts, summary->errors);
    if (summary->errors > 0 || summary->unresolved_conflicts > 0) summary->ok = 0;

    for (int si = 0; si < sources.count; si++) found_list_free(&found[si]);
    free(found);
    strlist_free(&local_titles);
    source_list_free(&sources);
    ctx_free(ctx);
    free(ctx);
    return summary->ok ? 0 : -1;
}

/* ----------------------------------------------------------- resolve */

static int find_source_title(const app_config_t *cfg, const char *wanted_source, const char *title,
                             source_entry_t *out_src, found_title_t *out_found) {
    source_list_t sources;
    source_discover(cfg->saves_root, &sources);
    int rc = -1;
    for (int i = 0; i < sources.count; i++) {
        if (wanted_source && wanted_source[0] && strcmp(sources.items[i].id, wanted_source) != 0) continue;
        found_list_t found;
        if (source_scan(&sources.items[i], &found) != 0) { found_list_free(&found); continue; }
        for (int t = 0; t < found.count; t++) {
            if (strcmp(found.items[t].title_id, title) == 0) {
                *out_src = sources.items[i];
                *out_found = found.items[t];
                rc = 0;
                break;
            }
        }
        found_list_free(&found);
        if (rc == 0) break;
    }
    source_list_free(&sources);
    return rc;
}

int sync_resolve(repo_t *repo, state_t *state, app_config_t *cfg,
                 const char *raw_title, const char *source_name, const char *keep,
                 char *result, size_t resultsz) {
    char title[16];
    if (!title_id_valid(raw_title)) {
        snprintf(result, resultsz, "titre invalide");
        return -1;
    }
    title_id_normalize(raw_title, title, sizeof(title));
    if (strcmp(keep, "local") != 0 && strcmp(keep, "remote") != 0) {
        snprintf(result, resultsz, "keep doit valoir local ou remote");
        return -1;
    }
    /* source : explicite ou celle du conflit actif */
    char src_choice[64] = "";
    if (source_name && source_name[0]) snprintf(src_choice, sizeof(src_choice), "%s", source_name);
    else {
        for (int i = 0; i < state->n_conflicts; i++) {
            if (strcmp(state->conflicts[i].title_id, title) == 0) {
                snprintf(src_choice, sizeof(src_choice), "%s", state->conflicts[i].source);
                break;
            }
        }
    }
    source_entry_t src;
    found_title_t found;
    if (find_source_title(cfg, src_choice[0] ? src_choice : NULL, title, &src, &found) != 0) {
        snprintf(result, resultsz, "titre %s introuvable dans les sources locales", title);
        return -1;
    }
    syncc_t *ctx = xcalloc(1, sizeof(*ctx));
    sync_summary_t dummy;
    memset(&dummy, 0, sizeof(dummy));
    ctx_init(ctx, repo, state, cfg, &dummy);
    pull_manifests(ctx);
    if (ctx->n_remotes > 0 && !remotes_any_ok(ctx)) {
        snprintf(result, resultsz, "remotes injoignables");
        ctx_free(ctx);
    free(ctx);
        return -1;
    }
    tree_t tree;
    if (tree_build(found.dir, &tree) != 0) {
        snprintf(result, resultsz, "scan de %s impossible", title);
        ctx_free(ctx);
    free(ctx);
        return -1;
    }
    manifest_t head;
    manifest_init(&head);
    int have_head = (head_for(ctx, title, &head) == 0);
    int rc = -1;
    if (strcmp(keep, "local") == 0) {
        const char *base_id = state_get_base(state, src.id, title);
        const char *parent = have_head ? head.snapshot_id : base_id;
        manifest_t snap;
        manifest_init(&snap);
        char err[256] = "";
        if (create_or_reuse_snapshot(ctx, &src, &found, &tree, parent, "conflict-resolved-local",
                                     1, &snap, err, sizeof(err)) != 0) {
            snprintf(result, resultsz, "snapshot impossible : %s", err);
        } else {
            state_unmark_local_only(state, snap.snapshot_id);
            int ok_count = 0;
            push_snapshot(ctx, &snap, &ok_count);
            if (ctx->n_remotes > 0 && ok_count == 0) {
                state_mark_local_only(state, snap.snapshot_id, "conflict-resolved-local");
                snprintf(result, resultsz, "push impossible vers les remotes");
            } else {
                state_set_base(state, src.id, title, snap.snapshot_id);
                state_resolve_conflicts(state, src.id, title);
                state_add_logf(state, "resolve", src.id, title, "local conserve -> %s", snap.snapshot_id);
                snprintf(result, resultsz, "%s", snap.snapshot_id);
                rc = 0;
            }
            manifest_free(&snap);
        }
    } else {
        manifest_t target;
        manifest_init(&target);
        int have_target = 0;
        if (have_head) { manifest_copy(&target, &head); have_target = 1; }
        else {
            for (int i = 0; i < state->n_conflicts; i++) {
                if (strcmp(state->conflicts[i].title_id, title) == 0 &&
                    repo_load_manifest_exact(repo, title, state->conflicts[i].remote_snapshot_id, &target) == 0) {
                    have_target = 1; break;
                }
            }
        }
        if (!have_target) {
            snprintf(result, resultsz, "aucune version distante pour %s", title);
        } else if (cfg->read_only) {
            snprintf(result, resultsz, "source en lecture seule");
        } else {
            char err[256] = "";
            if (strcmp(tree.tree_hash, target.tree_hash) != 0) {
                manifest_t loser;
                manifest_init(&loser);
                if (create_or_reuse_snapshot(ctx, &src, &found, &tree, target.snapshot_id,
                                             "conflict-local-loser", 1, &loser, err, sizeof(err)) == 0) {
                    state_mark_local_only(state, loser.snapshot_id, "version locale perdante");
                }
                manifest_free(&loser);
            }
            if (sync_ensure_objects(repo, cfg, &target, err, sizeof(err)) != 0 ||
                source_apply_manifest(repo, &target, src.root, title, NULL, NULL, err, sizeof(err)) != 0) {
                snprintf(result, resultsz, "application distante impossible : %s", err);
            } else {
                state_set_base(state, src.id, title, target.snapshot_id);
                state_resolve_conflicts(state, src.id, title);
                state_add_logf(state, "resolve", src.id, title, "remote applique -> %s", target.snapshot_id);
                snprintf(result, resultsz, "%s", target.snapshot_id);
                rc = 0;
            }
            manifest_free(&target);
        }
    }
    manifest_free(&head);
    tree_free(&tree);
    ctx_free(ctx);
    free(ctx);
    return rc;
}

/* ----------------------------------------------------------- restore */

typedef struct {
    char patterns[1024];
} pattern_ctx_t;

/* glob simple (* et ?) — evite fnmatch qui pointe vers libScePosixForWebKit en app native */
static int glob_match(const char *pat, const char *str) {
    while (*pat) {
        if (*pat == '*') {
            while (pat[1] == '*') pat++;
            if (!pat[1]) return 1;
            for (const char *t = str; ; t++) {
                if (glob_match(pat + 1, t)) return 1;
                if (!*t) return 0;
            }
        } else if (*pat == '?') {
            if (!*str) return 0;
            pat++; str++;
        } else {
            if (*pat != *str) return 0;
            pat++; str++;
        }
    }
    return *str == '\0';
}

static int pattern_filter(const char *path, void *vctx) {
    const pattern_ctx_t *pc = (const pattern_ctx_t *)vctx;
    if (!pc->patterns[0]) return 1;
    char buf[1024];
    snprintf(buf, sizeof(buf), "%s", pc->patterns);
    char *saveptr = NULL;
    for (char *tok = strtok_r(buf, ",;\n", &saveptr); tok; tok = strtok_r(NULL, ",;\n", &saveptr)) {
        str_trim(tok);
        if (!tok[0]) continue;
        if (glob_match(tok, path)) return 1;
        if (!strchr(tok, '/')) {
            const char *base = path_basename(path);
            if (glob_match(tok, base)) return 1;
        }
    }
    return 0;
}

int sync_restore(repo_t *repo, state_t *state, app_config_t *cfg,
                 const char *raw_title, const char *snapshot_prefix,
                 const char *mode, const char *patterns, const char *export_dest,
                 char *result, size_t resultsz) {
    char title[16];
    if (!title_id_valid(raw_title)) { snprintf(result, resultsz, "titre invalide"); return -1; }
    title_id_normalize(raw_title, title, sizeof(title));
    manifest_t snap;
    manifest_init(&snap);
    if (snapshot_prefix && snapshot_prefix[0]) {
        int ambiguous = 0;
        if (repo_find_manifest_prefix(repo, title, snapshot_prefix, &snap, &ambiguous) != 0) {
            snprintf(result, resultsz, ambiguous ? "prefixe de snapshot ambigu" : "snapshot introuvable");
            manifest_free(&snap);
            return -1;
        }
    } else {
        manifest_list_t all;
        repo_list_manifests(repo, title, &all);
        if (all.count == 0) {
            snprintf(result, resultsz, "aucune version pour %s", title);
            manifest_list_free(&all);
            manifest_free(&snap);
            return -1;
        }
        manifest_copy(&snap, &all.items[all.count - 1]);
        manifest_list_free(&all);
    }
    char err[256] = "";
    if (sync_ensure_objects(repo, cfg, &snap, err, sizeof(err)) != 0) {
        snprintf(result, resultsz, "%s", err);
        manifest_free(&snap);
        return -1;
    }
    if (!mode || strcmp(mode, "source") == 0) {
        if (cfg->read_only) {
            snprintf(result, resultsz, "source en lecture seule");
            manifest_free(&snap);
            return -1;
        }
        source_list_t sources;
        source_discover(cfg->saves_root, &sources);
        if (sources.count == 0) {
            snprintf(result, resultsz, "aucune source locale");
            source_list_free(&sources); manifest_free(&snap);
            return -1;
        }
        source_entry_t *src = &sources.items[0];
        for (int i = 0; i < sources.count; i++) {
            found_list_t fl;
            if (source_scan(&sources.items[i], &fl) == 0) {
                for (int t = 0; t < fl.count; t++) {
                    if (strcmp(fl.items[t].title_id, title) == 0) { src = &sources.items[i]; break; }
                }
            }
            found_list_free(&fl);
        }
        pattern_ctx_t pctx;
        memset(&pctx, 0, sizeof(pctx));
        if (patterns) snprintf(pctx.patterns, sizeof(pctx.patterns), "%s", patterns);
        int selective = pctx.patterns[0] != 0;
        if (source_apply_manifest(repo, &snap, src->root, title,
                                  selective ? pattern_filter : NULL,
                                  selective ? &pctx : NULL, err, sizeof(err)) != 0) {
            snprintf(result, resultsz, "%s", err);
            source_list_free(&sources); manifest_free(&snap);
            return -1;
        }
        if (cfg->n_remotes == 0) state_set_base(state, src->id, title, snap.snapshot_id);
        int closed = state_resolve_conflicts(state, src->id, title);
        state_add_logf(state, "restore-source", src->id, title,
                       "snapshot %s applique%s", snap.snapshot_id, selective ? " (selectif)" : "");
        snprintf(result, resultsz, "%s|%s|%d", src->id, snap.snapshot_id, closed);
        source_list_free(&sources);
        manifest_free(&snap);
        return 0;
    }
    /* export vers dossier */
    char dest[PS5SYNC_PATH_MAX];
    if (export_dest && export_dest[0]) snprintf(dest, sizeof(dest), "%s", export_dest);
    else {
        char shortid[13];
        snprintf(shortid, sizeof(shortid), "%.12s", snap.snapshot_id);
        snprintf(dest, sizeof(dest), "%s/%s-%s", PS5SYNC_EXPORT_DIR, title, shortid);
    }
    pattern_ctx_t pctx;
    memset(&pctx, 0, sizeof(pctx));
    if (patterns) snprintf(pctx.patterns, sizeof(pctx.patterns), "%s", patterns);
    int created = 0, skipped = 0;
    if (repo_export_manifest_to_dir(repo, &snap, dest,
                                    pctx.patterns[0] ? pattern_filter : NULL,
                                    &pctx, &created, &skipped) != 0) {
        snprintf(result, resultsz, "export impossible vers %s", dest);
        manifest_free(&snap);
        return -1;
    }
    state_add_logf(state, "restore-export", "", title, "snapshot %s exporte vers %s (%d fichiers)",
                   snap.snapshot_id, dest, created);
    snprintf(result, resultsz, "%s|%d|%d", dest, created, skipped);
    manifest_free(&snap);
    return 0;
}

/* ------------------------------------------------------- quick scan UI */
static void quick_scan_dir(const char *root, uint64_t *size, int *files, long long *mtime_sec) {
    strlist_t names;
    strlist_init(&names);
    if (list_dir(root, &names, 1) != 0) {
        strlist_free(&names);
        return;
    }
    for (int i = 0; i < names.count; i++) {
        const char *name = names.items[i];
        if (str_startswith(name, ".ps5sync-")) continue;
        char full[PS5SYNC_PATH_MAX];
        path_join(full, sizeof(full), root, name);
        struct stat st;
        if (lstat(full, &st) != 0) continue;
        if (S_ISLNK(st.st_mode)) continue;
        if (S_ISDIR(st.st_mode)) {
            quick_scan_dir(full, size, files, mtime_sec);
        } else if (S_ISREG(st.st_mode)) {
            (*files)++;
            *size += (uint64_t)st.st_size;
            if ((long long)st.st_mtime > *mtime_sec) *mtime_sec = (long long)st.st_mtime;
        }
    }
    strlist_free(&names);
}

int sync_scan_quick(const app_config_t *cfg, save_status_list_t *status_out) {
    save_status_list_init(status_out);
    source_list_t sources;
    if (source_discover(cfg->saves_root, &sources) != 0) {
        source_list_free(&sources);
        return -1;
    }
    for (int si = 0; si < sources.count; si++) {
        found_list_t found;
        if (source_scan(&sources.items[si], &found) != 0) {
            found_list_free(&found);
            continue;
        }
        for (int t = 0; t < found.count; t++) {
            save_status_t s;
            memset(&s, 0, sizeof(s));
            snprintf(s.title_id, sizeof(s.title_id), "%s", found.items[t].title_id);
            snprintf(s.name, sizeof(s.name), "%s",
                     found.items[t].meta.title[0] ? found.items[t].meta.title
                                                  : found.items[t].title_id);
            snprintf(s.app_ver, sizeof(s.app_ver), "%s", found.items[t].meta.app_ver);
            snprintf(s.category, sizeof(s.category), "%s", found.items[t].meta.category);
            snprintf(s.source, sizeof(s.source), "%s", sources.items[si].id);
            snprintf(s.state, sizeof(s.state), "pending");
            uint64_t size = 0;
            int files = 0;
            long long mtime = 0;
            quick_scan_dir(found.items[t].dir, &size, &files, &mtime);
            s.size = size;
            s.files = files;
            s.updated_at = mtime;
            save_status_list_add(status_out, &s);
        }
        found_list_free(&found);
    }
    source_list_free(&sources);
    return 0;
}

/* ----------------------------------------------------------- gc */

int sync_gc(repo_t *repo, state_t *state, app_config_t *cfg, int keep,
            int remote_too, int apply, char *result, size_t resultsz) {
    if (keep <= 0) {
        snprintf(result, resultsz, "retention illimitee (keep=0)");
        return 0;
    }
    strlist_t protected_sids;
    strlist_init(&protected_sids);
    for (int i = 0; i < state->n_bases; i++) strlist_add(&protected_sids, state->bases[i].snapshot_id);
    int del_snaps = 0, del_objs = 0;
    repo_gc(repo, keep, &protected_sids, apply, &del_snaps, &del_objs);
    strlist_free(&protected_sids);
    int remote_deleted = 0;
    if (remote_too && cfg->n_remotes > 0) {
        for (int ri = 0; ri < cfg->n_remotes; ri++) {
            remote_t r;
            remote_init(&r, &cfg->remotes[ri]);
            strlist_t keys; strlist_init(&keys);
            if (remote_list(&r, "snapshots/", &keys) != 0) {
                cfg->remotes[ri].last_ok = 0;
                snprintf(cfg->remotes[ri].last_error, sizeof(cfg->remotes[ri].last_error), "%s", r.cfg.last_error);
                strlist_free(&keys);
                remote_close(&r);
                continue;
            }
            manifest_list_t all; manifest_list_init(&all);
            strlist_t keystr; strlist_init(&keystr);
            for (int k = 0; k < keys.count; k++) {
                const char *key = keys.items[k];
                if (!str_endswith(key, ".manifest")) continue;
                bytebuf_t raw; bytebuf_init(&raw);
                if (remote_get_bytes(&r, key, &raw) != 0) { bytebuf_free(&raw); continue; }
                manifest_t m;
                if (manifest_parse_text((const char *)raw.data, raw.len, &m) == 0) {
                    manifest_list_add(&all, &m);
                    strlist_add(&keystr, key);
                    manifest_free(&m);
                }
                bytebuf_free(&raw);
            }
            manifest_list_sort(&all);
            strlist_t kept_sids; strlist_init(&kept_sids);
            strlist_t titles; strlist_init(&titles);
            for (int i = 0; i < all.count; i++) if (!strlist_contains(&titles, all.items[i].title_id)) strlist_add(&titles, all.items[i].title_id);
            for (int ti = 0; ti < titles.count; ti++) {
                manifest_list_t per; manifest_list_init(&per);
                for (int i = 0; i < all.count; i++) if (strcmp(all.items[i].title_id, titles.items[ti]) == 0) manifest_list_add(&per, &all.items[i]);
                manifest_list_sort(&per);
                for (int i = 0; i < per.count; i++) {
                    if (i >= per.count - keep) {
                        strlist_add(&kept_sids, per.items[i].snapshot_id);
                    } else {
                        const char *sid = per.items[i].snapshot_id;
                        remote_deleted++;
                        if (apply) {
                            char pkey[128];
                            snprintf(pkey, sizeof(pkey), "pruned/%s.manifest", sid);
                            remote_put_bytes(&r, pkey, "pruned\n", 7);
                            char skey[256];
                            snprintf(skey, sizeof(skey), "snapshots/%s/%s.manifest", per.items[i].title_id, sid);
                            remote_delete(&r, skey);
                        }
                    }
                }
                manifest_list_free(&per);
            }
            if (apply) {
                strlist_t referenced; strlist_init(&referenced);
                for (int i = 0; i < all.count; i++) {
                    if (!strlist_contains(&kept_sids, all.items[i].snapshot_id)) continue;
                    for (int f = 0; f < all.items[i].n_files; f++) {
                        if (!strlist_contains(&referenced, all.items[i].files[f].sha256))
                            strlist_add(&referenced, all.items[i].files[f].sha256);
                    }
                }
                strlist_t okeys; strlist_init(&okeys);
                if (remote_list(&r, "objects/", &okeys) == 0) {
                    for (int k = 0; k < okeys.count; k++) {
                        const char *base = path_basename(okeys.items[k]);
                        if (!strlist_contains(&referenced, base)) remote_delete(&r, okeys.items[k]);
                    }
                }
                strlist_free(&okeys);
                strlist_free(&referenced);
            }
            strlist_free(&kept_sids);
            strlist_free(&titles);
            strlist_free(&keystr);
            manifest_list_free(&all);
            strlist_free(&keys);
            remote_close(&r);
        }
    }
    snprintf(result, resultsz, "local: %d snapshot(s), %d objet(s)%s%d snapshot(s) distant(s) — %s",
             del_snaps, del_objs, remote_too ? ", " : " ; ", remote_deleted,
             apply ? "applique" : "simulation");
    state_add_logf(state, "gc", "", "", "%s", result);
    return 0;
}
