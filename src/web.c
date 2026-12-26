#include "web.h"
#include "dashboard_embed.h"
#include "crypto.h"
#include "remote.h"
#include "sync.h"
#include "version.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

static app_t *g_app = NULL;
static int g_server_fd = -1;

static void send_all(int fd, const void *data, size_t len) {
    const unsigned char *p = (const unsigned char *)data;
    while (len > 0) {
        ssize_t n = send(fd, p, len, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        p += n; len -= (size_t)n;
    }
}

static void send_response(int fd, int status, const char *reason, const char *ctype,
                          const void *body, size_t len, const char *extra_headers) {
    sb_t hdr; sb_init(&hdr);
    sb_printf(&hdr, "HTTP/1.1 %d %s\r\n", status, reason);
    sb_printf(&hdr, "Content-Type: %s\r\n", ctype);
    sb_printf(&hdr, "Content-Length: %zu\r\n", len);
    sb_puts(&hdr, "Cache-Control: no-cache, no-store, must-revalidate\r\n");
    sb_puts(&hdr, "Access-Control-Allow-Origin: *\r\n");
    sb_puts(&hdr, "Access-Control-Allow-Headers: Content-Type\r\n");
    sb_puts(&hdr, "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n");
    if (extra_headers) sb_puts(&hdr, extra_headers);
    sb_puts(&hdr, "Connection: close\r\n\r\n");
    send_all(fd, hdr.data, hdr.len);
    if (len > 0) send_all(fd, body, len);
    sb_free(&hdr);
}

static void send_json(int fd, int status, const char *reason, const char *json) {
    send_response(fd, status, reason, "application/json; charset=utf-8", json, strlen(json), NULL);
}

static void send_error_json(int fd, int status, const char *reason, const char *message) {
    sb_t out; sb_init(&out);
    sb_puts(&out, "{\"ok\":false,\"error\":\"");
    json_escape(&out, message);
    sb_puts(&out, "\"}");
    send_json(fd, status, reason, out.data);
    sb_free(&out);
}

static void json_str(sb_t *out, const char *s) {
    sb_puts(out, "\"");
    json_escape(out, s ? s : "");
    sb_puts(out, "\"");
}

/* ------------------------------------------------------- query / form */

static int hexv(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void url_decode_component(const char *in, size_t len, char *out, size_t outsz) {
    size_t o = 0;
    for (size_t i = 0; i < len && o + 1 < outsz; i++) {
        if (in[i] == '+') out[o++] = ' ';
        else if (in[i] == '%' && i + 2 < len) {
            int a = hexv(in[i+1]), b = hexv(in[i+2]);
            if (a >= 0 && b >= 0) { out[o++] = (char)((a << 4) | b); i += 2; }
            else out[o++] = in[i];
        } else out[o++] = in[i];
    }
    out[o] = 0;
}

static int query_get(const char *qs, const char *key, char *out, size_t outsz) {
    if (!qs) return 0;
    const char *p = qs;
    size_t klen = strlen(key);
    while (*p) {
        const char *amp = strchr(p, '&');
        size_t plen = amp ? (size_t)(amp - p) : strlen(p);
        const char *eq = memchr(p, '=', plen);
        size_t nlen = eq ? (size_t)(eq - p) : plen;
        char name[128];
        url_decode_component(p, nlen < sizeof(name) - 1 ? nlen : sizeof(name) - 1, name, sizeof(name));
        if (strcmp(name, key) == 0) {
            const char *val = eq ? eq + 1 : "";
            size_t vlen = eq ? (size_t)((p + plen) - val) : 0;
            url_decode_component(val, vlen, out, outsz);
            return 1;
        }
        if (!amp) break;
        p = amp + 1;
    }
    (void)klen;
    return 0;
}

/* ----------------------------------------------------------- handlers */

static void handle_versions(int fd, const char *query) {
    char title[32];
    if (!query_get(query, "title", title, sizeof(title)) || !title_id_valid(title)) {
        send_error_json(fd, 400, "Bad Request", "titre invalide");
        return;
    }
    char tnorm[16];
    title_id_normalize(title, tnorm, sizeof(tnorm));
    pthread_mutex_lock(&g_app->mutex);
    manifest_list_t list;
    repo_list_manifests(&g_app->repo, tnorm, &list);
    sb_t out; sb_init(&out);
    sb_puts(&out, "[");
    for (int i = 0; i < list.count; i++) {
        manifest_t *m = &list.items[i];
        if (i) sb_puts(&out, ",");
        char iso[32];
        format_iso(m->created_at / 1000000LL, iso, sizeof(iso));
        sb_puts(&out, "{\"snapshot_id\":"); json_str(&out, m->snapshot_id);
        sb_puts(&out, ",\"parent\":"); json_str(&out, m->parent);
        sb_printf(&out, ",\"created_at\":%lld,\"created_iso\":", m->created_at);
        json_str(&out, iso);
        sb_puts(&out, ",\"origin\":"); json_str(&out, m->origin);
        sb_puts(&out, ",\"label\":"); json_str(&out, m->label);
        sb_puts(&out, ",\"name\":"); json_str(&out, m->meta_title);
        sb_puts(&out, ",\"app_ver\":"); json_str(&out, m->meta_app_ver);
        sb_puts(&out, ",\"category\":"); json_str(&out, m->meta_category);
        sb_printf(&out, ",\"size\":%llu,\"files\":%d,\"local_only\":%s}",
                  (unsigned long long)m->total_size, m->n_files,
                  state_is_local_only(&g_app->state, m->snapshot_id) ? "true" : "false");
    }
    sb_puts(&out, "]");
    manifest_list_free(&list);
    pthread_mutex_unlock(&g_app->mutex);
    send_json(fd, 200, "OK", out.data);
    sb_free(&out);
}

static void handle_files(int fd, const char *query) {
    char title[32], snap_prefix[128];
    if (!query_get(query, "title", title, sizeof(title)) || !title_id_valid(title)) {
        send_error_json(fd, 400, "Bad Request", "titre invalide");
        return;
    }
    if (!query_get(query, "snapshot", snap_prefix, sizeof(snap_prefix)) || !snap_prefix[0]) {
        send_error_json(fd, 400, "Bad Request", "snapshot requis");
        return;
    }
    char tnorm[16];
    title_id_normalize(title, tnorm, sizeof(tnorm));
    manifest_t m;
    manifest_init(&m);
    int ambiguous = 0;
    pthread_mutex_lock(&g_app->mutex);
    int rc = repo_find_manifest_prefix(&g_app->repo, tnorm, snap_prefix, &m, &ambiguous);
    pthread_mutex_unlock(&g_app->mutex);
    if (rc != 0) {
        manifest_free(&m);
        send_error_json(fd, 404, "Not Found", ambiguous ? "prefixe ambigu" : "snapshot introuvable");
        return;
    }
    sb_t out; sb_init(&out);
    sb_puts(&out, "{\"snapshot_id\":"); json_str(&out, m.snapshot_id);
    sb_puts(&out, ",\"title_id\":"); json_str(&out, m.title_id);
    sb_puts(&out, ",\"label\":"); json_str(&out, m.label);
    sb_puts(&out, ",\"files\":[");
    for (int i = 0; i < m.n_files; i++) {
        if (i) sb_puts(&out, ",");
        sb_puts(&out, "{\"path\":"); json_str(&out, m.files[i].path);
        sb_puts(&out, ",\"sha256\":"); json_str(&out, m.files[i].sha256);
        sb_printf(&out, ",\"size\":%llu}", (unsigned long long)m.files[i].size);
    }
    sb_puts(&out, "]}");
    manifest_free(&m);
    send_json(fd, 200, "OK", out.data);
    sb_free(&out);
}

static void handle_download(int fd, const char *query) {
    char title[32], snap_prefix[128], filepath[512];
    if (!query_get(query, "title", title, sizeof(title)) || !title_id_valid(title) ||
        !query_get(query, "snapshot", snap_prefix, sizeof(snap_prefix)) ||
        !query_get(query, "path", filepath, sizeof(filepath)) || !filepath[0]) {
        send_error_json(fd, 400, "Bad Request", "parametres manquants");
        return;
    }
    char tnorm[16];
    title_id_normalize(title, tnorm, sizeof(tnorm));
    manifest_t m;
    manifest_init(&m);
    int ambiguous = 0;
    pthread_mutex_lock(&g_app->mutex);
    int rc = repo_find_manifest_prefix(&g_app->repo, tnorm, snap_prefix, &m, &ambiguous);
    const tree_file_t *target = NULL;
    if (rc == 0) {
        for (int i = 0; i < m.n_files; i++) {
            if (strcmp(m.files[i].path, filepath) == 0) { target = &m.files[i]; break; }
        }
    }
    bytebuf_t data; bytebuf_init(&data);
    int ok = 0;
    if (rc == 0 && target) {
        char err[256] = "";
        if (sync_fetch_object(&g_app->repo, &g_app->cfg, target->sha256, &data, err, sizeof(err)) == 0) ok = 1;
    }
    manifest_free(&m);
    pthread_mutex_unlock(&g_app->mutex);
    if (!ok) {
        bytebuf_free(&data);
        send_error_json(fd, 404, "Not Found", "fichier ou objet introuvable");
        return;
    }
    char extra[512];
    const char *base = path_basename(filepath);
    snprintf(extra, sizeof(extra), "Content-Disposition: attachment; filename=\"%s\"\r\n", base);
    send_response(fd, 200, "OK", "application/octet-stream", data.data, data.len, extra);
    bytebuf_free(&data);
}

static void handle_log(int fd, const char *query) {
    char lines_s[32];
    int max_lines = 100;
    if (query_get(query, "lines", lines_s, sizeof(lines_s))) max_lines = atoi(lines_s);
    if (max_lines < 1) max_lines = 1;
    if (max_lines > 500) max_lines = 500;
    pthread_mutex_lock(&g_app->mutex);
    sb_t out; sb_init(&out);
    sb_puts(&out, "[");
    int start = g_app->state.n_logs > max_lines ? g_app->state.n_logs - max_lines : 0;
    for (int i = start; i < g_app->state.n_logs; i++) {
        log_entry_t *l = &g_app->state.logs[i];
        if (i > start) sb_puts(&out, ",");
        char iso[32];
        format_iso(l->ts, iso, sizeof(iso));
        sb_printf(&out, "{\"ts\":%lld,\"time\":", l->ts);
        json_str(&out, iso);
        sb_puts(&out, ",\"action\":"); json_str(&out, l->action);
        sb_puts(&out, ",\"source\":"); json_str(&out, l->source);
        sb_puts(&out, ",\"title_id\":"); json_str(&out, l->title_id);
        sb_puts(&out, ",\"detail\":"); json_str(&out, l->detail);
        sb_puts(&out, "}");
    }
    sb_puts(&out, "]");
    pthread_mutex_unlock(&g_app->mutex);
    send_json(fd, 200, "OK", out.data);
    sb_free(&out);
}

static void handle_get_config(int fd) {
    bytebuf_t buf; bytebuf_init(&buf);
    if (read_file(g_app->config_path, &buf) != 0) {
        sb_t def; sb_init(&def);
        config_default_text(&def);
        send_response(fd, 200, "OK", "text/plain; charset=utf-8", def.data, def.len, NULL);
        sb_free(&def);
    } else {
        send_response(fd, 200, "OK", "text/plain; charset=utf-8", buf.data, buf.len, NULL);
    }
    bytebuf_free(&buf);
}

static void handle_post_config(int fd, const char *body, size_t body_len) {
    app_config_t *tmp = xcalloc(1, sizeof(*tmp));
    char err[256] = "";
    if (config_parse_text(body, tmp, err, sizeof(err)) != 0) {
        free(tmp);
        send_error_json(fd, 400, "Bad Request", err);
        return;
    }
    free(tmp);
    pthread_mutex_lock(&g_app->mutex);
    int wr = write_file_atomic(g_app->config_path, body, body_len, 0600);
    if (wr == 0) {
        app_reload_config_locked(g_app);
        app_refresh_cache_locked(g_app);
    }
    pthread_mutex_unlock(&g_app->mutex);
    if (wr != 0) {
        send_error_json(fd, 500, "Internal Server Error", "ecriture config impossible");
        return;
    }
    send_json(fd, 200, "OK", "{\"ok\":true,\"message\":\"Configuration enregistree\"}");
}

static void handle_post_resolve(int fd, const char *body) {
    char title[32], keep[32], source[64] = "";
    if (!query_get(body, "title", title, sizeof(title)) || !query_get(body, "keep", keep, sizeof(keep))) {
        send_error_json(fd, 400, "Bad Request", "title et keep requis");
        return;
    }
    query_get(body, "source", source, sizeof(source));
    char result[1024] = "";
    pthread_mutex_lock(&g_app->mutex);
    int rc = sync_resolve(&g_app->repo, &g_app->state, &g_app->cfg, title,
                          source[0] ? source : NULL, keep, result, sizeof(result));
    if (rc == 0) {
        state_save(&g_app->state, g_app->state_path);
        app_refresh_cache_locked(g_app);
    }
    pthread_mutex_unlock(&g_app->mutex);
    if (rc == 0) app_request_sync(g_app);
    sb_t out; sb_init(&out);
    sb_printf(&out, "{\"ok\":%s,\"result\":", rc == 0 ? "true" : "false");
    json_str(&out, result);
    sb_puts(&out, "}");
    send_json(fd, rc == 0 ? 200 : 400, rc == 0 ? "OK" : "Bad Request", out.data);
    sb_free(&out);
}

static void handle_post_restore(int fd, const char *body) {
    char title[32], snapshot[128] = "", mode[32] = "source", files[1024] = "";
    if (!query_get(body, "title", title, sizeof(title))) {
        send_error_json(fd, 400, "Bad Request", "title requis");
        return;
    }
    query_get(body, "snapshot", snapshot, sizeof(snapshot));
    query_get(body, "mode", mode, sizeof(mode));
    query_get(body, "files", files, sizeof(files));
    char result[1024] = "";
    char export_dest[PS5SYNC_PATH_MAX] = "";
    if (strcmp(mode, "export") == 0) {
        char tag[16];
        size_t si = 0;
        for (size_t k = 0; snapshot[k] && si + 1 < sizeof(tag) && si < 12; k++) {
            char c = snapshot[k];
            if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'z')) tag[si++] = c;
        }
        tag[si] = 0;
        if (!tag[0]) snprintf(tag, sizeof(tag), "latest");
        snprintf(export_dest, sizeof(export_dest), "%s/%s-%s", g_app->export_dir, title, tag);
    }
    pthread_mutex_lock(&g_app->mutex);
    int rc = sync_restore(&g_app->repo, &g_app->state, &g_app->cfg, title,
                          snapshot[0] ? snapshot : NULL, mode, files[0] ? files : NULL,
                          export_dest[0] ? export_dest : NULL, result, sizeof(result));
    if (rc == 0) {
        state_save(&g_app->state, g_app->state_path);
        app_refresh_cache_locked(g_app);
    }
    pthread_mutex_unlock(&g_app->mutex);
    if (rc == 0 && strcmp(mode, "source") == 0) app_request_sync(g_app);
    sb_t out; sb_init(&out);
    sb_printf(&out, "{\"ok\":%s,\"result\":", rc == 0 ? "true" : "false");
    json_str(&out, result);
    sb_puts(&out, "}");
    send_json(fd, rc == 0 ? 200 : 400, rc == 0 ? "OK" : "Bad Request", out.data);
    sb_free(&out);
}

