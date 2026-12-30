/* Généré par tools/update_titles_db.py — ne pas éditer à la main. */
#ifndef PS5SYNC_TITLES_DB_H
#define PS5SYNC_TITLES_DB_H
#include <stddef.h>

/* Retourne 0 et copie le nom du jeu dans out si le title id est connu. */
int titles_db_lookup(const char *title_id, char *out, size_t outsz);

#endif
