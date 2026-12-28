# PS5 File Explorer — explorateur de fichiers natif PS5

Application **native** (pas de Web UI) pour PS5 jailbreakée : un explorateur de
fichiers piloté à la manette, rendu en OpenGL 4.6, qui travaille sur le vrai
système de fichiers de la console.

Titre : `PPSA99012` — « Explorateur PS5 » (fr) / « PS5 File Explorer » (en).

![Aperçu de l'explorateur](docs/images/explorateur.jpg)
![Menu contextuel](docs/images/explorateur-menu.jpg)
![Clavier à l'écran](docs/images/explorateur-prompt.jpg)
![Sélecteur de destination](docs/images/explorateur-picker.jpg)

## Fonctionnalités

- **Navigation** : liste des emplacements (stockage interne `/data`, **`/` Racine
  PS5** pour `/system`, `/user`, `/mnt`…, `/user` et `/user/home`, clés USB
  `/mnt/usb0..7`, disques externes `/mnt/ext0..7`, zone application `/download0`,
  `/app0`), fil d'Ariane, tri par nom / taille / date / type,
  aperçu de l'élément ciblé, jauge d'espace libre. Sur PS5 (FW 4.xx), les
  appels `statvfs`/`statfs` directs font planter le titre natif : l'espace est
  mesuré par un petit payload `space_helper.elf` **embarqué dans le pkg**,
  lancé via elfldr (port 9021), qui écrit `/download0/hui/space.txt` ; sans
  elfldr la jauge reste sur « Espace inconnu ».
- **Sélection multiple** avec Carré, barre de sélection (nombre + taille des
  fichiers), menu contextuel.
- **Réseau (PC)** : clients **FTP** (passif, MLSD avec repli LIST) et
  **Samba/SMB2-3** (libsmb2 embarqué, chiffrement/AES/MD4/MD5/SHA/NTLM intégrés,
  sans OpenSSL) accessibles par **Options → Réseaux** ou Options depuis la
  colonne Emplacements. Connexions enregistrées dans
  `/download0/hui/network.ini` (identifiants en clair sur la console) et
  ajoutées aux Emplacements. Adresse IP numérique requise (pas de DNS).
  Copie, déplacement, renommage, nouveau dossier et suppression fonctionnent
  entre la PS5 et le PC (FTP comme SMB) ; la copie directe entre deux serveurs
  réseau est refusée (passer par le stockage local).
- **À propos / About** : mini-cracktro démo plein écran en boucle, avec
  scrolling sinusoïdal, starfield, bobs, shadebobs, rubber, Keftales / Kefrens
  Bars, wireframe et raymarching / Signed Distance Fields. Depuis la liste :
  **Options → À propos** (About) ; **Triangle / Droite** passe à l'effet
  suivant, **Gauche** au précédent, **Cercle** ou **Croix** ferme la démo.
- **Langues** : interface en **français** (défaut) ou **anglais**. Dans la
  liste, **Options → Passer en anglais** (ou **Switch to French**) change toute
  l'interface, les messages d'erreur et le clavier à l'écran ; le choix est
  enregistré dans les réglages de l'application.
- **Copier** (récursif, vers un dossier choisi dans un sélecteur de destination).
- **Déplacer** (renommage atomique sur le même volume, copie + suppression
  sinon).
- **Renommer** et **Nouveau dossier** via le clavier à l'écran (L1 efface tout
  le champ, Carré efface un caractère, Triangle espace, L2 majuscules, R2
  symboles).
- **Supprimer** (récursif, sans suivre les liens symboliques) avec écran de
  confirmation, Annuler par défaut.
- **Détails** d'un fichier ou dossier (type, taille exacte, date, emplacement,
  chemin complet).
- **Opérations en arrière-plan** : copie / déplacement / suppression dans un
  thread dédié, barre de progression mesurée (octets et éléments), pourcentage,
  annulation (Cercle) qui supprime la copie en cours ; les éléments déjà
  entièrement copiés/déplacés/supprimés avant l'annulation sont conservés.
- **Conflits de noms** : jamais d'écrasement, un nom libre est choisi
  automatiquement (`photo (2).jpg`).
- **Garde-fous** : impossible de copier un dossier dans lui-même, de déplacer un
  élément vers son dossier d'origine, de sortir au-dessus de la racine d'un
  emplacement avec Cercle. La suppression demande toujours confirmation.
- **Scrolling sinusoïdal** en bas à gauche, partant à côté du X de « Ouvrir » :
  « dark-explorer by darkstorm , hey idiot-squad where are you ? :) » défile en vague, en dégradé bleu/violet.
