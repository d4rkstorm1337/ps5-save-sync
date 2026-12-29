# How PS5 Save Sync works

```
                PS5 (payload ELF, /data/ps5sync)
 ┌──────────────────────────────────────────────────────────────────────┐
 │  main.c     : credential elevation, stop flag/PID, web poll, signals │
 │  sync thread: auto loop (interval / UI request), app lock            │
 │   ├─ source.c : /user/home/<uid>/savedata{,_prospero}/ + param.sfo   │
 │   ├─ repo.c   : SHA-256 tree, CAS objects/xx/sha, manifests          │
 │   ├─ state.c  : bases, conflicts, local-only, log (state.txt)        │
 │   ├─ remote.c : folder | WebDAV | S3 (SigV4) | FTP | SFTP            │
 │   │    ├─ http.c : SceHttp2+SceSsl on PS5 / host HTTP client tests   │
 │   │    └─ ftp.c / sftp.c : passive+active FTP / libssh2+mbedTLS SFTP │
 │   └─ sync.c   : 3-way sync, conflicts, push/pull, restore, gc        │
 │  web.c      : embedded dashboard + JSON API (port 8096)              │
 │  native UI  : OpenGL 1080p screen (ps5-homebrew-ui, same as explorer)│
 │    └─ reads app_get_snapshot() (protected state cache) in a loop     │
 └──────────────────────────────────────────────────────────────────────┘
        │ /data/ps5sync/repo (local)           │ network / folder
        ▼                                      ▼
   local versioning                    NAS / WebDAV / S3 / FTP / SFTP
```

## Sync cycle

1. `pull_manifests()` lists `snapshots/` and `pruned/` on each remote, downloads unknown manifests
   into the local repository after validation (body SHA-256, title, paths).
2. `source_discover()` finds the roots: `/user/home/<uid>/savedata` and
   `/user/home/<uid>/savedata_prospero` (or `saves_root` directly).
3. `source_scan()` lists the `CUSAxxxxx`/`PPSAxxxxx` folders and reads `param.sfo`.
4. For each `(source, title)`, `sync_one()` builds the local tree (`tree_hash`,
   `content_mtime_ns`), loads the base and the remote head (parent-chain depth then date), then
   applies the 3-way state machine:
   - push if only the local side changed;
   - pull + `source_apply_manifest()` (staging + atomic rename) if only the remote side changed;
   - convergence if the trees are identical;
   - conflict otherwise (`keep-both`, `local`, `remote`, `newest`, `manual`).
5. New snapshots are pushed immediately: missing objects (HEAD then PUT), then the manifest. On
   network failure the base is not advanced and the snapshot is retried on the next cycle
   (deduplicated by `parent + tree_hash`).
6. Titles that only exist remotely and have never been seen by this device are installed on the
   first source (except `read_only` or a deliberate local deletion = existing base).
7. `push_missing()` catches up local snapshots missing from a remote, except `local-only` and
   `pruned` (tombstones).
8. Atomic `state_save()` + `state_add_log()` + dashboard JSON cache.

## Conflicts and losing versions

- A `local-only` snapshot (`local_only` state in `state.txt`) is never pushed automatically. It
  remains listed, restorable and exportable.
- `resolve --keep local` reuses the conflicting local snapshot, unmarks `local-only`, pushes it as
  the new head (parent = remote head), updates the base and closes the conflict.
- `resolve --keep remote` applies the remote head into the PS5 save, keeps the local version as
  `local-only`, updates the base and closes the conflict.

## Restore

- `mode=source` without a filter: `source_apply_manifest()` writes into a staging folder
  `.ps5sync-<title>-tmp-…`, verifies each object's SHA-256, then renames the old folder to
  `.ps5sync-<title>-old-…`, moves the staging folder to `<TITLE>`, and deletes the old one
  (rollback on failure).
- `mode=source` with `files=` (glob patterns separated by comma/semicolon/newline): targeted merge
  of files into the existing folder (atomic write per file).
- `mode=export`: writes to `/data/ps5sync/exports/<TITLE>-<version>/` (or a supplied folder).
- If objects are missing locally, they are downloaded again from the remotes and verified before
  writing.

## Remote retention and tombstones

`gc --remote --apply` (dashboard or API) keeps the `keep` most recent versions per title on each
remote, writes `pruned/<id>.manifest`, deletes purged manifests and unreferenced objects. Other
devices read `pruned/` in `pull_manifests()` and never push those IDs again. Local GC keeps the
`keep` latest versions + all sync bases.

## Security and reliability

- Manifests: `snapshot_id = SHA-256(body)`, verified when loading from a remote; relative paths
  validated (no `..`, no absolute path, no `\`), sizes/hashes verified.
- Objects: name = SHA-256 of contents, verified on write and on every read/restore.
- Atomic writes (`*.tmp` + `rename`), sensitive permissions `0600` for `config.ini` and
  `state.txt`.
- Concurrency: app mutex around repository/state, request mutex to trigger a sync without blocking
  the web server; dashboard JSON cache served without lock.
- Network: socket timeouts (host) / `SceHttp2` (PS5), HTTP status checked, no reachable remote =
  sync deferred without modifying bases.
