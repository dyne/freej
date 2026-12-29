#!/usr/bin/env bash
# Build the browser reactor and assemble the standalone web/Node package.
set -euo pipefail

[[ $# == 2 ]] || { echo "Usage: $0 NEW_WORK_DIRECTORY PACKAGE_DIRECTORY" >&2; exit 2; }
repo=$(cd -- "$(dirname -- "$0")/.." && pwd -P)
work=$(realpath -m -- "$1")
out=$(realpath -m -- "$2")
source "$repo/tests/mozjs-inputs.sh"

mkdir -- "$work"
mkdir -- "$work/gh-cache"
export XDG_CACHE_HOME="$work/gh-cache"
engine=$work/engine
# This build consumes the C/C++ SDK. The Rust target library in the same lock
# belongs to the upstream SpiderMonkey producer.
awk '$2 ~ /\/wasi-sdk-.*\.tar\.gz$/ { print; exit }' "$repo/tests/mozjs-probe/wasi.lock" > "$work/sdk.lock"
# A recipe change has no published SDK until the master producer runs.
# Only an absent release permits a local source build. Never mask failed
# downloads, attestations or manifest checks.
if python3 -B "$repo/tests/mozjs_wasi_sdk.py" fetch "$engine"; then
    sdk=$work/sdk
    mkdir -- "$work/inputs" "$sdk"
    mozjs_inputs "$work/sdk.lock" gnu "$work/inputs" "${FREEJ_MOZJS_DOWNLOAD_CACHE:-}"
    tar -xf "$work"/inputs/wasi-sdk-*.tar.gz -C "$sdk" --strip-components=1
else
    status=$?
    if [[ $status != 3 ]]; then exit "$status"; fi
    producer="$work/producer"
    bash "$repo/tests/mozjs-wasi-build.sh" "$producer"
    sdk=$producer/toolchain/wasi-sdk
    python3 -B "$repo/tests/mozjs_wasi_sdk.py" pack "$producer/source" "$producer/obj" \
        "$sdk" "$producer/stage" "$work/engine.tar.xz"
    python3 -B "$repo/tests/mozjs_wasi_sdk.py" unpack "$work/engine.tar.xz" "$engine"
fi
bash "$repo/tests/mozjs-wasi-smoke.sh" "$sdk" "$engine" "$work/smoke"
bash "$repo/scripts/build-wasi-web.sh" "$sdk" "$engine" "$work/smoke" "$work/freej-web.wasm"
node --disable-warning=ExperimentalWarning "$repo/website/live/package.mjs" "$work/freej-web.wasm" "$out"

mkdir -- "$out/licenses"
cmake --install "$work/smoke/web" --prefix "$out" --component lunasvg-notices
cp -R -- "$engine/share/licenses/mozjs" "$out/licenses/"
cp -- "$repo/tests/mozjs-probe/"{lean.options,no-wasm.patch} "$out/licenses/mozjs/"
cp -- "$work/smoke/source/COPYING" "$out/licenses/frei0r-COPYING"
cp -- "$work/smoke/graphics/cairo/COPYING" "$out/licenses/cairo-COPYING"
cp -- "$work/smoke/graphics/cairo/COPYING-LGPL-2.1" "$out/licenses/"
cp -- "$work/smoke/graphics/cairo/COPYING-MPL-1.1" "$out/licenses/"
cp -- "$work/smoke/graphics/pixman/COPYING" "$out/licenses/pixman-COPYING"
cp -- "$work/smoke/graphics/gavl/COPYING" "$out/licenses/gavl-COPYING"
cp -- "$repo/tests/native-ci.lock" "$repo/tests/wasi-graphics.lock" "$work/sdk.lock" "$out/licenses/"
