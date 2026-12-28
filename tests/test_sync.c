#include "config.h"
#include "crypto.h"
#include "repo.h"
#include "sfo.h"
#include "source.h"
#include "state.h"
#include "sync.h"
#include "util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

static int g_failed = 0;
static int g_checks = 0;
#define CHECK(cond) do { g_checks++; if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); g_failed++; } } while (0)

typedef struct {
    char root[512];
    char saves[512];
    char repo_path[512];
    char state_path[512];
    char remote_path[512];
    app_config_t cfg;
    repo_t repo;
    state_t st;
} device_t;

static void setup_device(device_t *d, const char *tmp, const char *name, const char *remote_path, const char *policy) {
    memset(d, 0, sizeof(*d));
    snprintf(d->root, sizeof(d->root), "%s/%s", tmp, name);
    snprintf(d->saves, sizeof(d->saves), "%s/savedata", d->root);
    mkdir_p(d->saves, 0755);
    snprintf(d->repo_path, sizeof(d->repo_path), "%s/repo", d->root);
    snprintf(d->state_path, sizeof(d->state_path), "%s/state.txt", d->root);
    snprintf(d->remote_path, sizeof(d->remote_path), "%s", remote_path);
    CHECK(repo_init(&d->repo, d->repo_path) == 0);
    state_init(&d->st);
    config_defaults(&d->cfg);
    d->cfg.policy[0] = 0;
    snprintf(d->cfg.policy, sizeof(d->cfg.policy), "%s", policy);
    d->cfg.saves_root[0] = 0;
    snprintf(d->cfg.saves_root, sizeof(d->cfg.saves_root), "%s", d->saves);
    snprintf(d->cfg.device_id, sizeof(d->cfg.device_id), "%s", name);
    if (remote_path) {
        d->cfg.n_remotes = 1;
        remote_cfg_t *r = &d->cfg.remotes[0];
        memset(r, 0, sizeof(*r));
        snprintf(r->name, sizeof(r->name), "nas");
        r->kind = REMOTE_FOLDER;
        snprintf(r->path, sizeof(r->path), "%s", remote_path);
    }
}

static void destroy_device(device_t *d) {
    state_free(&d->st);
}

static void write_save(device_t *d, const char *title, const char *content, const char *app_ver,
                       const char *game_title, long long mtime_ns) {
    char tdir[640], p[640];
    snprintf(tdir, sizeof(tdir), "%s/%s", d->saves, title);
    mkdir_p(tdir, 0755);
    snprintf(p, sizeof(p), "%s/sce_sys", tdir); mkdir_p(p, 0755);
    snprintf(p, sizeof(p), "%s/data", tdir); mkdir_p(p, 0755);
    sfo_meta_t meta; memset(&meta, 0, sizeof(meta));
    snprintf(meta.title, sizeof(meta.title), "%s", game_title);
    snprintf(meta.title_id, sizeof(meta.title_id), "%s", title);
    snprintf(meta.app_ver, sizeof(meta.app_ver), "%s", app_ver);
    snprintf(meta.category, sizeof(meta.category), "gd");
    snprintf(p, sizeof(p), "%s/sce_sys/param.sfo", tdir);
    sfo_write_file(p, &meta);
    snprintf(p, sizeof(p), "%s/data/slot0.bin", tdir);
    write_file_atomic(p, content, strlen(content), 0644);
    if (mtime_ns > 0) {
        struct timeval tv[2];
        tv[0].tv_sec = tv[1].tv_sec = (time_t)(mtime_ns / 1000000000LL);
        tv[0].tv_usec = tv[1].tv_usec = (suseconds_t)((mtime_ns % 1000000000LL) / 1000);
        char q[640];
        utimes(p, tv);
        snprintf(q, sizeof(q), "%s/sce_sys/param.sfo", tdir);
        utimes(q, tv);
    }
}

static char *read_text(const char *path) {
    static char buf[4096];
    bytebuf_t b; bytebuf_init(&b);
    if (read_file(path, &b) != 0) { snprintf(buf, sizeof(buf), ""); bytebuf_free(&b); return buf; }
    snprintf(buf, sizeof(buf), "%s", (char *)b.data);
    bytebuf_free(&b);
    return buf;
}

static int save_contains(device_t *d, const char *title, const char *expected) {
    char p[640];
    snprintf(p, sizeof(p), "%s/%s/data/slot0.bin", d->saves, title);
    return strcmp(read_text(p), expected) == 0;
}

