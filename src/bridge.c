#include "bridge.h"
#include "config.h"
#include "http.h"
#include "repo.h"
#include "state.h"
#include "sync.h"
#include "util.h"
#include "version.h"
#include "web.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifdef __PROSPERO__

static app_t g_app;
static int g_started = 0;
static char g_diag[256] = "";
static pthread_mutex_t g_remote_cache_mutex = PTHREAD_MUTEX_INITIALIZER;
static bridge_remote_t g_remote_cache[CFG_MAX_REMOTES];
static int g_remote_cache_count = 0;
static void bridge_cache_remotes_locked(void);
static void bridge_fill_remote(bridge_remote_t *dst, const remote_cfg_t *r);

void ps5sync_ui_set_diag(const char *msg) {
    snprintf(g_diag, sizeof(g_diag), "%s", msg ? msg : "");
}

static void *bridge_web_loop(void *arg) {
    (void)arg;
    for (;;) {
        web_poll(now_ms());
        usleep(20000);
    }
    return NULL;
}

static void *bridge_sync_loop(void *arg) {
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&g_app.req_mutex);
        int stop = g_app.req_stop;
        int requested = g_app.req_sync;
        if (requested) g_app.req_sync = 0;
        pthread_mutex_unlock(&g_app.req_mutex);
        if (stop) break;
        if (!requested) {
            long long last = g_app.last_attempt;
            int interval = g_app.cfg.interval;
            if (interval < 5) interval = 5;
            long long now = now_sec();
            if (last > 0 && now < last + interval) {
                usleep(200000);
                continue;
            }
        }
        pthread_mutex_lock(&g_app.mutex);
        app_run_sync_locked(&g_app);
        bridge_cache_remotes_locked();
        pthread_mutex_unlock(&g_app.mutex);
    }
    return NULL;
}

static void start_thread(pthread_t *tid, void *(*fn)(void *)) {
    pthread_attr_t attr;
    int have = (pthread_attr_init(&attr) == 0);
    if (have) pthread_attr_setstacksize(&attr, 512 * 1024);
    int rc = pthread_create(tid, have ? &attr : NULL, fn, NULL);
    if (have) pthread_attr_destroy(&attr);
    if (rc == 0) pthread_detach(*tid);
}

void ps5sync_ui_start(void) {
    if (g_started) return;
    if (app_init(&g_app, PS5SYNC_STATE_DIR) != 0) {
        /* continue : l'UI affichera l'etat par defaut */
    }
    http_global_init();
    web_init(&g_app, g_app.port);
    pthread_mutex_lock(&g_app.mutex);
    save_status_list_t quick;
    if (sync_scan_quick(&g_app.cfg, &quick) == 0) {
        save_status_list_free(&g_app.last_status);
        g_app.last_status = quick;
    } else {
        save_status_list_free(&quick);
    }
    bridge_cache_remotes_locked();
    app_refresh_cache_locked(&g_app);
    pthread_mutex_unlock(&g_app.mutex);
    pthread_t t1, t2;
    start_thread(&t1, bridge_web_loop);
    start_thread(&t2, bridge_sync_loop);
    g_started = 1;
}

int ps5sync_ui_snapshot(dashboard_snapshot_t *out) {
    if (!g_started) ps5sync_ui_start();
    int rc = app_get_snapshot(&g_app, out);
    if (g_diag[0]) snprintf(out->diag, sizeof(out->diag), "%s", g_diag);
    return rc;
}

void ps5sync_ui_sync_now(void) {
    if (!g_started) ps5sync_ui_start();
    app_request_sync(&g_app);
}

