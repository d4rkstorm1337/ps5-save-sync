#include "config.h"
#include "crypto.h"
#include "http.h"
#include "remote.h"
#include "util.h"
#include <ctype.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

static int g_failed = 0, g_checks = 0;
#define CHECK(cond) do { g_checks++; if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); g_failed++; } } while (0)

typedef struct {
    char path[512];
    bytebuf_t data;
    int used;
} mock_file_t;

typedef struct {
    int listen_fd;
    int port;
    int is_s3;
    volatile int stop;
    char dav_auth[128];
    mock_file_t files[256];
    char colls[128][512];
    int n_colls;
    pthread_t thread;
} mock_server_t;

static void send_http(int fd, int status, const char *reason, const char *ctype,
                      const void *body, size_t len, const char *extra) {
    sb_t h; sb_init(&h);
    sb_printf(&h, "HTTP/1.1 %d %s\r\nContent-Length: %zu\r\nConnection: close\r\n", status, reason, len);
    if (ctype) sb_printf(&h, "Content-Type: %s\r\n", ctype);
    if (extra) sb_puts(&h, extra);
    sb_puts(&h, "\r\n");
    send(fd, h.data, h.len, 0);
    if (len) send(fd, body, len, 0);
    sb_free(&h);
}

static mock_file_t *mock_find(mock_server_t *s, const char *path) {
    for (int i = 0; i < 256; i++) {
        if (s->files[i].used && strcmp(s->files[i].path, path) == 0) return &s->files[i];
    }
    return NULL;
}

static void mock_put(mock_server_t *s, const char *path, const void *data, size_t len) {
    mock_file_t *f = mock_find(s, path);
    if (!f) {
        for (int i = 0; i < 256; i++) if (!s->files[i].used) { f = &s->files[i]; break; }
        if (!f) return;
        f->used = 1;
        snprintf(f->path, sizeof(f->path), "%s", path);
        bytebuf_init(&f->data);
    }
    bytebuf_clear(&f->data);
    bytebuf_append(&f->data, data, len);
}

static int has_coll(mock_server_t *s, const char *path) {
    for (int i = 0; i < s->n_colls; i++) if (strcmp(s->colls[i], path) == 0) return 1;
    return 0;
}

static void add_coll(mock_server_t *s, const char *path) {
    if (has_coll(s, path) || s->n_colls >= 128) return;
    snprintf(s->colls[s->n_colls++], 512, "%s", path);
}

static void parent_of(const char *path, char *out, size_t outsz) {
    snprintf(out, outsz, "%s", path);
    char *slash = strrchr(out, '/');
    if (!slash) { snprintf(out, outsz, "/"); return; }
    if (slash == out) out[1] = 0;
    else *slash = 0;
}

static void xml_escape(sb_t *out, const char *s) {
    for (; *s; s++) {
        if (*s == '<') sb_puts(out, "&lt;");
        else if (*s == '>') sb_puts(out, "&gt;");
        else if (*s == '&') sb_puts(out, "&amp;");
        else sb_append(out, s, 1);
    }
}

