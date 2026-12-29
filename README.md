# PS5 Save Sync — PS5 app (homebrew payload + web dashboard)

A **native/payload PS5 application** written in C with the `ps5-payload-sdk`, in the same spirit as
`PS5-Input-Bridge`: an ELF loaded on the console (FW 13.60 or 4.xx build), persistent state in
`/data/ps5sync`, an embedded web dashboard (`http://<IP_PS5>:8096/`) and PS5 notifications.
It runs in the background on the console and syncs **directly**
`/user/home/<uid>/savedata/CUSAxxxxx` (PS4) and `/user/home/<uid>/savedata_prospero/PPSAxxxxx` (PS5)
to a NAS, a personal WebDAV server, S3, FTP or SFTP — with versioning, conflict detection,
selective restore and settings from the browser (PC, phone or PS5 browser).

No PC required, no Sony account, no subscription: your **local and open PS Plus Cloud**.

---

## Screenshots

Native PS5 interface (1080p OpenGL, `ps5-homebrew-ui` kit — host-rendered preview with sample data):

| Saves list & preview | Context menu |
|---|---|
| ![Saves list](docs/screenshots/saves-list.jpg) | ![Context menu](docs/screenshots/menu.jpg) |
| **Version history & restore** | **Remotes manager (folder, WebDAV, S3, FTP, SFTP)** |
| ![Versions](docs/screenshots/versions.jpg) | ![Remotes](docs/screenshots/remotes.jpg) |
| **FTP form (port + active/passive mode)** | **Conflict resolution** |
| ![FTP remote form](docs/screenshots/ftp-remote.jpg) | ![Conflict resolution](docs/screenshots/conflict-resolve.jpg) |

---

## What the app does on the PS5

- **PS4/PS5 save discovery**: scans `/user/home/<uid>/savedata/` for PS4 games and
  `/user/home/<uid>/savedata_prospero/` for PS5 games (or a configurable `saves_root`), detects
  `CUSAxxxxx` / `PPSAxxxxx`, reads `sce_sys/param.sfo` in C (TITLE, TITLE_ID, APP_VER, CONTENT_ID,
  CATEGORY, ATTRIBUTE).
- **Automatic background sync**: at startup and every `interval` seconds (300 s by default), in a
  dedicated thread. `config.ini` is reloaded on every cycle.
- **Remote destinations**
  - `folder`: local folder / mounted NAS or USB drive.
  - `webdav`: Nextcloud, ownCloud, Caddy/Apache WebDAV (Basic auth). On the ELF payload:
    HTTP/HTTPS via `libSceHttp2`/`SceSsl`. In the native 4.xx app: HTTP via POSIX sockets +
    `sceNetResolver` DNS resolution (public HTTPS is not available in native 4.xx — see
    Limitations).
  - `s3`: MinIO, Ceph, Wasabi, Backblaze B2, Scaleway, OVH… (SigV4 HMAC-SHA256 implemented in C,
    path-style or virtual-host; HTTP/HTTPS in the payload, HTTP in the native 4.xx app).
  - `ftp`: FTP server, passive (default) or active mode, port 21 or custom, MLSD with LIST
    fallback.
  - `sftp`: SFTP/SSH server (port 22 or custom, password authentication) via statically embedded
    libssh2 + mbedTLS (cross-compiled for PS5 by `native-app/tools/build-ssh-deps.sh`).
  - Multiple simultaneous remotes (mirroring + catching up missing snapshots).
- **Content-addressed versioning**: local repository `/data/ps5sync/repo` with deduplicated SHA-256
  objects, per-title version manifests (parent, µs date, origin, label, SFO metadata), `local-only`
  snapshots for losing/manually conflicting versions.
- **3-way conflict detection** (local source / sync base / remote head) with policies `keep-both`
  (default), `newest`, `local`, `remote`, `manual`.
  - `manual`: nothing is overwritten, the conflict appears in the dashboard with “Keep local” /
    “Apply remote” buttons.
  - Losing versions are never lost (history or restorable `local-only`).
  - **Local deletions are not propagated** and a title deliberately deleted on this device is not
    reinstalled (detected through the sync base).
  - `read_only` source: remote updates are cached/queued, never applied.