static void handle_post_gc(int fd, const char *body) {
    char keep_s[32], apply_s[16], remote_s[16];
    int keep = g_app->cfg.retention;
    if (query_get(body, "keep", keep_s, sizeof(keep_s))) keep = atoi(keep_s);
    int apply = query_get(body, "apply", apply_s, sizeof(apply_s)) && strcmp(apply_s, "1") == 0;
    int remote_too = query_get(body, "remote", remote_s, sizeof(remote_s)) && strcmp(remote_s, "1") == 0;
    char result[1024] = "";
    pthread_mutex_lock(&g_app->mutex);
    int rc = sync_gc(&g_app->repo, &g_app->state, &g_app->cfg, keep, remote_too, apply, result, sizeof(result));
    if (rc == 0) {
        state_save(&g_app->state, g_app->state_path);
        app_refresh_cache_locked(g_app);
    }
    pthread_mutex_unlock(&g_app->mutex);
    sb_t out; sb_init(&out);
    sb_printf(&out, "{\"ok\":%s,\"result\":", rc == 0 ? "true" : "false");
    json_str(&out, result);
    sb_puts(&out, "}");
    send_json(fd, rc == 0 ? 200 : 400, rc == 0 ? "OK" : "Bad Request", out.data);
    sb_free(&out);
}

