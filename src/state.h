#ifndef PS5SYNC_STATE_H
#define PS5SYNC_STATE_H

#include "util.h"

typedef struct {
    char source[64];
    char title_id[16];
    char snapshot_id[65];
    long long updated_at;
} base_entry_t;

typedef struct {
    char snapshot_id[65];
    char reason[64];
} local_only_entry_t;

typedef struct {
    int id;
    char source[64];
    char title_id[16];
    char local_snapshot_id[65];
    char remote_snapshot_id[65];
    char policy[24];
    long long created_at;
} conflict_entry_t;

typedef struct {
    long long ts;
    char action[32];
    char source[64];
    char title_id[16];
    char detail[512];
} log_entry_t;

typedef struct {
    base_entry_t *bases;
    int n_bases;
    int cap_bases;
    local_only_entry_t *local_only;
    int n_local_only;
    int cap_local_only;
    conflict_entry_t *conflicts;
    int n_conflicts;
    int cap_conflicts;
    int next_conflict_id;
    log_entry_t *logs;
    int n_logs;
    int cap_logs;
    long long last_sync;
} state_t;

void state_init(state_t *st);
void state_free(state_t *st);
int state_load(state_t *st, const char *path);
int state_save(state_t *st, const char *path);

const char *state_get_base(state_t *st, const char *source, const char *title_id);
void state_set_base(state_t *st, const char *source, const char *title_id, const char *snapshot_id);
void state_clear_base(state_t *st, const char *source, const char *title_id);
int state_is_local_only(state_t *st, const char *snapshot_id);
void state_mark_local_only(state_t *st, const char *snapshot_id, const char *reason);
void state_unmark_local_only(state_t *st, const char *snapshot_id);
int state_upsert_conflict(state_t *st, const char *source, const char *title_id,
                          const char *local_sid, const char *remote_sid, const char *policy);
int state_resolve_conflicts(state_t *st, const char *source, const char *title_id);
void state_add_log(state_t *st, const char *action, const char *source, const char *title_id, const char *detail);
void state_add_logf(state_t *st, const char *action, const char *source, const char *title_id, const char *fmt, ...);
void state_set_last_sync(state_t *st, long long ts);

#endif
