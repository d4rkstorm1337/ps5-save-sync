# Comment fonctionne PS5 Save Sync

```
                PS5 (payload ELF, /data/ps5sync)
 ┌──────────────────────────────────────────────────────────────────────┐
 │  main.c     : elevation creds, stop flag/PID, web_poll, signaux      │
 │  sync thread: boucle auto (interval / demande UI), verrou app        │
 │   ├─ source.c : /user/home/<uid>/savedata/{CUSA,PPSA} + param.sfo    │
 │   ├─ repo.c   : arbre SHA-256, CAS objects/xx/sha, manifests         │
 │   ├─ state.c  : bases, conflits, local-only, journal (state.txt)     │
 │   ├─ remote.c : folder | WebDAV | S3 (SigV4)                         │
 │   │    └─ http.c : SceHttp2+SceSsl sur PS5 / client HTTP hote tests  │
 │   └─ sync.c   : 3-way sync, conflits, push/pull, restore, gc         │
 │  web.c      : dashboard embarqué + API JSON (port 8096)              │
 │  dashboard.cpp (app native) : dashboard TV VideoOut 1920x1080        │
 │    └─ lit app_get_snapshot() (cache JSON/état protégé) en boucle      │
 └──────────────────────────────────────────────────────────────────────┘
        │ /data/ps5sync/repo (local)           │ réseau / dossier
        ▼                                      ▼
   versioning local                    NAS / WebDAV / S3 perso
```

## Cycle de synchronisation

1. `pull_manifests()` liste `snapshots/` et `pruned/` sur chaque remote, télécharge les manifestes
   inconnus dans le dépôt local après validation (SHA-256 du corps, titre, chemins).
2. `source_discover()` trouve les racines : `/user/home/<uid>/savedata` (ou `saves_root` direct).
3. `source_scan()` liste les dossiers `CUSAxxxxx`/`PPSAxxxxx` et lit `param.sfo`.
4. Pour chaque `(source, titre)`, `sync_one()` construit l'arbre local (`tree_hash`,
   `content_mtime_ns`), charge la base et la tête distante (profondeur de chaîne de parents puis
   date), puis applique la machine d'état 3-way :
   - push si seul le local a changé ;
   - pull + `source_apply_manifest()` (staging + rename atomique) si seul le distant a changé ;
   - convergence si les arbres sont identiques ;
   - conflit sinon (`keep-both`, `local`, `remote`, `newest`, `manual`).
5. Les nouveaux snapshots sont poussés immédiatement : objets manquants (HEAD puis PUT), puis
   manifeste. En cas d'échec réseau, la base n'est pas avancée et le snapshot est re-tenté au
   cycle suivant (dédoublonné par `parent + tree_hash`).
6. Les titres présents uniquement à distance et jamais connus de cet appareil sont installés sur
   la première source (sauf `read_only` ou suppression locale volontaire = base existante).
7. `push_missing()` rattrape les snapshots locaux absents d'un remote, sauf `local-only` et
   `pruned` (tombstones).
8. `state_save()` atomique + `state_add_log()` + cache JSON du dashboard.

## Conflits et versions perdantes

- Un snapshot `local-only` (état `local_only` dans `state.txt`) n'est jamais poussé
  automatiquement. Il reste listé, restaurable et exportable.
- `resolve --keep local` réutilise le snapshot local en conflit, le démarque `local-only`, le
  pousse comme nouvelle tête (parent = tête distante), met la base à jour et clôt le conflit.
- `resolve --keep remote` applique la tête distante dans la sauvegarde PS5, conserve la version
  locale en `local-only`, met la base à jour et clôt le conflit.

## Restauration

- `mode=source` sans filtre : `source_apply_manifest()` écrit dans un dossier staging
  `.ps5sync-<titre>-tmp-…`, vérifie chaque objet SHA-256, puis renomme l'ancien dossier en
  `.ps5sync-<titre>-old-…`, le staging vers `<TITRE>`, et supprime l'ancien (rollback en cas
  d'échec).
- `mode=source` avec `files=` (motifs globs séparés par virgule/point-virgule/retour ligne) :
  fusion ciblée des fichiers dans le dossier existant (écriture atomique par fichier).
- `mode=export` : écrit dans `/data/ps5sync/exports/<TITRE>-<version>/` (ou dossier fourni).
- Si des objets manquent localement, ils sont retéléchargés depuis les remotes et vérifiés avant
  écriture.

## Rétention distante et tombstones

`gc --remote --apply` (dashboard ou API) garde les `keep` versions les plus récentes par titre sur
chaque remote, écrit `pruned/<id>.manifest`, supprime les manifestes purgés et les objets non
référencés. Les autres appareils lisent `pruned/` au `pull_manifests()` et ne re-poussent jamais
ces IDs. Le GC local garde les `keep` dernières versions + toutes les bases de synchro.

## Sécurité et fiabilité

- Manifestes : `snapshot_id = SHA-256(corps)`, vérifié au chargement distant ; chemins relatifs
  validés (pas de `..`, pas de chemin absolu, pas de `\\`), taille/empreintes vérifiées.
- Objets : nom = SHA-256 du contenu, vérifié à l'écriture et à chaque lecture/restauration.
- Écritures atomiques (`*.tmp` + `rename`), permissions sensibles `0600` pour `config.ini` et
  `state.txt`.
- Accès concurrent : mutex applicatif autour du dépôt/état, mutex de requête pour déclencher une
  synchro sans bloquer le serveur web ; cache JSON du dashboard servi sans verrou.
- Réseau : timeouts sockets (hôte) / `SceHttp2` (PS5), code HTTP vérifié, aucun remote joignable =
  synchro reportée sans modifier les bases.