int ps5sync_ui_versions(const char *title, bridge_version_t *out, int max, int *total) {
    if (total) *total = 0;
    if (!g_started) ps5sync_ui_start();
    pthread_mutex_lock(&g_app.mutex);
    manifest_list_t list;
    repo_list_manifests(&g_app.repo, title, &list);
    if (total) *total = list.count;
    int n = 0;
    for (int i = list.count - 1; i >= 0 && n < max; i--) {
        manifest_t *m = &list.items[i];
        bridge_version_t *v = &out[n++];
        memset(v, 0, sizeof(*v));
        snprintf(v->snapshot_id, sizeof(v->snapshot_id), "%s", m->snapshot_id);
        format_iso(m->created_at / 1000000LL, v->created_iso, sizeof(v->created_iso));
        snprintf(v->label, sizeof(v->label), "%s", m->label);
        snprintf(v->origin, sizeof(v->origin), "%s", m->origin);
        snprintf(v->app_ver, sizeof(v->app_ver), "%s", m->meta_app_ver);
        v->total_size = m->total_size;
        v->files = m->n_files;
        v->local_only = state_is_local_only(&g_app.state, m->snapshot_id);
    }
    manifest_list_free(&list);
    pthread_mutex_unlock(&g_app.mutex);
    return n;
}

int ps5sync_ui_restore(const char *title, const char *snapshot, const char *mode,
                       const char *files, char *result, int resultsz) {
    if (!g_started) ps5sync_ui_start();
    char export_dest[PS5SYNC_PATH_MAX] = "";
    if (mode && strcmp(mode, "export") == 0) {
        char tag[16];
        size_t si = 0;
        for (size_t k = 0; snapshot && snapshot[k] && si + 1 < sizeof(tag) && si < 12; k++) {
            char c = snapshot[k];
            if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
                (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'z'))
                tag[si++] = c;
        }
        tag[si] = 0;
        if (!tag[0]) snprintf(tag, sizeof(tag), "latest");
        snprintf(export_dest, sizeof(export_dest), "%s/%s-%s", g_app.export_dir, title, tag);
    }
    pthread_mutex_lock(&g_app.mutex);
    char res[1024] = "";
    int rc = sync_restore(&g_app.repo, &g_app.state, &g_app.cfg, title, snapshot, mode,
                          files, export_dest[0] ? export_dest : NULL, res, sizeof(res));
    if (rc == 0) {
        state_save(&g_app.state, g_app.state_path);
        app_refresh_cache_locked(&g_app);
    }
    pthread_mutex_unlock(&g_app.mutex);
    if (rc == 0 && mode && strcmp(mode, "source") == 0) app_request_sync(&g_app);
    if (result && resultsz > 0) snprintf(result, (size_t)resultsz, "%s", res[0] ? res : (rc == 0 ? "OK" : "ECHEC"));
    return rc;
}

int ps5sync_ui_resolve(const char *title, const char *keep, const char *source,
                       char *result, int resultsz) {
    if (!g_started) ps5sync_ui_start();
    pthread_mutex_lock(&g_app.mutex);
    char res[1024] = "";
    int rc = sync_resolve(&g_app.repo, &g_app.state, &g_app.cfg, title, source, keep, res, sizeof(res));
    if (rc == 0) {
        state_save(&g_app.state, g_app.state_path);
        app_refresh_cache_locked(&g_app);
    }
    pthread_mutex_unlock(&g_app.mutex);
    if (rc == 0) app_request_sync(&g_app);
    if (result && resultsz > 0) snprintf(result, (size_t)resultsz, "%s", res[0] ? res : (rc == 0 ? "OK" : "ECHEC"));
    return rc;
}

int ps5sync_ui_gc(int keep, int remote, int apply, char *result, int resultsz) {
    if (!g_started) ps5sync_ui_start();
    pthread_mutex_lock(&g_app.mutex);
    char res[1024] = "";
    int rc = sync_gc(&g_app.repo, &g_app.state, &g_app.cfg, keep, remote, apply, res, sizeof(res));
    if (rc == 0) {
        state_save(&g_app.state, g_app.state_path);
        app_refresh_cache_locked(&g_app);
    }
    pthread_mutex_unlock(&g_app.mutex);
    if (result && resultsz > 0) snprintf(result, (size_t)resultsz, "%s", res);
    return rc;
}