- **Selective restore**
  - By version (ID/prefix or latest), into the PS5 save (`mode=source`): full atomic replacement or
    merge of selected files (checkboxes in the dashboard).
  - Export to `/data/ps5sync/exports/<TITLE>-<version>/` and per-file browser download
    (`/api/download`).
  - A rollback restored on the console is published again as a **new version** on the next sync
    (no silent overwrite by the remote head).
- **Retention / cleanup**: local and remote `gc` with `pruned/<id>.manifest` **tombstones** so
  other devices do not push purged versions again.
- **Native PS5 interface (native 4.xx app)**: 1080p OpenGL screen built with the same visual kit as
  `ps5-file-explorer` (`ps5-homebrew-ui`, dark blue-steel theme, Inter fonts, `PLACES` rail,
  `NAME / TYPE / SIZE / DATE` list, right-hand preview, controller hints and scrolling ticker). It
  directly drives the engine: CUSA/PPSA save list, conflicts, remotes, per-title versions,
  restore/export, conflict resolution, immediate sync, cleanup and about — in addition to the web
  dashboard. Remotes (folder, WebDAV, S3, FTP, SFTP) are configured directly from the PS5 screen:
  `Options` → `Configure remotes` (add, edit, delete with the on-screen keyboard), without going
  through the web interface.
- **Embedded web dashboard** (no external dependencies, HTML/CSS/JS inside the ELF):
  - remote status, last push/pull/conflict/error summary;
  - CUSA/PPSA save cards, state (`synced`, `pending`, `conflict`, `error`);
  - conflicts + one-click resolution;
  - per-game versions, file list, selective restore, export, download;
  - built-in `config.ini` editor (validation before writing);
  - old-version cleanup (simulation/apply, local + remotes);
  - log of the last 500 operations.
- **Invisible / robust**: PS5 notifications (`sceKernelSendNotificationRequest`) at startup and on
  conflict/error, file log + klog, `stop` file, PID file (stops the previous instance like
  input-bridge), lock, atomic writes, SHA-256 verification on every object copy, validated remote
  manifests (path traversal protection, recomputed IDs), network timeouts.

---

## Build

Prerequisites: `ps5-payload-sdk` (like input-bridge), `clang`/`make`/`python3` on the host.

```bash
cd /path/to/ps5-save-sync
export PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk

# Host tests (SFO parser, crypto, repo/GC, sync/conflicts, mocked WebDAV/S3/FTP, web API)
make host-test

# PS5 ELF for FW 13.60 (standard) and 4.xx variant
make ps5 ps5-4xx

# Native 4.xx app + FW 4.00 FPKG (PPSA99011)
./build-fpkg.sh
```

> If `prospero-lld` complains that `/usr/lib/llvm21/bin/ld.lld` is missing, pass
> `LLVM_CONFIG=/usr/bin/llvm-config` (same workaround as in input-bridge). The build produces:

```
dist/PS5-Save-Sync-1.0.0.elf          # standard payload (FW 13.60)
dist/PS5-Save-Sync-standard.elf
dist/PS5-Save-Sync-1.0.0-b1.elf
dist/PS5-Save-Sync-4xx-1.0.0.elf      # FW 4.xx payload variant (-DPS5_FW4XX)
dist/PS5-Save-Sync-4xx.elf
dist/PS5-Save-Sync-4xx.pkg            # FW 4.00 FPKG (native app PPSA99011)
dist/PS5-Save-Sync-4xx-appfolder.zip  # PPSA99011 title folder for folder-based install
dist/SHA256SUMS-4xx.txt
```

