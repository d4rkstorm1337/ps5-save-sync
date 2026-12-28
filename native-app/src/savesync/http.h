#ifndef PS5SYNC_HTTP_H
#define PS5SYNC_HTTP_H

#include "util.h"
#include <stddef.h>

typedef struct {
    char name[128];
    char value[1024];
} http_header_t;

typedef struct {
    int status;
    bytebuf_t body;
    char error[256];
} http_response_t;

void http_response_init(http_response_t *resp);
void http_response_free(http_response_t *resp);
int http_global_init(void);
void http_global_shutdown(void);
int http_request(const char *method, const char *url, const http_header_t *headers, int n_headers,
                 const void *body, size_t body_len, http_response_t *resp);

#endif