static void handle_dav(mock_server_t *s, int fd, const char *method, const char *path, const char *query,
                       const char *headers, const void *body, size_t body_len) {
    (void)query;
    if (s->dav_auth[0]) {
        char needle[160];
        snprintf(needle, sizeof(needle), "Authorization: %s", s->dav_auth);
        if (!strstr(headers, needle)) { send_http(fd, 401, "Unauthorized", "text/plain", "no auth", 7, NULL); return; }
    }
    char decoded[1024];
    percent_decode(path, decoded, sizeof(decoded));
    size_t dl = strlen(decoded);
    while (dl > 1 && decoded[dl - 1] == '/') decoded[--dl] = 0;
    if (strcmp(method, "MKCOL") == 0) {
        if (has_coll(s, decoded)) { send_http(fd, 405, "Method Not Allowed", NULL, "", 0, NULL); return; }
        char parent[1024]; parent_of(decoded, parent, sizeof(parent));
        if (!has_coll(s, parent)) { send_http(fd, 409, "Conflict", NULL, "", 0, NULL); return; }
        add_coll(s, decoded);
        send_http(fd, 201, "Created", NULL, "", 0, NULL);
        return;
    }
    if (strcmp(method, "PUT") == 0) {
        char parent[1024]; parent_of(decoded, parent, sizeof(parent));
        if (!has_coll(s, parent)) { send_http(fd, 409, "Conflict", NULL, "", 0, NULL); return; }
        mock_put(s, decoded, body, body_len);
        send_http(fd, 201, "Created", NULL, "", 0, NULL);
        return;
    }
    if (strcmp(method, "GET") == 0 || strcmp(method, "HEAD") == 0) {
        mock_file_t *f = mock_find(s, decoded);
        if (!f) { send_http(fd, 404, "Not Found", NULL, "", 0, NULL); return; }
        if (strcmp(method, "HEAD") == 0) {
            sb_t h; sb_init(&h);
            sb_printf(&h, "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n", f->data.len);
            send(fd, h.data, h.len, 0);
            sb_free(&h);
        } else {
            send_http(fd, 200, "OK", "application/octet-stream", f->data.data, f->data.len, NULL);
        }
        return;
    }
    if (strcmp(method, "DELETE") == 0) {
        mock_file_t *f = mock_find(s, decoded);
        if (!f) { send_http(fd, 404, "Not Found", NULL, "", 0, NULL); return; }
        f->used = 0;
        bytebuf_free(&f->data);
        send_http(fd, 204, "No Content", NULL, "", 0, NULL);
        return;
    }
    if (strcmp(method, "PROPFIND") == 0) {
        if (!has_coll(s, decoded)) { send_http(fd, 404, "Not Found", NULL, "", 0, NULL); return; }
        sb_t xml; sb_init(&xml);
        sb_puts(&xml, "<?xml version=\"1.0\"?><d:multistatus xmlns:d=\"DAV:\">");
        char href[1200];
        snprintf(href, sizeof(href), "%s/", decoded);
        sb_puts(&xml, "<d:response><d:href>");
        xml_escape(&xml, href);
        sb_puts(&xml, "</d:href><d:propstat><d:prop><d:resourcetype><d:collection/></d:resourcetype></d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response>");
        for (int i = 0; i < s->n_colls; i++) {
            char par[1024]; parent_of(s->colls[i], par, sizeof(par));
            if (strcmp(par, decoded) == 0 && strcmp(s->colls[i], decoded) != 0) {
                snprintf(href, sizeof(href), "%s/", s->colls[i]);
                sb_puts(&xml, "<d:response><d:href>"); xml_escape(&xml, href);
                sb_puts(&xml, "</d:href><d:propstat><d:prop><d:resourcetype><d:collection/></d:resourcetype></d:prop></d:propstat></d:response>");
            }
        }
        for (int i = 0; i < 256; i++) {
            if (!s->files[i].used) continue;
            char par[1024]; parent_of(s->files[i].path, par, sizeof(par));
            if (strcmp(par, decoded) != 0) continue;
            sb_puts(&xml, "<d:response><d:href>"); xml_escape(&xml, s->files[i].path);
            sb_printf(&xml, "</d:href><d:propstat><d:prop><d:resourcetype/><d:getcontentlength>%zu</d:getcontentlength></d:prop></d:propstat></d:response>", s->files[i].data.len);
        }
        sb_puts(&xml, "</d:multistatus>");
        send_http(fd, 207, "Multi-Status", "application/xml", xml.data, xml.len, NULL);
        sb_free(&xml);
        return;
    }
    send_http(fd, 405, "Method Not Allowed", NULL, "", 0, NULL);
}

