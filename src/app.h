#ifndef PS5SYNC_APP_H
#define PS5SYNC_APP_H

#include "config.h"
#include "repo.h"
#include "state.h"
#include "sync.h"
#include <pthread.h>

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
    pthread_cond_t req_cond;
    pthread_mutex_t cache_mutex;
    char *status_json;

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

#endif
