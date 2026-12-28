#include "remote.h"
#include "crypto.h"
#include "http.h"
#include "ftp.h"
#include "sftp.h"
#include "version.h"
#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

static void set_err(remote_t *r, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r->cfg.last_error, sizeof(r->cfg.last_error), fmt, ap);
    va_end(ap);
}

static int key_is_safe(const char *key) {
    if (!key || !key[0] || key[0] == '/' || strchr(key, '\\')) return 0;
    const char *p = key;
    while (*p) {
        const char *slash = strchr(p, '/');
        size_t n = slash ? (size_t)(slash - p) : strlen(p);
        if (n == 0 || (n == 2 && p[0] == '.' && p[1] == '.')) return 0;
        if (!slash) break;
        p = slash + 1;
    }
    return 1;
}

void remote_init(remote_t *r, const remote_cfg_t *cfg) {
    memset(r, 0, sizeof(*r));
    r->cfg = *cfg;
    r->cfg.last_ok = 0;
    r->cfg.last_error[0] = 0;
}

/* ============================================================ FOLDER */

static int folder_path(remote_t *r, const char *key, char *out, size_t outsz) {
    if (!key_is_safe(key)) { set_err(r, "cle invalide : %s", key ? key : ""); return -1; }
    path_join(out, outsz, r->cfg.path, key);
    return 0;
}

static void folder_list_rec(remote_t *r, const char *base, const char *rel, strlist_t *keys) {
    char dir[PS5SYNC_PATH_MAX];
    if (rel[0]) path_join(dir, sizeof(dir), base, rel);
    else snprintf(dir, sizeof(dir), "%s", base);
    strlist_t names; strlist_init(&names);
    if (list_dir(dir, &names, 1) != 0) { strlist_free(&names); return; }
    for (int i = 0; i < names.count; i++) {
        const char *name = names.items[i];
        if (name[0] == '.') continue;
        char full[PS5SYNC_PATH_MAX];
        path_join(full, sizeof(full), dir, name);
        if (!is_dir(full) && !is_file(full)) continue;
        char child_rel[1024];
        if (rel[0]) snprintf(child_rel, sizeof(child_rel), "%s/%s", rel, name);
        else snprintf(child_rel, sizeof(child_rel), "%s", name);
        if (is_dir(full)) folder_list_rec(r, base, child_rel, keys);
        else strlist_add(keys, child_rel);
    }
    strlist_free(&names);
}

/* ============================================================ XML utils */

/* Trouve la prochaine balise ouvrante dont le nom local (sans prefixe ns) == local.
 * Retourne pointeur sur le contenu apres '>' (ou NULL si introuvable/auto-fermante). */
static const char *xml_find_open(const char *p, const char *end, const char *local,
                                 const char **content, size_t *clen) {
    size_t ll = strlen(local);
    while (p < end) {
        const char *lt = memchr(p, '<', (size_t)(end - p));
        if (!lt) return NULL;
        const char *q = lt + 1;
        if (q >= end) return NULL;
        if (*q == '/' || *q == '?' || *q == '!') { p = q; continue; }
        const char *name = q;
        while (q < end && *q != '>' && !isspace((unsigned char)*q) && *q != '/') q++;
        size_t nlen = (size_t)(q - name);
        const char *colon = memchr(name, ':', nlen);
        const char *ln = colon ? colon + 1 : name;
        size_t llen = colon ? nlen - (size_t)(colon + 1 - name) : nlen;
        const char *gt = memchr(q, '>', (size_t)(end - q));
        if (!gt) return NULL;
        int self_close = (gt > lt + 1 && gt[-1] == '/');
        if (llen == ll && strncmp(ln, local, ll) == 0) {
            if (self_close) { if (content) *content = gt + 1; if (clen) *clen = 0; return gt + 1; }
            const char *cstart = gt + 1;
            /* cherche la balise fermante </...local> */
            const char *s = cstart;
            while (s < end) {
                const char *cl = memchr(s, '<', (size_t)(end - s));
                if (!cl) return NULL;
                if (cl + 1 < end && cl[1] == '/') {
                    const char *cn = cl + 2;
                    const char *ce = cn;
                    while (ce < end && *ce != '>') ce++;
                    const char *cc = memchr(cn, ':', (size_t)(ce - cn));
                    const char *cln = cc ? cc + 1 : cn;
                    size_t cllen = cc ? (size_t)(ce - (cc + 1)) : (size_t)(ce - cn);
                    if (cllen == ll && strncmp(cln, local, ll) == 0) {
                        if (content) *content = cstart;
                        if (clen) *clen = (size_t)(cl - cstart);
                        return ce < end ? ce + 1 : end;
                    }
                }
                s = cl + 1;
            }
            return NULL;
        }
        p = gt + 1;
    }
    return NULL;
}