static void bridge_fill_remote(bridge_remote_t *dst, const remote_cfg_t *r) {
    memset(dst, 0, sizeof(*dst));
    snprintf(dst->name, sizeof(dst->name), "%s", r->name);
    snprintf(dst->kind, sizeof(dst->kind), "%s", remote_kind_name(r->kind));
    dst->port = r->port > 0 ? r->port : (r->kind == REMOTE_FTP ? 21 : (r->kind == REMOTE_SFTP ? 22 : 0));
    dst->ftp_active = r->ftp_active ? 1 : 0;
    snprintf(dst->path, sizeof(dst->path), "%s", r->path);
    snprintf(dst->url, sizeof(dst->url), "%s", r->url);
    snprintf(dst->username, sizeof(dst->username), "%s", r->username);
    snprintf(dst->password, sizeof(dst->password), "%s", r->password);
    snprintf(dst->prefix, sizeof(dst->prefix), "%s", r->prefix);
    snprintf(dst->endpoint, sizeof(dst->endpoint), "%s", r->endpoint);
    snprintf(dst->bucket, sizeof(dst->bucket), "%s", r->bucket);
    snprintf(dst->region, sizeof(dst->region), "%s", r->region);
    snprintf(dst->access_key, sizeof(dst->access_key), "%s", r->access_key);
    snprintf(dst->secret_key, sizeof(dst->secret_key), "%s", r->secret_key);
    dst->path_style = r->path_style;
    dst->verify_tls = r->verify_tls;
}

static void bridge_cache_remotes_locked(void) {
    bridge_remote_t tmp[CFG_MAX_REMOTES];
    int count = g_app.cfg.n_remotes;
    if (count < 0) count = 0;
    if (count > CFG_MAX_REMOTES) count = CFG_MAX_REMOTES;
    for (int i = 0; i < count; i++) bridge_fill_remote(&tmp[i], &g_app.cfg.remotes[i]);
    pthread_mutex_lock(&g_remote_cache_mutex);
    for (int i = 0; i < count; i++) g_remote_cache[i] = tmp[i];
    g_remote_cache_count = count;
    pthread_mutex_unlock(&g_remote_cache_mutex);
}

/* Rafraichit le cache si le mutex applicatif est libre, sans jamais bloquer
 * l'UI pendant une synchro (qui peut durer plusieurs secondes). */
static void bridge_try_refresh_remote_cache(void) {
    if (pthread_mutex_trylock(&g_app.mutex) == 0) {
        bridge_cache_remotes_locked();
        pthread_mutex_unlock(&g_app.mutex);
    }
}

int ps5sync_ui_remote_list(bridge_remote_t *out, int max, int *total) {
    if (!g_started) ps5sync_ui_start();
    bridge_try_refresh_remote_cache();
    pthread_mutex_lock(&g_remote_cache_mutex);
    if (total) *total = g_remote_cache_count;
    int n = 0;
    for (int i = 0; i < g_remote_cache_count && n < max; i++)
        out[n++] = g_remote_cache[i];
    pthread_mutex_unlock(&g_remote_cache_mutex);
    return n;
}