static void run_sync_dev(device_t *d, sync_summary_t *summary) {
    save_status_list_t status;
    sync_run(&d->repo, &d->st, &d->cfg, summary, &status);
    save_status_list_free(&status);
    state_save(&d->st, d->state_path);
}

static int count_manifests(device_t *d, const char *title) {
    manifest_list_t list;
    repo_list_manifests(&d->repo, title, &list);
    int n = list.count;
    manifest_list_free(&list);
    return n;
}

static void test_initial_and_versioning(const char *tmp) {
    char nas[512];
    snprintf(nas, sizeof(nas), "%s/nas", tmp);
    mkdir_p(nas, 0755);
    device_t a, b;
    setup_device(&a, tmp, "A", nas, "keep-both");
    setup_device(&b, tmp, "B", nas, "keep-both");
    write_save(&a, "CUSA12345", "ps4-v1", "01.00", "PS4 Game", 0);
    write_save(&a, "PPSA01234", "ps5-v1", "01.00", "PS5 Game", 0);
    sync_summary_t s;
    run_sync_dev(&a, &s);
    CHECK(s.ok && s.pushed == 2 && s.errors == 0);
    CHECK(is_dir(nas));
    char path[640];
    snprintf(path, sizeof(path), "%s/snapshots/PPSA01234", nas);
    CHECK(is_dir(path));

    run_sync_dev(&b, &s);
    CHECK(s.ok && s.pulled == 2 && s.pushed == 0);
    CHECK(save_contains(&b, "PPSA01234", "ps5-v1"));
    CHECK(save_contains(&b, "CUSA12345", "ps4-v1"));
    run_sync_dev(&b, &s);
    CHECK(s.ok && s.up_to_date == 2);

    /* version 2 poussee par A, recuperee par B */
    write_save(&a, "PPSA01234", "ps5-v2", "01.01", "PS5 Game", 0);
    run_sync_dev(&a, &s);
    CHECK(s.ok && s.pushed == 1);
    CHECK(count_manifests(&a, "PPSA01234") == 2);
    run_sync_dev(&b, &s);
    CHECK(s.ok && s.pulled == 1);
    CHECK(save_contains(&b, "PPSA01234", "ps5-v2"));
    manifest_list_t list;
    repo_list_manifests(&a.repo, "PPSA01234", &list);
    CHECK(list.count == 2);
    CHECK(strcmp(list.items[1].parent, list.items[0].snapshot_id) == 0);
    CHECK(strcmp(list.items[1].meta_app_ver, "01.01") == 0);
    char v1[65];
    snprintf(v1, sizeof(v1), "%s", list.items[0].snapshot_id);
    manifest_list_free(&list);

    /* retour arriere versionne dans la source B */
    char result[512];
    CHECK(sync_restore(&b.repo, &b.st, &b.cfg, "PPSA01234", v1, "source", NULL, NULL, result, sizeof(result)) == 0);
    CHECK(save_contains(&b, "PPSA01234", "ps5-v1"));
    state_save(&b.st, b.state_path);
    run_sync_dev(&b, &s);
    CHECK(s.ok && s.pushed == 1 && s.pulled == 0);
    CHECK(count_manifests(&b, "PPSA01234") == 3);
    run_sync_dev(&a, &s);
    CHECK(s.ok && s.pulled == 1);
    CHECK(save_contains(&a, "PPSA01234", "ps5-v1"));

    destroy_device(&a);
    destroy_device(&b);
}

static void test_keep_both_conflict(const char *tmp) {
    char nas[512];
    snprintf(nas, sizeof(nas), "%s/nas-conflict", tmp);
    mkdir_p(nas, 0755);
    device_t a, b;
    setup_device(&a, tmp, "CA", nas, "keep-both");
    setup_device(&b, tmp, "CB", nas, "keep-both");
    write_save(&a, "PPSA02222", "base", "1.0", "Conflict Game", 0);
    write_save(&b, "PPSA02222", "base", "1.0", "Conflict Game", 0);
    sync_summary_t s;
    run_sync_dev(&a, &s);
    CHECK(s.ok && s.pushed == 1);
    run_sync_dev(&b, &s);
    CHECK(s.ok && s.up_to_date == 1);
    write_save(&a, "PPSA02222", "A-update", "1.0", "Conflict Game", 0);
    run_sync_dev(&a, &s);
    CHECK(s.ok && s.pushed == 1);
    write_save(&b, "PPSA02222", "B-update", "1.0", "Conflict Game", 0);
    run_sync_dev(&b, &s);
    CHECK(s.ok && s.pushed == 1 && s.conflicts == 1 && s.unresolved_conflicts == 0);
    CHECK(save_contains(&b, "PPSA02222", "B-update"));
    run_sync_dev(&a, &s);
    CHECK(s.ok && s.pulled == 1);
    CHECK(save_contains(&a, "PPSA02222", "B-update"));
    CHECK(count_manifests(&a, "PPSA02222") == 3);
    destroy_device(&a);
    destroy_device(&b);
}

