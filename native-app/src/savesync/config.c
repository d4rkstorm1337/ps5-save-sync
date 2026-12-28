#include "config.h"
#include "version.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void config_defaults(app_config_t *cfg) {
    memset(cfg, 0, sizeof(*cfg));
    cfg->port = PS5SYNC_DEFAULT_PORT;
    cfg->interval = 300;
    snprintf(cfg->policy, sizeof(cfg->policy), "keep-both");
    cfg->retention = 30;
    cfg->notify = 1;
    cfg->read_only = 0;
    snprintf(cfg->saves_root, sizeof(cfg->saves_root), "%s", PS5SYNC_DEFAULT_SAVES_ROOT);
    snprintf(cfg->device_id, sizeof(cfg->device_id), "ps5");
}

int policy_valid(const char *policy) {
    return policy && (strcmp(policy, "keep-both") == 0 || strcmp(policy, "newest") == 0 ||
                      strcmp(policy, "local") == 0 || strcmp(policy, "remote") == 0 ||
                      strcmp(policy, "manual") == 0);
}

const char *remote_kind_name(remote_kind_t kind) {
    switch (kind) {
        case REMOTE_FOLDER: return "folder";
        case REMOTE_WEBDAV: return "webdav";
        case REMOTE_S3: return "s3";
        case REMOTE_FTP: return "ftp";
        case REMOTE_SFTP: return "sftp";
    }
    return "?";
}

static int parse_bool(const char *v) {
    return strcmp(v, "1") == 0 || strcmp(v, "true") == 0 || strcmp(v, "yes") == 0 ||
           strcmp(v, "on") == 0 || strcmp(v, "oui") == 0;
}

static void set_remote_defaults(remote_cfg_t *r, const char *name, remote_kind_t kind) {
    memset(r, 0, sizeof(*r));
    snprintf(r->name, sizeof(r->name), "%s", name);
    r->kind = kind;
    r->path_style = 1;
    r->verify_tls = 1;
    snprintf(r->prefix, sizeof(r->prefix), "ps5sync");
    snprintf(r->region, sizeof(r->region), "us-east-1");
}

static int find_remote(app_config_t *cfg, const char *name) {
    for (int i = 0; i < cfg->n_remotes; i++) {
        if (strcmp(cfg->remotes[i].name, name) == 0) return i;
    }
    return -1;
}

static int apply_kv_general(app_config_t *cfg, const char *key, const char *val) {
    if (strcmp(key, "port") == 0) cfg->port = atoi(val);
    else if (strcmp(key, "interval") == 0) cfg->interval = atoi(val);
    else if (strcmp(key, "policy") == 0) snprintf(cfg->policy, sizeof(cfg->policy), "%s", val);
    else if (strcmp(key, "retention") == 0) cfg->retention = atoi(val);
    else if (strcmp(key, "notify") == 0) cfg->notify = parse_bool(val);
    else if (strcmp(key, "read_only") == 0) cfg->read_only = parse_bool(val);
    else if (strcmp(key, "saves_root") == 0) snprintf(cfg->saves_root, sizeof(cfg->saves_root), "%s", val);
    else if (strcmp(key, "device_id") == 0) snprintf(cfg->device_id, sizeof(cfg->device_id), "%s", val);
    return 0;
}

