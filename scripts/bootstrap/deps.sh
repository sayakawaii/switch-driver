#!/usr/bin/env bash
# Build locked sources as the current user. No writes to /usr or to a SONiC node.
set -euo pipefail
export SD_PROFILE=full
source "$(dirname "$0")/env.sh"
case "$SD_CACHE" in
    /*) ;;
    *) echo 'SD_CACHE must be an absolute path' >&2; exit 2 ;;
esac
if [[ ! $SD_CACHE =~ ^[a-zA-Z0-9_./+-]+$ || $SD_CACHE = /mnt/[a-zA-Z]/* ]]; then
    echo 'Use a Linux cache path without spaces, e.g. SD_CACHE=$HOME/.cache/switch-driver' >&2
    exit 2
fi
mkdir -p "$SD_CACHE/src" "$SD_PREFIX"/{include/sai,include/swss,lib,share/swss}
exec 9>"$SD_CACHE/install.lock"
flock 9
cd "$SD_CACHE"
valid_stage() {
    # A copied prefix may contain valid files but refer to another user's Lua
    # path. Move the source cache between machines instead of the binaries.
    [[ -f $SD_PREFIX/$1 ]] &&
        (cd "$SD_PREFIX" && sha256sum --quiet -c "$1") &&
        grep -aFq "$SD_PREFIX/share/swss/" "$SD_PREFIX/lib/libswsscommon.so"
}
if valid_stage complete; then
    echo "Reusing verified VS dependencies in $SD_PREFIX"
    exit 0
fi
# Fetch only the requested commits. A mirror may override the GitHub base URL.
fetch() {
    local path=$1 sha=$2 cache="$SD_CACHE/src/${1##*/}.git"
    [[ -d $cache ]] || git init -q --bare "$cache"
    if ! git -C "$cache" cat-file -e "$sha^{commit}" 2>/dev/null; then
        if [[ ${SD_OFFLINE:-0} == 1 ]]; then
            echo "Offline source missing: $path $sha ($cache)" >&2
            exit 1
        fi
        local attempt
        for attempt in 1 2 3; do
            git -C "$cache" fetch -q --no-tags --depth 1 "${SD_GIT_BASE:-https://github.com}/$path.git" "$sha" && break
            sleep "$attempt"
        done
    fi
    git -C "$cache" cat-file -e "$sha^{commit}" || { echo "Cannot fetch $path $sha" >&2; exit 1; }
    git -C "$cache" update-ref "refs/heads/locked-$sha" "$sha"
}
fetch sonic-net/sonic-swss-common "$SWSS_COMMON_SHA"
fetch sonic-net/sonic-sairedis "$SAIREDIS_SHA"
fetch opencomputeproject/SAI "$SAI_SHA"
[[ $(git -C "$SD_CACHE/src/sonic-sairedis.git" rev-parse "$SAIREDIS_SHA:SAI") == "$SAI_SHA" ]] ||
    { echo 'SAI pin differs from sonic-sairedis submodule' >&2; exit 1; }

# Build working trees are disposable. Never patch upstream files in the source cache.
tmp=$(mktemp -d "$SD_CACHE/compile.XXXXXXXX")
trap 'rm -rf -- "$tmp"' EXIT
checkout() {
    local name=$1 target=$2 sha=$3
    git init -q "$target"
    git -C "$target" fetch -q --no-tags --depth 1 "$SD_CACHE/src/$name.git" "refs/heads/locked-$sha"
    git -C "$target" -c core.autocrlf=false checkout -q --detach "$sha"
}
export CXXFLAGS="-O0 -g0" CFLAGS="-O0 -g0"
export MAKEFLAGS='-s V=0'
export CPPFLAGS="-I$SD_PREFIX/include ${CPPFLAGS:-}"
export LDFLAGS="-L$SD_PREFIX/lib ${LDFLAGS:-}"
build_common() {
    checkout sonic-swss-common "$tmp/common" "$SWSS_COMMON_SHA"
    cd "$tmp/common"
    # Upstream compiles an absolute Lua directory into this header. Point the
    # private libswsscommon at its own matching scripts, even on a SONiC host.
    grep -q '"/usr/share/swss/"' common/redisapi.h
    sed -i "s@\"/usr/share/swss/\"@\"$SD_PREFIX/share/swss/\"@g" common/redisapi.h
    bash ./autogen.sh
    ./configure --prefix="$SD_PREFIX" --disable-yangmodules --disable-python2 --disable-static
    make common/cfg_schema.h
    make -j"$JOBS" common/libswsscommon.la
    make install-libLTLIBRARIES
    cp common/*.h "$SD_PREFIX/include/swss/"
    find common -maxdepth 1 -name '*.hpp' -exec cp -t "$SD_PREFIX/include/swss/" {} +
    cp common/*.lua "$SD_PREFIX/share/swss/"
}
build_vs() {
    checkout sonic-sairedis "$tmp/sairedis" "$SAIREDIS_SHA"
    cd "$tmp/sairedis"
    checkout SAI "$tmp/sairedis/SAI" "$SAI_SHA"
    test "$(awk '/^#define SAI_(MAJOR|MINOR|REVISION) / {print $3}' SAI/inc/saiversion.h | paste -sd.)" = "$SAI_VERSION"
    cp SAI/inc/*.h SAI/experimental/*.h "$SD_PREFIX/include/sai/"
    bash ./autogen.sh
    ./configure --prefix="$SD_PREFIX" --with-sai=vs --disable-syncd --disable-python2 --disable-static \
        --with-swss-common-inc="$SD_PREFIX/include/swss" --with-swss-common-lib="$SD_PREFIX/lib"
    # Skip upstream's English spelling check. All metadata is still generated.
    make -C SAI/meta xml saiattrversion.h
    (cd SAI/meta && perl -I. parse.pl -A)
    make -j"$JOBS" -C meta libsaimetadata.la
    make -j"$JOBS" -C meta libsaimeta.la
    make -C meta install-libLTLIBRARIES
    make -j"$JOBS" -C vslib libsaivs.la
    make -C vslib install-libLTLIBRARIES
}
if ! valid_stage common.complete; then
    echo "Building libswsscommon with local Lua scripts ($JOBS jobs)"
    build_common
    cd "$SD_PREFIX"
    sha256sum lib/libswsscommon.so include/swss/*.h share/swss/*.lua > common.tmp
    mv -f common.tmp common.complete
fi
echo "Building libsaivs and SAI $SAI_VERSION"
build_vs
cd "$SD_PREFIX"
sha256sum lib/{libsaivs,libswsscommon,libsaimetadata,libsaimeta}.so include/sai/*.h include/swss/*.h share/swss/*.lua > complete.tmp
mv -f complete.tmp complete
valid_stage complete
echo "Verified VS stack installed in $SD_PREFIX"