static void xml_copy_text(const char *start, const char *end, const char *local,
                          char *out, size_t outsz) {
    if (!outsz) return;
    out[0] = 0;
    const char *content = NULL; size_t clen = 0;
    if (xml_find_open(start, end, local, &content, &clen) && content) {
        size_t n = clen < outsz - 1 ? clen : outsz - 1;
        memcpy(out, content, n); out[n] = 0;
        str_trim(out);
    }
}

/* ============================================================ FOLDER API */

static int folder_test(remote_t *r) {
    if (mkdir_p(r->cfg.path, 0755) != 0) { set_err(r, "dossier inaccessible : %s", r->cfg.path); return -1; }
    char probe[PS5SYNC_PATH_MAX];
    snprintf(probe, sizeof(probe), "%s/.ps5sync-probe-%d", r->cfg.path, (int)getpid());
    if (write_file_atomic(probe, "ok", 2, 0644) != 0) {
        set_err(r, "ecriture impossible dans %s", r->cfg.path);
        return -1;
    }
    unlink(probe);
    return 0;
}

static int folder_list(remote_t *r, const char *prefix, strlist_t *keys) {
    if (path_exists(r->cfg.path) && !is_dir(r->cfg.path)) {
        set_err(r, "%s n'est pas un dossier", r->cfg.path);
        return -1;
    }
    strlist_t all; strlist_init(&all);
    folder_list_rec(r, r->cfg.path, "", &all);
    for (int i = 0; i < all.count; i++) {
        if (!prefix || !prefix[0] || str_startswith(all.items[i], prefix)) strlist_add(keys, all.items[i]);
    }
    strlist_free(&all);
    return 0;
}

static int folder_exists(remote_t *r, const char *key) {
    char path[PS5SYNC_PATH_MAX];
    if (folder_path(r, key, path, sizeof(path)) != 0) return 0;
    return is_file(path);
}

static int folder_get(remote_t *r, const char *key, bytebuf_t *out) {
    char path[PS5SYNC_PATH_MAX];
    if (folder_path(r, key, path, sizeof(path)) != 0) return -1;
    if (read_file(path, out) != 0) { set_err(r, "lecture impossible : %s", key); return -1; }
    return 0;
}

static int folder_put(remote_t *r, const char *key, const void *data, size_t len) {
    char path[PS5SYNC_PATH_MAX];
    if (folder_path(r, key, path, sizeof(path)) != 0) return -1;
    if (write_file_atomic(path, data, len, 0644) != 0) { set_err(r, "ecriture impossible : %s", key); return -1; }
    return 0;
}

static int folder_delete(remote_t *r, const char *key) {
    char path[PS5SYNC_PATH_MAX];
    if (folder_path(r, key, path, sizeof(path)) != 0) return -1;
    if (unlink(path) != 0 && errno != ENOENT) { set_err(r, "suppression impossible : %s", key); return -1; }
    return 0;
}

/* ============================================================ WEBDAV */

static void webdav_url(remote_t *r, const char *rel_path, int trailing_slash, sb_t *url) {
    /* rel_path inclut deja le prefixe distant (ex. "ps5sync/snapshots/...") */
    size_t ul = strlen(r->cfg.url);
    while (ul > 0 && r->cfg.url[ul - 1] == '/') ul--;
    sb_append(url, r->cfg.url, ul);
    if (rel_path && rel_path[0]) {
        sb_puts(url, "/");
        url_encode(rel_path, 1, url);
    }
    if (trailing_slash) sb_puts(url, "/");
}

static void webdav_auth_headers(remote_t *r, http_header_t *headers, int *n) {
    if (r->cfg.username[0] || r->cfg.password[0]) {
        char creds[512], b64[1024];
        snprintf(creds, sizeof(creds), "%s:%s", r->cfg.username, r->cfg.password);
        base64_encode((const unsigned char *)creds, strlen(creds), b64, sizeof(b64));
        http_header_t *h = &headers[(*n)++];
        snprintf(h->name, sizeof(h->name), "Authorization");
        snprintf(h->value, sizeof(h->value), "Basic %s", b64);
    }
}

static int webdav_mkcol_chain(remote_t *r, const char *key_rel) {
    char tmp[1024];
    snprintf(tmp, sizeof(tmp), "%s/%s", r->cfg.prefix, key_rel);
    int ok = 0;
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            sb_t url; sb_init(&url);
            sb_puts(&url, r->cfg.url);
            while (url.len && url.data[url.len - 1] == '/') url.data[--url.len] = 0;
            sb_puts(&url, "/");
            url_encode(tmp, 1, &url);
            sb_puts(&url, "/");
            http_header_t headers[4]; int nh = 0;
            webdav_auth_headers(r, headers, &nh);
            http_response_t resp; http_response_init(&resp);
            int tr = http_request("MKCOL", url.data, headers, nh, NULL, 0, &resp);
            sb_free(&url);
            if (tr != 0) { set_err(r, "WebDAV MKCOL %s", resp.error); http_response_free(&resp); return -1; }
            int st = resp.status;
            http_response_free(&resp);
            if (!(st == 200 || st == 201 || st == 204 || st == 301 || st == 405 || st == 409)) {
                set_err(r, "WebDAV MKCOL %s : HTTP %d", tmp, st);
                return -1;
            }
            *p = '/';
            ok = 1;
        }
    }
    (void)ok;
    return 0;
}