int ps5sync_ui_remote_save(const bridge_remote_t *remote, const char *original_name,
                           char *result, int resultsz) {
    if (!g_started) ps5sync_ui_start();
    char err[256] = "";
    int rc = -1;
    char name[48];
    snprintf(name, sizeof(name), "%s", remote ? remote->name : "");
    str_trim(name);
    if (!name[0]) {
        snprintf(err, sizeof(err), "nom requis");
    } else if (strchr(name, '[') || strchr(name, ']') || strchr(name, '\n') || strchr(name, '\r')) {
        snprintf(err, sizeof(err), "nom invalide");
    } else {
        remote_kind_t kind;
        if (strcmp(remote->kind, "folder") == 0) kind = REMOTE_FOLDER;
        else if (strcmp(remote->kind, "webdav") == 0) kind = REMOTE_WEBDAV;
        else if (strcmp(remote->kind, "s3") == 0) kind = REMOTE_S3;
        else if (strcmp(remote->kind, "ftp") == 0) kind = REMOTE_FTP;
        else if (strcmp(remote->kind, "sftp") == 0) kind = REMOTE_SFTP;
        else kind = (remote_kind_t)-1;
        if (kind != REMOTE_FOLDER && kind != REMOTE_WEBDAV && kind != REMOTE_S3 &&
            kind != REMOTE_FTP && kind != REMOTE_SFTP) {
            snprintf(err, sizeof(err), "type de distant invalide");
        } else if (kind == REMOTE_FOLDER && !remote->path[0]) {
            snprintf(err, sizeof(err), "chemin requis");
        } else if ((kind == REMOTE_WEBDAV || kind == REMOTE_FTP || kind == REMOTE_SFTP) &&
                   !remote->url[0]) {
            snprintf(err, sizeof(err), kind == REMOTE_WEBDAV ? "URL requise" : "serveur requis");
        } else if ((kind == REMOTE_FTP || kind == REMOTE_SFTP) &&
                   (remote->port < 0 || remote->port > 65535)) {
            snprintf(err, sizeof(err), "port invalide (1-65535)");
        } else if (kind == REMOTE_S3 && (!remote->endpoint[0] || !remote->bucket[0] ||
                                         !remote->access_key[0] || !remote->secret_key[0])) {
            snprintf(err, sizeof(err), "endpoint, bucket, access_key et secret_key requis");
        } else {
            pthread_mutex_lock(&g_app.mutex);
            app_config_t *cfg = xcalloc(1, sizeof(*cfg));
            *cfg = g_app.cfg;
            int target = -1;
            for (int i = 0; i < cfg->n_remotes; i++) {
                if (original_name && original_name[0] &&
                    strcmp(cfg->remotes[i].name, original_name) == 0) {
                    target = i;
                    break;
                }
            }
            for (int i = 0; i < cfg->n_remotes; i++) {
                if (i != target && strcmp(cfg->remotes[i].name, name) == 0) {
                    snprintf(err, sizeof(err), "un distant porte deja ce nom");
                    target = -2;
                    break;
                }
            }
            if (target == -2) {
                /* erreur deja renseignee */
            } else if (target < 0 && cfg->n_remotes >= CFG_MAX_REMOTES) {
                snprintf(err, sizeof(err), "limite de %d distants atteinte", CFG_MAX_REMOTES);
            } else {
                if (target < 0) target = cfg->n_remotes++;
                remote_cfg_t *r = &cfg->remotes[target];
                int last_ok = r->last_ok;
                long long last_sync = r->last_sync;
                char last_error[256];
                snprintf(last_error, sizeof(last_error), "%s", r->last_error);
                if (original_name && original_name[0]) {
                    /* conserve l'etat runtime lors d'une modification */
                } else {
                    last_ok = 0; last_sync = 0; last_error[0] = 0;
                }
                memset(r, 0, sizeof(*r));
                snprintf(r->name, sizeof(r->name), "%s", name);
                r->kind = kind;
                r->path_style = 1;
                r->verify_tls = 1;
                snprintf(r->prefix, sizeof(r->prefix), "ps5sync");
                snprintf(r->region, sizeof(r->region), "us-east-1");
                r->last_ok = last_ok;
                r->last_sync = last_sync;
                snprintf(r->last_error, sizeof(r->last_error), "%s", last_error);
                if (kind == REMOTE_FOLDER) {
                    snprintf(r->path, sizeof(r->path), "%s", remote->path);
                } else if (kind == REMOTE_WEBDAV || kind == REMOTE_FTP || kind == REMOTE_SFTP) {
                    snprintf(r->url, sizeof(r->url), "%s", remote->url);
                    snprintf(r->username, sizeof(r->username), "%s", remote->username);
                    snprintf(r->password, sizeof(r->password), "%s", remote->password);
                    if (remote->prefix[0]) snprintf(r->prefix, sizeof(r->prefix), "%s", remote->prefix);
                    if (kind == REMOTE_FTP || kind == REMOTE_SFTP)
                        r->port = remote->port > 0 ? remote->port : (kind == REMOTE_FTP ? 21 : 22);
                    if (kind == REMOTE_FTP)
                        r->ftp_active = remote->ftp_active ? 1 : 0;
                    if (kind == REMOTE_WEBDAV)
                        r->verify_tls = remote->verify_tls ? 1 : 0;
                } else {
                    snprintf(r->endpoint, sizeof(r->endpoint), "%s", remote->endpoint);
                    snprintf(r->bucket, sizeof(r->bucket), "%s", remote->bucket);
                    if (remote->region[0]) snprintf(r->region, sizeof(r->region), "%s", remote->region);
                    snprintf(r->access_key, sizeof(r->access_key), "%s", remote->access_key);
                    snprintf(r->secret_key, sizeof(r->secret_key), "%s", remote->secret_key);
                    if (remote->prefix[0]) snprintf(r->prefix, sizeof(r->prefix), "%s", remote->prefix);
                    r->path_style = remote->path_style ? 1 : 0;
                    r->verify_tls = remote->verify_tls ? 1 : 0;
                }
                if (config_save_text(g_app.config_path, cfg) != 0) {
                    snprintf(err, sizeof(err), "ecriture de la configuration impossible");
                } else {
                    g_app.cfg = *cfg;
                    bridge_cache_remotes_locked();
                    app_refresh_cache_locked(&g_app);
                    rc = 0;
                }
            }
            pthread_mutex_unlock(&g_app.mutex);
            free(cfg);
            if (rc == 0) app_request_sync(&g_app);
        }
    }
    if (result && resultsz > 0)
        snprintf(result, (size_t)resultsz, "%s", rc == 0 ? name : err);
    return rc == 0 ? 0 : -1;
}

