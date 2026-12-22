#!/usr/bin/env bash
# Two processes, two isolated Redis instances. The only state shared between
# the switches is the temporary checkpoint created by libsaivs itself.
set -euo pipefail
if (( $# )); then
    echo 'Usage: ./sd warm-probe  (local virtual SAI only)'
    [[ $# == 1 && ( $1 == --help || $1 == -h ) ]] && exit 0
    exit 2
fi
export SD_PROFILE=full
source "$(dirname "$0")/../../scripts/bootstrap/env.sh"
if ! (cd "$SD_PREFIX" && sha256sum --quiet -c complete); then
    echo 'Install the locked VS stack with ./install.sh before the probe.' >&2
    exit 1
fi
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
g++ -std=c++20 -Wall -Wextra -I"$SD_PREFIX/include/sai" -I"$SD_PREFIX/include" \
    "$SD_ROOT/tools/warm/probe.cpp" -o "$tmp/probe" -L"$SD_PREFIX/lib" -lsaivs -lswsscommon
export SD_TEST_VS_FILE="$tmp/checkpoint"
for phase in save restore; do
    SD_TEST_VS_PHASE="$phase" python3 -B "$SD_ROOT/tests/telemetry_db.py" --isolated-tests "$tmp/probe"
    [[ -s $SD_TEST_VS_FILE ]] || { echo 'Missing VS checkpoint' >&2; exit 1; }
done
echo "PASS: SAI VS $SAI_VERSION saved and recovered one route, verified deletion. No traffic or ASIC involved."
