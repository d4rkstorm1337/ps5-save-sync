# PS5 Save Sync — application PS5 (payload homebrew + dashboard web)

Application PS5 **native/payload** écrite en C avec le `ps5-payload-sdk`, dans le même esprit que
`PS5-Input-Bridge` : un ELF chargé sur la console (FW 13.60 ou build 4.xx), un état persistant dans
`/data/ps5sync`, un dashboard web embarqué (`http://<IP_PS5>:8096/`) et des notifications PS5.
Elle tourne en tâche de fond sur la console et synchronise **directement**
`/user/home/<uid>/savedata/CUSAxxxxx` (PS4) et `/user/home/<uid>/savedata_prospero/PPSAxxxxx` (PS5) vers un NAS, un WebDAV perso ou un S3
compatible — avec versioning, détection de conflits, restauration sélective et réglages depuis le
navigateur (PC, téléphone ou navigateur PS5).

Pas de PC obligatoire, pas de compte Sony, pas d'abonnement : ton **PS Plus Cloud local et ouvert**.

---

## Ce que l'application fait sur la PS5

- **Découverte des sauvegardes PS4/PS5** : scanne `/user/home/<uid>/savedata/` pour les jeux PS4 et `/user/home/<uid>/savedata_prospero/` pour les jeux PS5 (ou `saves_root`
  configurable), détecte `CUSAxxxxx` / `PPSAxxxxx`, lit `sce_sys/param.sfo` en C (TITLE, TITLE_ID,
  APP_VER, CONTENT_ID, CATEGORY, ATTRIBUTE).
- **Sync automatique en arrière-plan** : au démarrage puis toutes les `interval` secondes
  (300 s par défaut), dans un thread dédié. Rechargement à chaud de `config.ini` à chaque cycle.
- **Destinations distantes**
  - `folder` : dossier local / montage NAS ou USB.
  - `webdav` : Nextcloud, ownCloud, Caddy/Apache WebDAV (Basic auth).
    Sur le payload ELF : HTTP/HTTPS via `libSceHttp2`/`SceSsl`. En app native 4.xx : HTTP via
    sockets POSIX + résolution DNS `sceNetResolver` (le HTTPS public n'est pas disponible en
    natif 4.xx — voir Limites).
  - `s3` : MinIO, Ceph, Wasabi, Backblaze B2, Scaleway, OVH… (SigV4 HMAC-SHA256 implémenté en C,
    path-style ou virtual-host ; HTTP/HTTPS en payload, HTTP en app native 4.xx).
  - `ftp` : serveur FTP en mode passif (port 21 ou personnalisé, MLSD avec repli LIST).
  - `sftp` : serveur SFTP/SSH (port 22 ou personnalisé, authentification par mot de passe)
    via libssh2 + mbedTLS embarqués statiquement (compilés pour PS5 par
    `native-app/tools/build-ssh-deps.sh`).
  - Plusieurs remotes simultanés (miroir + rattrapage des snapshots manquants).
- **Versioning content-addressed** : dépôt local `/data/ps5sync/repo` avec objets SHA-256
  dédupliqués, manifestes de versions par titre (parent, date µs, origine, label, métadonnées SFO),
  snapshots `local-only` pour les versions perdantes/manuellement en conflit.
- **Détection de conflits à 3 points** (source locale / base de synchro / tête distante) avec
  politiques `keep-both` (défaut), `newest`, `local`, `remote`, `manual`.
  - `manual` : rien n'est écrasé, conflit affiché dans le dashboard, boutons « Garder la locale »
    / « Appliquer la distante ».
  - Les versions perdantes ne sont jamais perdues (historique ou `local-only` restaurable).
  - **Les suppressions locales ne sont pas propagées** et un titre supprimé volontairement n'est
    pas réinstallé sur le même appareil (détection via la base de synchro).
  - Source `read_only` : les MAJ distantes sont mises en cache/en attente, jamais appliquées.
