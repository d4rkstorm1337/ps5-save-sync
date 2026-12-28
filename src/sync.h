#ifndef PS5SYNC_SYNC_H
#define PS5SYNC_SYNC_H

#include "config.h"
#include "repo.h"
#include "state.h"

typedef struct {
    int ok;
    int pushed;
    int pulled;
    int up_to_date;
    int conflicts;
    int unresolved_conflicts;
    int errors;
    int warnings;
    char last_error[256];
} sync_summary_t;

typedef struct {
    char title_id[16];
    char name[160];
    char app_ver[32];
    char category[16];
    char source[64];
    char state[24];
    uint64_t size;
    int files;
    long long updated_at;
    char error[256];
} save_status_t;

typedef struct {
    save_status_t *items;
    int count;
    int cap;
} save_status_list_t;

void save_status_list_init(save_status_list_t *list);
void save_status_list_free(save_status_list_t *list);
void save_status_list_add(save_status_list_t *list, const save_status_t *item);

int sync_run(repo_t *repo, state_t *state, app_config_t *cfg,
             sync_summary_t *summary, save_status_list_t *status_out);
/* Scan rapide sans hachage : remplit l'UI immediatement avant la synchro. */
int sync_scan_quick(const app_config_t *cfg, save_status_list_t *status_out);

int sync_resolve(repo_t *repo, state_t *state, app_config_t *cfg,
                 const char *title_id, const char *source_name, const char *keep,
                 char *result, size_t resultsz);

int sync_restore(repo_t *repo, state_t *state, app_config_t *cfg,
                 const char *title_id, const char *snapshot_prefix,
                 const char *mode, const char *patterns, const char *export_dest,
                 char *result, size_t resultsz);

int sync_gc(repo_t *repo, state_t *state, app_config_t *cfg, int keep,
            int remote_too, int apply, char *result, size_t resultsz);

int sync_fetch_object(repo_t *repo, const app_config_t *cfg, const char *sha,
                      bytebuf_t *out, char *err, size_t errsz);
int sync_ensure_objects(repo_t *repo, const app_config_t *cfg, const manifest_t *m,
                        char *err, size_t errsz);

#endif
