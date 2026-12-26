#include "app.h"
#include "config.h"
#include "http.h"
#include "sfo.h"
#include "util.h"
#include "web.h"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int g_failed = 0, g_checks = 0;
#define CHECK(cond) do { g_checks++; if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); g_failed++; } } while (0)

static volatile int g_web_stop = 0;
static void *web_thread(void *arg) {
    (void)arg;
    while (!g_web_stop) {
        web_poll(now_ms());
    }
    return NULL;
}

static int free_port(void) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    bind(fd, (struct sockaddr *)&a, sizeof(a));
    socklen_t al = sizeof(a);
    getsockname(fd, (struct sockaddr *)&a, &al);
    int port = ntohs(a.sin_port);
    close(fd);
    return port;
}

static void write_save(const char *saves, const char *title, const char *content) {
    char dir[640], p[700];
    snprintf(dir, sizeof(dir), "%s/%s", saves, title);
    mkdir_p(dir, 0755);
    snprintf(p, sizeof(p), "%s/sce_sys", dir); mkdir_p(p, 0755);
    snprintf(p, sizeof(p), "%s/data", dir); mkdir_p(p, 0755);
    sfo_meta_t meta; memset(&meta, 0, sizeof(meta));
    snprintf(meta.title, sizeof(meta.title), "Web Game");
    snprintf(meta.title_id, sizeof(meta.title_id), "%s", title);
    snprintf(meta.app_ver, sizeof(meta.app_ver), "1.00");
    snprintf(p, sizeof(p), "%s/sce_sys/param.sfo", dir);
    sfo_write_file(p, &meta);
    snprintf(p, sizeof(p), "%s/data/slot0.bin", dir);
    write_file_atomic(p, content, strlen(content), 0644);
}

static int http_get(const char *url, http_response_t *resp) {
    return http_request("GET", url, NULL, 0, NULL, 0, resp);
}
static int http_post(const char *url, const char *body, http_response_t *resp) {
    return http_request("POST", url, NULL, 0, body, strlen(body), resp);
}

