#ifndef PS5SYNC_REPO_H
#define PS5SYNC_REPO_H

#include "util.h"
#include <stdint.h>

typedef struct {
    char path[512];
    uint64_t size;
    char sha256[65];
    long long mtime_ns;
    unsigned mode;
} tree_file_t;

typedef struct {
    tree_file_t *files;
    int n_files;
    char **dirs;
    int n_dirs;
    char tree_hash[65];
    uint64_t total_size;
    long long content_mtime_ns;
} tree_t;

void tree_init(tree_t *tree);
void tree_free(tree_t *tree);
int tree_build(const char *root, tree_t *out);

typedef struct {
    char snapshot_id[65];
    char title_id[16];
    char tree_hash[65];
    char parent[65];
    long long created_at;
    char origin[128];
    char label[48];
    long long content_mtime_ns;
    uint64_t total_size;
    tree_file_t *files;
    int n_files;
    char **dirs;
    int n_dirs;
    char meta_title[160];
    char meta_app_ver[32];
    char meta_category[16];
    char meta_content_id[160];
    char meta_title_id[16];
} manifest_t;

typedef struct {
    manifest_t *items;
    int count;
    int cap;
} manifest_list_t;

void manifest_init(manifest_t *m);
void manifest_free(manifest_t *m);
void manifest_copy(manifest_t *dst, const manifest_t *src);
void manifest_add_file(manifest_t *m, const tree_file_t *file);
void manifest_add_dir(manifest_t *m, const char *dir);
void manifest_compute_id(manifest_t *m);
int manifest_body_text(const manifest_t *m, sb_t *out);
int manifest_write_file(const char *path, const manifest_t *m);
int manifest_parse_text(const char *text, size_t len, manifest_t *out);
int manifest_is_local_only_label(const manifest_t *m);

void manifest_list_init(manifest_list_t *list);
void manifest_list_free(manifest_list_t *list);
void manifest_list_clear(manifest_list_t *list);
void manifest_list_add(manifest_list_t *list, const manifest_t *m);
void manifest_list_sort(manifest_list_t *list);

typedef struct {
    char root[PS5SYNC_PATH_MAX];
} repo_t;

int repo_init(repo_t *repo, const char *root);
int repo_put_object_bytes(repo_t *repo, const void *data, size_t len, char sha_out[65]);
int repo_put_object_file(repo_t *repo, const char *src_path, const char *expected_sha);
const char *repo_last_error(void);
int repo_has_object(repo_t *repo, const char *sha);
int repo_verify_object(repo_t *repo, const char *sha);
void repo_object_path(repo_t *repo, const char *sha, char *out, size_t outsz);
int repo_get_object_bytes(repo_t *repo, const char *sha, bytebuf_t *out);
int repo_export_object_to_file(repo_t *repo, const char *sha, const char *dest, unsigned mode, long long mtime_ns);
int repo_write_manifest(repo_t *repo, manifest_t *m);
int repo_load_manifest_path(const char *path, manifest_t *out);
int repo_load_manifest_exact(repo_t *repo, const char *title_id, const char *sid, manifest_t *out);
int repo_find_manifest_prefix(repo_t *repo, const char *title_id, const char *prefix, manifest_t *out, int *ambiguous);
int repo_list_manifests(repo_t *repo, const char *title_id, manifest_list_t *out);
int repo_list_titles(repo_t *repo, strlist_t *titles);
int repo_manifest_exists(repo_t *repo, const char *title_id, const char *sid);
int repo_depth(repo_t *repo, const char *title_id, const char *sid);
int repo_export_manifest_to_dir(repo_t *repo, const manifest_t *m, const char *dest_dir,
                                int (*filter)(const char *path, void *ctx), void *filter_ctx,
                                int *created, int *skipped);
int repo_delete_manifest_file(repo_t *repo, const manifest_t *m);
int repo_gc(repo_t *repo, int keep, const strlist_t *protected_sids, int apply,
            int *deleted_snapshots, int *deleted_objects);

#endif