The FPKG build uses the native PS5 boilerplate and the `ps5-homebrew-ui` kit taken from
`ps5-file-explorer` (GPL-3.0-or-later, MIT Lapy helper): `./build-native.sh` copies the sync core
into `native-app/src/savesync`, compiles the native app (`NATIVE_APP PS5SYNC_UI PS5_FW4XX`, plus
`PS5SYNC_LIBSSH2` for SFTP) with `eboot.bin`, `sce_module/libc.prx`, `lapy.elf`, fonts/assets and
the OpenGL screen `src/concepts/savesync.cpp`, then `ps5-pkgkit` builds and verifies the 4.00
`.pkg`. The first build downloads the pinned dependencies from `native-app/deps.json` (local cache
`native-app/.deps`, ignored by Git) and cross-compiles mbedTLS/libssh2 through
`native-app/tools/build-ssh-deps.sh`; the FPKG is then verified by `ps5pkgkit.py verify`. A host
preview of the screens is available with
`cd native-app && USE_CCACHE=0 HUI_FONT_DIR=<fonts folder> bash tools/host-snapshots.sh build/snapshots savesync`.

> **4.xx launch fix (CE-100022-5)**: the FPKG is built with the **default Kraken layout**,
> **without `--stored`**. The old flat layout (`--stored`) produces error `CE-100022-5`
> (`SCE_KERNEL_ERROR_EINVA`) at launch on 4.xx — same cause and same fix as for
> `ps5-input-bridge`: removing the `--stored` option in `build-fpkg.sh`.
>
> **Native 4.xx crash fix (CE-108255-1)**: in the native app, the application no longer uses
> `libSceHttp2`/`libSceSsl` at startup nor `fnmatch`/`getaddrinfo` from `libScePosixForWebKit`
> (modules not loaded in a native app → crash at address 0). Native logs serialise `localtime`,
> file matching is done in internal C, HTTP goes through POSIX sockets + `sceNetResolver`, and the
> `eboot.bin` NEEDED libs are now the same as the input-bridge native app (`libSceLibcInternal`,
> `libkernel`, `libSceNet`, `libSceSystemService`, `libSceVideoOut`). Large local buffers (SHA-256/
> 64 KB copies) and large stack structures (`app_config_t`, `syncc_t` ~28-30 KB) were moved to the
> heap / reduced to 8 KB, and the sync/UI threads get an explicit 512 KB stack (stack overflow in
> the sync thread on the first save scan). `sb_printf` no longer uses `vsnprintf(NULL, 0, …)` (not
> supported by some PS5 libc implementations → crash when generating the config on first launch),
> `app_init` no longer exits `main`, and `main` never returns in native mode
> (`sceSystemServiceLoadExec("exit")` on shutdown). A startup log `/download0/ps5sync/boot.log`
> tracks each stage (`01 native...` → `07 main loop active`) for troubleshooting on the console.

Optional: `make ps5` in the provided Dockerfile (`docker build -t ps5save-sync .`).

### Installing the 4.xx FPKG

```bash
# Copy dist/PS5-Save-Sync-4xx.pkg to the PS5 (FTP/USB) then install it with
# your usual FPKG package manager (4.xx loader).
# Or install the title folder extracted from dist/PS5-Save-Sync-4xx-appfolder.zip.
```

The native app appears as **PS5 Save Sync** (title `PPSA99011`, FW requirement 4.00).
It uses `/download0/ps5sync` as its state folder (sandbox), requests filesystem elevation through
the embedded Lapy helper `lapy.elf` (like input-bridge), displays its **native PS5 interface**
(OpenGL 1920x1080, same style as ps5-file-explorer) while the web server runs on
`http://<IP_PS5>:8096/`. Without elevation, the app stays in the `/download0` sandbox (config/UI
still work, but access to `/user/home` saves is limited).

---

## Deploying on the PS5

```bash
# Send the payload through the loader (port 9021), like input-bridge:
/path/to/ps5-payload-sdk/bin/prospero-deploy -h <IP_PS5> -p 9021 \
  dist/PS5-Save-Sync-1.0.0.elf
# or:
make send PS5_HOST=192.168.1.22 PS5_PORT=9021
```

For autoload at boot, use your usual mechanism (payload/loader, autoload plugin such as
etaHEN/kstuff depending on your firmware, like for input-bridge). On FW 13.60 the payload elevates
its credentials (`kernel_set_ucred_authid`/`caps`) to access saves; on 4.xx use the `-4xx` ELF
with your usual loader.

At startup, a PS5 notification reads `PS5 Save Sync v1.0.0 active — Web UI: port 8096`, and the
dashboard is available at:

