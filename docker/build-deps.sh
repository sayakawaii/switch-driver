#!/usr/bin/env bash
# Builds SAI headers, libswsscommon and libsaivs from source into /usr.
# Existing checkouts under /src and already-installed libraries are reused.
set -euo pipefail
export MAKEFLAGS="-s V=0"

JOBS=$(nproc)
mkdir -p /src && cd /src

for repo in sonic-swss-common sonic-sairedis; do
    [ -d "$repo" ] || git clone "https://github.com/sonic-net/$repo.git"
done
git -C sonic-swss-common checkout -q "${SWSS_COMMON_SHA}"
git -C sonic-sairedis checkout -q "${SAIREDIS_SHA}"
git -C sonic-sairedis submodule update --init SAI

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
make -C meta saimeta-gen
make -j"${JOBS}" -C meta libsaimetadata.la
make -j"${JOBS}" -C meta libsaimeta.la
make -C meta install-libLTLIBRARIES
make -j"${JOBS}" -C vslib libsaivs.la
make -C vslib install-libLTLIBRARIES
ldconfig

ls -l /usr/lib/libsaivs.so* /usr/lib/libswsscommon.so* /usr/include/sai/sai.h