int ps5sync_ui_remote_delete(const char *name, char *result, int resultsz) {
    if (!g_started) ps5sync_ui_start();
    char err[128] = "";
    int rc = -1;
    pthread_mutex_lock(&g_app.mutex);
    int found = -1;
    for (int i = 0; i < g_app.cfg.n_remotes; i++) {
        if (strcmp(g_app.cfg.remotes[i].name, name ? name : "") == 0) {
            found = i;
            break;
        }
    }
    if (found < 0) {
        snprintf(err, sizeof(err), "distant introuvable");
    } else {
        for (int i = found; i + 1 < g_app.cfg.n_remotes; i++)
            g_app.cfg.remotes[i] = g_app.cfg.remotes[i + 1];
        g_app.cfg.n_remotes--;
        memset(&g_app.cfg.remotes[g_app.cfg.n_remotes], 0, sizeof(remote_cfg_t));
        if (config_save_text(g_app.config_path, &g_app.cfg) != 0) {
            snprintf(err, sizeof(err), "ecriture de la configuration impossible");
        } else {
            bridge_cache_remotes_locked();
            app_refresh_cache_locked(&g_app);
            rc = 0;
        }
    }
    pthread_mutex_unlock(&g_app.mutex);
    if (rc == 0) app_request_sync(&g_app);
    if (result && resultsz > 0)
        snprintf(result, (size_t)resultsz, "%s", rc == 0 ? "OK" : err);
    return rc == 0 ? 0 : -1;
}

#else /* apercu hote : donnees de demonstration */

static dashboard_snapshot_t g_mock;