```
http://<IP_PS5>:8096/
```

State lives in `/data/ps5sync`:

```
/data/ps5sync/config.ini      # configuration (created on first launch, 0600)
/data/ps5sync/repo/           # CAS objects + snapshots (local versioning)
/data/ps5sync/state.txt       # sync bases, conflicts, local-only, log, last_sync
/data/ps5sync/exports/        # restored version exports
/data/ps5sync/ps5sync.log     # text log
/data/ps5sync/stop            # create this file to stop the payload cleanly
/data/ps5sync/ps5sync.pid
```

In the native 4.xx app, small state files (config, state, log) stay under `/download0/ps5sync`;
the CAS repository and exports are stored under `/data/ps5sync/repo` and `/data/ps5sync/exports`
when elevated access to `/data` is available (to avoid the 256 MiB `/download0` quota).

---

## Configuration (`config.ini`)

Editable directly in `/data/ps5sync/config.ini` (or through the dashboard **Configuration** tab,
which validates before writing and reloads the engine on the fly). Full example:
[`docs/example-config.ini`](docs/example-config.ini).

```ini
[general]
port=8096               # dashboard port (payload restart required if changed)
interval=300            # seconds between automatic syncs (min 5)
policy=keep-both        # keep-both | newest | local | remote | manual
retention=30            # versions kept per title during cleanup (0 = unlimited)
notify=1               # PS5 notifications on conflict/error
read_only=0            # 1 = never write to PS5 saves (pull queued/cached)
saves_root=/user/home   # saves root (discovers <uid>/savedata and <uid>/savedata_prospero)
device_id=ps5

[remote:nas]
type=folder
path=/data/ps5sync/remotes/nas     # or any mount/folder accessible on the PS5

[remote:nextcloud]
type=webdav
url=https://cloud.example/remote.php/dav/files/user   # base URL WITHOUT the prefix
username=user
password=secret
prefix=ps5sync          # folder created automatically (MKCOL)
verify_tls=1

[remote:minio]
type=s3
endpoint=http://192.168.1.10:9000
bucket=ps5sync
region=us-east-1
access_key=ps5sync
secret_key=secret
prefix=ps5sync
path_style=1
verify_tls=1

[remote:ftpnas]
type=ftp
url=192.168.1.20
port=2121
ftp_mode=passive       # passive (default) or active
username=user
password=secret
prefix=ps5sync

[remote:sshserver]
type=sftp
url=192.168.1.21
port=22
username=user
password=secret
prefix=ps5sync
```

- **WebDAV**: `url` is the WebDAV root (Nextcloud: `https://server/remote.php/dav/files/<user>`),
  `prefix` is the application subfolder (default `ps5sync`), created via `MKCOL`.
- **S3**: `path_style=1` for MinIO/Ceph/Wasabi/etc.; `path_style=0` for virtual-host.
  SigV4 signature (`host;x-amz-content-sha256;x-amz-date`), paginated `ListObjectsV2`.
- **FTP / SFTP**: `url` is the host/IP (`host:port` is also accepted), `port` the server port
  (default 21 for FTP, 22 for SFTP), `prefix` the remote directory (or URL path if present).
  FTP supports `ftp_mode=passive` or `ftp_mode=active` (PORT/EPRT).
- **HTTPS on PS5**: handled by `libSceHttp2` + `libSceSsl` (PS5 system certificates).
  `verify_tls` is kept in the config; host tests use HTTP.
- **`saves_root`**: `/user/home` on PS5 (automatically discovers users with `<uid>/savedata` for
  PS4 saves or `<uid>/savedata_prospero` for PS5 saves). It can also point directly to a `savedata`
  folder (handy for tests or a work folder).

---

## Using the dashboard

1. **Sync now**: queues an immediate sync (background thread), the UI refreshes.
2. **Saves**: each CUSA/PPSA game with size, files, source (`ps4-<uid>` / `ps5-<uid>`) and state.
3. **Versions & restore**: lists the history (newest first), lets you:
   - view a version's files with checkboxes;
   - **Restore selection to PS5** (merge the chosen files into the current save folder) or
     **Restore to PS5** (full atomic replacement);
   - **Export** all or part of it to `/data/ps5sync/exports/...` (or `/data/ps5sync/exports/` when
     elevated);
   - **download** `param.sfo` or any file through `/api/download`.
