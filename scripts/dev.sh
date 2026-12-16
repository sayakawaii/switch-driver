#!/usr/bin/env bash
# Runs build / test / e2e inside the dev image, with the repo mounted at /work.
#   scripts/dev.sh image      build the dev image (needs proxy env if behind one)
#   scripts/dev.sh build      cmake + build into build/
#   scripts/dev.sh test       build, then ctest
#   scripts/dev.sh e2e        build, then tools/e2e/run.sh
#   scripts/dev.sh shell      interactive shell
set -euo pipefail

IMAGE=${SD_IMAGE:-switch-driver-dev:latest}
ROOT=$(cd "$(dirname "$0")/.." && pwd)

# Runs as root (redis and the SONiC db config live under /var/run), then hands
# build/ back to the calling user.
run() {
    docker run --rm -i $([ -t 0 ] && echo -t) -v "$ROOT":/work -w /work "$IMAGE" \
        bash -c "$1; rc=\$?; chown -R $(id -u):$(id -g) build 2>/dev/null; exit \$rc"
}

BUILD='cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug >/dev/null && cmake --build build'

case "${1:-build}" in
    image)
        docker build --build-arg http_proxy="${http_proxy:-}" --build-arg https_proxy="${https_proxy:-}" \
            -t "$IMAGE" "$ROOT/docker"
        ;;
    build) run "$BUILD" ;;
    test) run "$BUILD && cd build && ctest --output-on-failure" ;;
    e2e) run "$BUILD && tools/e2e/run.sh" ;;
    shell) run bash ;;
    *) sed -n '2,7p' "$0"; exit 2 ;;
esac