/* ----------------------------------------------------------- server */

static int read_http_request(int fd, char **method, char **target, char **body, size_t *body_len) {
    bytebuf_t raw; bytebuf_init(&raw);
    unsigned char buf[8192];
    char *hdr_end = NULL;
    size_t header_len = 0;
    size_t max_total = 1024 * 1024;
    while (raw.len < max_total) {
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n > 0) {
            bytebuf_append(&raw, buf, (size_t)n);
            hdr_end = strstr((char *)raw.data, "\r\n\r\n");
            if (hdr_end) { header_len = (size_t)(hdr_end - (char *)raw.data) + 4; break; }
        } else if (n == 0) break;
        else if (errno == EINTR) continue;
        else break;
    }
    if (!hdr_end) { bytebuf_free(&raw); return -1; }
    /* Content-Length */
    size_t content_len = 0;
    char *hdr_copy = xmalloc(header_len + 1);
    memcpy(hdr_copy, raw.data, header_len);
    hdr_copy[header_len] = 0;
    char *saveptr = NULL;
    for (char *line = strtok_r(hdr_copy, "\r\n", &saveptr); line; line = strtok_r(NULL, "\r\n", &saveptr)) {
        if (strncasecmp(line, "Content-Length:", 15) == 0) content_len = (size_t)strtoul(line + 15, NULL, 10);
    }
    free(hdr_copy);
    if (content_len > max_total - header_len) { bytebuf_free(&raw); return -1; }
    while (raw.len < header_len + content_len) {
        size_t need = header_len + content_len - raw.len;
        if (need > sizeof(buf)) need = sizeof(buf);
        ssize_t n = recv(fd, buf, need, 0);
        if (n > 0) bytebuf_append(&raw, buf, (size_t)n);
        else if (n == 0) break;
        else if (errno == EINTR) continue;
        else break;
    }
    char *line_end = strstr((char *)raw.data, "\r\n");
    if (!line_end) { bytebuf_free(&raw); return -1; }
    char reqline[2048];
    size_t rl = (size_t)(line_end - (char *)raw.data);
    if (rl >= sizeof(reqline)) { bytebuf_free(&raw); return -1; }
    memcpy(reqline, raw.data, rl); reqline[rl] = 0;
    char m[16] = "", tgt[1536] = "", ver[32] = "";
    if (sscanf(reqline, "%15s %1535s %31s", m, tgt, ver) < 2) { bytebuf_free(&raw); return -1; }
    *method = xstrdup(m);
    *target = xstrdup(tgt);
    *body_len = raw.len > header_len ? raw.len - header_len : 0;
    if (*body_len > content_len) *body_len = content_len;
    *body = xmalloc(*body_len + 1);
    if (*body_len) memcpy(*body, raw.data + header_len, *body_len);
    (*body)[*body_len] = 0;
    bytebuf_free(&raw);
    return 0;
}

