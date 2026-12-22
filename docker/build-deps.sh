#!/usr/bin/env bash
# Builds SAI headers, libswsscommon and libsaivs from source into /usr.
# Existing checkouts under /src and already-installed libraries are reused.
set -euo pipefail
export MAKEFLAGS="-s V=0"

JOBS=${JOBS:-4}
mkdir -p /src && cd /src

fetch() {
    local dir=$1 repo=$2 sha=$3
    git init -q "$dir"
    for i in 1 2 3; do
        git -C "$dir" -c http.version=HTTP/1.1 fetch --no-tags --depth 1 "https://github.com/$repo.git" "$sha" && break
        sleep "$i"
    done
    git -C "$dir" checkout -q --detach "$sha"
}
fetch sonic-swss-common sonic-net/sonic-swss-common "$SWSS_COMMON_SHA"
fetch sonic-sairedis sonic-net/sonic-sairedis "$SAIREDIS_SHA"
fetch sonic-sairedis/SAI opencomputeproject/SAI "$(git -C sonic-sairedis rev-parse HEAD:SAI)"

mkdir -p /usr/include/sai
cp sonic-sairedis/SAI/inc/*.h sonic-sairedis/SAI/experimental/*.h /usr/include/sai/

if [ ! -e /usr/lib/libswsscommon.so ]; then
    cd /src/sonic-swss-common
    ./autogen.sh
    ./configure --prefix=/usr --disable-yangmodules --disable-python2
    make common/cfg_schema.h
    make -j"${JOBS}" common/libswsscommon.la
    make install-libLTLIBRARIES
    mkdir -p /usr/include/swss
    cp common/*.h /usr/include/swss/
    cp common/*.hpp /usr/include/swss/ 2>/dev/null || true
    mkdir -p /usr/share/swss
    cp common/*.lua /usr/share/swss/
    ldconfig
fi

cd /src/sonic-sairedis
./autogen.sh
./configure --prefix=/usr --with-sai=vs --disable-syncd --disable-python2 \
    --with-swss-common-inc=/usr/include/swss --with-swss-common-lib=/usr/lib
make -C SAI/meta xml saiattrversion.h
(cd SAI/meta && perl -I. parse.pl -A)
make -j"${JOBS}" -C meta libsaimetadata.la
make -j"${JOBS}" -C meta libsaimeta.la
make -C meta install-libLTLIBRARIES
make -j"${JOBS}" -C vslib libsaivs.la
make -C vslib install-libLTLIBRARIES
ldconfig

ls -l /usr/lib/libsaivs.so* /usr/lib/libswsscommon.so* /usr/include/sai/sai.h