int main(void) {
    char tmp[] = "/tmp/opencode/ps5sync-app-XXXXXX";
    if (!mkdtemp(tmp)) return 1;
    char saves[640], nas[640], state_dir[640], cfgfile[700];
    snprintf(saves, sizeof(saves), "%s/saves", tmp);
    snprintf(nas, sizeof(nas), "%s/nas", tmp);
    snprintf(state_dir, sizeof(state_dir), "%s/state", tmp);
    mkdir_p(saves, 0755);
    mkdir_p(nas, 0755);
    write_save(saves, "PPSA01234", "v1");
    write_save(saves, "CUSA12345", "ps4");
    int port = free_port();
    snprintf(cfgfile, sizeof(cfgfile), "%s/config.ini", state_dir);
    mkdir_p(state_dir, 0755);
    app_config_t cfg;
    config_defaults(&cfg);
    cfg.port = port;
    cfg.notify = 0;
    snprintf(cfg.saves_root, sizeof(cfg.saves_root), "%s", saves);
    cfg.n_remotes = 1;
    memset(&cfg.remotes[0], 0, sizeof(cfg.remotes[0]));
    snprintf(cfg.remotes[0].name, sizeof(cfg.remotes[0].name), "nas");
    cfg.remotes[0].kind = REMOTE_FOLDER;
    snprintf(cfg.remotes[0].path, sizeof(cfg.remotes[0].path), "%s", nas);
    config_save_text(cfgfile, &cfg);

    static app_t app;
    CHECK(app_init(&app, state_dir) == 0);
    pthread_mutex_lock(&app.mutex);
    app_reload_config_locked(&app);
    app.port = port;
    int sr = app_run_sync_locked(&app);
    pthread_mutex_unlock(&app.mutex);
    CHECK(sr == 0);
    CHECK(web_init(&app, port) == 0);
    pthread_mutex_lock(&app.mutex);
    app_refresh_cache_locked(&app);
    pthread_mutex_unlock(&app.mutex);
    pthread_t wt;
    pthread_create(&wt, NULL, web_thread, NULL);

    char url[512];
    http_response_t resp;

    snprintf(url, sizeof(url), "http://127.0.0.1:%d/", port);
    CHECK(http_get(url, &resp) == 0 && resp.status == 200);
    CHECK(strstr((char *)resp.body.data, "PS5 Save Sync") != NULL);
    http_response_free(&resp);

    snprintf(url, sizeof(url), "http://127.0.0.1:%d/api/status", port);
    CHECK(http_get(url, &resp) == 0 && resp.status == 200);
    const char *status_json = (const char *)resp.body.data;
    CHECK(strstr(status_json, "\"saves\":[") != NULL);
    CHECK(strstr(status_json, "PPSA01234") != NULL);
    CHECK(strstr(status_json, "\"remotes\":[") != NULL);
    http_response_free(&resp);

    snprintf(url, sizeof(url), "http://127.0.0.1:%d/api/versions?title=PPSA01234", port);
    CHECK(http_get(url, &resp) == 0 && resp.status == 200);
    char versions_copy[8192];
    snprintf(versions_copy, sizeof(versions_copy), "%s", (char *)resp.body.data);
    http_response_free(&resp);
    CHECK(strstr(versions_copy, "snapshot_id") != NULL);
    /* extrait le snapshot_id */
    char sid[65] = "";
    const char *sp = strstr(versions_copy, "\"snapshot_id\":\"");
    if (sp) { sp += 15; memcpy(sid, sp, 64); sid[64] = 0; }
    CHECK(strlen(sid) == 64);

    snprintf(url, sizeof(url), "http://127.0.0.1:%d/api/files?title=PPSA01234&snapshot=%s", port, sid);
    CHECK(http_get(url, &resp) == 0 && resp.status == 200);
    CHECK(strstr((char *)resp.body.data, "data/slot0.bin") != NULL);
    http_response_free(&resp);

    snprintf(url, sizeof(url), "http://127.0.0.1:%d/api/download?title=PPSA01234&snapshot=%s&path=data%%2Fslot0.bin", port, sid);
    CHECK(http_get(url, &resp) == 0 && resp.status == 200);
    CHECK(resp.body.len == 2 && memcmp(resp.body.data, "v1", 2) == 0);
    http_response_free(&resp);

    snprintf(url, sizeof(url), "http://127.0.0.1:%d/api/config", port);
    CHECK(http_get(url, &resp) == 0 && resp.status == 200);
    char cfg_copy[2048];
    snprintf(cfg_copy, sizeof(cfg_copy), "%s", (char *)resp.body.data);
    http_response_free(&resp);
    CHECK(strstr(cfg_copy, "[general]") != NULL && strstr(cfg_copy, "[remote:nas]") != NULL);

    /* export selectif */
    char body[512];
    snprintf(url, sizeof(url), "http://127.0.0.1:%d/api/restore", port);
    snprintf(body, sizeof(body), "title=PPSA01234&snapshot=%s&mode=export&files=slot0.bin", sid);
    CHECK(http_post(url, body, &resp) == 0 && resp.status == 200);
    CHECK(strstr((char *)resp.body.data, "\"ok\":true") != NULL);
    http_response_free(&resp);
    char exported[700];
    snprintf(exported, sizeof(exported), "%s/exports/PPSA01234-%.12s/data/slot0.bin", state_dir, sid);
    CHECK(is_file(exported));

    /* config invalide refusee */
    snprintf(url, sizeof(url), "http://127.0.0.1:%d/api/config", port);
    CHECK(http_post(url, "[general]\npolicy=bad\n", &resp) == 0 && resp.status == 400);
    http_response_free(&resp);
    /* config valide : passage en manual */
    char newcfg[2048];
    snprintf(newcfg, sizeof(newcfg),
             "# test\n[general]\nport=%d\ninterval=300\npolicy=manual\nretention=30\n"
             "notify=0\nread_only=0\nsaves_root=%s\ndevice_id=test-app\n"
             "[remote:nas]\ntype=folder\npath=%s\n", port, saves, nas);
    CHECK(http_post(url, newcfg, &resp) == 0 && resp.status == 200);
    http_response_free(&resp);
    CHECK(strcmp(app.cfg.policy, "manual") == 0);

    /* version 2 puis restauration source de la v1 via API */
    write_save(saves, "PPSA01234", "v2");
    pthread_mutex_lock(&app.mutex);
    CHECK(app_run_sync_locked(&app) == 0);
    pthread_mutex_unlock(&app.mutex);
    char filev2[700];
    snprintf(filev2, sizeof(filev2), "%s/PPSA01234/data/slot0.bin", saves);
    bytebuf_t fb; bytebuf_init(&fb);
    read_file(filev2, &fb);
    CHECK(fb.len == 2 && memcmp(fb.data, "v2", 2) == 0);
    bytebuf_free(&fb);
    snprintf(url, sizeof(url), "http://127.0.0.1:%d/api/restore", port);
    snprintf(body, sizeof(body), "title=PPSA01234&snapshot=%s&mode=source", sid);
    CHECK(http_post(url, body, &resp) == 0 && resp.status == 200);
    http_response_free(&resp);
    read_file(filev2, &fb);
    CHECK(fb.len == 2 && memcmp(fb.data, "v1", 2) == 0);
    bytebuf_free(&fb);

    /* gc simulation */
    snprintf(url, sizeof(url), "http://127.0.0.1:%d/api/gc", port);
    CHECK(http_post(url, "keep=1&apply=0&remote=0", &resp) == 0 && resp.status == 200);
    CHECK(strstr((char *)resp.body.data, "simulation") != NULL);
    http_response_free(&resp);

    /* log + sync queue */
    snprintf(url, sizeof(url), "http://127.0.0.1:%d/api/log?lines=20", port);
    CHECK(http_get(url, &resp) == 0 && resp.status == 200);
    CHECK(strstr((char *)resp.body.data, "\"action\"") != NULL);
    http_response_free(&resp);
    snprintf(url, sizeof(url), "http://127.0.0.1:%d/api/sync", port);
    CHECK(http_post(url, "", &resp) == 0 && resp.status == 200);
    http_response_free(&resp);
    CHECK(app.req_sync == 1);

    g_web_stop = 1;
    pthread_join(wt, NULL);
    web_cleanup();
    http_global_shutdown();
    app_free(&app);
    log_close();
    rm_rf(tmp);
    printf("test_app: %d checks, %d echecs\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