- **Restauration sélective**
  - Par version (ID/préfixe ou dernière), dans la sauvegarde PS5 (`mode=source`) : remplacement
    atomique complet ou fusion de fichiers sélectionnés (checkboxes dans le dashboard).
  - Export vers `/data/ps5sync/exports/<TITRE>-<version>/` et téléchargement fichier par fichier
    depuis le navigateur (`/api/download`).
  - Un retour arrière restauré dans la console est republié comme **nouvelle version** au prochain
    sync (pas d'écrasement silencieux par la tête distante).
- **Rétention / purge** : `gc` local et distant avec **tombstones** `pruned/<id>.manifest` pour que
  les autres appareils ne re-poussent pas les versions purgées.
- **Interface PS5 native (application native 4.xx)** : écran OpenGL 1080p construit avec le
  même kit visuel que `ps5-file-explorer` (`ps5-homebrew-ui`, thème sombre bleu-acier, polices
  Inter, rail `EMPLACEMENTS`, liste `NOM / TYPE / TAILLE / DATE`, aperçu à droite, invites
  manette et bandeau défilant). Elle pilote directement le moteur : liste des sauvegardes
  CUSA/PPSA, conflits, distants, versions d'un titre, restauration/export, résolution de conflit,
  synchronisation immédiate, nettoyage et à-propos — en plus du dashboard web. Les distants
  (dossier, WebDAV, S3, FTP, SFTP) se configurent directement depuis l'écran PS5 : `Options` →
  `Configurer les distants` (ajout, modification, suppression avec clavier à l'écran), sans
  passer par l'interface web.
- **Dashboard web embarqué** (aucune dépendance externe, HTML/CSS/JS dans l'ELF) :
  - état des remotes, dernier bilan push/pull/conflits/erreurs ;
  - cartes de sauvegardes CUSA/PPSA, état (`synced`, `pending`, `conflict`, `error`) ;
  - conflits + résolution en un clic ;
  - versions d'un jeu, liste des fichiers, restauration sélective, export, téléchargement ;
  - éditeur de `config.ini` intégré (validation avant écriture) ;
  - purge des anciennes versions (simulation/application, locale + remotes) ;
  - journal des 500 dernières opérations.
- **Invisible / robuste** : notifications PS5 (`sceKernelSendNotificationRequest`) au démarrage et
  sur conflit/erreur, log fichier + klog, fichier `stop`, PID file (arrêt de l'instance précédente
  comme input-bridge), verrou, écritures atomiques, vérification SHA-256 à chaque copie d'objet,
  manifestes distants validés (chemins anti-traversée, IDs recalculés), timeouts réseau.

---

## Build

Prérequis : `ps5-payload-sdk` (comme input-bridge), `clang`/`make`/`python3` côté hôte.

```bash
cd /chemin/vers/Projets/ps5/ps5-save-sync
export PS5_PAYLOAD_SDK=/chemin/vers/Projets/ps5/ps5-payload-sdk

# Tests hôtes (parseur SFO, crypto, repo/GC, sync/conflits, WebDAV/S3 mockés, API web)
make host-test

# ELF PS5 FW 13.60 (standard) et variante 4.xx
LLVM_CONFIG=/usr/bin/llvm-config make ps5 ps5-4xx

# Application native 4.xx + FPKG FW 4.00 (PPSA99011)
./build-fpkg.sh
```

> Si `prospero-lld` se plaint de `/usr/lib/llvm21/bin/ld.lld` absent, passez
> `LLVM_CONFIG=/usr/bin/llvm-config` (même astuce que dans input-bridge). Le build produit :

```
dist/PS5-Save-Sync-1.0.0.elf          # payload standard (FW 13.60)
dist/PS5-Save-Sync-standard.elf
dist/PS5-Save-Sync-1.0.0-b1.elf
dist/PS5-Save-Sync-4xx-1.0.0.elf      # payload variante FW 4.xx (-DPS5_FW4XX)
dist/PS5-Save-Sync-4xx.elf
dist/PS5-Save-Sync-4xx.pkg            # FPKG FW 4.00 (application native PPSA99011)
dist/PS5-Save-Sync-4xx-appfolder.zip  # dossier de titre PPSA99011 pour installation par dossier
dist/SHA256SUMS-4xx.txt
```

Le build FPKG utilise le boilerplate natif PS5 et le kit `ps5-homebrew-ui` repris de
`ps5-file-explorer` (GPL-3.0-or-later, helper Lapy MIT) : `./build-native.sh` recopie le coeur
de synchro dans `native-app/src/savesync`, compile l'application native
(`NATIVE_APP PS5SYNC_UI PS5_FW4XX`) avec `eboot.bin`, `sce_module/libc.prx`, `lapy.elf`, les
polices/assets et l'écran OpenGL `src/concepts/savesync.cpp`, puis `ps5-pkgkit` fabrique et
vérifie le `.pkg` 4.00. Le premier build télécharge les dépendances épinglées dans
`native-app/deps.json` (cache local `native-app/.deps`, ignoré par Git) ; le FPKG est ensuite
vérifié par `ps5pkgkit.py verify`. Un aperçu hôte des écrans est possible avec
`cd native-app && USE_CCACHE=0 HUI_FONT_DIR=<dossier de polices> bash tools/host-snapshots.sh build/snapshots savesync`.

> **Correctif lancement 4.xx (CE-100022-5)** : le FPKG est construit avec le layout **Kraken par
> défaut**, **sans `--stored`**. L'ancien layout plat (`--stored`) produit l'erreur
> `CE-100022-5` (`SCE_KERNEL_ERROR_EINVA`) au lancement sur 4.xx — même cause et même correctif
> que pour `ps5-input-bridge` : suppression de l'option `--stored` dans `build-fpkg.sh`.
>
> **Correctif crash natif 4.xx (CE-108255-1)** : en app native, l'application n'utilise plus
> `libSceHttp2`/`libSceSsl` au démarrage ni `fnmatch`/`getaddrinfo` de `libScePosixForWebKit`
> (modules non chargés dans une app native → crash à l'adresse 0). Les logs natifs utilisent
> `localtime` sérialisé, le matching de fichiers est fait en C interne, le HTTP passe par des
> sockets POSIX + `sceNetResolver`, et les libs NEEDED de l'`eboot.bin` sont désormais les mêmes
> que l'app native input-bridge (`libSceLibcInternal`, `libkernel`, `libSceNet`,
> `libSceSystemService`, `libSceVideoOut`). Les gros buffers locaux (SHA-256/copies 64 Ko) et
> grosses structures sur pile (`app_config_t`, `syncc_t` ~28-30 Ko) ont été passés en tas /
> réduits à 8 Ko, et les threads sync/TV reçoivent une pile explicite de 512 Ko (stack overflow
> dans le thread de synchro au premier scan de sauvegarde). `sb_printf` n'utilise plus
> `vsnprintf(NULL, 0, …)` (non supporté par certaines libc PS5 → crash à la génération de la config
> au premier lancement), `app_init` ne fait plus sortir de `main`, et `main` ne retourne jamais en
> mode natif (`sceSystemServiceLoadExec("exit")` à l'arrêt). Un journal de démarrage
> `/download0/ps5sync/boot.log` trace chaque étape (`01 native...` → `07 boucle principale
> active`) pour diagnostiquer sur la console.

Optionnel : `make ps5` dans le Dockerfile fourni (`docker build -t ps5save-sync .`).

### Installation du FPKG 4.xx

```bash
# Copier dist/PS5-Save-Sync-4xx.pkg sur la PS5 (FTP/USB) puis l'installer avec
# votre gestionnaire de paquets FPKG habituel (loader 4.xx).
# Ou installer le dossier de titre décompressé depuis dist/PS5-Save-Sync-4xx-appfolder.zip.
```

L'application native apparaît sous le nom **PS5 Save Sync** (titre `PPSA99011`, FW requis 4.00).
Elle utilise `/download0/ps5sync` comme dossier d'état (sandbox), demande l'élévation fichiers
via le helper Lapy `lapy.elf` embarqué (comme input-bridge), affiche son **interface PS5 native**
(OpenGL 1920x1080, identique au style de ps5-file-explorer) pendant que le serveur web tourne sur
`http://<IP_PS5>:8096/`. Sans élévation disponible, l'app reste en sandbox `/download0`
(config/interface fonctionnelles, mais accès aux sauvegardes `/user/home` limité).

---

## Déploiement sur la PS5

```bash
# Envoi du payload via le loader (port 9021), comme input-bridge :
/chemin/vers/Projets/ps5/ps5-payload-sdk/bin/prospero-deploy -h <IP_PS5> -p 9021 \
  dist/PS5-Save-Sync-1.0.0.elf
# ou :
make send PS5_HOST=192.168.1.22 PS5_PORT=9021
```

Pour un autochargement au démarrage, utilisez votre mécanisme habituel (payload/loader, plugin
d'autoload type etaHEN/kstuff selon votre firmware, comme pour input-bridge). Sur FW 13.60 le
payload élève ses credentials (`kernel_set_ucred_authid`/`caps`) pour accéder aux sauvegardes ;
sur 4.xx utilisez l'ELF `-4xx` avec votre chargeur habituel.

Au démarrage, une notification PS5 indique `PS5 Save Sync v1.0.0 actif — Web UI: port 8096`,
et le dashboard est disponible sur :

```
http://<IP_PS5>:8096/
```

L'état vit dans `/data/ps5sync` :

```
/data/ps5sync/config.ini     # configuration (créée au premier lancement, 0600)
/data/ps5sync/repo/          # objets CAS + snapshots (versioning local)
/data/ps5sync/state.txt      # bases de synchro, conflits, local-only, journal, last_sync
/data/ps5sync/exports/       # exports de versions restaurées
/data/ps5sync/ps5sync.log    # journal texte
/data/ps5sync/stop           # créer ce fichier pour arrêter proprement le payload
/data/ps5sync/ps5sync.pid
```

---

## Configuration (`config.ini`)

Modifiable directement dans `/data/ps5sync/config.ini` (ou via l'onglet **Configuration** du
dashboard, qui valide avant d'écrire et recharge à chaud le moteur). Exemple complet :
[`docs/example-config.ini`](docs/example-config.ini).

```ini
[general]
port=8096              # port du dashboard (redémarrage payload requis si changé)
interval=300           # secondes entre deux synchros automatiques (min 5)
policy=keep-both       # keep-both | newest | local | remote | manual
retention=30           # versions gardées par titre lors d'une purge (0 = illimité)
notify=1               # notifications PS5 sur conflit/erreur
read_only=0            # 1 = ne jamais écrire dans les sauvegardes PS5 (pull en attente/cache)
saves_root=/user/home  # racine des sauvegardes (découvre <uid>/savedata et <uid>/savedata_prospero)
device_id=ps5

[remote:nas]
type=folder
path=/data/ps5sync/remotes/nas   # ou un montage / dossier accessible sur la PS5

[remote:nextcloud]
type=webdav
url=https://cloud.example/remote.php/dav/files/moi   # URL de base SANS le prefix
username=moi
password=secret
prefix=ps5sync                                       # dossier créé automatiquement (MKCOL)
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
```

- **WebDAV** : `url` est la racine WebDAV (Nextcloud : `https://serveur/remote.php/dav/files/<user>`),
  `prefix` est le sous-dossier de l'application (défaut `ps5sync`), créé par `MKCOL`.
- **S3** : `path_style=1` pour MinIO/Ceph/Wasabi/etc. ; `path_style=0` pour virtual-host.
  Signature SigV4 (`host;x-amz-content-sha256;x-amz-date`), `ListObjectsV2` paginé.
- **HTTPS sur PS5** : géré par `libSceHttp2` + `libSceSsl` (certificats système PS5).
  `verify_tls` est conservé dans la config ; les tests hôtes utilisent HTTP.
- **`saves_root`** : `/user/home` sur PS5 (découverte automatique des utilisateurs ayant
  `<uid>/savedata` pour les sauvegardes PS4 ou `<uid>/savedata_prospero` pour les sauvegardes PS5). Peut aussi pointer directement sur un dossier `savedata` (pratique pour les
  tests ou un dossier de travail).

---

## Utilisation du dashboard

1. **Synchroniser maintenant** : file la synchro immédiatement (thread de fond), l'UI se met à jour.
2. **Sauvegardes** : chaque jeu CUSA/PPSA avec taille, fichiers, source (`ps5-<uid>`), état.
3. **Versions & restauration** : liste l'historique (plus récente en haut), permet de :
   - voir les fichiers d'une version avec cases à cocher ;
   - **Restaurer la sélection dans la PS5** (fusion des fichiers choisis dans le dossier de save
     actuel) ou **Restaurer dans la PS5** (remplacement complet atomique) ;
   - **Exporter** tout ou partie vers `/data/ps5sync/exports/...` ;
   - **télécharger** `param.sfo` ou n'importe quel fichier via `/api/download`.
4. **Conflits** (politique `manual`) : « Garder la version locale » la publie comme nouvelle
   version ; « Appliquer la version distante » restaure la distante et conserve la locale en
   `local-only`.
5. **Configuration** : édite le fichier INI brut (validation côté serveur).
6. **Purger** : choisit `keep`, option remotes, simulation ou application.
7. **Journal** : dernières lignes (état + fichier `ps5sync.log`).

> ⚠ **Avant toute restauration dans une sauvegarde PS5, ferme le jeu.** L'application remplace le
> dossier de sauvegarde de façon atomique (staging + rename) ou fusionne des fichiers ciblés ; une
> sauvegarde active par le jeu pourrait être corrompue. En cas de doute, mets `read_only=1`.

### API HTTP (utilisée par le dashboard)

| Méthode | Route | Rôle |
|---|---|---|
| GET | `/` | Dashboard embarqué |
| GET | `/api/status` | JSON état complet (saves, remotes, conflits, résumé, compteurs) |
| GET | `/api/versions?title=PPSA…` | Historique des versions d'un titre |
| GET | `/api/files?title=…&snapshot=…` | Liste des fichiers d'une version |
| GET | `/api/download?title=…&snapshot=…&path=…` | Télécharge un fichier d'une version |
| GET | `/api/log?lines=120` | Journal |
| GET | `/api/config` | Contenu brut de `config.ini` |
| POST | `/api/config` | Valide + enregistre `config.ini` (corps texte INI) |
| POST | `/api/sync` | Demande une synchro immédiate |
| POST | `/api/resolve` | `title=…&keep=local|remote[&source=…]` |
| POST | `/api/restore` | `title=…&snapshot=…&mode=source|export&files=…` |
| POST | `/api/gc` | `keep=…&remote=0|1&apply=0|1` |

---

## Fonctionnement de la synchro

Pour chaque source (`ps5-<uid>`) et titre :

1. **Scan** du dossier de save : arbre déterministe (`tree_hash` = SHA-256 des chemins + tailles +
   SHA-256 fichiers ; les mtimes ne déclenchent pas de faux changements) et `content_mtime_ns`
   (mtime max) pour la politique `newest`.
2. **Base** = dernier snapshot commun connu pour `(source, titre)`.
3. **Pull des manifestes** de tous les remotes (`snapshots/<TITRE>/<id>.manifest`, une ligne
   `snapshot_id=` + corps `PS5SYNC1` avec métadonnées, dossiers, fichiers). Les manifestes sont
   vérifiés (SHA-256 du corps, `TITLE_ID`, chemins sûrs) avant d'entrer dans le dépôt local.
4. **Décision** :

| Local vs base | Distant vs base | Action |
|---|---|---|
| inchangé | inchangé | rien (`up_to_date`) |
| modifié | inchangé | snapshot `auto` (parent=base) + push |
| inchangé | modifié | pull + application atomique dans la sauvegarde PS5 |
| modifié | modifié, même contenu | convergence, base mise à jour |
| modifié | modifié, différent | conflit selon `policy` |
| absent (nouveau titre) | présent | installé sur la première source locale |

5. **Conflits** :
   - `keep-both` / `local` : snapshot local `conflict-keep-both` (parent=tête distante) poussé ;
     la version distante reste dans l'historique.
   - `remote` / `newest` (distante plus récente) : snapshot local perdant marqué `local-only`
     (jamais poussé), puis application de la version distante. Le perdant reste restaurable.
   - `manual` : snapshot local `conflict-local` `local-only` + conflit actif dans
     `state.txt`, état `conflict` dans l'UI.
6. **Rattrapage** : les snapshots locaux non `local-only` absents d'un remote (push ayant échoué,
   nouveau remote, snapshot reçu d'un autre remote) sont poussés, sauf s'ils sont dans une
   tombstone `pruned/<id>.manifest` de ce remote.
7. **Têtes distantes** : choisies par profondeur dans la chaîne de parents puis date puis ID
   (robuste aux horloges décalées entre PS5/PC).

Le format des manifestes et le layout du dépôt :

```
repo/
  objects/ab/cdef…sha256           # objets immuables (contenu des fichiers)
  snapshots/<TITRE>/<id>.manifest  # versions
remote/
  objects/…  snapshots/…  pruned/<id>.manifest   # tombstones de purge distante
```

---

## Tests

```bash
make host-test
```

4 binaires de test C (229 vérifications) :

- `test_core` : SHA-256/HMAC/base64, parseur/encodeur `param.sfo`, config INI, arbre/CAS,
  manifestes (roundtrip + rejet traversée de chemin), état, GC local.
- `test_sync` : deux « appareils » simulés sur un remote dossier : push/pull/idempotence,
  versioning + retour arrière, `keep-both`, `newest`/`remote` avec perdant `local-only`,
  `manual` + `resolve local/remote`, suppression non propagée, source lecture seule, mode local
  seul, GC + tombstones sans résurrection.
- `test_remote` : serveur HTTP mocké en C — cycle complet WebDAV (PROPFIND/MKCOL/PUT/GET/HEAD/
  DELETE, Basic auth, auth refusée) et S3 (SigV4 vérifiée côté mock, payload hash, ListObjectsV2
  paginé, PUT/GET/HEAD/DELETE).
- `test_app` : serveur web réel + app : page HTML, `/api/status`, versions, fichiers, download,
  config GET/POST (validation + rechargement), export sélectif, restauration source, GC simulation,
  journal, demande de sync.

Le binaire hôte `build/ps5sync-host` peut aussi tourner sur PC avec
`PS5SYNC_STATE_DIR=/tmp/test ./build/ps5sync-host` (même code que le payload, sans couche PS5).

---

## Limites / notes honnêtes

- Nécessite une **PS5 jailbreakée** et un chargeur de payload (comme input-bridge). L'accès en
  écriture à `/user/home/<uid>/savedata` dépend de l'élévation de credentials (testée sur le
  modèle input-bridge FW 13.60 ; à valider sur ta console).
- L'outil **ne déchiffre pas** les sauvegardes PS5 et ne contourne aucune protection Sony : il
  synchronise les fichiers tels quels (opaques) et lit `param.sfo` en clair. Il fonctionne avec
  les dossiers de sauvegardes accessibles sur PS5 jailbreakée (savedata vivant) ; pas de support
  des conteneurs chiffrés Sony destinés à l'export USB officiel.
- **Ferme le jeu** avant restauration dans la console (ou `read_only=1`).
- Les objets distants (PUT/GET) sont chargés en mémoire (comme les buffers HTTP) : les
  sauvegardes volumineuses consomment d'autant de RAM pendant le transfert.
- **HTTPS / cloud public** : le payload ELF (FW 13.60) utilise `libSceHttp2`/`libSceSsl` (HTTP et
  HTTPS). L'app native 4.xx utilise des sockets HTTP simples + `sceNetResolver` (pas de TLS
  embarqué) : les remotes `folder` et WebDAV/S3 en `http://` (MinIO/NAS/Nextcloud local) sont
  supportés ; pour du HTTPS en 4.xx natif il faudrait embarquer libcurl/OpenSSL via PacBrew
  (non inclus, et de toute façon l'élévation Lapy casse les certificats publics de `sceSsl`
  d'après la doc du boilerplate). Les tests hôtes valident WebDAV/S3 en HTTP.
- SFTP (libssh2 + mbedTLS embarqués dans l'app native) accepte la clé d'hôte du serveur sans
  vérification de type `known_hosts` ; l'authentification se fait par mot de passe. Le payload
  ELF garde FTP mais pas SFTP (stub) ; l'app native 4.xx supporte FTP et SFTP.
- ELF compilé (standard + 4xx) et testé en simulation hôte complète ; FPKG/native compilé et
  validé structurellement. Exécution réelle sur console 4.xx en cours de validation utilisateur
  (voir `/download0/ps5sync/boot.log` et `/download0/ps5sync/ps5sync.log` en cas de souci).
- Le FPKG/application native est fourni (`dist/PS5-Save-Sync-4xx.pkg` et le dossier zippé) en
  plus du payload ELF ; le dashboard web reste accessible depuis le navigateur de la PS5 ou de
  n'importe quel appareil du réseau.

## Licence

MIT pour l'application Save Sync — voir [LICENSE](LICENSE). Les outils de packaging natif, le
runtime shim et le kit UI `ps5-homebrew-ui` repris de `ps5-file-explorer` sont sous
GPL-3.0-or-later (`native-app/LICENSE`, `native-app/THIRD_PARTY_NOTICES.md`) ; le helper Lapy
embarqué est sous MIT (`licenses/Lapy-MIT.txt` dans le dossier/FPKG). Architecture et conventions
de déploiement inspirées de `ps5-input-bridge` et `ps5-file-explorer` (même SDK, même logique
payload/native, même kit visuel).