4. **Conflicts** (`manual` policy): “Keep local version” publishes it as a new version; “Apply
   remote version” restores the remote one and keeps the local one as `local-only`.
5. **Configuration**: edits the raw INI file (server-side validation).
6. **Clean up**: chooses `keep`, remote option, simulation or apply.
7. **Log**: latest lines (state + `ps5sync.log` file).

> ⚠ **Before restoring into a PS5 save, close the game.** The application replaces the save folder
> atomically (staging + rename) or merges targeted files; a save in use by the game could become
> corrupted. When in doubt, set `read_only=1`.

### HTTP API (used by the dashboard)

| Method | Route | Purpose |
|---|---|---|
| GET | `/` | Embedded dashboard |
| GET | `/api/status` | Full state JSON (saves, remotes, conflicts, summary, counters) |
| GET | `/api/versions?title=PPSA…` | Version history for a title |
| GET | `/api/files?title=…&snapshot=…` | File list for a version |
| GET | `/api/download?title=…&snapshot=…&path=…` | Download a file from a version |
| GET | `/api/log?lines=120` | Log |
| GET | `/api/config` | Raw `config.ini` content |
| POST | `/api/config` | Validate + save `config.ini` (INI text body) |
| POST | `/api/sync` | Request an immediate sync |
| POST | `/api/resolve` | `title=…&keep=local|remote[&source=…]` |
| POST | `/api/restore` | `title=…&snapshot=…&mode=source|export&files=…` |
| POST | `/api/gc` | `keep=…&remote=0|1&apply=0|1` |

---

## How sync works

For each source (`ps4-<uid>` / `ps5-<uid>`) and title:

1. **Scan** the save folder: deterministic tree (`tree_hash` = SHA-256 of paths + sizes + file
   SHA-256s; mtimes do not trigger false changes) and `content_mtime_ns` (max mtime) for the
   `newest` policy.
2. **Base** = last known common snapshot for `(source, title)`.
3. **Pull manifests** from all remotes (`snapshots/<TITLE>/<id>.manifest`, a `snapshot_id=` line +
   `PS5SYNC1` body with metadata, folders and files). Manifests are verified (body SHA-256,
   `TITLE_ID`, safe paths) before entering the local repository.
4. **Decision**:

| Local vs base | Remote vs base | Action |
|---|---|---|
| unchanged | unchanged | nothing (`up_to_date`) |
| changed | unchanged | `auto` snapshot (parent=base) + push |
| unchanged | changed | pull + atomic apply into the PS5 save |
| changed | changed, same content | convergence, base updated |
| changed | changed, different | conflict according to `policy` |
| absent (new title) | present | installed on the first local source |

5. **Conflicts**:
   - `keep-both` / `local`: local `conflict-keep-both` snapshot (parent=remote head) pushed; the
     remote version stays in history.
   - `remote` / `newest` (remote newer): losing local snapshot marked `local-only` (never pushed),
     then the remote version is applied. The loser remains restorable.
   - `manual`: local `conflict-local` `local-only` snapshot + active conflict in `state.txt`,
     `conflict` state in the UI.
6. **Catch-up**: local non-`local-only` snapshots missing from a remote (failed push, new remote,
   snapshot received from another remote) are pushed, unless they are in that remote's
   `pruned/<id>.manifest` tombstone.
7. **Remote heads**: chosen by parent-chain depth, then date, then ID (robust to clock skew between
   PS5/PC).

Manifest format and repository layout:

```
repo/
  objects/ab/cdef…sha256            # immutable objects (file contents)
  snapshots/<TITLE>/<id>.manifest   # versions
  remote/
    objects/… snapshots/… pruned/<id>.manifest   # remote cleanup tombstones
```

---

## Tests

```bash
make host-test
```

5 C test binaries (267 checks):

