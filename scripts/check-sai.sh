#!/usr/bin/env bash
# This never loads the supplied ABI or attempts to run a chip driver.
set -euo pipefail
source "$(dirname "$0")/bootstrap/env.sh"
sha=23d8579cd02327b6cc99df174a72395b8fa3af64
if [[ $# == 0 ]]; then
    base=$SD_CACHE/compat/sai-$sha
    if [[ ! -d $base/.git ]]; then
        mkdir -p "$base"
        git init -q "$base"
    fi
    if ! git -C "$base" cat-file -e "$sha^{commit}" 2>/dev/null; then
        [[ ${SD_OFFLINE:-0} == 0 ]] || { echo 'Missing SAI checkout in offline cache.' >&2; exit 1; }
        git -C "$base" fetch --depth 1 "${SD_GIT_BASE:-https://github.com}/opencomputeproject/SAI.git" "$sha"
    fi
    git -C "$base" checkout -q --detach "$sha"
    git -C "$base" diff --quiet HEAD || { echo 'SAI cache contains edits.' >&2; exit 1; }
    set -- "$base/inc"
fi
inc=$(cd "$1" && pwd -P)
version=$(awk '/^#define SAI_(MAJOR|MINOR|REVISION) / {print $3}' "$inc/saiversion.h" | paste -sd.)
echo "Target headers $version"
[[ $version == 1.16.1 ]] || { echo "Expected the team's SAI 1.16.1 headers" >&2; exit 2; }
[[ $SD_PROFILE == full && -f $SD_PREFIX/complete ]] || { echo 'Run ./install.sh first.' >&2; exit 1; }
build=$SD_BUILD-compat-$(printf '%s' "$inc" | sha256sum | cut -c1-12)
cmake -S "$SD_ROOT" -B "$build" -DSD_PORTABLE=ON -DSAI_INCLUDE_DIR="$inc"
cmake --build "$build" -j"$JOBS"
ctest --test-dir "$build" --output-on-failure
cd "$SD_ROOT"
# Link every production translation unit without ever substituting a VS
# library compiled with different headers. The mock deliberately differs by
# one revision so the production ABI check has to reject it.
mock="$build/vendor-test"
mkdir -p "$mock"
g++ -std=c++20 -fPIC -shared -I"$inc" -I"$inc/../experimental" tests/vendor_stub.cpp -o "$mock/libsai_test.so"
cmake -S "$SD_ROOT" -B "$mock" -DSAI_INCLUDE_DIR="$inc" -DSD_VENDOR_SAI="$mock/libsai_test.so" \
    -DSWSSCOMMON="$SD_PREFIX/lib/libswsscommon.so"
cmake --build "$mock" --target switch-driver -j"$JOBS"
python3 -B tests/vendor_check.py "$mock/switch-driver"
echo "Header and guard checks passed. No physical vendor library or hardware exercised."