static void apply_kv_remote(remote_cfg_t *r, const char *key, const char *val) {
    if (strcmp(key, "type") == 0) {
        if (strcmp(val, "folder") == 0) r->kind = REMOTE_FOLDER;
        else if (strcmp(val, "webdav") == 0) r->kind = REMOTE_WEBDAV;
        else if (strcmp(val, "s3") == 0) r->kind = REMOTE_S3;
        else if (strcmp(val, "ftp") == 0) r->kind = REMOTE_FTP;
        else if (strcmp(val, "sftp") == 0) r->kind = REMOTE_SFTP;
    }
    else if (strcmp(key, "path") == 0) snprintf(r->path, sizeof(r->path), "%s", val);
    else if (strcmp(key, "url") == 0) snprintf(r->url, sizeof(r->url), "%s", val);
    else if (strcmp(key, "username") == 0) snprintf(r->username, sizeof(r->username), "%s", val);
    else if (strcmp(key, "password") == 0) snprintf(r->password, sizeof(r->password), "%s", val);
    else if (strcmp(key, "prefix") == 0) snprintf(r->prefix, sizeof(r->prefix), "%s", val);
    else if (strcmp(key, "port") == 0) {
        int pv = atoi(val);
        if (pv > 0 && pv <= 65535) r->port = pv;
    }
    else if (strcmp(key, "ftp_mode") == 0) {
        r->ftp_active = parse_bool(val) ||
                        strcmp(val, "active") == 0 || strcmp(val, "actif") == 0;
    }
    else if (strcmp(key, "endpoint") == 0) snprintf(r->endpoint, sizeof(r->endpoint), "%s", val);
    else if (strcmp(key, "bucket") == 0) snprintf(r->bucket, sizeof(r->bucket), "%s", val);
    else if (strcmp(key, "region") == 0) snprintf(r->region, sizeof(r->region), "%s", val);
    else if (strcmp(key, "access_key") == 0) snprintf(r->access_key, sizeof(r->access_key), "%s", val);
    else if (strcmp(key, "secret_key") == 0) snprintf(r->secret_key, sizeof(r->secret_key), "%s", val);
    else if (strcmp(key, "path_style") == 0) r->path_style = parse_bool(val);
    else if (strcmp(key, "verify_tls") == 0) r->verify_tls = parse_bool(val);
}