static void handle_s3(mock_server_t *s, int fd, const char *method, const char *path, const char *query,
                      const char *headers, const void *body, size_t body_len) {
    if (!strstr(headers, "Authorization: AWS4-HMAC-SHA256 Credential=AKTEST/") ||
        !strstr(headers, "x-amz-date:") || !strstr(headers, "x-amz-content-sha256:")) {
        send_http(fd, 403, "Forbidden", "text/plain", "bad auth", 8, NULL);
        return;
    }
    char decoded[1024];
    percent_decode(path, decoded, sizeof(decoded));
    if (!str_startswith(decoded, "/saves")) { send_http(fd, 404, "Not Found", NULL, "", 0, NULL); return; }
    const char *key = decoded + 6;
    if (*key == '/') key++;
    if (strcmp(method, "GET") == 0 && !key[0] && strstr(query, "list-type=2")) {
        char prefix[512] = "";
        const char *pp = strstr(query, "prefix=");
        if (pp) {
            const char *v = pp + 7;
            size_t n = strcspn(v, "&");
            percent_decode(v, prefix, sizeof(prefix));
            prefix[n < sizeof(prefix) ? n : sizeof(prefix) - 1] = 0;
        }
        int start = 0;
        const char *ct = strstr(query, "continuation-token=");
        if (ct) start = atoi(ct + 19);
        char keys[256][512]; int nk = 0;
        for (int i = 0; i < 256; i++) {
            if (!s->files[i].used) continue;
            if (str_startswith(s->files[i].path, "/saves/")) {
                const char *k = s->files[i].path + 7;
                if (str_startswith(k, prefix)) snprintf(keys[nk++], 512, "%s", k);
            }
        }
        for (int i = 0; i < nk; i++) for (int j = i + 1; j < nk; j++)
            if (strcmp(keys[i], keys[j]) > 0) { char t[512]; snprintf(t, sizeof(t), "%s", keys[i]); snprintf(keys[i], 512, "%s", keys[j]); snprintf(keys[j], 512, "%s", t); }
        int page = 2;
        int end = start + page < nk ? start + page : nk;
        int truncated = end < nk;
        sb_t xml; sb_init(&xml);
        sb_puts(&xml, "<?xml version=\"1.0\"?><ListBucketResult xmlns=\"http://s3.amazonaws.com/doc/2006-03-01/\">");
        for (int i = start; i < end; i++) {
            sb_puts(&xml, "<Contents><Key>"); xml_escape(&xml, keys[i]); sb_puts(&xml, "</Key><Size>0</Size></Contents>");
        }
        sb_printf(&xml, "<IsTruncated>%s</IsTruncated>", truncated ? "true" : "false");
        if (truncated) sb_printf(&xml, "<NextContinuationToken>%d</NextContinuationToken>", end);
        sb_puts(&xml, "</ListBucketResult>");
        send_http(fd, 200, "OK", "application/xml", xml.data, xml.len, NULL);
        sb_free(&xml);
        return;
    }
    char full[700];
    snprintf(full, sizeof(full), "/saves/%s", key);
    if (strcmp(method, "PUT") == 0) {
        char hash[65]; sha256_hex(body, body_len, hash);
        const char *ph = strstr(headers, "x-amz-content-sha256: ");
        if (!ph || strncmp(ph + 22, hash, 64) != 0) {
            send_http(fd, 400, "Bad Request", "text/plain", "bad sha", 7, NULL);
            return;
        }
        mock_put(s, full, body, body_len);
        send_http(fd, 200, "OK", NULL, "", 0, NULL);
        return;
    }
    if (strcmp(method, "GET") == 0 || strcmp(method, "HEAD") == 0) {
        mock_file_t *f = mock_find(s, full);
        if (!f) { send_http(fd, 404, "Not Found", NULL, "", 0, NULL); return; }
        if (strcmp(method, "HEAD") == 0) {
            sb_t h; sb_init(&h);
            sb_printf(&h, "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n", f->data.len);
            send(fd, h.data, h.len, 0);
            sb_free(&h);
        } else send_http(fd, 200, "OK", "application/octet-stream", f->data.data, f->data.len, NULL);
        return;
    }
    if (strcmp(method, "DELETE") == 0) {
        mock_file_t *f = mock_find(s, full);
        if (!f) { send_http(fd, 404, "Not Found", NULL, "", 0, NULL); return; }
        f->used = 0;
        bytebuf_free(&f->data);
        send_http(fd, 204, "No Content", NULL, "", 0, NULL);
        return;
    }
    send_http(fd, 405, "Method Not Allowed", NULL, "", 0, NULL);
}

