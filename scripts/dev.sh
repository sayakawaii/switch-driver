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

# Return ownership of the build output to the caller even after test failures.
run() {
    local image=$1 cmd=$2
    docker run --rm -i $([ -t 0 ] && echo -t) --network none -e JOBS="${JOBS:-4}" \
        -e SD_VERSION="${SD_VERSION:-}" -v "$ROOT":/work -w /work "$image" \
        bash -c "$cmd; rc=\$?; chown -R $(id -u):$(id -g) build build-bookworm dist 2>/dev/null; exit \$rc"
}

BUILD='cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug >/dev/null && cmake --build build'

case "${1:-build}" in
    image|image-bookworm)
        [ "$1" = image ] && { img=$IMAGE; file=Dockerfile; } || { img=$BOOKWORM_IMAGE; file=Dockerfile.bookworm; }
        docker build --network="${SD_BUILD_NETWORK:-default}" \
            --build-arg http_proxy="${http_proxy:-}" --build-arg https_proxy="${https_proxy:-}" \
            -t "$img" -f "$ROOT/docker/$file" "$ROOT/docker"
        ;;
    build) run "$IMAGE" "$BUILD" ;;
    test) run "$IMAGE" "$BUILD && cd build && ctest --output-on-failure" ;;
    e2e) run "$IMAGE" "$BUILD && tools/e2e/run.sh" ;;
    shell) run "$IMAGE" bash ;;
    bundle)
        if [[ -z ${SD_VERSION:-} ]]; then
            SD_VERSION=$(git -C "$ROOT" rev-parse --short=12 HEAD)
            if [[ -n $(git -C "$ROOT" status --porcelain) ]]; then SD_VERSION+="-local"; fi
        fi
        run "$BOOKWORM_IMAGE" "bash scripts/bundle.sh" ;;
    bundle-check)
        vs=${2:-docker-sonic-vs:202511}
        file=$(bash "$ROOT/scripts/bundle-path.sh")
        docker run --network none --rm -v "$file":/bundle.tar.gz:ro --entrypoint bash "$vs" -c '
            set -e
            tar -C / -xzf /bundle.tar.gz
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
        file=$(bash "$ROOT/scripts/bundle-path.sh")
        cp "$file" "$ctx/switch-driver-bookworm.tar.gz"
        cp "$ROOT"/tools/sonic-vs/{Dockerfile,sd-orchagent.sh,sd-syncd.sh} "$ctx/"
        docker build --network none --build-arg BASE="$base" -t "$tag" "$ctx"
        ;;
    *) sed -n '2,15p' "$0"; exit 2 ;;
esac
