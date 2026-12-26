#!/usr/bin/env bash
# Construit l'application native puis le FPKG FW 4.00 avec ps5-pkgkit.
set -euo pipefail
cd "$(dirname "$0")"
./build-native.sh
PKG_KIT="${PS5_PKGKIT:-.tools/ps5-pkgkit}"
if [ ! -f "$PKG_KIT/ps5pkgkit.py" ]; then
  mkdir -p .tools
  git clone --depth 1 https://github.com/BlackBearRevived/ps5-pkgkit.git "$PKG_KIT"
fi
python3 "$PKG_KIT/ps5pkgkit.py" build native-app/dist/PPSA99011 \
  -o dist/PS5-Save-Sync-4xx.pkg --firmware 4.00 --size-firmware 4.00 --stored
python3 "$PKG_KIT/ps5pkgkit.py" verify dist/PS5-Save-Sync-4xx.pkg
# Archive de l'application (dossier de titre) pour installation par dossier
cp native-app/dist/PPSA99011.zip dist/PS5-Save-Sync-4xx-appfolder.zip
sha256sum dist/PS5-Save-Sync-4xx.pkg dist/PS5-Save-Sync-4xx-appfolder.zip > dist/SHA256SUMS-4xx.txt
cat dist/SHA256SUMS-4xx.txt
