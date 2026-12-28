#ifndef PS5SYNC_FTP_H
#define PS5SYNC_FTP_H
#include "remote.h"

int ftp_test(remote_t *r);
int ftp_list(remote_t *r, const char *prefix, strlist_t *keys);
int ftp_exists(remote_t *r, const char *key);
int ftp_get(remote_t *r, const char *key, bytebuf_t *out);
int ftp_put(remote_t *r, const char *key, const void *data, size_t len);
int ftp_delete(remote_t *r, const char *key);
void ftp_close(remote_t *r);

#endif
