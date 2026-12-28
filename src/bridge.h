#ifndef PS5SYNC_UI_BRIDGE_H
#define PS5SYNC_UI_BRIDGE_H

#include "app.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char snapshot_id[65];
    char created_iso[32];
    char label[48];
    char origin[128];
    char app_ver[32];
    unsigned long long total_size;
    int files;
    int local_only;
} bridge_version_t;

void ps5sync_ui_start(void);
void ps5sync_ui_set_diag(const char *msg);
int ps5sync_ui_snapshot(dashboard_snapshot_t *out);
void ps5sync_ui_sync_now(void);
int ps5sync_ui_versions(const char *title, bridge_version_t *out, int max, int *total);
int ps5sync_ui_restore(const char *title, const char *snapshot, const char *mode,
                       const char *files, char *result, int resultsz);
int ps5sync_ui_resolve(const char *title, const char *keep, const char *source,
                       char *result, int resultsz);
int ps5sync_ui_gc(int keep, int remote, int apply, char *result, int resultsz);

#ifdef __cplusplus
}
#endif

#endif
