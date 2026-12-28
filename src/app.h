#ifndef PS5SYNC_APP_H
#define PS5SYNC_APP_H

#include "config.h"
#include "repo.h"
#include "state.h"
#include "sync.h"
#include <pthread.h>

#define DASH_MAX_SAVES 64
#define DASH_MAX_REMOTES 8
#define DASH_MAX_CONFLICTS 16

typedef struct {
    char title_id[16];
    char name[160];
    char app_ver[32];
    char source[64];
    char state[24];
    uint64_t size;
    int files;
    long long updated_at;
    char error[256];
} dash_save_t;

typedef struct {
    char name[48];
    char type[16];
    char error[160];
    int ok;
} dash_remote_t;

typedef struct {
    char title_id[16];
    char name[160];
    char source[64];
    char policy[24];
} dash_conflict_t;

typedef struct {
    int ok;
    int web_ok;
    int http_ready;
    int port;
    int interval;
    int retention;
    char device_id[64];
    char policy[24];
    char last_error[256];
    int pushed;
    int pulled;
    int up_to_date;
    int conflicts;
    int unresolved_conflicts;
    int errors;
    int warnings;
    int versions_count;
    int local_only_count;
    long long last_sync;
    long long last_attempt;
    int n_saves;
    dash_save_t saves[DASH_MAX_SAVES];
    int n_remotes;
    dash_remote_t remotes[DASH_MAX_REMOTES];
    int n_conflicts;
    dash_conflict_t conflict_list[DASH_MAX_CONFLICTS];
    char last_log[256];
    long long last_log_ts;
    char saves_root[PS5SYNC_PATH_MAX];
    char diag[256];
} dashboard_snapshot_t;

typedef struct {
    char state_dir[PS5SYNC_PATH_MAX];
    char config_path[PS5SYNC_PATH_MAX];
    char repo_path[PS5SYNC_PATH_MAX];
    char state_path[PS5SYNC_PATH_MAX];
    char log_path[PS5SYNC_PATH_MAX];
    char export_dir[PS5SYNC_PATH_MAX];
    char stop_path[PS5SYNC_PATH_MAX];
    char pid_path[PS5SYNC_PATH_MAX];

    pthread_mutex_t mutex;
    pthread_mutex_t req_mutex;
    pthread_mutex_t cache_mutex;
    char *status_json;
    dashboard_snapshot_t snapshot;

    int running;
    int req_sync;
    int req_stop;
    int port;
    int web_ok;
    int http_ready;
    long long last_attempt;

    app_config_t cfg;
    repo_t repo;
    state_t state;
    sync_summary_t last_summary;
    save_status_list_t last_status;
} app_t;

int app_init(app_t *app, const char *state_dir);
void app_free(app_t *app);
/* Toutes les fonctions *_locked supposent app->mutex verrouille. */
int app_reload_config_locked(app_t *app);
int app_run_sync_locked(app_t *app);
void app_refresh_cache_locked(app_t *app);
char *app_copy_status_json(app_t *app);
int app_request_sync(app_t *app);
void app_request_stop(app_t *app);
int app_get_snapshot(app_t *app, dashboard_snapshot_t *out);

#endif