static void *server_thread(void *arg) {
    mock_server_t *s = (mock_server_t *)arg;
    while (!s->stop) {
        struct timeval tv = { .tv_sec = 0, .tv_usec = 100000 };
        fd_set fds;
        FD_ZERO(&fds); FD_SET(s->listen_fd, &fds);
        if (select(s->listen_fd + 1, &fds, NULL, NULL, &tv) <= 0) continue;
        int fd = accept(s->listen_fd, NULL, NULL);
        if (fd < 0) continue;
        bytebuf_t req; bytebuf_init(&req);
        unsigned char buf[8192];
        char *hdr_end = NULL;
        while (req.len < 1024 * 1024) {
            ssize_t n = recv(fd, buf, sizeof(buf), 0);
            if (n <= 0) break;
            bytebuf_append(&req, buf, (size_t)n);
            hdr_end = strstr((char *)req.data, "\r\n\r\n");
            if (hdr_end) break;
        }
        if (!hdr_end) { close(fd); bytebuf_free(&req); continue; }
        size_t header_len = (size_t)(hdr_end - (char *)req.data) + 4;
        size_t content_len = 0;
        char *hc = xmalloc(header_len + 1);
        memcpy(hc, req.data, header_len); hc[header_len] = 0;
        char *hc_copy = xstrdup(hc);
        for (char *p = hc_copy; p; ) {
            char *e = strstr(p, "\r\n");
            if (e) *e = 0;
            if (strncasecmp(p, "Content-Length:", 15) == 0) content_len = (size_t)strtoul(p + 15, NULL, 10);
            if (!e) break;
            p = e + 2;
        }
        free(hc_copy);
        /* method / path / query */
        char method[16] = "", target[2048] = "";
        sscanf((char *)req.data, "%15s %2047s", method, target);
        char *headers = hc;
        while (req.len < header_len + content_len) {
            ssize_t n = recv(fd, buf, sizeof(buf), 0);
            if (n <= 0) break;
            bytebuf_append(&req, buf, (size_t)n);
        }
        const void *body = req.len > header_len ? req.data + header_len : (const unsigned char *)"";
        size_t blen = req.len > header_len ? req.len - header_len : 0;
        if (blen > content_len) blen = content_len;
        char *q = strchr(target, '?');
        if (q) { *q = 0; q++; }
        if (s->is_s3) handle_s3(s, fd, method, target, q ? q : "", headers, body, blen);
        else handle_dav(s, fd, method, target, q ? q : "", headers, body, blen);
        free(hc);
        bytebuf_free(&req);
        close(fd);
    }
    return NULL;
}

