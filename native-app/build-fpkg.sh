#!/usr/bin/env bash
# Construit l'application native PS5 (PPSA99012) puis le FPKG FW 4.00.
set -euo pipefail
cd "$(dirname "$0")"
PS5_CLANG="${PS5_CLANG:-$(command -v clang-18 || command -v clang)}"
LLVM_CONFIG="${LLVM_CONFIG:-/usr/bin/llvm-config}"
export PS5_CLANG LLVM_CONFIG USE_CCACHE="${USE_CCACHE:-0}"
make app
make pkg
cp dist/PPSA99012.pkg dist/PS5-File-Explorer-4xx.pkg
cp dist/PPSA99012.zip dist/PS5-File-Explorer-4xx-appfolder.zip
sha256sum dist/PS5-File-Explorer-4xx.pkg dist/PS5-File-Explorer-4xx-appfolder.zip \
  > dist/SHA256SUMS-4xx.txt
cat dist/SHA256SUMS-4xx.txt
