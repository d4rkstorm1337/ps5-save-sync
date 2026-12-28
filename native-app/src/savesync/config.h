#ifndef PS5SYNC_CONFIG_H
#define PS5SYNC_CONFIG_H

#include "util.h"
#include <stddef.h>

#define CFG_MAX_REMOTES 8

typedef enum {
    REMOTE_FOLDER = 0,
    REMOTE_WEBDAV = 1,
    REMOTE_S3 = 2,
    REMOTE_FTP = 3,
    REMOTE_SFTP = 4
} remote_kind_t;

typedef struct {
    char name[48];
    remote_kind_t kind;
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
    int port; /* FTP/SFTP : port du serveur (0 = defaut 21/22) */
    int ftp_active; /* FTP : 0 = passif (defaut), 1 = actif */
    int path_style;
    int verify_tls;
    /* etat runtime */
    int last_ok;
    char last_error[256];
    long long last_sync;
} remote_cfg_t;

typedef struct {
    int port;
    int interval;
    char policy[24];
    int retention;
    int notify;
    int read_only;
    char saves_root[PS5SYNC_PATH_MAX];
    char device_id[64];
    remote_cfg_t remotes[CFG_MAX_REMOTES];
    int n_remotes;
} app_config_t;

void config_defaults(app_config_t *cfg);
void config_default_text(sb_t *out);
int config_parse_text(const char *text, app_config_t *out, char *err, size_t errsz);
int config_load(const char *path, app_config_t *out);
int config_save_text(const char *path, const app_config_t *cfg);
int policy_valid(const char *policy);
const char *remote_kind_name(remote_kind_t kind);

#endif
