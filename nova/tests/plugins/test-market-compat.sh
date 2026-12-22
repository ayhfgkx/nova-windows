#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
MAC="${NOVA_MACOS_DIR:-../nova-macos}"
REG="${NOVA_MARKET_REPO:-../nova-plugins}/registry.json"
T=$(mktemp -d -t nova-market)
trap 'rm -rf "$T"' EXIT
# Use the actual market records for the two reviewed archives. Add the
# negative capture_keys probe only to the temporary fixture.
python3 -B - "$REG" "$T/fixtures.json" <<'PY'
import json, sys
from pathlib import Path
registry, fixture = map(Path, sys.argv[1:])
ids = {"keymap-letter-cursor", "aux-code-hint"}
items = [p for p in json.loads(registry.read_text())["plugins"] if p["id"] in ids]
if len(items) != len(ids) or {p["id"] for p in items} != ids:
    raise ValueError("missing or duplicate desktop-tested plugin")
items.append({"id": "reject-capture", "compat": {**items[0]["compat"], "requires": ["navigation", "capture_keys"]}})
fixture.write_text(json.dumps({"plugins": items}), encoding="utf-8")
PY
clang++ -std=c++17 -Iinclude -INovaPlugins NovaPlugins/NovaMarketplace.cpp \
  nova/tests/plugins/market_compat.cpp -o "$T/windows"
"$T/windows" "$REG" "$T/fixtures.json"
swiftc -parse-as-library -module-cache-path "$T/cache" "$MAC/sources/NovaPlugins.swift" \
  "$MAC/NovaPluginsApp/MarketplaceClient.swift" nova/tests/plugins/market_compat.swift -o "$T/mac"
"$T/mac" "$REG" "$T/fixtures.json"
echo 'PASS native market compatibility'