static int webdav_test(remote_t *r) {
    strlist_t keys; strlist_init(&keys);
    int rc = remote_list(r, "snapshots/", &keys);
    strlist_free(&keys);
    if (rc != 0) return -1;
    /* teste aussi l'ecriture */
    char key[128];
    snprintf(key, sizeof(key), "tmp/.probe-%d", (int)getpid());
    if (remote_put_bytes(r, key, "ok", 2) != 0) return -1;
    remote_delete(r, key);
    return 0;
}

static int webdav_list(remote_t *r, const char *prefix, strlist_t *keys) {
    char root_path[2048];
    const char *p = strstr(r->cfg.url, "://");
    const char *path_start = p ? strchr(p + 3, '/') : strchr(r->cfg.url, '/');
    if (path_start) snprintf(root_path, sizeof(root_path), "%s", path_start);
    else root_path[0] = 0;
    /* enleve slash final de root_path */
    size_t rpl = strlen(root_path);
    while (rpl > 1 && root_path[rpl - 1] == '/') root_path[--rpl] = 0;
    char root_prefix[512];
    if (r->cfg.prefix[0]) {
        size_t n = strlen(root_path);
        snprintf(root_prefix, sizeof(root_prefix), "%s/%s", root_path[0] ? root_path : "", r->cfg.prefix);
        (void)n;
    } else snprintf(root_prefix, sizeof(root_prefix), "%s", root_path);
    while (root_prefix[0] && root_prefix[strlen(root_prefix) - 1] == '/')
        root_prefix[strlen(root_prefix) - 1] = 0;

    /* sous-dossier demande : prefix sans slash final */
    char sub[1024];
    snprintf(sub, sizeof(sub), "%s", prefix ? prefix : "");
    size_t sl = strlen(sub);
    while (sl > 0 && sub[sl - 1] == '/') sub[--sl] = 0;

    strlist_t stack; strlist_init(&stack);
    strlist_add(&stack, sub);
    strlist_t seen; strlist_init(&seen);
    while (stack.count > 0) {
        char *cur = stack.items[--stack.count];
        char cur_copy[1024];
        snprintf(cur_copy, sizeof(cur_copy), "%s", cur);
        free(cur);
        if (strlist_contains(&seen, cur_copy)) continue;
        strlist_add(&seen, cur_copy);

        char rel_dir[1200];
        if (cur_copy[0]) snprintf(rel_dir, sizeof(rel_dir), "%s/%s", r->cfg.prefix, cur_copy);
        else snprintf(rel_dir, sizeof(rel_dir), "%s", r->cfg.prefix);
        sb_t url; sb_init(&url);
        webdav_url(r, rel_dir, 1, &url);
        http_header_t headers[8]; int nh = 0;
        webdav_auth_headers(r, headers, &nh);
        snprintf(headers[nh].name, sizeof(headers[nh].name), "Depth");
        snprintf(headers[nh].value, sizeof(headers[nh].value), "1");
        nh++;
        snprintf(headers[nh].name, sizeof(headers[nh].name), "Content-Type");
        snprintf(headers[nh].value, sizeof(headers[nh].value), "application/xml; charset=utf-8");
        nh++;
        const char *body = "<?xml version=\"1.0\"?><d:propfind xmlns:d=\"DAV:\"><d:prop><d:resourcetype/><d:getcontentlength/></d:prop></d:propfind>";
        http_response_t resp; http_response_init(&resp);
        int tr = http_request("PROPFIND", url.data, headers, nh, body, strlen(body), &resp);
        sb_free(&url);
        if (tr != 0) { set_err(r, "WebDAV PROPFIND : %s", resp.error); http_response_free(&resp); strlist_free(&stack); strlist_free(&seen); return -1; }
        if (resp.status == 404) { http_response_free(&resp); continue; }
        if (resp.status != 207 && resp.status != 200) {
            set_err(r, "WebDAV PROPFIND : HTTP %d", resp.status);
            http_response_free(&resp); strlist_free(&stack); strlist_free(&seen); return -1;
        }
        const char *bp = (const char *)resp.body.data;
        const char *bend = bp + resp.body.len;
        const char *scan = bp;
        for (;;) {
            const char *cont = NULL; size_t clen = 0;
            const char *next = xml_find_open(scan, bend, "response", &cont, &clen);
            if (!next || !cont) break;
            const char *rstart = cont, *rend = cont + clen;
            /* saute un eventuel response suivant mal detecte : on borne a clen */
            char href[2048] = "";
            xml_copy_text(rstart, rend, "href", href, sizeof(href));
            int is_coll = 0;
            const char *dummy = NULL; size_t dlen = 0;
            if (xml_find_open(rstart, rend, "collection", &dummy, &dlen) != NULL) is_coll = 1;
            scan = next;
            if (!href[0]) continue;
            /* extrait le chemin de l'URL (href peut etre absolu ou relatif) */
            char path[2048];
            const char *hp = strstr(href, "://");
            if (hp) {
                hp = strchr(hp + 3, '/');
                snprintf(path, sizeof(path), "%s", hp ? hp : "/");
            } else snprintf(path, sizeof(path), "%s", href);
            char *q = strchr(path, '?'); if (q) *q = 0;
            char decoded[2048];
            percent_decode(path, decoded, sizeof(decoded));
            size_t dl = strlen(decoded);
            while (dl > 1 && decoded[dl - 1] == '/') decoded[--dl] = 0;
            if (strcmp(decoded, root_prefix) == 0) continue;
            size_t rlen = strlen(root_prefix);
            const char *rel = NULL;
            if (rlen && strncmp(decoded, root_prefix, rlen) == 0 && decoded[rlen] == '/') rel = decoded + rlen + 1;
            else continue;
            if (!rel[0]) continue;
            if (is_coll) {
                if (strcmp(rel, cur_copy) == 0) continue;
                /* ne descend que dans l'arborescence du prefix demande */
                if (cur_copy[0] && strncmp(rel, cur_copy, strlen(cur_copy)) == 0 && rel[strlen(cur_copy)] == '/')
                    strlist_add(&stack, rel);
                else if (!cur_copy[0]) strlist_add(&stack, rel);
            } else {
                if (!prefix || !prefix[0] || str_startswith(rel, prefix)) strlist_add(keys, rel);
            }
        }
        http_response_free(&resp);
    }
    strlist_free(&stack);
    strlist_free(&seen);
    strlist_sort(keys);
    return 0;
}

