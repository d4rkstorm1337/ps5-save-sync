#!/usr/bin/env bash
# Aperçu PC de l'explorateur : arbre de démonstration + snapshots PNG.
# usage: tools/explorer-preview.sh [dossier-fixture] [dossier-sortie]
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
fixture=${1:-/tmp/ps5-explorer-demo}
output=${2:-$root/build/snapshots}
bash "$root/tools/make-explorer-fixture.sh" "$fixture" >/dev/null

font_dir=""
if command -v fc-match >/dev/null 2>&1; then
    font=$(fc-match -f '%{file}' 'Noto Sans' 2>/dev/null || true)
    if [[ -n $font && -f $font ]]; then
        font_dir=$(mktemp -d)
        cp "$font" "$font_dir/SST-Medium.otf"
        export HUI_FONT_DIR="$font_dir"
    fi
fi
cleanup() { [[ -n $font_dir ]] && rm -rf -- "$font_dir"; }
trap cleanup EXIT

cd "$root"
PS5_EXPLORER_ROOT="$fixture" USE_CCACHE="${USE_CCACHE:-0}" \
    bash "$root/tools/host-snapshots.sh" "$output" explorer
printf 'Snapshots : %s/01-explorer-*.png\n' "$output"