static void handle_client(int cfd) {
    struct timeval tv = { .tv_sec = 10, .tv_usec = 0 };
    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    char *method = NULL, *target = NULL, *body = NULL;
    size_t body_len = 0;
    if (read_http_request(cfd, &method, &target, &body, &body_len) != 0) {
        send_error_json(cfd, 400, "Bad Request", "requete invalide");
        close(cfd);
        return;
    }
    char *query = strchr(target, '?');
    if (query) { *query = 0; query++; }
    if (strcmp(method, "OPTIONS") == 0) {
        send_response(cfd, 204, "No Content", "text/plain", "", 0, NULL);
    } else if (strcmp(method, "GET") == 0) {
        if (strcmp(target, "/") == 0 || strcmp(target, "/index.html") == 0) {
            send_response(cfd, 200, "OK", "text/html; charset=utf-8", DASHBOARD_HTML, sizeof(DASHBOARD_HTML) - 1, NULL);
        } else if (strcmp(target, "/api/status") == 0) {
            char *json = app_copy_status_json(g_app);
            send_json(cfd, 200, "OK", json);
            free(json);
        } else if (strcmp(target, "/api/versions") == 0) {
            handle_versions(cfd, query);
        } else if (strcmp(target, "/api/files") == 0) {
            handle_files(cfd, query);
        } else if (strcmp(target, "/api/download") == 0) {
            handle_download(cfd, query);
        } else if (strcmp(target, "/api/log") == 0) {
            handle_log(cfd, query);
        } else if (strcmp(target, "/api/config") == 0) {
            handle_get_config(cfd);
        } else if (strcmp(target, "/favicon.ico") == 0) {
            send_response(cfd, 204, "No Content", "image/x-icon", "", 0, NULL);
        } else {
            send_error_json(cfd, 404, "Not Found", "route inconnue");
        }
    } else if (strcmp(method, "POST") == 0) {
        if (strcmp(target, "/api/sync") == 0) {
            app_request_sync(g_app);
            send_json(cfd, 200, "OK", "{\"ok\":true,\"queued\":true}");
        } else if (strcmp(target, "/api/config") == 0) {
            handle_post_config(cfd, body, body_len);
        } else if (strcmp(target, "/api/resolve") == 0) {
            handle_post_resolve(cfd, body);
        } else if (strcmp(target, "/api/restore") == 0) {
            handle_post_restore(cfd, body);
        } else if (strcmp(target, "/api/gc") == 0) {
            handle_post_gc(cfd, body);
        } else {
            send_error_json(cfd, 404, "Not Found", "route inconnue");
        }
    } else {
        send_error_json(cfd, 405, "Method Not Allowed", "methode non supportee");
    }
    free(method); free(target); free(body);
    close(cfd);
}

