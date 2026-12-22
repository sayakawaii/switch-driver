#!/usr/bin/env bash
# A stable entry point for the project CLI and CI.
set -euo pipefail
source "$(dirname "$0")/env.sh"
cmd=${1:-build}
if (( $# > 0 )); then shift; fi
case "$cmd" in
    exec) (( $# )) || { echo 'Usage: exec COMMAND [args...]' >&2; exit 2; }
          exec "$@" ;;
    build|test) ;;
    *) echo 'Usage: run.sh build|test [ctest options...]|exec COMMAND' >&2; exit 2 ;;
esac
# Never inherit an existing vendor-library or bundle build by accident.
if [[ -r $SD_BUILD/CMakeCache.txt ]] &&
    grep -qE '^SD_VENDOR_(SAI|ADAPTER):[^=]+=.+|^SD_BUNDLE:BOOL=ON' "$SD_BUILD/CMakeCache.txt"; then
    echo 'Choose a separate SD_BUILD directory for the development profile.' >&2
    exit 1
fi
if [[ $SD_PROFILE == lite ]]; then
    args=(-DSD_PORTABLE=ON)
else
    [[ -r $SD_PREFIX/complete ]] ||
        { echo 'Full dependencies unavailable. Run ./install.sh or use SD_PROFILE=lite.' >&2; exit 1; }
    args=(-DSD_PORTABLE=OFF "-DSAI_INCLUDE_DIR=$SD_PREFIX/include/sai"
          "-DSWSSCOMMON=$SD_PREFIX/lib/libswsscommon.so" "-DSAIVS=$SD_PREFIX/lib/libsaivs.so")
fi
cmake -S "$SD_ROOT" -B "$SD_BUILD" "${args[@]}"
cmake --build "$SD_BUILD" -j"$JOBS"
if [[ $cmd == test ]]; then
    ctest --test-dir "$SD_BUILD" --output-on-failure --no-tests=error "$@"
fi
