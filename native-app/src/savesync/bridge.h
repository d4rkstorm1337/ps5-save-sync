#ifndef PS5SYNC_UI_BRIDGE_H
#define PS5SYNC_UI_BRIDGE_H

#include "app.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char name[48];
    char kind[16];
    int port;
    int ftp_active;
    char path[PS5SYNC_PATH_MAX];
    char url[512];
    char username[128];
    char password[256];
    char prefix[128];
    char endpoint[512];
    char bucket[128];
    char region[64];
    char access_key[128];
    char secret_key[256];
    int path_style;
    int verify_tls;
} bridge_remote_t;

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
int ps5sync_ui_remote_list(bridge_remote_t *out, int max, int *total);
int ps5sync_ui_remote_save(const bridge_remote_t *remote, const char *original_name,
                           char *result, int resultsz);
int ps5sync_ui_remote_delete(const char *name, char *result, int resultsz);

#ifdef __cplusplus
}
#endif

#endif
