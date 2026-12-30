# Dark-Sync

**Dark-Sync** is a PS5 homebrew save synchronizer for PS4 and PS5 save data. It runs as a
background payload ELF or as a native PS5 app (FW 4.xx FPKG) and syncs
`/user/home/<uid>/savedata/CUSAxxxxx` and `/user/home/<uid>/savedata_prospero/PPSAxxxxx`
directly to a folder/NAS, WebDAV, S3, FTP or SFTP server — with content-addressed versioning,
three-way conflict detection, selective restore, an embedded web dashboard and a native
OpenGL interface.

No PC is required, and no account or subscription is involved: Dark-Sync is your local,
open save cloud.

---

## Highlights

- **PS4 / PS5 save discovery** — finds `CUSAxxxxx` (PS4) and `PPSAxxxxx` (PS5) folders, reads
  `sce_sys/param.sfo`, and resolves real game names from console app metadata with an embedded
  fallback database of ~72,000 title IDs.
- **Automatic background sync** — runs at startup and every `interval` seconds (300 s by
  default); configuration is reloaded on each sync cycle.
- **Five remote backends** — `folder`, `webdav`, `s3`, `ftp` (passive or active, custom port),
  and `sftp` (password auth, custom port, embedded libssh2 + mbedTLS in the native app). Up to
  8 remotes can be configured at once.
- **Content-addressed versioning** — deduplicated SHA-256 objects and per-title version
  manifests stored in a local repository; no silent overwrite and no data loss on conflicts.
- **Three-way sync and conflict policies** — `keep-both`, `newest`, `local`, `remote`, `manual`.
- **Selective restore and export** — restore a full version atomically, merge only selected
  files, export a version to the local `exports/` folder, or download individual files from
  the dashboard.
- **Retention with tombstones** — clean old versions locally and remotely without other devices
  re-uploading deleted snapshots.
- **Native PS5 interface** — 1080p OpenGL screen built with the `ps5-homebrew-ui` kit (same
  visual language as `ps5-file-explorer`): save list, preview, conflicts, remotes manager with
  on-screen keyboard, version history, restore/export, sync, cleanup and about.
- **About cracktro** — a full-screen demoscene cracktro in the About screen with starfield,
  sine scroller, neon logo and 8 automatic tableaux cycling every 10 seconds. See
  [docs/CRACKTRO.md](docs/CRACKTRO.md).
- **Embedded web dashboard** — HTML/CSS/JS served by the device itself on port 8096, with save
  cards, version history, conflict resolution, remote status, config editor, cleanup and log.
- **Safe by design** — SHA-256 verification on every object, manifest validation and path
  traversal protection, atomic writes, rollback on failed restores, and no propagation of
  accidental local deletions.

---

## Screenshots

Native PS5 interface (host-rendered preview with sample data, 1920 x 1080):

| Saves list and preview | Context menu |
|---|---|
| ![Saves list](docs/screenshots/saves-list.jpg) | ![Context menu](docs/screenshots/menu.jpg) |
| **Version history and restore** | **Remotes manager** |
| ![Version history](docs/screenshots/versions.jpg) | ![Remotes manager](docs/screenshots/remotes.jpg) |
| **FTP remote form (port and active/passive mode)** | **Conflict resolution** |
| ![FTP remote form](docs/screenshots/ftp-remote.jpg) | ![Conflict resolution](docs/screenshots/conflict-resolve.jpg) |

### About cracktro

The About screen is a demoscene cracktro built into the native app. The scroller text is shared
with the main screen ticker:

![Cracktro — copper bars and starfield](docs/screenshots/cracktro-copper.jpg)
![Cracktro — plasma, moire and halftone](docs/screenshots/cracktro-plasma.jpg)
![Cracktro — tunnel and twisted bars](docs/screenshots/cracktro-tunnel.jpg)
![Cracktro — fire, water ripples and metaballs](docs/screenshots/cracktro-fire-water.jpg)

All eight tableaux, controls and effect details are documented in
[docs/CRACKTRO.md](docs/CRACKTRO.md).

---

## Requirements and compatibility

- Jailbroken PS5 with a payload loader (for the ELF builds) or FW 4.xx FPKG support for the
  native app.
- Standard payload ELF: PS5 firmware up to 13.60 (`make ps5`).
- FW 4.xx payload ELF: built with `-DPS5_FW4XX` (`make ps5-4xx`).
- Native app FPKG: PPSA99011, firmware 4.00 minimum (`./build-fpkg.sh`).
- Host build/tests: Linux (or WSL) with `clang`/`cc`, `make`, `python3`, plus
  `ps5-payload-sdk` for the ELF targets.