int config_parse_text(const char *text, app_config_t *out, char *err, size_t errsz) {
    config_defaults(out);
    int in_remote = -1; /* -2 = section inconnue, -1 = general */
    char section_kind[16] = "general";
    const char *p = text;
    int lineno = 0;
    while (p && *p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        char line[2048];
        if (len >= sizeof(line)) len = sizeof(line) - 1;
        memcpy(line, p, len);
        line[len] = 0;
        p = nl ? nl + 1 : p + strlen(p);
        lineno++;
        str_trim(line);
        if (!line[0] || line[0] == '#' || line[0] == ';') continue;
        if (line[0] == '[') {
            char *end = strchr(line, ']');
            if (!end) { if (err) snprintf(err, errsz, "ligne %d : section invalide", lineno); return -1; }
            *end = 0;
            char *name = line + 1;
            str_trim(name);
            if (strcmp(name, "general") == 0) {
                in_remote = -1;
                snprintf(section_kind, sizeof(section_kind), "general");
            } else if (str_startswith(name, "remote:")) {
                const char *rname = name + 7;
                str_trim((char *)rname);
                if (!rname[0]) { if (err) snprintf(err, errsz, "ligne %d : nom de remote vide", lineno); return -1; }
                if (out->n_remotes >= CFG_MAX_REMOTES) {
                    if (err) snprintf(err, errsz, "ligne %d : trop de remotes (max %d)", lineno, CFG_MAX_REMOTES);
                    return -1;
                }
                if (find_remote(out, rname) >= 0) {
                    if (err) snprintf(err, errsz, "ligne %d : remote '%s' duplique", lineno, rname);
                    return -1;
                }
                in_remote = out->n_remotes;
                set_remote_defaults(&out->remotes[out->n_remotes], rname, REMOTE_FOLDER);
                out->n_remotes++;
                snprintf(section_kind, sizeof(section_kind), "remote");
            } else {
                in_remote = -2;
            }
            continue;
        }
        char *eq = strchr(line, '=');
        if (!eq) {
            if (err) snprintf(err, errsz, "ligne %d : '=' attendu", lineno);
            return -1;
        }
        *eq = 0;
        char *key = line;
        char *val = eq + 1;
        str_trim(key);
        str_trim(val);
        if (in_remote == -1 && strcmp(section_kind, "general") == 0) {
            apply_kv_general(out, key, val);
        } else if (in_remote >= 0) {
            remote_cfg_t *r = &out->remotes[in_remote];
            if (strcmp(key, "type") == 0) {
                if (strcmp(val, "folder") == 0) r->kind = REMOTE_FOLDER;
                else if (strcmp(val, "webdav") == 0) r->kind = REMOTE_WEBDAV;
                else if (strcmp(val, "s3") == 0) r->kind = REMOTE_S3;
                else if (strcmp(val, "ftp") == 0) r->kind = REMOTE_FTP;
                else if (strcmp(val, "sftp") == 0) r->kind = REMOTE_SFTP;
                else {
                    if (err) snprintf(err, errsz, "ligne %d : type de remote inconnu '%s'", lineno, val);
                    return -1;
                }
            } else {
                apply_kv_remote(r, key, val);
            }
        }
    }
    if (out->port < 1 || out->port > 65535) {
        if (err) snprintf(err, errsz, "port invalide (1-65535)");
        return -1;
    }
    if (out->interval < 5) out->interval = 5;
    if (out->retention < 0) out->retention = 0;
    if (!policy_valid(out->policy)) {
        if (err) snprintf(err, errsz, "politique de conflit invalide '%s'", out->policy);
        return -1;
    }
    if (!out->saves_root[0]) snprintf(out->saves_root, sizeof(out->saves_root), "%s", PS5SYNC_DEFAULT_SAVES_ROOT);
    if (!out->device_id[0]) snprintf(out->device_id, sizeof(out->device_id), "ps5");
    for (int i = 0; i < out->n_remotes; i++) {
        remote_cfg_t *r = &out->remotes[i];
        if (r->kind == REMOTE_FOLDER && !r->path[0]) {
            if (err) snprintf(err, errsz, "remote '%s' : path requis pour type folder", r->name);
            return -1;
        }
        if ((r->kind == REMOTE_WEBDAV || r->kind == REMOTE_FTP || r->kind == REMOTE_SFTP) &&
            !r->url[0]) {
            if (err) snprintf(err, errsz, "remote '%s' : url/serveur requis pour ce type", r->name);
            return -1;
        }
        if (r->kind == REMOTE_S3) {
            if (!r->endpoint[0] || !r->bucket[0] || !r->access_key[0] || !r->secret_key[0]) {
                if (err) snprintf(err, errsz, "remote '%s' : endpoint, bucket, access_key et secret_key requis pour S3", r->name);
                return -1;
            }
        }
    }
    return 0;
}

void config_default_text(sb_t *out) {
    sb_printf(out, "# %s v%s — configuration\n", PS5SYNC_NAME, PS5SYNC_VERSION);
    sb_printf(out, "# Redemarrage non necessaire : la config est relue a chaque synchro.\n\n");
    sb_printf(out, "[general]\n");
    sb_printf(out, "port=%d\n", PS5SYNC_DEFAULT_PORT);
    sb_printf(out, "interval=300\n");
    sb_printf(out, "policy=keep-both\n");
    sb_printf(out, "retention=30\n");
    sb_printf(out, "notify=1\n");
    sb_printf(out, "read_only=0\n");
    sb_printf(out, "saves_root=%s\n", PS5SYNC_DEFAULT_SAVES_ROOT);
    sb_printf(out, "device_id=ps5\n\n");
    sb_printf(out, "# Remotes disponibles : folder (NAS/USB monte), webdav (Nextcloud/HTTP), s3 (MinIO/HTTP/HTTPS)\n");
    sb_printf(out, "# Exemples :\n");
    sb_printf(out, "# [remote:nas]\n# type=folder\n# path=/data/ps5sync/remotes/nas\n\n");
    sb_printf(out, "# [remote:nextcloud]\n# type=webdav\n# url=https://cloud.example/remote.php/dav/files/moi\n");
    sb_printf(out, "# username=moi\n# password=secret\n# prefix=ps5sync\n\n");
    sb_printf(out, "# [remote:minio]\n# type=s3\n# endpoint=http://192.168.1.10:9000\n# bucket=ps5sync\n");
    sb_printf(out, "# region=us-east-1\n# access_key=ps5sync\n# secret_key=secret\n# prefix=ps5sync\n# path_style=1\n");
}

