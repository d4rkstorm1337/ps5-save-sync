#include "app.h"
#include "version.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void app_set_path(app_t *app, char *dst, size_t dstsz, const char *rel) {
    path_join(dst, dstsz, app->state_dir, rel);
}

int app_init(app_t *app, const char *state_dir) {
    memset(app, 0, sizeof(*app));
    snprintf(app->state_dir, sizeof(app->state_dir), "%s", state_dir && state_dir[0] ? state_dir : PS5SYNC_STATE_DIR);
    app_set_path(app, app->config_path, sizeof(app->config_path), "config.ini");
    app_set_path(app, app->repo_path, sizeof(app->repo_path), "repo");
    app_set_path(app, app->state_path, sizeof(app->state_path), "state.txt");
    app_set_path(app, app->log_path, sizeof(app->log_path), "ps5sync.log");
    app_set_path(app, app->export_dir, sizeof(app->export_dir), "exports");
    app_set_path(app, app->stop_path, sizeof(app->stop_path), "stop");
    app_set_path(app, app->pid_path, sizeof(app->pid_path), "ps5sync.pid");
#if defined(__PROSPERO__) && (defined(NATIVE_APP) || defined(PS5SYNC_UI))
    /* /download0 est limite par downloadDataSize (256 Mio) : le depot CAS et les
     * exports vont sur /data (accessible apres elevation Lapy) pour pouvoir
     * stocker toutes les sauvegardes, meme volumineuses. Config/etat/journal
     * restent dans /download0/ps5sync (petits et preservés entre versions). */
    if (is_dir("/data") && mkdir_p("/data/ps5sync", 0755) == 0) {
        char old_repo[PS5SYNC_PATH_MAX];
        path_join(old_repo, sizeof(old_repo), app->state_dir, "repo");
        snprintf(app->repo_path, sizeof(app->repo_path), "/data/ps5sync/repo");
        snprintf(app->export_dir, sizeof(app->export_dir), "/data/ps5sync/exports");
        /* libere l'ancien depot /download0 s'il ne contient aucun snapshot
         * (objets orphelins d'un premier essai) pour ne pas saturer la zone. */
        if (is_dir(old_repo)) {
            char snapdir[PS5SYNC_PATH_MAX];
            path_join(snapdir, sizeof(snapdir), old_repo, "snapshots");
            strlist_t names;
            strlist_init(&names);
            if (list_dir(snapdir, &names, 1) == 0 && names.count == 0)
                rm_rf(old_repo);
            strlist_free(&names);
        }
    }
#endif
    pthread_mutex_init(&app->mutex, NULL);
    pthread_mutex_init(&app->req_mutex, NULL);
    pthread_mutex_init(&app->cache_mutex, NULL);
    config_defaults(&app->cfg);
    save_status_list_init(&app->last_status);
    if (mkdir_p(app->state_dir, 0755) != 0) {
        /* on continue : les chemins restent definis, l'UI signalera l'erreur */
    }
    mkdir_p(app->export_dir, 0755);
    log_init(app->log_path);
    log_line("app: demarrage dans %s", app->state_dir);
    if (config_load(app->config_path, &app->cfg) != 0) {
        config_defaults(&app->cfg);
        config_save_text(app->config_path, &app->cfg);
    }
    log_line("app: config chargee (port=%d interval=%d policy=%s saves=%s)",
             app->cfg.port, app->cfg.interval, app->cfg.policy, app->cfg.saves_root);
    if (repo_init(&app->repo, app->repo_path) != 0) {
        log_line("app: initialisation du depot impossible : %s", app->repo_path);
        /* repli sur /download0/ps5sync/repo si /data pose probleme */
        app_set_path(app, app->repo_path, sizeof(app->repo_path), "repo");
        app_set_path(app, app->export_dir, sizeof(app->export_dir), "exports");
        if (repo_init(&app->repo, app->repo_path) != 0) {
            log_line("app: repli depot impossible : %s", app->repo_path);
            snprintf(app->repo.root, sizeof(app->repo.root), "%s", app->repo_path);
        }
    }
    log_line("app: depot pret");
    state_load(&app->state, app->state_path);
    log_line("app: etat charge");
    app->port = app->cfg.port;
    app->running = 1;
    pthread_mutex_lock(&app->mutex);
    app_refresh_cache_locked(app);
    pthread_mutex_unlock(&app->mutex);
    log_line("app: cache initial pret");
    return 0;
}