static int webdav_put(remote_t *r, const char *key, const void *data, size_t len) {
    if (!key_is_safe(key)) { set_err(r, "cle invalide"); return -1; }
    char rel[1200];
    snprintf(rel, sizeof(rel), "%s/%s", r->cfg.prefix, key);
    sb_t url; sb_init(&url);
    webdav_url(r, rel, 0, &url);
    http_header_t headers[8]; int nh = 0;
    webdav_auth_headers(r, headers, &nh);
    snprintf(headers[nh].name, sizeof(headers[nh].name), "Content-Type");
    snprintf(headers[nh].value, sizeof(headers[nh].value), "application/octet-stream");
    nh++;
    http_response_t resp; http_response_init(&resp);
    int tr = http_request("PUT", url.data, headers, nh, data, len, &resp);
    int status = resp.status;
    http_response_free(&resp);
    if (tr == 0 && (status == 404 || status == 409)) {
        if (webdav_mkcol_chain(r, key) != 0) { sb_free(&url); return -1; }
        http_response_init(&resp);
        tr = http_request("PUT", url.data, headers, nh, data, len, &resp);
        status = resp.status;
        if (tr != 0) set_err(r, "WebDAV PUT : %s", resp.error);
        http_response_free(&resp);
    } else if (tr != 0) {
        set_err(r, "WebDAV PUT : %s", resp.error);
    }
    sb_free(&url);
    if (tr != 0) return -1;
    if (!(status == 200 || status == 201 || status == 204)) {
        set_err(r, "WebDAV PUT %s : HTTP %d", key, status);
        return -1;
    }
    return 0;
}

static int webdav_get(remote_t *r, const char *key, bytebuf_t *out) {
    if (!key_is_safe(key)) { set_err(r, "cle invalide"); return -1; }
    char rel[1200];
    snprintf(rel, sizeof(rel), "%s/%s", r->cfg.prefix, key);
    sb_t url; sb_init(&url);
    webdav_url(r, rel, 0, &url);
    http_header_t headers[4]; int nh = 0;
    webdav_auth_headers(r, headers, &nh);
    http_response_t resp; http_response_init(&resp);
    int tr = http_request("GET", url.data, headers, nh, NULL, 0, &resp);
    sb_free(&url);
    if (tr != 0) { set_err(r, "WebDAV GET : %s", resp.error); http_response_free(&resp); return -1; }
    if (resp.status != 200) {
        set_err(r, "WebDAV GET %s : HTTP %d", key, resp.status);
        http_response_free(&resp);
        return -1;
    }
    bytebuf_append(out, resp.body.data, resp.body.len);
    http_response_free(&resp);
    return 0;
}

static int webdav_exists(remote_t *r, const char *key) {
    if (!key_is_safe(key)) return 0;
    char rel[1200];
    snprintf(rel, sizeof(rel), "%s/%s", r->cfg.prefix, key);
    sb_t url; sb_init(&url);
    webdav_url(r, rel, 0, &url);
    http_header_t headers[4]; int nh = 0;
    webdav_auth_headers(r, headers, &nh);
    http_response_t resp; http_response_init(&resp);
    int tr = http_request("HEAD", url.data, headers, nh, NULL, 0, &resp);
    sb_free(&url);
    int st = resp.status;
    http_response_free(&resp);
    if (tr != 0) return 0;
    return st == 200 || st == 204;
}