int config_load(const char *path, app_config_t *out) {
    bytebuf_t buf;
    bytebuf_init(&buf);
    char err[256] = "";
    if (read_file(path, &buf) != 0) {
        bytebuf_free(&buf);
        config_defaults(out);
        sb_t def; sb_init(&def); config_default_text(&def);
        write_file_atomic(path, def.data, def.len, 0600);
        sb_free(&def);
        return 0;
    }
    int r = config_parse_text((const char *)buf.data, out, err, sizeof(err));
    bytebuf_free(&buf);
    if (r != 0) log_line("config: %s", err[0] ? err : "invalide");
    return r;
}

int config_save_text(const char *path, const app_config_t *cfg) {
    sb_t out;
    sb_init(&out);
    sb_printf(&out, "# %s v%s — configuration\n\n[general]\n", PS5SYNC_NAME, PS5SYNC_VERSION);
    sb_printf(&out, "port=%d\n", cfg->port);
    sb_printf(&out, "interval=%d\n", cfg->interval);
    sb_printf(&out, "policy=%s\n", cfg->policy);
    sb_printf(&out, "retention=%d\n", cfg->retention);
    sb_printf(&out, "notify=%d\n", cfg->notify ? 1 : 0);
    sb_printf(&out, "read_only=%d\n", cfg->read_only ? 1 : 0);
    sb_printf(&out, "saves_root=%s\n", cfg->saves_root);
    sb_printf(&out, "device_id=%s\n", cfg->device_id);
    for (int i = 0; i < cfg->n_remotes; i++) {
        const remote_cfg_t *r = &cfg->remotes[i];
        sb_printf(&out, "\n[remote:%s]\ntype=%s\n", r->name, remote_kind_name(r->kind));
        if (r->kind == REMOTE_FOLDER) {
            sb_printf(&out, "path=%s\n", r->path);
        } else if (r->kind == REMOTE_WEBDAV || r->kind == REMOTE_FTP || r->kind == REMOTE_SFTP) {
            sb_printf(&out, "url=%s\n", r->url);
            if (r->kind == REMOTE_FTP || r->kind == REMOTE_SFTP)
                sb_printf(&out, "port=%d\n", r->port > 0 ? r->port : (r->kind == REMOTE_FTP ? 21 : 22));
            if (r->kind == REMOTE_FTP)
                sb_printf(&out, "ftp_mode=%s\n", r->ftp_active ? "active" : "passive");
            sb_printf(&out, "username=%s\n", r->username);
            sb_printf(&out, "password=%s\n", r->password);
            sb_printf(&out, "prefix=%s\n", r->prefix);
            if (r->kind == REMOTE_WEBDAV)
                sb_printf(&out, "verify_tls=%d\n", r->verify_tls ? 1 : 0);
        } else {
            sb_printf(&out, "endpoint=%s\n", r->endpoint);
            sb_printf(&out, "bucket=%s\n", r->bucket);
            sb_printf(&out, "region=%s\n", r->region);
            sb_printf(&out, "access_key=%s\n", r->access_key);
            sb_printf(&out, "secret_key=%s\n", r->secret_key);
            sb_printf(&out, "prefix=%s\n", r->prefix);
            sb_printf(&out, "path_style=%d\n", r->path_style ? 1 : 0);
            sb_printf(&out, "verify_tls=%d\n", r->verify_tls ? 1 : 0);
        }
    }
    int r = write_file_atomic(path, out.data, out.len, 0600);
    sb_free(&out);
    return r;
}