void app_free(app_t *app) {
    state_free(&app->state);
    save_status_list_free(&app->last_status);
    free(app->status_json);
    pthread_mutex_destroy(&app->cache_mutex);
    pthread_mutex_destroy(&app->req_mutex);
    pthread_mutex_destroy(&app->mutex);
}

int app_reload_config_locked(app_t *app) {
    app_config_t *fresh = xcalloc(1, sizeof(*fresh));
    if (config_load(app->config_path, fresh) != 0) {
        free(fresh);
        log_line("app: config invalide, conservation de la configuration precedente");
        return -1;
    }
    /* conserve l'etat runtime des remotes de meme nom */
    for (int i = 0; i < fresh->n_remotes; i++) {
        for (int j = 0; j < app->cfg.n_remotes; j++) {
            if (strcmp(fresh->remotes[i].name, app->cfg.remotes[j].name) == 0 &&
                fresh->remotes[i].kind == app->cfg.remotes[j].kind) {
                fresh->remotes[i].last_ok = app->cfg.remotes[j].last_ok;
                fresh->remotes[i].last_sync = app->cfg.remotes[j].last_sync;
                snprintf(fresh->remotes[i].last_error, sizeof(fresh->remotes[i].last_error),
                         "%s", app->cfg.remotes[j].last_error);
                break;
            }
        }
    }
    app->cfg = *fresh;
    free(fresh);
    return 0;
}

static void json_str(sb_t *out, const char *s) {
    sb_puts(out, "\"");
    json_escape(out, s ? s : "");
    sb_puts(out, "\"");
}

static const char *find_title_name(app_t *app, const char *title, const char *local_sid, char *buf, size_t bufsz) {
    for (int i = 0; i < app->last_status.count; i++) {
        if (strcmp(app->last_status.items[i].title_id, title) == 0 && app->last_status.items[i].name[0]) {
            snprintf(buf, bufsz, "%s", app->last_status.items[i].name);
            return buf;
        }
    }
    if (local_sid && local_sid[0]) {
        manifest_t m;
        if (repo_load_manifest_exact(&app->repo, title, local_sid, &m) == 0) {
            snprintf(buf, bufsz, "%s", m.meta_title[0] ? m.meta_title : title);
            manifest_free(&m);
            return buf;
        }
    }
    snprintf(buf, bufsz, "%s", title);
    return buf;
}