static void test_newest_and_remote_policy(const char *tmp) {
    char nas[512];
    snprintf(nas, sizeof(nas), "%s/nas-newest", tmp);
    mkdir_p(nas, 0755);
    device_t a, b;
    setup_device(&a, tmp, "NA", nas, "keep-both");
    setup_device(&b, tmp, "NB", nas, "newest");
    long long old_ns = 1600000000000000000LL;
    long long new_ns = 1700000000000000000LL;
    write_save(&a, "PPSA03333", "base", "1.0", "Newest", 0);
    write_save(&b, "PPSA03333", "base", "1.0", "Newest", 0);
    sync_summary_t s;
    run_sync_dev(&a, &s);
    run_sync_dev(&b, &s);
    write_save(&a, "PPSA03333", "A-newer", "1.0", "Newest", new_ns);
    run_sync_dev(&a, &s);
    write_save(&b, "PPSA03333", "B-older", "1.0", "Newest", old_ns);
    run_sync_dev(&b, &s);
    CHECK(s.ok && s.pulled == 1 && s.conflicts == 1);
    CHECK(save_contains(&b, "PPSA03333", "A-newer"));
    manifest_list_t list;
    repo_list_manifests(&b.repo, "PPSA03333", &list);
    char loser_sid[65] = "";
    for (int i = 0; i < list.count; i++) {
        if (strcmp(list.items[i].label, "conflict-newest-loser") == 0) {
            snprintf(loser_sid, sizeof(loser_sid), "%s", list.items[i].snapshot_id);
            CHECK(state_is_local_only(&b.st, loser_sid));
        }
    }
    CHECK(loser_sid[0] != 0);
    manifest_list_free(&list);
    /* le perdant n'est pas sur le remote, mais restaurable en export */
    char nas_manifest[700];
    snprintf(nas_manifest, sizeof(nas_manifest), "%s/snapshots/PPSA03333/%s.manifest", nas, loser_sid);
    CHECK(!is_file(nas_manifest));
    char dest[512], result[512];
    snprintf(dest, sizeof(dest), "%s/restored-loser", tmp);
    CHECK(sync_restore(&b.repo, &b.st, &b.cfg, "PPSA03333", loser_sid, "export", NULL, dest, result, sizeof(result)) == 0);
    char p[700];
    snprintf(p, sizeof(p), "%s/data/slot0.bin", dest);
    CHECK(strcmp(read_text(p), "B-older") == 0);
    /* politique remote */
    device_t c;
    setup_device(&c, tmp, "NC", nas, "remote");
    write_save(&c, "CUSA04444", "rc-base", "1.0", "RemotePolicy", 0);
    device_t d;
    setup_device(&d, tmp, "ND", nas, "remote");
    write_save(&d, "CUSA04444", "rc-base", "1.0", "RemotePolicy", 0);
    run_sync_dev(&c, &s);
    run_sync_dev(&d, &s);
    write_save(&c, "CUSA04444", "remote-wins", "1.0", "RemotePolicy", 0);
    run_sync_dev(&c, &s);
    write_save(&d, "CUSA04444", "local-loses", "1.0", "RemotePolicy", 0);
    run_sync_dev(&d, &s);
    CHECK(s.ok && s.pulled == 1 && s.conflicts == 1);
    CHECK(save_contains(&d, "CUSA04444", "remote-wins"));
    repo_list_manifests(&d.repo, "CUSA04444", &list);
    int found_loser = 0;
    for (int i = 0; i < list.count; i++) {
        if (strcmp(list.items[i].label, "conflict-local-loser") == 0) {
            found_loser = 1;
            CHECK(state_is_local_only(&d.st, list.items[i].snapshot_id));
        }
    }
    CHECK(found_loser);
    manifest_list_free(&list);
    destroy_device(&a); destroy_device(&b); destroy_device(&c); destroy_device(&d);
}

