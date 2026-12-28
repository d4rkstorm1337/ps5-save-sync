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
#include <string.h>
#include <unistd.h>

#ifdef __PROSPERO__

static app_t g_app;
static int g_started = 0;
static char g_diag[256] = "";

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
    pthread_mutex_lock(&g_app.mutex);
    char res[1024] = "";
    int rc = sync_restore(&g_app.repo, &g_app.state, &g_app.cfg, title, snapshot, mode,
                          files, NULL, res, sizeof(res));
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
#endif