void app_refresh_cache_locked(app_t *app) {
    sb_t out; sb_init(&out);
    sb_puts(&out, "{");
    sb_puts(&out, "\"name\":"); json_str(&out, PS5SYNC_NAME);
    sb_printf(&out, ",\"version\":\"%s\",\"build\":%d", PS5SYNC_VERSION, PS5SYNC_BUILD);
    sb_puts(&out, ",\"device_id\":"); json_str(&out, app->cfg.device_id);
    sb_puts(&out, ",\"saves_root\":"); json_str(&out, app->cfg.saves_root);
    sb_printf(&out, ",\"port\":%d,\"interval\":%d,\"policy\":", app->port, app->cfg.interval);
    json_str(&out, app->cfg.policy);
    sb_printf(&out, ",\"retention\":%d,\"read_only\":%s,\"notify\":%s",
              app->cfg.retention, app->cfg.read_only ? "true" : "false",
              app->cfg.notify ? "true" : "false");
    sb_printf(&out, ",\"last_sync\":%lld,\"last_attempt\":%lld,\"web_ok\":%s,\"http_ready\":%s",
              app->state.last_sync, app->last_attempt, app->web_ok ? "true" : "false",
              app->http_ready ? "true" : "false");
    sb_printf(&out, ",\"summary\":{\"ok\":%s,\"pushed\":%d,\"pulled\":%d,\"up_to_date\":%d,"
              "\"conflicts\":%d,\"unresolved_conflicts\":%d,\"errors\":%d,\"warnings\":%d,\"last_error\":",
              app->last_summary.ok ? "true" : "false", app->last_summary.pushed,
              app->last_summary.pulled, app->last_summary.up_to_date,
              app->last_summary.conflicts, app->last_summary.unresolved_conflicts,
              app->last_summary.errors, app->last_summary.warnings);
    json_str(&out, app->last_summary.last_error);
    sb_puts(&out, "}");
    /* remotes */
    sb_puts(&out, ",\"remotes\":[");
    for (int i = 0; i < app->cfg.n_remotes; i++) {
        remote_cfg_t *r = &app->cfg.remotes[i];
        if (i) sb_puts(&out, ",");
        sb_puts(&out, "{\"name\":"); json_str(&out, r->name);
        sb_puts(&out, ",\"type\":"); json_str(&out, remote_kind_name(r->kind));
        sb_printf(&out, ",\"ok\":%s,\"last_sync\":%lld,\"error\":",
                  r->last_ok ? "true" : "false", r->last_sync);
        json_str(&out, r->last_error);
        sb_puts(&out, "}");
    }
    sb_puts(&out, "]");
    /* sauvegardes */
    sb_puts(&out, ",\"saves\":[");
    for (int i = 0; i < app->last_status.count; i++) {
        save_status_t *s = &app->last_status.items[i];
        if (i) sb_puts(&out, ",");
        sb_puts(&out, "{\"title_id\":"); json_str(&out, s->title_id);
        sb_puts(&out, ",\"name\":"); json_str(&out, s->name);
        sb_puts(&out, ",\"app_ver\":"); json_str(&out, s->app_ver);
        sb_puts(&out, ",\"category\":"); json_str(&out, s->category);
        sb_puts(&out, ",\"source\":"); json_str(&out, s->source);
        sb_puts(&out, ",\"state\":"); json_str(&out, s->state);
        sb_printf(&out, ",\"size\":%llu,\"files\":%d,\"updated_at\":%lld}",
                  (unsigned long long)s->size, s->files, s->updated_at);
    }
    sb_puts(&out, "]");
    /* conflits */
    sb_puts(&out, ",\"conflicts\":[");
    for (int i = 0; i < app->state.n_conflicts; i++) {
        conflict_entry_t *c = &app->state.conflicts[i];
        if (i) sb_puts(&out, ",");
        char namebuf[160];
        const char *tname = find_title_name(app, c->title_id, c->local_snapshot_id, namebuf, sizeof(namebuf));
        sb_printf(&out, "{\"id\":%d,\"source\":", c->id);
        json_str(&out, c->source);
        sb_puts(&out, ",\"title_id\":"); json_str(&out, c->title_id);
        sb_puts(&out, ",\"name\":"); json_str(&out, tname);
        sb_puts(&out, ",\"local_snapshot\":"); json_str(&out, c->local_snapshot_id);
        sb_puts(&out, ",\"remote_snapshot\":"); json_str(&out, c->remote_snapshot_id);
        sb_puts(&out, ",\"policy\":"); json_str(&out, c->policy);
        sb_printf(&out, ",\"created_at\":%lld}", c->created_at);
    }
    sb_puts(&out, "]");
    strlist_t titles; strlist_init(&titles);
    repo_list_titles(&app->repo, &titles);
    int version_count = 0;
    for (int i = 0; i < titles.count; i++) {
        manifest_list_t list;
        repo_list_manifests(&app->repo, titles.items[i], &list);
        version_count += list.count;
        manifest_list_free(&list);
    }
    strlist_free(&titles);
    sb_printf(&out, ",\"versions_count\":%d,\"local_only_count\":%d}", version_count, app->state.n_local_only);
    dashboard_snapshot_t snap;
    memset(&snap, 0, sizeof(snap));
    snap.ok = app->last_summary.ok;
    snap.web_ok = app->web_ok;
    snap.http_ready = app->http_ready;
    snap.port = app->port;
    snap.interval = app->cfg.interval;
    snap.retention = app->cfg.retention;
    snprintf(snap.device_id, sizeof(snap.device_id), "%s", app->cfg.device_id);
    snprintf(snap.policy, sizeof(snap.policy), "%s", app->cfg.policy);
    snprintf(snap.last_error, sizeof(snap.last_error), "%s", app->last_summary.last_error);
    snap.pushed = app->last_summary.pushed;
    snap.pulled = app->last_summary.pulled;
    snap.up_to_date = app->last_summary.up_to_date;
    snap.conflicts = app->last_summary.conflicts;
    snap.unresolved_conflicts = app->last_summary.unresolved_conflicts;
    snap.errors = app->last_summary.errors;
    snap.warnings = app->last_summary.warnings;
    snap.versions_count = version_count;
    snap.local_only_count = app->state.n_local_only;
    snap.last_sync = app->state.last_sync;
    snap.last_attempt = app->last_attempt;
    for (int i = 0; i < app->last_status.count && snap.n_saves < DASH_MAX_SAVES; i++) {
        save_status_t *s = &app->last_status.items[i];
        dash_save_t *d = &snap.saves[snap.n_saves++];
        snprintf(d->title_id, sizeof(d->title_id), "%s", s->title_id);
        snprintf(d->name, sizeof(d->name), "%s", s->name);
        snprintf(d->app_ver, sizeof(d->app_ver), "%s", s->app_ver);
        snprintf(d->source, sizeof(d->source), "%s", s->source);
        snprintf(d->state, sizeof(d->state), "%s", s->state);
        d->size = s->size;
        d->files = s->files;
        d->updated_at = s->updated_at;
        snprintf(d->error, sizeof(d->error), "%s", s->error);
    }
    for (int i = 0; i < app->cfg.n_remotes && snap.n_remotes < DASH_MAX_REMOTES; i++) {
        remote_cfg_t *r = &app->cfg.remotes[i];
        dash_remote_t *d = &snap.remotes[snap.n_remotes++];
        snprintf(d->name, sizeof(d->name), "%s", r->name);
        snprintf(d->type, sizeof(d->type), "%s", remote_kind_name(r->kind));
        snprintf(d->error, sizeof(d->error), "%s", r->last_error);
        d->ok = r->last_ok;
    }
    for (int i = 0; i < app->state.n_conflicts && snap.n_conflicts < DASH_MAX_CONFLICTS; i++) {
        conflict_entry_t *c = &app->state.conflicts[i];
        dash_conflict_t *d = &snap.conflict_list[snap.n_conflicts++];
        char namebuf[160];
        const char *tname = find_title_name(app, c->title_id, c->local_snapshot_id, namebuf, sizeof(namebuf));
        snprintf(d->title_id, sizeof(d->title_id), "%s", c->title_id);
        snprintf(d->name, sizeof(d->name), "%s", tname);
        snprintf(d->source, sizeof(d->source), "%s", c->source);
        snprintf(d->policy, sizeof(d->policy), "%s", c->policy);
    }
    snprintf(snap.saves_root, sizeof(snap.saves_root), "%s", app->cfg.saves_root);
    if (app->state.n_logs > 0) {
        log_entry_t *l = &app->state.logs[app->state.n_logs - 1];
        snap.last_log_ts = l->ts;
        snprintf(snap.last_log, sizeof(snap.last_log), "%s", l->detail[0] ? l->detail : l->action);
    }
    pthread_mutex_lock(&app->cache_mutex);
    free(app->status_json);
    app->status_json = xstrdup(out.data ? out.data : "{}");
    app->snapshot = snap;
    pthread_mutex_unlock(&app->cache_mutex);
    sb_free(&out);
}