int web_init(app_t *app, int port) {
    g_app = app;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        log_line("web: socket error (%s)", strerror(errno));
        return -1;
    }
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((uint16_t)port);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        log_line("web: bind error on port %d (%s)", port, strerror(errno));
        close(fd);
        return -1;
    }
    if (listen(fd, 16) != 0) {
        log_line("web: listen error (%s)", strerror(errno));
        close(fd);
        return -1;
    }
    g_server_fd = fd;
    app->web_ok = 1;
    log_line("web: dashboard listening at http://0.0.0.0:%d/", port);
    return 0;
}

void web_poll(long now_ms_now) {
    (void)now_ms_now;
    if (g_server_fd < 0) return;
    struct pollfd pfd = { .fd = g_server_fd, .events = POLLIN };
    int pr = poll(&pfd, 1, 50);
    if (pr <= 0) return;
    if (pfd.revents & POLLIN) {
        struct sockaddr_in caddr;
        socklen_t clen = sizeof(caddr);
        int cfd = accept(g_server_fd, (struct sockaddr *)&caddr, &clen);
        if (cfd >= 0) handle_client(cfd);
    }
}

void web_cleanup(void) {
    if (g_server_fd >= 0) {
        close(g_server_fd);
        g_server_fd = -1;
    }
}
