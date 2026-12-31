#!/bin/bash
# Match build.bat staging, without touching an existing librime checkout.
set -euo pipefail
cd "$(dirname "$0")/../../.."
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
src="${NOVA_MACOS_DIR:-../nova-macos}/nova-lm"
dest="$T/plugins/nova-lm"
mkdir -p "$dest"
cp "$src"/{nova_lm.cc,tree_lm.h,tree_lm_iface.h,beam_policy.h,mixed_tokenizer.h,nova_context_helpers.h} "$dest/"
cp "$src/build-win.cmake" "$dest/CMakeLists.txt"
patch="$PWD/nova/win-setup/patches/nova-lm-gpu-backend.patch"
(cd "$T"; git apply --directory=plugins/nova-lm --check "$patch")