int app_get_snapshot(app_t *app, dashboard_snapshot_t *out) {
    pthread_mutex_lock(&app->cache_mutex);
    *out = app->snapshot;
    pthread_mutex_unlock(&app->cache_mutex);
    return 0;
}

char *app_copy_status_json(app_t *app) {
    pthread_mutex_lock(&app->cache_mutex);
    char *copy = xstrdup(app->status_json ? app->status_json : "{}");
    pthread_mutex_unlock(&app->cache_mutex);
    return copy;
}

int app_run_sync_locked(app_t *app) {
    app_reload_config_locked(app);
    sync_summary_t summary;
    save_status_list_t status;
    sync_run(&app->repo, &app->state, &app->cfg, &summary, &status);
    save_status_list_free(&app->last_status);
    app->last_status = status;
    app->last_summary = summary;
    app->last_attempt = now_sec();
    state_save(&app->state, app->state_path);
    app_refresh_cache_locked(app);
    if (app->cfg.notify && (summary.unresolved_conflicts > 0 || summary.errors > 0)) {
        ps5_notify("%s : %d conflit(s), %d erreur(s) — http://PS5:%d/",
                   PS5SYNC_NAME, summary.unresolved_conflicts, summary.errors, app->port);
    }
    return summary.ok ? 0 : -1;
}

int app_request_sync(app_t *app) {
    pthread_mutex_lock(&app->req_mutex);
    app->req_sync = 1;
    pthread_mutex_unlock(&app->req_mutex);
    return 0;
}

void app_request_stop(app_t *app) {
    pthread_mutex_lock(&app->req_mutex);
    app->req_stop = 1;
    app->req_sync = 1;
    pthread_mutex_unlock(&app->req_mutex);
}
