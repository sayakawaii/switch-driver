#!/usr/bin/env bash
# Runs build / test / e2e inside the dev image, with the repo mounted at /work.
#   scripts/dev.sh image           build the dev image (needs proxy env if behind one)
#   scripts/dev.sh build           cmake + build into build/
#   scripts/dev.sh test            build, then ctest
#   scripts/dev.sh e2e             build, then tools/e2e/run.sh
#   scripts/dev.sh shell           interactive shell
#   scripts/dev.sh image-bookworm  build the Debian 12 image used for the bundle
#   scripts/dev.sh bundle          build dist/switch-driver-bookworm.tar.gz in it
#   scripts/dev.sh bundle-check [IMAGE]
#                                  unpack the bundle in a SONiC VS image and check
#                                  which libraries it resolves
#   scripts/dev.sh image-vs [BASE] [TAG]
#                                  docker-sonic-vs:sd = BASE + bundle, switch-driver
#                                  replaces orchagent/syncd (tools/sonic-vs)
set -euo pipefail

IMAGE=${SD_IMAGE:-switch-driver-dev:latest}
BOOKWORM_IMAGE=${SD_BOOKWORM_IMAGE:-switch-driver-bookworm:latest}
ROOT=$(cd "$(dirname "$0")/.." && pwd)

# Runs as root (redis and the SONiC db config live under /var/run), then hands
# the build output back to the calling user.
run() {
    local image=$1 cmd=$2
    docker run --rm -i $([ -t 0 ] && echo -t) -v "$ROOT":/work -w /work "$image" \
        bash -c "$cmd; rc=\$?; chown -R $(id -u):$(id -g) build build-bookworm dist 2>/dev/null; exit \$rc"
}

BUILD='cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug >/dev/null && cmake --build build'

case "${1:-build}" in
    image|image-bookworm)
        [ "$1" = image ] && { img=$IMAGE; file=Dockerfile; } || { img=$BOOKWORM_IMAGE; file=Dockerfile.bookworm; }
        docker build --build-arg http_proxy="${http_proxy:-}" --build-arg https_proxy="${https_proxy:-}" \
            -t "$img" -f "$ROOT/docker/$file" "$ROOT/docker"
        ;;
    build) run "$IMAGE" "$BUILD" ;;
    test) run "$IMAGE" "$BUILD && cd build && ctest --output-on-failure" ;;
    e2e) run "$IMAGE" "$BUILD && tools/e2e/run.sh" ;;
    shell) run "$IMAGE" bash ;;
    bundle) run "$BOOKWORM_IMAGE" "scripts/bundle.sh" ;;
    bundle-check)
        vs=${2:-docker-sonic-vs:202511}
        docker run --rm -v "$ROOT/dist":/dist:ro --entrypoint bash "$vs" -c '
            set -e
            tar -C / -xzf /dist/switch-driver-bookworm.tar.gz
            echo "== $(cat /etc/debian_version) $(grep build_version /etc/sonic/sonic_version.yml)"
            out=$(ldd /opt/switch-driver/bin/switch-driver)
            echo "$out" | grep -E "swsscommon|sai|boost|hiredis|zmq|nl-|not found"
            if echo "$out" | grep -q "not found"; then echo "FAIL: unresolved libraries"; exit 1; fi
            for l in libswsscommon libsaivs libsaimeta libsaimetadata libboost_serialization; do
                echo "$out" | grep "$l.so" | grep -qE "/opt/switch-driver/(bin/\.\./)?lib/" ||
                    { echo "FAIL: $l not from the bundle"; exit 1; }
            done
            /opt/switch-driver/bin/switch-driver --help 2>&1 | head -1
            echo "PASS: bundle libraries resolve to /opt/switch-driver/lib"'
        ;;
    image-vs)
        base=${2:-docker-sonic-vs:202511}
        tag=${3:-docker-sonic-vs:sd}
        ctx=$(mktemp -d)
        trap 'rm -rf "$ctx"' EXIT
        cp "$ROOT/dist/switch-driver-bookworm.tar.gz" "$ROOT"/tools/sonic-vs/{Dockerfile,sd-orchagent.sh,sd-syncd.sh} "$ctx/"
        docker build --build-arg BASE="$base" -t "$tag" "$ctx"
        ;;
    *) sed -n '2,15p' "$0"; exit 2 ;;
esac
