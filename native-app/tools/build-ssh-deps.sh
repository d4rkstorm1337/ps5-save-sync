#!/usr/bin/env bash
# Construit mbedTLS (mbedcrypto) et libssh2 pour la PS5 (x86_64-sie-ps5) dans .deps/ps5-ssh.
# Utilisé par l'application native pour le support SFTP (client SSH/SFTP).
set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
dest="$root/.deps/ps5-ssh"
if [[ -f $dest/lib/libssh2.a && -f $dest/lib/libmbedcrypto.a && -f $dest/include/libssh2.h ]]; then
    exit 0
fi

sdk="$root/.deps/native/ps5-payload-sdk"
[[ -x $sdk/bin/prospero-cmake ]] || { echo "ps5-payload-sdk introuvable dans $sdk" >&2; exit 2; }
command -v curl >/dev/null || { echo "curl requis pour télécharger mbedTLS/libssh2" >&2; exit 2; }
command -v cmake >/dev/null || { echo "cmake requis pour compiler mbedTLS/libssh2" >&2; exit 2; }

downloads="$root/.deps/downloads"
work="$root/.deps/ssh-build"
mkdir -p "$downloads" "$work" "$dest/include" "$dest/lib"

fetch() {
    local url=$1 out=$2
    if [[ ! -s $out ]]; then
        local tmp="$out.part"
        rm -f "$tmp"
        curl -fsSL --retry 2 "$url" -o "$tmp"
        mv "$tmp" "$out"
    fi
}

MBEDTLS_VER=3.6.2
LIBSSH2_VER=1.11.1
fetch "https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-${MBEDTLS_VER}/mbedtls-${MBEDTLS_VER}.tar.bz2" \
      "$downloads/mbedtls-${MBEDTLS_VER}.tar.bz2"
fetch "https://www.libssh2.org/download/libssh2-${LIBSSH2_VER}.tar.gz" \
      "$downloads/libssh2-${LIBSSH2_VER}.tar.gz"

rm -rf "$work/mbedtls-${MBEDTLS_VER}" "$work/libssh2-${LIBSSH2_VER}"
tar -xjf "$downloads/mbedtls-${MBEDTLS_VER}.tar.bz2" -C "$work"
tar -xzf "$downloads/libssh2-${LIBSSH2_VER}.tar.gz" -C "$work"

# Config mbedTLS : entropie fournie par arc4random() de la PS5 via mbedtls_hardware_poll (sftp.c).
mbed_cfg="$work/mbedtls_config_ps5.h"
cp "$work/mbedtls-${MBEDTLS_VER}/include/mbedtls/mbedtls_config.h" "$mbed_cfg"
python3 - "$mbed_cfg" <<'PY'
import sys
from pathlib import Path
p = Path(sys.argv[1])
s = p.read_text()
s = s.replace('//#define MBEDTLS_ENTROPY_HARDWARE_ALT', '#define MBEDTLS_ENTROPY_HARDWARE_ALT')
if '#define MBEDTLS_ENTROPY_HARDWARE_ALT' not in s:
    s += '\n#define MBEDTLS_ENTROPY_HARDWARE_ALT\n'
p.write_text(s)
PY

export LLVM_CONFIG="${LLVM_CONFIG:-/usr/bin/llvm-config}"
export PS5_PAYLOAD_SDK="$sdk"

rm -rf "$work/mbedtls-build" "$work/libssh2-build"
"$sdk/bin/prospero-cmake" -S "$work/mbedtls-${MBEDTLS_VER}" -B "$work/mbedtls-build" \
    -DCMAKE_BUILD_TYPE=Release \
    -DENABLE_PROGRAMS=OFF -DENABLE_TESTING=OFF \
    -DUSE_SHARED_MBEDTLS_LIBRARY=OFF -DUSE_STATIC_MBEDTLS_LIBRARY=ON \
    -DMBEDTLS_CONFIG_FILE="$mbed_cfg" \
    -DCMAKE_C_FLAGS="-fno-stack-protector -fno-plt -O2" >/dev/null
cmake --build "$work/mbedtls-build" --target mbedcrypto -j"${BUILD_JOBS:-$(nproc)}" >/dev/null

rm -rf "$dest/include/mbedtls" "$dest/include/psa"
cp -a "$work/mbedtls-${MBEDTLS_VER}/include/mbedtls" "$dest/include/"
cp -a "$work/mbedtls-${MBEDTLS_VER}/include/psa" "$dest/include/" 2>/dev/null || true
cp "$mbed_cfg" "$dest/include/mbedtls/mbedtls_config.h"
cp "$work/mbedtls-build/library/libmbedcrypto.a" "$dest/lib/"
cp "$work/mbedtls-build/library/libmbedx509.a" "$dest/lib/" 2>/dev/null || true

"$sdk/bin/prospero-cmake" -S "$work/libssh2-${LIBSSH2_VER}" -B "$work/libssh2-build" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCRYPTO_BACKEND=mbedTLS \
    -DMBEDTLS_INCLUDE_DIR="$dest/include" \
    -DMBEDCRYPTO_LIBRARY="$dest/lib/libmbedcrypto.a" \
    -DMBEDTLS_LIBRARIES="$dest/lib/libmbedcrypto.a" \
    -DBUILD_SHARED_LIBS=OFF -DBUILD_STATIC_LIBS=ON \
    -DBUILD_EXAMPLES=OFF -DBUILD_TESTING=OFF \
    -DENABLE_ZLIB_COMPRESSION=OFF \
    -DCMAKE_C_FLAGS="-fno-stack-protector -fno-plt -O2" >/dev/null
cmake --build "$work/libssh2-build" --target libssh2_static -j"${BUILD_JOBS:-$(nproc)}" >/dev/null

cp "$work/libssh2-build/src/libssh2.a" "$dest/lib/"
cp "$work/libssh2-${LIBSSH2_VER}/include/"*.h "$dest/include/"
mkdir -p "$dest/licenses"
cp "$work/mbedtls-${MBEDTLS_VER}/LICENSE" "$dest/licenses/mbedtls.txt" 2>/dev/null || true
cp "$work/libssh2-${LIBSSH2_VER}/COPYING" "$dest/licenses/libssh2.txt" 2>/dev/null || true
echo "mbedTLS ${MBEDTLS_VER} + libssh2 ${LIBSSH2_VER} prets dans $dest"