- `test_core` (72 checks): SHA-256/HMAC/base64, `param.sfo` parser/encoder, INI config,
  tree/CAS, manifests (roundtrip + path traversal rejection), state, local GC.
- `test_sync` (112 checks): two simulated “devices” on a folder remote: push/pull/idempotence,
  versioning + rollback, `keep-both`, `newest`/`remote` with `local-only` loser, `manual` +
  `resolve local/remote`, deletions not propagated, read-only source, local-only mode, GC +
  tombstones without resurrection, PS5 `savedata_prospero` discovery, local saves shown when a
  remote is unreachable.
- `test_remote` (31 checks): C mocked HTTP server — full WebDAV cycle (PROPFIND/MKCOL/PUT/GET/HEAD/
  DELETE, Basic auth, refused auth) and S3 (SigV4 verified on the mock side, payload hash,
  paginated ListObjectsV2, PUT/GET/HEAD/DELETE).
- `test_ftp` (18 checks): mocked FTP server — full cycle (login, MKD, MLSD/LIST, STOR, RETR, SIZE,
  DELE) in both passive and active modes.
- `test_app` (34 checks): real web server + app: HTML page, `/api/status`, versions, files,
  download, config GET/POST (validation + reload), selective export, source restore, GC simulation,
  log, sync request.

The host binary `build/ps5sync-host` can also run on a PC with
`PS5SYNC_STATE_DIR=/tmp/test ./build/ps5sync-host` (same code as the payload, without the PS5
layer).

---

## Limitations / honest notes

- Requires a **jailbroken PS5** and a payload loader (like input-bridge). Write access to
  `/user/home/<uid>/savedata` depends on credential elevation (tested with the input-bridge model
  on FW 13.60; validate on your console).
- The tool **does not decrypt** PS5 saves and bypasses no Sony protection: it syncs files as-is
  (opaque) and reads `param.sfo` in clear. It works with save folders accessible on a jailbroken
  PS5 (live savedata); no support for Sony encrypted containers intended for official USB export.
- **Close the game** before restoring on the console (or use `read_only=1`).
- Remote objects (PUT/GET) are loaded in memory (like HTTP buffers): large saves use that much RAM
  during transfer.
- **HTTPS / public cloud**: the ELF payload (FW 13.60) uses `libSceHttp2`/`libSceSsl` (HTTP and
  HTTPS). The native 4.xx app uses plain HTTP sockets + `sceNetResolver` (no embedded TLS):
  `folder` and WebDAV/S3 remotes over `http://` (MinIO/local NAS/Nextcloud) are supported; HTTPS
  in native 4.xx would require embedding libcurl/OpenSSL via PacBrew (not included, and Lapy
  elevation breaks `sceSsl` public certificates per the boilerplate docs anyway). Host tests
  validate WebDAV/S3 over HTTP.
- SFTP (libssh2 + mbedTLS embedded in the native app) accepts the server host key without a
  `known_hosts`-style verification; authentication uses a password. The ELF payload keeps FTP but
  not SFTP (stub); the native 4.xx app supports both FTP and SFTP.
- ELF compiled (standard + 4xx) and tested in full host simulation; FPKG/native compiled and
  structurally validated. Real execution on a 4.xx console is being validated by the user (see
  `/download0/ps5sync/boot.log` and `/download0/ps5sync/ps5sync.log` if anything goes wrong).
- The FPKG/native app is provided (`dist/PS5-Save-Sync-4xx.pkg` and the zipped folder) in addition
  to the ELF payload; the web dashboard remains reachable from the PS5 browser or any device on the
  network.

## License

MIT for the Save Sync application — see [LICENSE](LICENSE). The native packaging tools, runtime
shim and the `ps5-homebrew-ui` UI kit taken from `ps5-file-explorer` are under GPL-3.0-or-later
(`native-app/LICENSE`, `native-app/THIRD_PARTY_NOTICES.md`); the embedded Lapy helper is under MIT
(`licenses/Lapy-MIT.txt` in the app folder/FPKG). Architecture and deployment conventions inspired
by `ps5-input-bridge` and `ps5-file-explorer` (same SDK, same payload/native logic, same visual
kit).
