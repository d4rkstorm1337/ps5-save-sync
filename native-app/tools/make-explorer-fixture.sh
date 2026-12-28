#!/usr/bin/env bash
# PS5 File Explorer - builds a harmless demo tree for host snapshots and tests.
# usage: tools/make-explorer-fixture.sh [directory]
set -euo pipefail
root=${1:-/tmp/ps5-explorer-demo}
rm -rf -- "$root"
mkdir -p "$root/Documents" "$root/Images/Vacances 2026" "$root/Musique/Albums" \
         "$root/Sauvegardes" "$root/Vidéos"
printf 'Liste de courses\n- pain\n- cafe\n' > "$root/Documents/courses.txt"
printf 'Notes de la console\n' > "$root/Documents/notes.txt"
head -c 140000 /dev/urandom > "$root/Images/Vacances 2026/plage.png"
head -c 90000 /dev/urandom > "$root/Images/Vacances 2026/coucher-soleil.jpg"
head -c 64000 /dev/urandom > "$root/Images/logo.png"
head -c 2200000 /dev/urandom > "$root/Musique/Albums/01 - Nuit d ete.flac"
head -c 1200000 /dev/urandom > "$root/Musique/theme.ogg"
head -c 320000 /dev/urandom > "$root/Sauvegardes/save-01.sav"
head -c 4200000 /dev/urandom > "$root/Vidéos/session-ps5.mp4"
printf 'archive de test' | gzip > "$root/sauvegarde-systeme.tar.gz"
printf 'Journal\n' > "$root/journal.txt"
printf 'application' > "$root/demo.pkg"
mkdir -p "$root/Dossier vide"
echo "Fixture ready: $root"