static void test_manual_resolve(const char *tmp) {
    char nas[512];
    snprintf(nas, sizeof(nas), "%s/nas-manual", tmp);
    mkdir_p(nas, 0755);
    device_t a, b;
    setup_device(&a, tmp, "MA", nas, "manual");
    setup_device(&b, tmp, "MB", nas, "manual");
    write_save(&a, "PPSA05555", "base", "1.0", "Manual", 0);
    write_save(&b, "PPSA05555", "base", "1.0", "Manual", 0);
    sync_summary_t s;
    run_sync_dev(&a, &s);
    run_sync_dev(&b, &s);
    write_save(&a, "PPSA05555", "A-version", "1.0", "Manual", 0);
    run_sync_dev(&a, &s);
    write_save(&b, "PPSA05555", "B-version", "1.0", "Manual", 0);
    run_sync_dev(&b, &s);
    CHECK(!s.ok && s.conflicts == 1 && s.unresolved_conflicts == 1);
    CHECK(save_contains(&b, "PPSA05555", "B-version"));
    CHECK(b.st.n_conflicts == 1);
    int before = count_manifests(&b, "PPSA05555");
    run_sync_dev(&b, &s);
    CHECK(!s.ok && s.unresolved_conflicts == 1);
    CHECK(count_manifests(&b, "PPSA05555") == before);
    char result[512];
    CHECK(sync_resolve(&b.repo, &b.st, &b.cfg, "PPSA05555", NULL, "local", result, sizeof(result)) == 0);
    CHECK(b.st.n_conflicts == 0);
    state_save(&b.st, b.state_path);
    run_sync_dev(&b, &s);
    CHECK(s.ok && s.up_to_date == 1);
    run_sync_dev(&a, &s);
    CHECK(s.ok && s.pulled == 1);
    CHECK(save_contains(&a, "PPSA05555", "B-version"));

    /* second titre : resolution cote remote */
    write_save(&a, "CUSA06666", "r-base", "1.0", "ManualRemote", 0);
    write_save(&b, "CUSA06666", "r-base", "1.0", "ManualRemote", 0);
    run_sync_dev(&a, &s);
    run_sync_dev(&b, &s);
    write_save(&a, "CUSA06666", "A-remote", "1.0", "ManualRemote", 0);
    run_sync_dev(&a, &s);
    write_save(&b, "CUSA06666", "B-local", "1.0", "ManualRemote", 0);
    run_sync_dev(&b, &s);
    CHECK(!s.ok && s.unresolved_conflicts == 1);
    CHECK(sync_resolve(&b.repo, &b.st, &b.cfg, "CUSA06666", NULL, "remote", result, sizeof(result)) == 0);
    CHECK(save_contains(&b, "CUSA06666", "A-remote"));
    CHECK(b.st.n_conflicts == 0);
    manifest_list_t list;
    repo_list_manifests(&b.repo, "CUSA06666", &list);
    int found_loser = 0;
    for (int i = 0; i < list.count; i++) {
        if (state_is_local_only(&b.st, list.items[i].snapshot_id)) found_loser = 1;
    }
    CHECK(found_loser);
    manifest_list_free(&list);
    state_save(&b.st, b.state_path);
    run_sync_dev(&b, &s);
    CHECK(s.ok && s.pushed == 0 && s.pulled == 0);
    destroy_device(&a);
    destroy_device(&b);
}

