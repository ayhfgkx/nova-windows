#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
MAC="${NOVA_MACOS_DIR:-../nova-macos}"
REG="${NOVA_MARKET_REPO:-../nova-plugins}/registry.json"
T=$(mktemp -d -t nova-market)
trap 'rm -rf "$T"' EXIT
clang++ -std=c++17 -Iinclude -INovaPlugins NovaPlugins/NovaMarketplace.cpp \
  nova/tests/plugins/market_compat.cpp -o "$T/windows"
"$T/windows" "$REG"
swiftc -parse-as-library -module-cache-path "$T/cache" "$MAC/sources/NovaPlugins.swift" \
  "$MAC/NovaPluginsApp/MarketplaceClient.swift" nova/tests/plugins/market_compat.swift -o "$T/mac"
"$T/mac" "$REG"
echo 'PASS native market compatibility'