static void server_start(mock_server_t *s, int is_s3) {
    memset(s, 0, sizeof(*s));
    s->is_s3 = is_s3;
    s->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(s->listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    bind(s->listen_fd, (struct sockaddr *)&addr, sizeof(addr));
    socklen_t alen = sizeof(addr);
    getsockname(s->listen_fd, (struct sockaddr *)&addr, &alen);
    s->port = ntohs(addr.sin_port);
    listen(s->listen_fd, 8);
    if (!is_s3) {
        add_coll(s, "/dav");
        snprintf(s->dav_auth, sizeof(s->dav_auth), "Basic YWxpY2U6c2VjcmV0");
    }
    pthread_create(&s->thread, NULL, server_thread, s);
}

static void server_stop(mock_server_t *s) {
    s->stop = 1;
    pthread_join(s->thread, NULL);
    close(s->listen_fd);
    for (int i = 0; i < 256; i++) if (s->files[i].used) bytebuf_free(&s->files[i].data);
}

static void test_webdav(const char *tmp) {
    mock_server_t srv;
    server_start(&srv, 0);
    remote_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    snprintf(cfg.name, sizeof(cfg.name), "cloud");
    cfg.kind = REMOTE_WEBDAV;
    snprintf(cfg.url, sizeof(cfg.url), "http://127.0.0.1:%d/dav", srv.port);
    snprintf(cfg.username, sizeof(cfg.username), "alice");
    snprintf(cfg.password, sizeof(cfg.password), "secret");
    snprintf(cfg.prefix, sizeof(cfg.prefix), "ps5sync");
    remote_t r;
    remote_init(&r, &cfg);
    CHECK(remote_test(&r) == 0);
    strlist_t keys; strlist_init(&keys);
    CHECK(remote_list(&r, "snapshots/", &keys) == 0);
    CHECK(keys.count == 0);
    CHECK(remote_put_bytes(&r, "snapshots/PPSA00001/abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789.manifest", "{\"a\":1}", 7) == 0);
    CHECK(remote_put_bytes(&r, "snapshots/PPSA00002/snap2.manifest", "hello", 5) == 0);
    CHECK(remote_list(&r, "snapshots/", &keys) == 0);
    CHECK(keys.count == 2);
    strlist_clear(&keys);
    CHECK(remote_exists(&r, "snapshots/PPSA00002/snap2.manifest"));
    CHECK(!remote_exists(&r, "snapshots/PPSA00002/absent"));
    bytebuf_t b; bytebuf_init(&b);
    CHECK(remote_get_bytes(&r, "snapshots/PPSA00002/snap2.manifest", &b) == 0);
    CHECK(b.len == 5 && memcmp(b.data, "hello", 5) == 0);
    bytebuf_free(&b);
    char file[512], payload[1000];
    memset(payload, 'Z', sizeof(payload));
    snprintf(file, sizeof(file), "%s/obj.bin", tmp);
    write_file_atomic(file, payload, sizeof(payload), 0644);
    char sha[65]; sha256_hex(payload, sizeof(payload), sha);
    char okey[128]; snprintf(okey, sizeof(okey), "objects/%.2s/%s", sha, sha);
    CHECK(remote_put_file(&r, okey, file, sha) == 0);
    CHECK(remote_delete(&r, "snapshots/PPSA00002/snap2.manifest") == 0);
    CHECK(remote_list(&r, "snapshots/", &keys) == 0 && keys.count == 1);
    strlist_free(&keys);
    /* mauvais mot de passe -> erreur */
    cfg.password[0] = 0;
    snprintf(cfg.password, sizeof(cfg.password), "wrong");
    remote_t bad;
    remote_init(&bad, &cfg);
    CHECK(remote_test(&bad) != 0);
    server_stop(&srv);
}

static void test_s3(const char *tmp) {
    mock_server_t srv;
    server_start(&srv, 1);
    remote_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    snprintf(cfg.name, sizeof(cfg.name), "minio");
    cfg.kind = REMOTE_S3;
    snprintf(cfg.endpoint, sizeof(cfg.endpoint), "http://127.0.0.1:%d", srv.port);
    snprintf(cfg.bucket, sizeof(cfg.bucket), "saves");
    snprintf(cfg.prefix, sizeof(cfg.prefix), "ps5sync");
    snprintf(cfg.region, sizeof(cfg.region), "us-east-1");
    snprintf(cfg.access_key, sizeof(cfg.access_key), "AKTEST");
    snprintf(cfg.secret_key, sizeof(cfg.secret_key), "SECRET");
    cfg.path_style = 1;
    remote_t r;
    remote_init(&r, &cfg);
    CHECK(remote_test(&r) == 0);
    for (int i = 0; i < 5; i++) {
        char key[256];
        snprintf(key, sizeof(key), "snapshots/PPSA0000%d/snap%d.manifest", i, i);
        CHECK(remote_put_bytes(&r, key, "data", 4) == 0);
    }
    strlist_t keys; strlist_init(&keys);
    CHECK(remote_list(&r, "snapshots/", &keys) == 0);
    CHECK(keys.count == 5); /* pagination page_size=2 */
    strlist_clear(&keys);
    bytebuf_t b; bytebuf_init(&b);
    CHECK(remote_get_bytes(&r, "snapshots/PPSA00003/snap3.manifest", &b) == 0);
    CHECK(b.len == 4 && memcmp(b.data, "data", 4) == 0);
    bytebuf_free(&b);
    char file[512];
    snprintf(file, sizeof(file), "%s/s3obj.bin", tmp);
    write_file_atomic(file, "payload-s3", 10, 0644);
    char sha[65]; sha256_hex("payload-s3", 10, sha);
    char okey[128]; snprintf(okey, sizeof(okey), "objects/%.2s/%s", sha, sha);
    CHECK(remote_put_file(&r, okey, file, sha) == 0);
    CHECK(remote_exists(&r, okey));
    CHECK(!remote_exists(&r, "objects/00/absent"));
    CHECK(remote_delete(&r, "snapshots/PPSA00000/snap0.manifest") == 0);
    CHECK(remote_list(&r, "snapshots/", &keys) == 0 && keys.count == 4);
    strlist_free(&keys);
    /* mauvais bucket -> erreur */
    snprintf(cfg.bucket, sizeof(cfg.bucket), "other");
    remote_t bad;
    remote_init(&bad, &cfg);
    CHECK(remote_test(&bad) != 0);
    server_stop(&srv);
}

int main(void) {
    char tmp[] = "/tmp/opencode/ps5sync-remote-XXXXXX";
    mkdtemp(tmp);
    test_webdav(tmp);
    test_s3(tmp);
    rm_rf(tmp);
    printf("test_remote: %d checks, %d echecs\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