static int webdav_delete(remote_t *r, const char *key) {
    if (!key_is_safe(key)) return -1;
    char rel[1200];
    snprintf(rel, sizeof(rel), "%s/%s", r->cfg.prefix, key);
    sb_t url; sb_init(&url);
    webdav_url(r, rel, 0, &url);
    http_header_t headers[4]; int nh = 0;
    webdav_auth_headers(r, headers, &nh);
    http_response_t resp; http_response_init(&resp);
    int tr = http_request("DELETE", url.data, headers, nh, NULL, 0, &resp);
    sb_free(&url);
    int st = resp.status;
    if (tr != 0) set_err(r, "WebDAV DELETE : %s", resp.error);
    http_response_free(&resp);
    if (tr != 0) return -1;
    if (st != 200 && st != 202 && st != 204 && st != 404) {
        set_err(r, "WebDAV DELETE %s : HTTP %d", key, st);
        return -1;
    }
    return 0;
}

/* ============================================================ S3 */

typedef struct {
    char scheme[8];
    char host[256];
    int port;
    char path[512];
} url_parts_t;

static int parse_endpoint(const char *endpoint, url_parts_t *u) {
    memset(u, 0, sizeof(*u));
    const char *p = strstr(endpoint, "://");
    if (!p) return -1;
    size_t sl = (size_t)(p - endpoint);
    if (sl != 4 && sl != 5) return -1;
    memcpy(u->scheme, endpoint, sl); u->scheme[sl] = 0;
    if (strcasecmp(u->scheme, "http") != 0 && strcasecmp(u->scheme, "https") != 0) return -1;
    p += 3;
    const char *slash = strchr(p, '/');
    const char *hend = slash ? slash : p + strlen(p);
    const char *colon = memchr(p, ':', (size_t)(hend - p));
    size_t hl = colon ? (size_t)(colon - p) : (size_t)(hend - p);
    if (hl == 0 || hl >= sizeof(u->host)) return -1;
    memcpy(u->host, p, hl); u->host[hl] = 0;
    u->port = colon ? atoi(colon + 1) : (strcasecmp(u->scheme, "https") == 0 ? 443 : 80);
    if (u->port <= 0) return -1;
    if (slash) snprintf(u->path, sizeof(u->path), "%s", slash);
    while (strlen(u->path) > 1 && u->path[strlen(u->path) - 1] == '/')
        u->path[strlen(u->path) - 1] = 0;
    return 0;
}

typedef struct { char *key; char *val; } kv_t;

static int cmp_kv(const void *a, const void *b) {
    return strcmp(((const kv_t *)a)->key, ((const kv_t *)b)->key);
}

static void build_canonical_query(kv_t *kvs, int n, sb_t *out) {
    qsort(kvs, (size_t)n, sizeof(kv_t), cmp_kv);
    for (int i = 0; i < n; i++) {
        if (i) sb_puts(out, "&");
        url_encode(kvs[i].key, 0, out);
        sb_puts(out, "=");
        url_encode(kvs[i].val, 0, out);
    }
}

static void s3_full_key(remote_t *r, const char *key, sb_t *out) {
    if (r->cfg.prefix[0]) {
        sb_puts(out, r->cfg.prefix);
        sb_puts(out, "/");
    }
    sb_puts(out, key);
}

static void s3_authority(remote_t *r, url_parts_t *u, char *host_header, size_t hhsz, char *conn_host, size_t chsz) {
    char base[300];
    if (r->cfg.path_style) snprintf(base, sizeof(base), "%s", u->host);
    else snprintf(base, sizeof(base), "%s.%s", r->cfg.bucket, u->host);
    int default_port = (strcasecmp(u->scheme, "http") == 0 && u->port == 80) ||
                       (strcasecmp(u->scheme, "https") == 0 && u->port == 443);
    if (!default_port) {
        size_t n = strlen(base);
        snprintf(base + n, sizeof(base) - n, ":%d", u->port);
    }
    snprintf(host_header, hhsz, "%s", base);
    snprintf(conn_host, chsz, "%s", base);
}

