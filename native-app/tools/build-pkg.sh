#!/usr/bin/env bash
# ps5-homebrew-ui - Package the staged showcase app with the ps5-pkgkit deps.json pins.
# Copyright (C) 2026 BlackBearReloaded
# SPDX-License-Identifier: GPL-3.0-or-later

set -euo pipefail
cd -- "$(dirname -- "$0")/.."
title=$(python3 -c 'import json; print(json.load(open("sce_sys/param.json"))["titleId"])')
[[ $title =~ ^PPSA[0-9]{5}$ ]]
test -s "dist/$title.zip"
# The wheel deps.json pins; tools/deps.py checks its SHA-256 before pip sees it.
wheel=$(python3 tools/deps.py fetch --print ps5-pkgkit)
kit=".deps/ps5-pkgkit-$(python3 tools/deps.py get ps5-pkgkit version)"
python3 -m venv "$kit"
"$kit/bin/python" -m pip install --quiet --no-index --no-deps "$wheel"
# Layout Kraken par defaut (ne PAS passer --stored : CE-100022-5 sur 4.xx).
"$kit/bin/ps5-pkgkit" build "dist/$title" -o "dist/$title.pkg" \
    --firmware 4.00 --size-firmware 4.00
"$kit/bin/ps5-pkgkit" verify "dist/$title.pkg"
(cd dist && sha256sum "$title.pkg" > "$title.pkg.sha256" && sha256sum "$title.zip" > SHA256SUMS)