static void mock_init(void) {
    static int done = 0;
    if (done) return;
    done = 1;
    memset(&g_mock, 0, sizeof(g_mock));
    g_mock.ok = 1; g_mock.web_ok = 1; g_mock.http_ready = 1;
    g_mock.port = 8096; g_mock.interval = 300; g_mock.retention = 30;
    snprintf(g_mock.device_id, sizeof(g_mock.device_id), "PS5-CONSOLE");
    snprintf(g_mock.policy, sizeof(g_mock.policy), "keep-both");
    g_mock.last_sync = 1798276000; g_mock.last_attempt = 1798276000;
    g_mock.pushed = 2; g_mock.pulled = 3; g_mock.up_to_date = 6;
    g_mock.versions_count = 27;
    g_mock.n_remotes = 2;
    snprintf(g_mock.remotes[0].name, sizeof(g_mock.remotes[0].name), "nas-salon");
    snprintf(g_mock.remotes[0].type, sizeof(g_mock.remotes[0].type), "folder");
    g_mock.remotes[0].ok = 1;
    snprintf(g_mock.remotes[1].name, sizeof(g_mock.remotes[1].name), "nextcloud");
    snprintf(g_mock.remotes[1].type, sizeof(g_mock.remotes[1].type), "webdav");
    g_mock.remotes[1].ok = 1;
    static const char *names[] = {"Astro Bot", "Demon's Souls", "God of War Ragnarok",
                                  "Gran Turismo 7", "Spider-Man 2", "Horizon Forbidden West",
                                  "Ratchet & Clank", "Returnal", "Stellar Blade"};
    static const unsigned long long sizes[] = {8123456ULL, 41234567ULL, 210000000ULL,
                                               99000000ULL, 187000000ULL, 154000000ULL,
                                               102000000ULL, 72000000ULL, 88000000ULL};
    g_mock.n_conflicts = 1;
    snprintf(g_mock.conflict_list[0].title_id, sizeof(g_mock.conflict_list[0].title_id), "PPSA01238");
    snprintf(g_mock.conflict_list[0].name, sizeof(g_mock.conflict_list[0].name), "God of War Ragnarok");
    snprintf(g_mock.conflict_list[0].source, sizeof(g_mock.conflict_list[0].source), "ps5-1000000001");
    snprintf(g_mock.conflict_list[0].policy, sizeof(g_mock.conflict_list[0].policy), "keep-both");
    g_mock.unresolved_conflicts = 1;
    g_mock.n_saves = 9;
    for (int i = 0; i < 9; i++) {
        dash_save_t *s = &g_mock.saves[i];
        snprintf(s->title_id, sizeof(s->title_id), i % 2 ? "CUSA%05d" : "PPSA%05d", 1234 + i);
        snprintf(s->name, sizeof(s->name), "%s", names[i]);
        snprintf(s->app_ver, sizeof(s->app_ver), "01.%02d", i + 3);
        snprintf(s->source, sizeof(s->source), "ps5-1000000001");
        snprintf(s->state, sizeof(s->state), i == 4 ? "conflict" : (i == 6 ? "pending" : "synced"));
        s->size = sizes[i]; s->files = 12 + i; s->updated_at = 1798275600 + i * 3600;
    }
}

void ps5sync_ui_start(void) { mock_init(); }
void ps5sync_ui_set_diag(const char *msg) { (void)msg; }
int ps5sync_ui_snapshot(dashboard_snapshot_t *out) {
    mock_init();
    *out = g_mock;
    snprintf(out->saves_root, sizeof(out->saves_root), "/user/home");
    snprintf(out->diag, sizeof(out->diag), "mode apercu hote");
    return 0;
}
void ps5sync_ui_sync_now(void) { mock_init(); }
int ps5sync_ui_versions(const char *title, bridge_version_t *out, int max, int *total) {
    (void)title;
    static const char *labels[] = {"auto", "auto", "conflict-keep-both", "auto"};
    int n = max < 4 ? max : 4;
    for (int i = 0; i < n; i++) {
        bridge_version_t *v = &out[i];
        memset(v, 0, sizeof(*v));
        snprintf(v->snapshot_id, sizeof(v->snapshot_id), "%064d", 1000 + i);
        snprintf(v->created_iso, sizeof(v->created_iso), "2026-12-2%dT18:0%d:00", 6 - i, i);
        snprintf(v->label, sizeof(v->label), "%s", labels[i]);
        snprintf(v->origin, sizeof(v->origin), "ps5:ps5-1000000001");
        snprintf(v->app_ver, sizeof(v->app_ver), "01.03");
        v->total_size = 8123456ULL + i * 1024; v->files = 14 + i; v->local_only = i == 2;
    }
    if (total) *total = 4;
    return n;
}
int ps5sync_ui_restore(const char *title, const char *snapshot, const char *mode,
                       const char *files, char *result, int resultsz) {
    (void)title; (void)snapshot; (void)files;
    snprintf(result, (size_t)resultsz, "%s", (mode && strcmp(mode, "export") == 0) ? "apercu/export" : "OK");
    return 0;
}
int ps5sync_ui_resolve(const char *title, const char *keep, const char *source,
                       char *result, int resultsz) {
    (void)title; (void)keep; (void)source;
    snprintf(result, (size_t)resultsz, "OK");
    return 0;
}
int ps5sync_ui_gc(int keep, int remote, int apply, char *result, int resultsz) {
    (void)keep; (void)remote; (void)apply;
    snprintf(result, (size_t)resultsz, "simulation");
    return 0;
}

static bridge_remote_t g_mock_remotes[CFG_MAX_REMOTES];
static int g_mock_n_remotes = 0;

