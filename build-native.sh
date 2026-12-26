#!/usr/bin/env bash
# Construit l'application native PS5 (dossier de titre PPSA99011 + eboot.bin + libc.prx + helper Lapy).
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p native-app/savesync_src
rm -f native-app/savesync_src/*.c native-app/savesync_src/*.h native-app/savesync_src/*.cpp native-app/savesync_src/*.hpp
cp src/*.c src/*.h native-app/savesync_src/
cp native-app/native_support/* native-app/savesync_src/
cd native-app
PS5_CLANG="${PS5_CLANG:-$(command -v clang-18 || command -v clang)}"
LLVM_CONFIG="${LLVM_CONFIG:-/usr/bin/llvm-config}"
export PS5_CLANG LLVM_CONFIG USE_CCACHE="${USE_CCACHE:-0}"
APP_LAPY_HELPER=1 APP_SOURCE_DIR=savesync_src APP_PARAM=sce_sys/param.json \
APP_SCE_SYS=sce_sys APP_ASSETS= APP_DEFINITIONS="NATIVE_APP PS5_FW4XX" \
bash tools/build.sh Folder
