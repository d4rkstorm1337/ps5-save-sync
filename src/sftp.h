#ifndef PS5SYNC_SFTP_H
#define PS5SYNC_SFTP_H
#include "remote.h"

int sftp_test(remote_t *r);
int sftp_list(remote_t *r, const char *prefix, strlist_t *keys);
int sftp_exists(remote_t *r, const char *key);
int sftp_get(remote_t *r, const char *key, bytebuf_t *out);
int sftp_put(remote_t *r, const char *key, const void *data, size_t len);
int sftp_delete(remote_t *r, const char *key);
void sftp_close(remote_t *r);

#endif
