#!/usr/bin/env bash
set -euo pipefail
if [[ $# != 4 ]]; then
    echo 'Usage: freej-musl-build.sh NEW_WORK ENGINE_WORK TARGET_CC TARGET_CXX' >&2
    exit 2
fi
repo=$(cd -- "$(dirname -- "$0")/.." && pwd -P)
sdk_identity=$(CC="$3" CXX="$4" python3 "$repo/tests/musl_inputs.py")
work=$(realpath -m -- "$1")
engine=$(realpath -- "$2")
compiler_bin=$(dirname -- "$(realpath -- "$3")")
sdk=$(realpath -- "$compiler_bin/../..")
triple=$("$3" -dumpmachine)
target=$sdk/$triple
bundle=$(realpath -- "${FREEJ_FREI0R_BUNDLE:?Set FREEJ_FREI0R_BUNDLE to the verified portable stage}")
build_testing=${FREEJ_MUSL_BUILD_TESTING:-OFF}
case "$build_testing" in
    ON|OFF) ;;
    *) echo 'FREEJ_MUSL_BUILD_TESTING must be ON or OFF' >&2; exit 2 ;;
esac
mkdir -- "$work"
printf '%s\n' "$sdk_identity" > "$work/target-inputs.json"
python3 "$repo/tests/test-frei0r-musl.py" "$bundle" "$engine" "$work/target-inputs.json"
cmake -S "$repo" -B "$work" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$sdk/gcc-musl/settings.cmake" \
    -DARCH="$triple" -DTOOLCHAIN_PREFIX="$sdk/gcc-musl" -DTARGET_PREFIX="$target" \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
    -DCMAKE_INSTALL_LIBDIR=lib -DFREEJ_BUILD_VERSION="${FREEJ_BUILD_VERSION:-}" \
    -DFREEJ_NATIVE_PROFILE=static -DFREEJ_MOZJS_STAGE="$engine/stage" \
    -DFREEJ_NATIVE_SDK="$target" -DFREEJ_FREI0R_BUNDLE="$bundle" \
    -DBUILD_TESTING="$build_testing"
if [[ $build_testing == OFF ]]; then
    set -- --target freej
else
    set --
fi
cmake --build "$work" --parallel "${FREEJ_CI_JOBS:-4}" "$@"
