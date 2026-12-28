#ifndef PS5SYNC_REMOTE_H
#define PS5SYNC_REMOTE_H

#include "config.h"
#include "util.h"

typedef struct {
    remote_cfg_t cfg;
    void *session; /* connexion persistante FTP/SFTP */
} remote_t;

void remote_init(remote_t *r, const remote_cfg_t *cfg);
void remote_close(remote_t *r);
int remote_test(remote_t *r);
int remote_list(remote_t *r, const char *prefix, strlist_t *keys);
int remote_exists(remote_t *r, const char *key);
int remote_get_bytes(remote_t *r, const char *key, bytebuf_t *out);
int remote_put_bytes(remote_t *r, const char *key, const void *data, size_t len);
int remote_put_file(remote_t *r, const char *key, const char *path, const char *sha_hex);
int remote_delete(remote_t *r, const char *key);

#endif