static void test_readonly_deletion_localonly(const char *tmp) {
    char nas[512];
    snprintf(nas, sizeof(nas), "%s/nas-misc", tmp);
    mkdir_p(nas, 0755);
    device_t a, b;
    setup_device(&a, tmp, "XA", nas, "keep-both");
    setup_device(&b, tmp, "XB", nas, "keep-both");
    write_save(&a, "PPSA07777", "keep-me", "1.0", "Keep", 0);
    write_save(&b, "PPSA07777", "keep-me", "1.0", "Keep", 0);
    sync_summary_t s;
    run_sync_dev(&a, &s);
    run_sync_dev(&b, &s);
    CHECK(s.ok && s.up_to_date == 1);
    /* suppression locale A non propagee */
    char tdir[640];
    snprintf(tdir, sizeof(tdir), "%s/PPSA07777", a.saves);
    rm_rf(tdir);
    run_sync_dev(&a, &s);
    CHECK(s.ok && s.pushed == 0 && s.pulled == 0);
    char nas_manifest_dir[640];
    snprintf(nas_manifest_dir, sizeof(nas_manifest_dir), "%s/snapshots/PPSA07777", nas);
    CHECK(is_dir(nas_manifest_dir));
    run_sync_dev(&b, &s);
    CHECK(save_contains(&b, "PPSA07777", "keep-me"));
    /* source lecture seule : maj distante en attente */
    b.cfg.read_only = 1;
    write_save(&a, "PPSA07777", "remote-change", "1.0", "Keep", 0);
    run_sync_dev(&a, &s);
    CHECK(s.ok && s.pushed == 1);
    run_sync_dev(&b, &s);
    CHECK(s.ok && s.pulled == 0 && s.warnings >= 1);
    CHECK(save_contains(&b, "PPSA07777", "keep-me"));
    b.cfg.read_only = 0;
    run_sync_dev(&b, &s);
    CHECK(s.ok && s.pulled == 1);
    CHECK(save_contains(&b, "PPSA07777", "remote-change"));

    /* mode local seul (aucun remote) : versionnage local */
    device_t l;
    setup_device(&l, tmp, "LOCAL", NULL, "keep-both");
    write_save(&l, "CUSA08888", "local-v1", "1.0", "LocalOnly", 0);
    run_sync_dev(&l, &s);
    CHECK(s.ok && s.pushed == 1);
    CHECK(strcmp(l.st.bases[0].snapshot_id, "") != 0);
    write_save(&l, "CUSA08888", "local-v2", "1.0", "LocalOnly", 0);
    run_sync_dev(&l, &s);
    CHECK(s.ok && s.pushed == 1);
    CHECK(count_manifests(&l, "CUSA08888") == 2);
    manifest_list_t list;
    repo_list_manifests(&l.repo, "CUSA08888", &list);
    CHECK(strcmp(list.items[1].parent, list.items[0].snapshot_id) == 0);
    manifest_list_free(&list);
    destroy_device(&l);
    destroy_device(&a);
    destroy_device(&b);
}

static void test_gc_tombstones(const char *tmp) {
    char nas[512];
    snprintf(nas, sizeof(nas), "%s/nas-gc", tmp);
    mkdir_p(nas, 0755);
    device_t a, b;
    setup_device(&a, tmp, "GA", nas, "keep-both");
    setup_device(&b, tmp, "GB", nas, "keep-both");
    write_save(&a, "PPSA09999", "v1", "1.0", "GC", 0);
    sync_summary_t s;
    run_sync_dev(&a, &s);
    write_save(&a, "PPSA09999", "v2", "1.0", "GC", 0);
    run_sync_dev(&a, &s);
    write_save(&a, "PPSA09999", "v3", "1.0", "GC", 0);
    run_sync_dev(&a, &s);
    CHECK(count_manifests(&a, "PPSA09999") == 3);
    char result[512];
    CHECK(sync_gc(&a.repo, &a.st, &a.cfg, 1, 1, 1, result, sizeof(result)) == 0);
    CHECK(count_manifests(&a, "PPSA09999") == 1);
    /* remote : 1 manifeste + tombstones */
    repo_t remote_repo;
    CHECK(repo_init(&remote_repo, nas) == 0);
    manifest_list_t rlist;
    repo_list_manifests(&remote_repo, "PPSA09999", &rlist);
    CHECK(rlist.count == 1);
    manifest_list_free(&rlist);
    char tombstone[640];
    snprintf(tombstone, sizeof(tombstone), "%s/pruned", nas);
    CHECK(is_dir(tombstone));
    /* A resynchronise : les anciennes versions ne reviennent pas */
    state_save(&a.st, a.state_path);
    run_sync_dev(&a, &s);
    CHECK(s.ok);
    repo_list_manifests(&remote_repo, "PPSA09999", &rlist);
    CHECK(rlist.count == 1);
    manifest_list_free(&rlist);
    /* nouvel appareil : ne recoit que la derniere version */
    run_sync_dev(&b, &s);
    CHECK(s.ok && s.pulled == 1);
    CHECK(save_contains(&b, "PPSA09999", "v3"));
    CHECK(count_manifests(&b, "PPSA09999") == 1);
    /* nouvelle version apres purge : poussee normalement */
    write_save(&a, "PPSA09999", "v4", "1.0", "GC", 0);
    run_sync_dev(&a, &s);
    CHECK(s.ok && s.pushed == 1);
    repo_list_manifests(&remote_repo, "PPSA09999", &rlist);
    CHECK(rlist.count == 2);
    manifest_list_free(&rlist);
    repo_init(&remote_repo, nas);
    destroy_device(&a);
    destroy_device(&b);
}