- **Journal** : `/download0/hui/dev/app.log` (lisible par FTP pendant que
  l'application tourne), statut de l'élévation Lapy au démarrage.

## Commandes

| Contexte | Bouton | Action |
| --- | --- | --- |
| Liste | Croix | Ouvrir un dossier / détails d'un fichier |
| Liste | Cercle | Effacer la sélection, sinon remonter d'un dossier |
| Liste | Carré | Sélectionner / désélectionner la ligne ciblée |
| Liste | Triangle | Changer le tri (Nom → Taille → Date → Type) |
| Liste | Options | Menu contextuel (Ouvrir, Copier, Déplacer, Renommer, Nouveau dossier, Supprimer, Détails, Réseaux, Passer en anglais / Switch to French, À propos / About) |
| Liste | L2 / R2 | Page précédente / suivante |
| Liste | Gauche | Passer dans la colonne Emplacements |
| Emplacements | Croix / Cercle / Droite | Ouvrir / revenir à la liste |
| Emplacements | Options | Ouvrir les connexions réseau (FTP / SMB) |
| Connexions réseau | Croix / Triangle / Carré / Cercle | Choisir ou créer / Modifier / Supprimer / Fermer |
| Formulaire réseau | Croix / Carré / Cercle | Modifier le champ / Enregistrer et se connecter / Annuler |
| À propos / cracktro | Triangle ou Droite | Effet suivant |
| À propos / cracktro | Gauche | Effet précédent |
| À propos / cracktro | Cercle / Croix / Options | Fermer la démo |
| Sélecteur de destination | Croix | Entrer dans le dossier ciblé |
| Sélecteur de destination | Triangle | Dossier parent |
| Sélecteur de destination | Carré | Choisir ce dossier comme destination |
| Sélecteur de destination | Cercle | Annuler |
| Confirmation | Gauche / Droite puis Croix | Annuler (par défaut) / Supprimer |
| Progression | Cercle (ou Croix / Options) | Annuler l'opération |
| Clavier à l'écran | Croix | Valider (ou bouton Valider) |
| Clavier à l'écran | L1 | Effacer tout le champ |
| Clavier à l'écran | Carré / Triangle / L2 / R2 | Effacer / Espace / Majuscules / Symboles |
| Clavier à l'écran | Cercle | Annuler |

## Installation sur la PS5

Le paquet est prévu pour un **FPKG FW 4.xx** (layout Kraken, sans `--stored`),
comme `PS5-Save-Sync-4xx.pkg` et `PS5-Input-Bridge-4xx.pkg` :

```bash
# Construit native-app/dist/PPSA99012, puis dist/PS5-File-Explorer-4xx.pkg
./build-fpkg.sh
```

Fichiers produits dans `dist/` :

- `PS5-File-Explorer-4xx.pkg` — FPKG à installer avec votre gestionnaire de
  faux paquets FW 4.xx habituel ;
- `PS5-File-Explorer-4xx-appfolder.zip` — dossier de titre `PPSA99012/`
  installable par dossier (ShadowMountPlus : `/data/homebrew/PPSA99012/`) ;
- `SHA256SUMS-4xx.txt`.

L'application demande l'élévation fichiers au service **Lapy** résident
(`/download0/elevate_proc`), puis au helper `lapy.elf` embarqué (envoi au
`elfldr` local port 9021) — même mécanisme que `ps5-save-sync`. Sans Lapy
disponible, l'application démarre quand même en mode sandbox et n'affiche que
`/download0` et `/app0` (accès lecture seule).

À lancer : icône **Explorateur PS5** sur l'écran d'accueil. La fermeture se fait
par le bouton PS / fermeture de l'application (l'application utilise
`sceSystemServiceLoadExec("exit")` comme le boilerplate).

> État de validation : compile pour PS5 (eboot, libc, helper Lapy, FPKG vérifié),
> testé côté PC (snapshots de l'interface + tests unitaires et d'intégration sur
> le système de fichiers) et lancé avec succès sur PS5 FW 4.xx (interface
> affichée, navigation OK ; les opérations de fichiers restent à confirmer sur
> console). Les polices et le helper Lapy sont embarqués dans `eboot.bin` en
> secours si `/app0` est illisible. En cas de
> souci, consulter `/download0/hui/dev/app.log` (FTP :
> `/mnt/sandbox/PPSA99012_000/download0/hui/dev/app.log`) et
> `/download0/hui/dev/app.prev.log`.