- Native app build: the native toolchain and dependencies fetched by `native-app/tools/*`
  (OpenGL package, pinned deps in `native-app/deps.json`, and cross-compiled mbedTLS/libssh2).

---

## Installation

### 4.xx native app (FPKG)

The prebuilt package is `dist/Dark-Sync-4xx.pkg` (or build it with `./build-fpkg.sh`).

```bash
# Copy dist/Dark-Sync-4xx.pkg to the PS5 (FTP/USB), then install it with
# your usual 4.xx FPKG package manager.
```

Alternatively, extract `dist/Dark-Sync-4xx-appfolder.zip` and install the title folder through
a folder-based loader. Checksums for the package and the app folder zip are in
`dist/SHA256SUMS-4xx.txt`.

The native app appears on the PS5 home screen as **Dark-Sync** (title `PPSA99011`, FW
requirement 4.00). On launch it requests filesystem elevation through the bundled Lapy helper
`lapy.elf` (the same mechanism used by `ps5-input-bridge`), starts the embedded web server on
`http://<IP_PS5>:8096/`, and opens the native OpenGL screen.

State and logs:

- `/download0/ps5sync/` — small, persistent state: `config.ini`, `state.txt`,
  `ps5sync.log`, `boot.log`, `ps5sync.pid`, and the `stop` flag.
- `/data/ps5sync/repo/` and `/data/ps5sync/exports/` — CAS repository and exports, used when
  elevation provides access to `/data` (avoids the 256 MiB `downloadDataSize` quota of
  `/download0`).

Without elevation, the app stays in the `/download0` sandbox: configuration and the UI still
work, but access to `/user/home` save folders is limited.

### Payload ELF (13.60 standard or 4.xx)