static void mock_remotes_init(void) {
    if (g_mock_n_remotes != 0) return;
    memset(g_mock_remotes, 0, sizeof(g_mock_remotes));
    g_mock_n_remotes = 2;
    snprintf(g_mock_remotes[0].name, sizeof(g_mock_remotes[0].name), "nas-salon");
    snprintf(g_mock_remotes[0].kind, sizeof(g_mock_remotes[0].kind), "folder");
    snprintf(g_mock_remotes[0].path, sizeof(g_mock_remotes[0].path), "/mnt/nas/ps5sync");
    snprintf(g_mock_remotes[1].name, sizeof(g_mock_remotes[1].name), "nextcloud");
    snprintf(g_mock_remotes[1].kind, sizeof(g_mock_remotes[1].kind), "webdav");
    snprintf(g_mock_remotes[1].url, sizeof(g_mock_remotes[1].url), "http://192.168.1.10:8080/remote.php/dav/files/user");
    snprintf(g_mock_remotes[1].username, sizeof(g_mock_remotes[1].username), "user");
    snprintf(g_mock_remotes[1].prefix, sizeof(g_mock_remotes[1].prefix), "ps5sync");
    g_mock_remotes[1].path_style = 1;
    g_mock_remotes[1].verify_tls = 1;
}

int ps5sync_ui_remote_list(bridge_remote_t *out, int max, int *total) {
    mock_init();
    mock_remotes_init();
    if (total) *total = g_mock_n_remotes;
    int n = g_mock_n_remotes < max ? g_mock_n_remotes : max;
    for (int i = 0; i < n; i++) out[i] = g_mock_remotes[i];
    return n;
}

int ps5sync_ui_remote_save(const bridge_remote_t *remote, const char *original_name,
                           char *result, int resultsz) {
    mock_init();
    mock_remotes_init();
    if (!remote || !remote->name[0] || !remote->kind[0]) {
        snprintf(result, (size_t)resultsz, "nom et type requis");
        return -1;
    }
    int target = -1;
    for (int i = 0; i < g_mock_n_remotes; i++)
        if (original_name && original_name[0] && strcmp(g_mock_remotes[i].name, original_name) == 0)
            target = i;
    for (int i = 0; i < g_mock_n_remotes; i++)
        if (i != target && strcmp(g_mock_remotes[i].name, remote->name) == 0) {
            snprintf(result, (size_t)resultsz, "un distant porte deja ce nom");
            return -1;
        }
    if (target < 0) {
        if (g_mock_n_remotes >= CFG_MAX_REMOTES) {
            snprintf(result, (size_t)resultsz, "limite atteinte");
            return -1;
        }
        target = g_mock_n_remotes++;
    }
    g_mock_remotes[target] = *remote;
    snprintf(result, (size_t)resultsz, "%s", remote->name);
    /* garde l'apercu coherent avec la liste des distants affichee */
    if (target < DASH_MAX_REMOTES) {
        snprintf(g_mock.remotes[target].name, sizeof(g_mock.remotes[target].name), "%s", remote->name);
        snprintf(g_mock.remotes[target].type, sizeof(g_mock.remotes[target].type), "%s", remote->kind);
        g_mock.remotes[target].ok = 1;
        if (g_mock.n_remotes < target + 1) g_mock.n_remotes = target + 1;
    }
    return 0;
}

int ps5sync_ui_remote_delete(const char *name, char *result, int resultsz) {
    mock_init();
    mock_remotes_init();
    int found = -1;
    for (int i = 0; i < g_mock_n_remotes; i++)
        if (strcmp(g_mock_remotes[i].name, name ? name : "") == 0) found = i;
    if (found < 0) {
        snprintf(result, (size_t)resultsz, "distant introuvable");
        return -1;
    }
    for (int i = found; i + 1 < g_mock_n_remotes; i++) g_mock_remotes[i] = g_mock_remotes[i + 1];
    g_mock_n_remotes--;
    memset(&g_mock_remotes[g_mock_n_remotes], 0, sizeof(g_mock_remotes[0]));
    snprintf(result, (size_t)resultsz, "OK");
    return 0;
}
#endif
