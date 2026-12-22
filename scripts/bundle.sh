#!/usr/bin/env bash
# Runs inside the bookworm image: builds switch-driver for /opt/switch-driver
# with its own libswsscommon/libsaivs in lib/ (found through DT_RPATH
# $ORIGIN/../lib), runs the unit tests and packs dist/switch-driver-bookworm.tar.gz.
set -euo pipefail

BUILD=build-bookworm
STAGE=$BUILD/stage
PREFIX=/opt/switch-driver

cmake -S . -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DSD_BUNDLE=ON \
    -DCMAKE_INSTALL_PREFIX="$PREFIX" >/dev/null
cmake --build "$BUILD" -j"${JOBS:-4}"
ctest --test-dir "$BUILD" --output-on-failure --no-tests=error

rm -rf "$STAGE"
DESTDIR="$PWD/$STAGE" cmake --install "$BUILD" >/dev/null
mkdir -p "$STAGE$PREFIX/lib"
version=${SD_VERSION:-$(git -c safe.directory="$PWD" rev-parse --short=12 HEAD)}
[[ $version =~ ^[a-zA-Z0-9][a-zA-Z0-9_.-]{0,79}$ ]] || exit 2
printf '%s\n' "$version" >"$STAGE$PREFIX/VERSION"
cp -r /usr/share/swss "$STAGE$PREFIX/share/"
for lib in libswsscommon libsaivs libsaimeta libsaimetadata; do
    cp -a /usr/lib/$lib.so.0* "$STAGE$PREFIX/lib/"
done
# Not installed in docker-sonic-vs; libsaimeta needs it.
cp -a /usr/lib/x86_64-linux-gnu/libboost_serialization.so.1.74.0 "$STAGE$PREFIX/lib/"
# The libraries find each other through the same rpath.
for so in "$STAGE$PREFIX"/lib/*.so.0.0.0; do
    patchelf --force-rpath --set-rpath '$ORIGIN' "$so"
done

mkdir -p dist
tar -C "$STAGE" -czf dist/switch-driver-bookworm.tar.gz opt
(
    cd dist
    cp switch-driver-bookworm.tar.gz "switch-driver-bookworm-$version.tar.gz"
    sha256sum switch-driver-bookworm.tar.gz > switch-driver-bookworm.tar.gz.sha256
    sha256sum "switch-driver-bookworm-$version.tar.gz" > "switch-driver-bookworm-$version.tar.gz.sha256"
)
echo "bundle: dist/switch-driver-bookworm.tar.gz ($(du -h dist/switch-driver-bookworm.tar.gz | cut -f1))"
readelf -d "$STAGE$PREFIX/bin/switch-driver" | grep -E 'RPATH|RUNPATH'
