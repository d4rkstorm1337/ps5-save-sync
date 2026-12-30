#ifndef PS5SYNC_SOURCE_H
#define PS5SYNC_SOURCE_H

#include "repo.h"
#include "sfo.h"

typedef struct {
    char id[64];
    char root[PS5SYNC_PATH_MAX];
} source_entry_t;

typedef struct {
    source_entry_t *items;
    int count;
    int cap;
} source_list_t;

typedef struct {
    char title_id[16];
    char dir[PS5SYNC_PATH_MAX];
    char source_id[64];
    sfo_meta_t meta;
} found_title_t;

typedef struct {
    found_title_t *items;
    int count;
    int cap;
} found_list_t;

void source_list_init(source_list_t *list);
void source_list_free(source_list_t *list);
int source_discover(const char *saves_root, source_list_t *out);

void found_list_init(found_list_t *list);
void found_list_free(found_list_t *list);
void found_list_add(found_list_t *list, const found_title_t *item);
int source_scan(const source_entry_t *src, found_list_t *out);
/* Cherche le vrai nom d'un jeu via /user/appmeta (param.json / param.sfo). */
int source_lookup_title_name(const char *title_id, char *out, size_t outsz);
/* Extrait titleName d'un param.json PS5 (expose pour les tests). */
int source_param_json_title(const char *json, char *out, size_t outsz);

int source_apply_manifest(repo_t *repo, const manifest_t *m, const char *source_root,
                          const char *title_id, int (*filter)(const char *, void *), void *ctx,
                          char *err, size_t errsz);

#endif