static void s3_build_url_and_uri(remote_t *r, const char *key, kv_t *query, int nquery,
                                 sb_t *url, sb_t *canonical_uri, sb_t *canonical_query,
                                 char *host_header, size_t hhsz) {
    url_parts_t u;
    parse_endpoint(r->cfg.endpoint, &u);
    char conn_host[300];
    s3_authority(r, &u, host_header, hhsz, conn_host, sizeof(conn_host));
    sb_t path; sb_init(&path);
    if (r->cfg.path_style) {
        if (u.path[0] && strcmp(u.path, "/") != 0) sb_puts(&path, u.path);
        sb_printf(&path, "/%s", r->cfg.bucket);
        if (key && key[0]) {
            sb_puts(&path, "/");
            sb_t fk; sb_init(&fk);
            s3_full_key(r, key, &fk);
            url_encode(fk.data ? fk.data : "", 1, &path);
            sb_free(&fk);
        }
    } else {
        if (u.path[0] && strcmp(u.path, "/") != 0) sb_puts(&path, u.path);
        sb_puts(&path, "/");
        if (key && key[0]) {
            sb_t fk; sb_init(&fk);
            s3_full_key(r, key, &fk);
            url_encode(fk.data ? fk.data : "", 1, &path);
            sb_free(&fk);
        }
    }
    sb_clear(canonical_uri);
    sb_puts(canonical_uri, path.data ? path.data : "/");
    sb_clear(canonical_query);
    if (nquery > 0) build_canonical_query(query, nquery, canonical_query);
    sb_printf(url, "%s://%s%s", u.scheme, conn_host, path.data ? path.data : "/");
    if (canonical_query->len) {
        sb_puts(url, "?");
        sb_puts(url, canonical_query->data);
    }
    sb_free(&path);
}

static int s3_request(remote_t *r, const char *method, const char *key, kv_t *query, int nquery,
                      const void *body, size_t body_len, http_response_t *resp, int no_body_read) {
    url_parts_t u;
    if (parse_endpoint(r->cfg.endpoint, &u) != 0) { set_err(r, "endpoint S3 invalide"); return -1; }
    sb_t url, canonical_uri, canonical_query;
    sb_init(&url); sb_init(&canonical_uri); sb_init(&canonical_query);
    char host_header[320];
    s3_build_url_and_uri(r, key, query, nquery, &url, &canonical_uri, &canonical_query, host_header, sizeof(host_header));
    char payload_hash[65];
    if (body && body_len > 0) sha256_hex(body, body_len, payload_hash);
    else sha256_hex("", 0, payload_hash);
    char amz_date[32], datestamp[16];
    format_amz_dates((long long)time(NULL), amz_date, sizeof(amz_date), datestamp, sizeof(datestamp));
    sb_t canon_headers; sb_init(&canon_headers);
    sb_printf(&canon_headers, "host:%s\nx-amz-content-sha256:%s\nx-amz-date:%s\n", host_header, payload_hash, amz_date);
    sb_t canonical_request; sb_init(&canonical_request);
    sb_printf(&canonical_request, "%s\n%s\n%s\n%s\nhost;x-amz-content-sha256;x-amz-date\n%s",
              method, canonical_uri.data, canonical_query.data ? canonical_query.data : "",
              canon_headers.data, payload_hash);
    char cr_hash[65];
    sha256_hex(canonical_request.data, canonical_request.len, cr_hash);
    const char *region = r->cfg.region[0] ? r->cfg.region : "us-east-1";
    char scope[128], string_to_sign[512];
    snprintf(scope, sizeof(scope), "%s/%s/s3/aws4_request", datestamp, region);
    snprintf(string_to_sign, sizeof(string_to_sign), "AWS4-HMAC-SHA256\n%s\n%s\n%s", amz_date, scope, cr_hash);
    unsigned char k_date[32], k_region[32], k_service[32], k_signing[32], sig[32];
    char key0[300];
    snprintf(key0, sizeof(key0), "AWS4%s", r->cfg.secret_key);
    hmac_sha256(key0, strlen(key0), datestamp, strlen(datestamp), k_date);
    hmac_sha256(k_date, 32, region, strlen(region), k_region);
    hmac_sha256(k_region, 32, "s3", 2, k_service);
    hmac_sha256(k_service, 32, "aws4_request", 12, k_signing);
    hmac_sha256(k_signing, 32, string_to_sign, strlen(string_to_sign), sig);
    char sig_hex[65]; hex_encode(sig, 32, sig_hex);
    char auth[512];
    snprintf(auth, sizeof(auth),
             "AWS4-HMAC-SHA256 Credential=%s/%s, SignedHeaders=host;x-amz-content-sha256;x-amz-date, Signature=%s",
             r->cfg.access_key, scope, sig_hex);
    http_header_t headers[8]; int nh = 0;
    snprintf(headers[nh].name, sizeof(headers[nh].name), "Host");
    snprintf(headers[nh].value, sizeof(headers[nh].value), "%s", host_header);
    nh++;
    snprintf(headers[nh].name, sizeof(headers[nh].name), "x-amz-content-sha256");
    snprintf(headers[nh].value, sizeof(headers[nh].value), "%s", payload_hash);
    nh++;
    snprintf(headers[nh].name, sizeof(headers[nh].name), "x-amz-date");
    snprintf(headers[nh].value, sizeof(headers[nh].value), "%s", amz_date);
    nh++;
    snprintf(headers[nh].name, sizeof(headers[nh].name), "Authorization");
    snprintf(headers[nh].value, sizeof(headers[nh].value), "%s", auth);
    nh++;
    if (strcmp(method, "PUT") == 0) {
        snprintf(headers[nh].name, sizeof(headers[nh].name), "Content-Type");
        snprintf(headers[nh].value, sizeof(headers[nh].value), "application/octet-stream");
        nh++;
    }
    sb_free(&canon_headers); sb_free(&canonical_request);
    http_response_init(resp);
    int tr = http_request(method, url.data, headers, nh, body, body_len, resp);
    if (tr != 0) set_err(r, "S3 %s %s : %s", method, key ? key : "", resp->error);
    sb_free(&url); sb_free(&canonical_uri); sb_free(&canonical_query);
    if (tr != 0) return -1;
    (void)no_body_read;
    return 0;
}