static void test_discover_ps5_layout(const char *tmp) {
    char home[512], user[512], ps4[512], ps5[512], title[640];
    snprintf(home, sizeof(home), "%s/home-layout", tmp);
    snprintf(user, sizeof(user), "%s/150c0b98", home);
    snprintf(ps4, sizeof(ps4), "%s/savedata", user);
    snprintf(ps5, sizeof(ps5), "%s/savedata_prospero", user);
    mkdir_p(ps4, 0755);
    mkdir_p(ps5, 0755);
    snprintf(title, sizeof(title), "%s/CUSA12345", ps4);
    mkdir_p(title, 0755);
    snprintf(title, sizeof(title), "%s/PPSA01234", ps5);
    mkdir_p(title, 0755);
    source_list_t list;
    CHECK(source_discover(home, &list) == 0);
    CHECK(list.count == 2);
    int have_ps4 = 0, have_ps5 = 0;
    for (int i = 0; i < list.count; i++) {
        if (strcmp(list.items[i].root, ps4) == 0) have_ps4 = 1;
        if (strcmp(list.items[i].root, ps5) == 0) have_ps5 = 1;
    }
    CHECK(have_ps4 && have_ps5);
    source_list_free(&list);
    /* racine pointant directement sur un dossier utilisateur */
    CHECK(source_discover(user, &list) == 0);
    CHECK(list.count == 2);
    source_list_free(&list);
    /* racine pointant directement sur savedata_prospero */
    CHECK(source_discover(ps5, &list) == 0);
    CHECK(list.count == 1 && strcmp(list.items[0].root, ps5) == 0);
    found_list_t found;
    CHECK(source_scan(&list.items[0], &found) == 0);
    CHECK(found.count == 1 && strcmp(found.items[0].title_id, "PPSA01234") == 0);
    found_list_free(&found);
    source_list_free(&list);
    (void)0;
}

static void test_remote_unreachable_keeps_local(const char *tmp) {
    device_t d;
    setup_device(&d, tmp, "RU", NULL, "keep-both");
    d.cfg.n_remotes = 1;
    remote_cfg_t *r = &d.cfg.remotes[0];
    memset(r, 0, sizeof(*r));
    snprintf(r->name, sizeof(r->name), "offline");
    r->kind = REMOTE_WEBDAV;
    snprintf(r->url, sizeof(r->url), "http://127.0.0.1:1/dav");
    snprintf(r->prefix, sizeof(r->prefix), "ps5sync");
    r->path_style = 1;
    write_save(&d, "PPSA07777", "local", "1.0", "Offline", 0);
    sync_summary_t s;
    save_status_list_t status;
    CHECK(sync_run(&d.repo, &d.st, &d.cfg, &s, &status) != 0);
    CHECK(!s.ok);
    CHECK(status.count == 1);
    if (status.count == 1) {
        CHECK(strcmp(status.items[0].title_id, "PPSA07777") == 0);
        CHECK(strcmp(status.items[0].state, "pending") == 0);
    }
    save_status_list_free(&status);
    destroy_device(&d);
}

int main(void) {
    char tmp_template[] = "/tmp/opencode/ps5sync-sync-XXXXXX";
    char *tmp = mkdtemp(tmp_template);
    if (!tmp) { perror("mkdtemp"); return 1; }
    test_initial_and_versioning(tmp);
    test_keep_both_conflict(tmp);
    test_newest_and_remote_policy(tmp);
    test_manual_resolve(tmp);
    test_readonly_deletion_localonly(tmp);
    test_gc_tombstones(tmp);
    test_discover_ps5_layout(tmp);
    test_remote_unreachable_keeps_local(tmp);
    rm_rf(tmp);
    printf("test_sync: %d checks, %d echecs\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
