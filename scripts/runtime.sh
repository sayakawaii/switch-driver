#!/usr/bin/env bash
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd -P)
cd "$root"
version=$(git rev-parse --short=12 HEAD)
[[ -z $(git status --porcelain) ]] || version+="-local"
file=$(bash scripts/bundle-path.sh)
ctx=$(mktemp -d)
trap 'rm -rf -- "$ctx"' EXIT
cp "$file" "$ctx/bundle.tar.gz"
cp docker/entrypoint.sh "$ctx/"
docker build --network="${SD_BUILD_NETWORK:-default}" -f docker/Dockerfile.runtime \
    -t "$1" --build-arg VERSION="$version" --build-arg BUNDLE_SHA="$(sha256sum < "$ctx/bundle.tar.gz" | cut -d' ' -f1)" "$ctx"
docker run --rm --network none --read-only "$1" version