The payload ELF files are local build artifacts: they are ignored by Git and are not uploaded to
GitHub releases. Build them first with `make ps5 ps5-4xx` (see
[Building from source](#building-from-source)).

```bash
# Standard payload, FW 13.60
/path/to/ps5-payload-sdk/bin/prospero-deploy -h <IP_PS5> -p 9021 \
  dist/Dark-Sync-1.0.0.elf

# Or use the Makefile target
make send PS5_HOST=<IP_PS5> PS5_PORT=9021
```

For FW 4.xx, load `dist/Dark-Sync-4xx.elf` with your usual 4.xx loader. For autoload at boot,
use your preferred loader/autoload mechanism (for example etaHEN/kstuff depending on your
firmware). On FW 13.60 the payload elevates its credentials so it can read and write save
folders; on 4.xx use the `-4xx` ELF with a compatible loader.

At startup, a PS5 notification shows `Dark-Sync v1.0.0 active — Web UI: port 8096` and the
dashboard is available at `http://<IP_PS5>:8096/`.

Payload state lives in `/data/ps5sync/`:

```
/data/ps5sync/config.ini      configuration (created on first launch, mode 0600)
/data/ps5sync/repo/           CAS objects, snapshots and version manifests
/data/ps5sync/state.txt       sync bases, conflicts, local-only snapshots, log, last sync
/data/ps5sync/exports/        restored version exports
/data/ps5sync/ps5sync.log     text log
/data/ps5sync/stop            create this file to stop the payload cleanly
/data/ps5sync/ps5sync.pid     running instance PID
```

---

## Building from source

Prerequisites: `ps5-payload-sdk` (for the ELF targets), `clang`/`cc`, `make`, `python3`, and
`ps5-pkgkit` for packaging (the build script fetches it into `.tools/` if missing).

```bash
export PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk

# Host tests: SFO parser, crypto, repo/GC, sync/conflicts, mocked WebDAV/S3/FTP, web API
make host-test

# PS5 ELF payloads: FW 13.60 standard and 4.xx variant
make ps5 ps5-4xx

# Native 4.xx app + FW 4.00 FPKG (PPSA99011)
./build-fpkg.sh
```

If `prospero-lld` complains about a missing `/usr/lib/llvm21/bin/ld.lld`, override the LLVM
config lookup:

```bash
LLVM_CONFIG=/usr/bin/llvm-config make ps5 ps5-4xx
```

Build outputs in `dist/`:

```
dist/Dark-Sync-1.0.0.elf               standard payload (FW 13.60, local only)
dist/Dark-Sync-standard.elf            standard payload copy (local only)
dist/Dark-Sync-1.0.0-b1.elf            standard payload with build number (local only)
dist/Dark-Sync-4xx-1.0.0.elf           FW 4.xx payload variant (-DPS5_FW4XX, local only)
dist/Dark-Sync-4xx-1.0.0-b1.elf        FW 4.xx payload with build number (local only)
dist/Dark-Sync-4xx.elf                 FW 4.xx payload copy (local only)
dist/Dark-Sync-4xx.pkg                 FW 4.00 FPKG (native app PPSA99011)
dist/Dark-Sync-4xx-appfolder.zip       PPSA99011 title folder for folder-based install
dist/SHA256SUMS-4xx.txt                checksums of the FPKG and app folder zip
```

`dist/*.elf` is ignored by Git; the ELF payloads are not committed or attached to the GitHub
release. Only the FPKG, the app folder zip and `SHA256SUMS-4xx.txt` are published.

The native build copies the C sync core from `src/` into `native-app/src/savesync/`, compiles
the app with `NATIVE_APP`, `PS5SYNC_UI`, `PS5_FW4XX` and `PS5SYNC_LIBSSH2` (for SFTP), bundles
the fonts/assets, the Lapy helper and the OpenGL screen in `native-app/src/concepts/savesync.cpp`,
then builds and verifies the FPKG with `ps5-pkgkit`.

### Native app notes

The FPKG is built with the default Kraken layout (**not** `--stored`). The old flat layout
causes `CE-100022-5` (`SCE_KERNEL_ERROR_EINVA`) at launch on 4.xx.

In the native app, HTTP support uses POSIX sockets and `sceNetResolver` instead of
`libSceHttp2`/`libSceSsl` or `getaddrinfo`, so the `eboot.bin` only imports the modules needed by
the native runtime (`libSceLibcInternal`, `libkernel`, `libSceNet`, `libSceSystemService`,
`libSceVideoOut`, plus the UI modules). Large buffers and stack structures were moved to the
heap or reduced, and the sync/UI threads have explicit stacks. A startup log in
`/download0/ps5sync/boot.log` tracks each boot stage (`01 native...` through `07 main loop active`)
for troubleshooting on the console.

### Host preview and screenshots

The UI can be rendered on a PC with Mesa EGL, without a console:

```bash
cd native-app
USE_CCACHE=0 bash tools/host-snapshots.sh build/snapshots savesync
```

This writes PNG snapshots under `native-app/build/snapshots/` (including the eight
`about_00` … `about_07` cracktro tableaux). The docs screenshots in `docs/screenshots/` are
generated from these snapshots.

### Updating the embedded title database

The fallback title database in `src/titles_db.c` / `src/titles_db.h` is generated from the
sharpemu-site PS5/PS4 game databases (~72,000 title IDs):

```bash
python3 tools/update_titles_db.py
# or from local JSON files:
python3 tools/update_titles_db.py --ps5 games.json --ps4 ps4-games.json
```

The generator escapes names and emits a sorted lookup table used only after the local save's
`param.sfo` and the console's app metadata fail to provide a name.

---

## Configuration (`config.ini`)

The configuration lives in `/data/ps5sync/config.ini` for the payload or
`/download0/ps5sync/config.ini` for the native app. It can be edited directly or through the
dashboard's **Configuration** view, which validates the INI before writing it and reloads the
engine on the fly (a change to `port` requires restarting the app/payload).

A complete commented example is available in
[`docs/example-config.ini`](docs/example-config.ini). Comments must be on their own line;
inline comments after values are not supported.

### `[general]`

| Key | Default | Description |
|---|---|---|
| `port` | `8096` | Dashboard HTTP port (1–65535; restart required when changed). |
| `interval` | `300` | Seconds between automatic sync cycles (minimum 5). |
| `policy` | `keep-both` | Conflict policy: `keep-both`, `newest`, `local`, `remote` or `manual`. |
| `retention` | `30` | Default number of versions kept per title during cleanup (`0` = unlimited). |
| `notify` | `1` | Send PS5 notifications on unresolved conflicts or errors. |
| `read_only` | `0` | `1` = never write to PS5 save folders; remote updates are cached/queued. |
| `saves_root` | `/user/home` | Root scanned for `<uid>/savedata` and `<uid>/savedata_prospero`; can also point directly to a save folder. |
| `device_id` | `ps5` | Device identifier shown in the UI and stored with snapshots. |

### Remotes

Remotes are declared as `[remote:<name>]` sections, up to 8 sections total. All remotes accept:

| Key | Description |
|---|---|
| `type` | `folder`, `webdav`, `s3`, `ftp` or `sftp`. |
| `prefix` | Subfolder inside the remote (default `ps5sync`). |

Type-specific keys:

| Type | Keys |
|---|---|
| `folder` | `path` — local folder or mounted NAS/USB path. |
| `webdav` | `url` (WebDAV root **without** the prefix), `username`, `password`, `prefix`, optional `verify_tls` (default `1`). |
| `s3` | `endpoint`, `bucket`, `region` (default `us-east-1`), `access_key`, `secret_key`, `prefix`, `path_style` (default `1`), optional `verify_tls` (default `1`). |
| `ftp` | `url` (host/IP; `host:port` also accepted), `port` (default `21`), `ftp_mode` (`passive` default, or `active`), `username`, `password`, `prefix`. |
| `sftp` | `url` (host/IP; `host:port` also accepted), `port` (default `22`), `username`, `password`, `prefix`. |

Notes:

- **WebDAV**: `url` is the WebDAV root (Nextcloud:
  `https://server/remote.php/dav/files/<user>`); `prefix` is created automatically with
  `MKCOL`.
- **S3**: uses SigV4 (`host;x-amz-content-sha256;x-amz-date`) and paginated `ListObjectsV2`.
  `path_style=1` is suited to MinIO, Ceph, Wasabi, B2, Scaleway, OVH, etc.;
  `path_style=0` uses virtual-host addressing.
- **FTP / SFTP**: the `url` is a host, not a full URL. FTP supports passive and active
  transfers; SFTP uses password authentication (the server host key is accepted without a
  `known_hosts` check).
- **HTTPS**: the payload ELF (FW 13.60) uses `libSceHttp2`/`libSceSsl` (system certificates).
  The native 4.xx app supports plain `http://` for WebDAV/S3 (for example MinIO or a local
  NAS/WebDAV endpoint) and embeds mbedTLS/libssh2 for SFTP. Host tests exercise WebDAV/S3 over
  HTTP.
- **Quick example**:

```ini
[general]
port=8096
interval=300
policy=keep-both
retention=30
notify=1
read_only=0
saves_root=/user/home
device_id=ps5

[remote:nas]
type=folder
path=/data/ps5sync/remotes/nas

[remote:nextcloud]
type=webdav
url=https://cloud.example/remote.php/dav/files/user
username=user
password=secret
prefix=ps5sync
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

[remote:ftpnas]
type=ftp
url=192.168.1.20
port=2121
ftp_mode=passive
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

---

## Native PS5 interface

The native app uses the same visual kit as `ps5-file-explorer`: dark blue-steel theme, Inter
fonts, a left **PLACES** rail, a central list with right-hand preview, controller hints and a
scrolling ticker at the bottom.

- **Places**: `Saves`, `Conflicts`, `Remotes`.
- **Saves list**: title, type (`PS4`/`PS5`), size and date; right preview shows title ID, state,
  source, modification date and local folder details.
- **Actions** (`Options` menu): Sync now, Versions, Restore, Export, Configure remotes,
  Resolve (when a conflict is selected), Clean up, language toggle (French/English), About.
- **Remotes**: list and manage folder, WebDAV, S3, FTP and SFTP destinations entirely from the
  controller with the on-screen keyboard; FTP exposes the port and active/passive mode, SFTP
  exposes the port and credentials. The remote list uses a non-blocking cached snapshot so
  opening the screen does not wait on a running sync.
- **Versions**: per-title history with restore to the PS5 save, export to the local exports
  folder and file details.
- **Conflicts**: choose which side wins or apply the remote version while keeping the local one
  recoverable.
- **Display**: the list is primed by a quick local scan before the full sync cycle, so saves
  appear even if every remote is temporarily unreachable.
- **Ticker / scroller text**: the main screen ticker and the About cracktro share the same
  scroller text, defined in `native-app/src/concepts/cracktro.hpp`.

### About cracktro controls

The `About` entry opens a full-screen cracktro. A new tableau starts automatically every 10
seconds; `D-pad left/right` switches tableaux manually and `Cross`, `Circle` or `Options`
closes it. When reduced-motion is enabled in the UI settings, the animation runs slower.

The eight current tableaux mix the following effects: copper/raster bars and feedback trails;
plasma, moire, glitch, dithering and halftone; tunnel, twisted bars and radial zoom blur;
fire, water ripples and metaballs; wireframe, flat shading, Phong shading and Glenz vectors;
sphere/environment mapping and cube mapping/reflections; bobs, shadebobs, dot sphere/morphing
and particles; bloom, god rays and feedback. See [docs/CRACKTRO.md](docs/CRACKTRO.md) for
screenshots and implementation notes.

---

## Web dashboard

The embedded dashboard is served at `http://<IP_PS5>:8096/` from the device itself. It shows:

- global counters (saves, versions, conflicts, last sync, last balance) and the active policy;
- **Conflicts**: keep the local version or apply the remote version directly;
- **Destinations**: remote type, status and last error;
- **Saves**: cards per `CUSA`/`PPSA` title with state (`synced`, `pending`, `conflict`,
  `error`), size, files and source;
- **Versions**: history, file list with checkboxes, restore selection to PS5, restore full
  version atomically, export a version, or download individual files;
- **Configuration**: raw `config.ini` editor with validation;
- **Cleanup**: choose versions to keep, optionally purge remotes, simulate or apply;
- **Log**: last operations from state and `ps5sync.log`.

> **Security note:** the dashboard has no authentication and listens on all interfaces
> (`0.0.0.0:8096`). Keep it on a trusted LAN and never expose the port to the internet. The
> `config.ini` file contains remote credentials in plain text and is written with mode `0600`;
> protect console access accordingly.

### HTTP API used by the dashboard

| Method | Route | Parameters / body | Purpose |
|---|---|---|---|
| GET | `/` | — | Embedded dashboard HTML |
| GET | `/api/status` | — | Full state JSON (saves, remotes, conflicts, summary, counters) |
| GET | `/api/versions` | `title=PPSA…` | Version history for a title |
| GET | `/api/files` | `title=…&snapshot=…` | File list for a version |
| GET | `/api/download` | `title=…&snapshot=…&path=…` | Download a file from a version |
| GET | `/api/log` | `lines=120` | State and file log |
| GET | `/api/config` | — | Raw `config.ini` text |
| POST | `/api/config` | INI text body | Validate, save and reload `config.ini` |
| POST | `/api/sync` | — | Request an immediate sync |
| POST | `/api/resolve` | `title=…&keep=local\|remote[&source=…]` | Resolve a conflict |
| POST | `/api/restore` | `title=…&snapshot=…&mode=source\|export&files=…` | Restore or export a version |
| POST | `/api/gc` | `keep=…&remote=0\|1&apply=0\|1` | Local/remote cleanup |

POST parameters are URL-encoded (`application/x-www-form-urlencoded` syntax, parsed from the
request body).

---

## How sync works (summary)

For each source (`ps4-<uid>` or `ps5-<uid>`) and title:

1. **Scan** the save tree and compute `tree_hash` (SHA-256 over paths, sizes and file hashes;
   file mtimes do not create false changes) plus `content_mtime_ns` for the `newest` policy.
2. **Base** is the last known common snapshot for that source/title.
3. **Pull manifests** from all remotes (`snapshots/<TITLE>/<id>.manifest`), validate them
   (body hash, title ID, safe paths) and add unknown snapshots to the local repository.
4. **Three-way decision**:

| Local vs base | Remote vs base | Action |
|---|---|---|
| unchanged | unchanged | nothing (`up_to_date`) |
| changed | unchanged | create an `auto` snapshot (parent = base) and push it |
| unchanged | changed | pull and atomically apply into the PS5 save |
| changed | changed, same content | convergence; update the base |
| changed | changed, different | conflict according to `policy` |
| absent (new title) | present | install on the first local source |

5. **Conflict policies**:
   - `keep-both` (default): keep both sides; the local conflict snapshot is pushed as a child
     of the remote head and the remote version stays in history.
   - `local`: local wins and is pushed; remote history is preserved.
   - `remote`: remote wins and is applied; the losing local snapshot is kept as `local-only`.
   - `newest`: compares `content_mtime_ns`; ties fall back to `keep-both`.
   - `manual`: nothing is overwritten; a local `conflict-local` snapshot is kept `local-only`
     and an active conflict appears in the dashboard and native Conflicts screen.
6. **Catch-up**: local non-`local-only` snapshots missing from a remote are pushed on the next
   cycle, unless that remote has a `pruned/<id>.manifest` tombstone for the snapshot.
7. **Remote heads** are chosen by parent-chain depth, then date, then ID, so clock skew between
   devices does not corrupt history.

Local deletions are not propagated, and a title deliberately deleted on a device is not
re-installed from the remote. See [docs/HOW_IT_WORKS.md](docs/HOW_IT_WORKS.md) for the full
architecture, restore/rollback logic and remote details.

---

## Repository layout

```
repo/
  objects/ab/cdef…sha256          immutable file contents (content-addressed)
  snapshots/<TITLE>/<id>.manifest version manifests
  remote/
    objects/… snapshots/… pruned/<id>.manifest   remote cleanup tombstones
```

A manifest contains the snapshot ID, title ID, parent snapshot, creation date, origin, label
and merge base, SFO metadata (title, app version, content ID, category, attributes), folders
and the file list with sizes and SHA-256 hashes.

---

## Tests

```bash
make host-test
```

Five C test binaries, 277 checks total:

- `test_core` (82 checks): SHA-256/HMAC/base64, `param.sfo` parser/encoder, INI config,
  tree/CAS, manifests (round-trip and path traversal rejection), state, local GC, embedded
  title lookup.
- `test_sync` (112 checks): simulated devices on a folder remote — push/pull/idempotence,
  versioning and rollback, `keep-both`, `newest`/`remote` with `local-only` loser, `manual` and
  `resolve local/remote`, deletions not propagated, `read_only`, local-only mode, GC and
  tombstones without resurrection, PS5 `savedata_prospero` discovery, and local saves shown
  when a remote is unreachable.
- `test_remote` (31 checks): mocked HTTP server — full WebDAV cycle
  (PROPFIND/MKCOL/PUT/GET/HEAD/DELETE, Basic auth, refused auth) and S3 (SigV4 verified by the
  mock, payload hash, paginated ListObjectsV2, PUT/GET/HEAD/DELETE).
- `test_ftp` (18 checks): mocked FTP server — login, MKD, MLSD/LIST, STOR, RETR, SIZE, DELE in
  both passive and active modes.
- `test_app` (34 checks): real web server and app — HTML page, `/api/status`, versions, files,
  download, config GET/POST validation and reload, selective export, source restore, GC
  simulation, log and sync request.

---

## Limitations, security and troubleshooting

- Requires a jailbroken PS5 and a compatible payload loader. Save folder write access depends
  on credential elevation; firmware behavior can vary.
- Dark-Sync does **not** decrypt PS5 saves or bypass Sony protection: it syncs accessible save
  folders as opaque files and reads `param.sfo` in clear. It does not handle encrypted
  official USB-export containers.
- **Close the game before restoring into a PS5 save.** Restores replace the save folder
  atomically (staging + rename) or merge targeted files; writing while the game is using the
  save could corrupt it. Use `read_only=1` when in doubt.
- Remote objects are transferred through memory buffers; very large individual files require
  that much RAM during the transfer.
- The native 4.00 app supports HTTP for WebDAV/S3, FTP and SFTP over its embedded mbedTLS;
  public HTTPS for WebDAV/S3 requires the payload ELF with `libSceHttp2`/`libSceSsl`.
- SFTP in the native app uses password authentication and does not verify the server host key
  against `known_hosts`. SFTP is not included in the host/payload ELF builds (it is compiled
  into the native app with `PS5SYNC_LIBSSH2`).
- Host simulation covers the sync engine, web API and remote backends; hardware-specific
  behavior (frame rate, controller feel, elevation on a particular firmware) must be checked
  on the console.
- Troubleshooting logs:
  - native app: `/download0/ps5sync/boot.log` (startup stages) and
    `/download0/ps5sync/ps5sync.log`;
  - payload ELF: `/data/ps5sync/ps5sync.log`.
  - The dashboard Log view shows the most recent state/file log lines.

---

## License and credits

MIT for the Dark-Sync application — see [LICENSE](LICENSE). Native packaging tools, the runtime
shim and the `ps5-homebrew-ui` UI kit taken from `ps5-file-explorer` are under
GPL-3.0-or-later (`native-app/LICENSE`, `native-app/THIRD_PARTY_NOTICES.md`); the bundled Lapy
helper is under MIT (`licenses/Lapy-MIT.txt` in the app folder/FPKG). The embedded title
database is generated from the sharpemu-site PS5/PS4 game lists by
`tools/update_titles_db.py`.