## Développement / aperçu PC

Prérequis : `clang`, `ninja`, `make`, `python3`, `LLVM_CONFIG=/usr/bin/llvm-config`
(voir `docs/` du boilerplate pour le détail). `clang-18` n'est pas obligatoire :
`PS5_CLANG=clang` (et `LLVM_CONFIG=/usr/bin/llvm-config`) fonctionne avec
clang 21/23 du système.

```bash
# Aperçu PC (Mesa EGL) : arbre de démonstration + snapshots dans build/snapshots
tools/explorer-preview.sh
# Les images sont dans build/snapshots/01-explorer-*.png

# Tests hôte (couche POSIX + écran complet câblé sur de vrais fichiers) :
make test-unit GTEST_ARGS='--gtest_filter=Explorer*'
# Suite complète : 516 tests, tous verts.

# Build PS5 + FPKG FW 4.00 (définit PS5_CLANG/LLVM_CONFIG si besoin) :
PS5_CLANG=clang LLVM_CONFIG=/usr/bin/llvm-config ./build-fpkg.sh
```

`tools/explorer-preview.sh` crée l'arbre de démonstration avec
`tools/make-explorer-fixture.sh` et configure la police de repli si `fc-match`
est disponible. Sans police de repli, les accents français apparaissent en `?`
sur PC uniquement (sur PS5, la police système est trouvée automatiquement dans
`/preinst/common/font`). Pour un lancement manuel :
`PS5_EXPLORER_ROOT=/tmp/ps5-explorer-demo HUI_FONT_DIR=/dossier/fonts bash tools/host-snapshots.sh build/snapshots explorer`.

## Architecture

```
src/concepts/explorer.cpp   écran natif complet (rendu OpenGL via le kit ps5-homebrew-ui)
src/fs/explorer_fs.*        couche POSIX réelle : listage, stats, copie/déplacement/
                            suppression récursifs, noms uniques, opérations asynchrones
src/platform/ps5/elevation.* client Lapy (élévation fichiers, avant tout thread)
src/main.cpp                démarrage, élévation Lapy, boucle de rendu
src/concepts/registry.cpp   un seul écran : l'explorateur
tests/unit/explorer_fs_test.cpp   tests de la couche fichiers
tests/unit/explorer_ui_test.cpp   tests de l'écran (copie, déplacement, suppression, prompt)
tools/make-explorer-fixture.sh    arbre de démonstration pour l'aperçu PC
tools/build-lapy-helper.py        helper Lapy exact-titre (titre PPSA99012)
tools/space_helper.c              payload d'espace disque (statfs), embarqué dans eboot
build-fpkg.sh                     build natif + FPKG FW 4.00
```

L'interface s'appuie sur [ps5-homebrew-ui](https://github.com/BlackBearRevived/ps5-homebrew-ui)
(kit OpenGL 4.6, composants `InputPrompt`, `Keyboard`, `TextField`, thème par
défaut), lui-même basé sur `ps5-native-app-boilerplate` et `ps5-opengl`, avec
l'ajout du client d'élévation `PS5-Lapy-JB-Daemon` déjà utilisé par
`ps5-save-sync`.

## Limites connues

- Pas d'écrasement de fichier existant (choix d'un nom libre automatique).
- Pas de lecteur de contenu intégré pour ouvrir un fichier (un fichier ouvre ses
  détails ; les dossiers s'ouvrent).
- Les opérations de copie/déplacement/suppression sont annulables ; une
  suppression interrompue laisse les éléments déjà supprimés supprimés.
- Les tailles de dossiers ne sont pas calculées récursivement dans la liste
  (seuls les fichiers affichent une taille) ; les statistiques récursives sont
  faites au moment de l'opération pour la barre de progression.
- L'accès à `/data`, `/user/home` et aux supports USB dépend de l'élévation
  Lapy et des droits de la console.
- Le tri des noms est ASCII/casse-insensible (UTF-8 non normalisé).
- Pas de glisser-déposer ni de presse-papiers persistant : la destination se
  choisit dans le sélecteur à chaque copie/déplacement.

## Licence et crédits

Code du kit et du boilerplate : GPL-3.0-or-later — voir `LICENSE`,
`THIRD_PARTY_NOTICES.md`. Helper Lapy : MIT (`licenses/Lapy-MIT.txt` dans le
paquet). Le présent écran `explorer.cpp` et la couche `src/fs/` sont publiés
sous la même licence GPL-3.0-or-later.