static int s3_test(remote_t *r) {
    strlist_t keys; strlist_init(&keys);
    int rc = remote_list(r, "snapshots/", &keys);
    strlist_free(&keys);
    return rc;
}

static int s3_list(remote_t *r, const char *prefix, strlist_t *keys) {
    char root_full[600];
    if (r->cfg.prefix[0]) snprintf(root_full, sizeof(root_full), "%s/", r->cfg.prefix);
    else root_full[0] = 0;
    sb_t sub; sb_init(&sub);
    sb_puts(&sub, root_full);
    const char *pstrip = prefix ? prefix : "";
    while (*pstrip == '/') pstrip++;
    sb_puts(&sub, pstrip);
    char continuation[512] = "";
    for (;;) {
        kv_t query[4]; int nq = 0;
        char qv[3][1024];
        snprintf(qv[0], sizeof(qv[0]), "2");
        query[nq].key = "list-type"; query[nq].val = qv[0]; nq++;
        snprintf(qv[1], sizeof(qv[1]), "%s", sub.data ? sub.data : "");
        query[nq].key = "prefix"; query[nq].val = qv[1]; nq++;
        if (continuation[0]) {
            snprintf(qv[2], sizeof(qv[2]), "%s", continuation);
            query[nq].key = "continuation-token"; query[nq].val = qv[2]; nq++;
        }
        http_response_t resp;
        int tr = s3_request(r, "GET", "", query, nq, NULL, 0, &resp, 1);
        if (tr != 0) { http_response_free(&resp); sb_free(&sub); return -1; }
        if (resp.status != 200) {
            set_err(r, "S3 LIST : HTTP %d", resp.status);
            http_response_free(&resp); sb_free(&sub); return -1;
        }
        const char *bp = (const char *)resp.body.data;
        const char *bend = bp + resp.body.len;
        const char *scan = bp;
        for (;;) {
            const char *content = NULL; size_t clen = 0;
            const char *next = xml_find_open(scan, bend, "Key", &content, &clen);
            if (!next || !content) break;
            char key[1024];
            size_t n = clen < sizeof(key) - 1 ? clen : sizeof(key) - 1;
            memcpy(key, content, n); key[n] = 0; str_trim(key);
            scan = next;
            if (!key[0] || key[strlen(key) - 1] == '/') continue;
            size_t rl = strlen(root_full);
            if (rl && strncmp(key, root_full, rl) == 0) {
                if (key[rl]) strlist_add(keys, key + rl);
            } else if (!rl) strlist_add(keys, key);
        }
        char trunc[32] = "";
        xml_copy_text(bp, bend, "IsTruncated", trunc, sizeof(trunc));
        char nexttok[512] = "";
        if (strcasecmp(trunc, "true") == 0) xml_copy_text(bp, bend, "NextContinuationToken", nexttok, sizeof(nexttok));
        http_response_free(&resp);
        if (!nexttok[0]) break;
        snprintf(continuation, sizeof(continuation), "%s", nexttok);
    }
    sb_free(&sub);
    strlist_sort(keys);
    return 0;
}

static int s3_put(remote_t *r, const char *key, const void *data, size_t len) {
    if (!key_is_safe(key)) { set_err(r, "cle invalide"); return -1; }
    http_response_t resp;
    int tr = s3_request(r, "PUT", key, NULL, 0, data, len, &resp, 0);
    int st = resp.status;
    if (tr == 0 && st >= 300) set_err(r, "S3 PUT %s : HTTP %d", key, st);
    http_response_free(&resp);
    return (tr == 0 && st < 300) ? 0 : -1;
}

static int s3_get(remote_t *r, const char *key, bytebuf_t *out) {
    if (!key_is_safe(key)) { set_err(r, "cle invalide"); return -1; }
    http_response_t resp;
    int tr = s3_request(r, "GET", key, NULL, 0, NULL, 0, &resp, 0);
    if (tr != 0) { http_response_free(&resp); return -1; }
    if (resp.status != 200) {
        set_err(r, "S3 GET %s : HTTP %d", key, resp.status);
        http_response_free(&resp); return -1;
    }
    bytebuf_append(out, resp.body.data, resp.body.len);
    http_response_free(&resp);
    return 0;
}

