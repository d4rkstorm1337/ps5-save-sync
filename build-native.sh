#!/usr/bin/env bash
# Construit l'application native PS5 (dossier de titre PPSA99011 + eboot.bin + libc.prx + helper).
set -euo pipefail
root=$(cd "$(dirname "$0")" && pwd)
make -C "$root" dashboard >/dev/null
# Le coeur de synchronisation est partagé avec le payload : on le recopie avant
# chaque build pour éviter toute dérive entre src/ et l'application native.
mkdir -p "$root/native-app/src/savesync"
for f in "$root"/src/*.c "$root"/src/*.h; do
  [[ $(basename "$f") == main.c ]] && continue
  cp "$f" "$root/native-app/src/savesync/"
done
cd "$root/native-app"
PS5_CLANG="${PS5_CLANG:-$(command -v clang-18 || command -v clang)}"
LLVM_CONFIG="${LLVM_CONFIG:-/usr/bin/llvm-config}"
export PS5_CLANG LLVM_CONFIG USE_CCACHE="${USE_CCACHE:-0}"
bash tools/prepare-opengl.sh >/dev/null
bash tools/build-ssh-deps.sh
make app APP_LAPY_HELPER=1 \
  APP_INCLUDE_PATHS=".deps/ps5-ssh/include" \
  APP_STATIC_ARCHIVES=".deps/ps5-ssh/lib/libssh2.a .deps/ps5-ssh/lib/libmbedcrypto.a" \
  APP_DEFINITIONS="NATIVE_APP PS5SYNC_UI PS5_FW4XX PS5SYNC_LIBSSH2"