static int s3_exists(remote_t *r, const char *key) {
    if (!key_is_safe(key)) return 0;
    http_response_t resp;
    int tr = s3_request(r, "HEAD", key, NULL, 0, NULL, 0, &resp, 1);
    int st = resp.status;
    http_response_free(&resp);
    return tr == 0 && (st == 200 || st == 204);
}

static int s3_delete(remote_t *r, const char *key) {
    if (!key_is_safe(key)) return -1;
    http_response_t resp;
    int tr = s3_request(r, "DELETE", key, NULL, 0, NULL, 0, &resp, 1);
    int st = resp.status;
    if (tr != 0) return -1;
    http_response_free(&resp);
    if (st != 200 && st != 204 && st != 404) { set_err(r, "S3 DELETE %s : HTTP %d", key, st); return -1; }
    return 0;
}

/* ============================================================ API */

void remote_close(remote_t *r) {
    if (!r->session) return;
    if (r->cfg.kind == REMOTE_FTP) ftp_close(r);
    else if (r->cfg.kind == REMOTE_SFTP) sftp_close(r);
    else r->session = NULL;
}

int remote_test(remote_t *r) {
    int rc;
    switch (r->cfg.kind) {
        case REMOTE_FOLDER: rc = folder_test(r); break;
        case REMOTE_WEBDAV: rc = webdav_test(r); break;
        case REMOTE_FTP: rc = ftp_test(r); break;
        case REMOTE_SFTP: rc = sftp_test(r); break;
        default: rc = s3_test(r); break;
    }
    r->cfg.last_ok = (rc == 0);
    if (rc == 0) r->cfg.last_sync = now_sec();
    return rc;
}

int remote_list(remote_t *r, const char *prefix, strlist_t *keys) {
    int rc;
    switch (r->cfg.kind) {
        case REMOTE_FOLDER: rc = folder_list(r, prefix, keys); break;
        case REMOTE_WEBDAV: rc = webdav_list(r, prefix, keys); break;
        case REMOTE_FTP: rc = ftp_list(r, prefix, keys); break;
        case REMOTE_SFTP: rc = sftp_list(r, prefix, keys); break;
        default: rc = s3_list(r, prefix, keys); break;
    }
    if (rc != 0) r->cfg.last_ok = 0;
    return rc;
}

int remote_exists(remote_t *r, const char *key) {
    switch (r->cfg.kind) {
        case REMOTE_FOLDER: return folder_exists(r, key);
        case REMOTE_WEBDAV: return webdav_exists(r, key);
        case REMOTE_FTP: return ftp_exists(r, key);
        case REMOTE_SFTP: return sftp_exists(r, key);
        default: return s3_exists(r, key);
    }
}

int remote_get_bytes(remote_t *r, const char *key, bytebuf_t *out) {
    int rc;
    switch (r->cfg.kind) {
        case REMOTE_FOLDER: rc = folder_get(r, key, out); break;
        case REMOTE_WEBDAV: rc = webdav_get(r, key, out); break;
        case REMOTE_FTP: rc = ftp_get(r, key, out); break;
        case REMOTE_SFTP: rc = sftp_get(r, key, out); break;
        default: rc = s3_get(r, key, out); break;
    }
    if (rc != 0) r->cfg.last_ok = 0;
    return rc;
}

int remote_put_bytes(remote_t *r, const char *key, const void *data, size_t len) {
    int rc;
    switch (r->cfg.kind) {
        case REMOTE_FOLDER: rc = folder_put(r, key, data, len); break;
        case REMOTE_WEBDAV: rc = webdav_put(r, key, data, len); break;
        case REMOTE_FTP: rc = ftp_put(r, key, data, len); break;
        case REMOTE_SFTP: rc = sftp_put(r, key, data, len); break;
        default: rc = s3_put(r, key, data, len); break;
    }
    if (rc != 0) r->cfg.last_ok = 0;
    return rc;
}

int remote_put_file(remote_t *r, const char *key, const char *path, const char *sha_hex) {
    bytebuf_t buf; bytebuf_init(&buf);
    if (read_file(path, &buf) != 0) {
        set_err(r, "fichier local illisible : %s", path);
        bytebuf_free(&buf);
        return -1;
    }
    if (sha_hex && sha_hex[0]) {
        char check[65];
        sha256_hex(buf.data, buf.len, check);
        if (strcmp(check, sha_hex) != 0) {
            set_err(r, "objet corrompu localement : %s", path);
            bytebuf_free(&buf);
            return -1;
        }
    }
    int rc = remote_put_bytes(r, key, buf.data, buf.len);
    bytebuf_free(&buf);
    return rc;
}

int remote_delete(remote_t *r, const char *key) {
    switch (r->cfg.kind) {
        case REMOTE_FOLDER: return folder_delete(r, key);
        case REMOTE_WEBDAV: return webdav_delete(r, key);
        case REMOTE_FTP: return ftp_delete(r, key);
        case REMOTE_SFTP: return sftp_delete(r, key);
        default: return s3_delete(r, key);
    }
}
