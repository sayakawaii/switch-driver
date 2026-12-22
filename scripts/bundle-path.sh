#!/usr/bin/env bash
# Resolve a bundle for this revision only. Parse and verify its exact filename,
# digest and embedded version before handing it to either Docker build.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd -P)
cd "$root"
version=$(git rev-parse --short=12 HEAD)
[[ -z $(git status --porcelain) ]] || version+="-local"
file="switch-driver-bookworm-$version.tar.gz"
cd "$root/dist"
if [[ ! -f $file || ! -f $file.sha256 ]]; then
    echo "Run ./sd package for $version first." >&2
    exit 1
fi
read -r want name <"$file.sha256"
[[ $name == "$file" && $want =~ ^[a-f0-9]{64}$ && $(sha256sum <"$file" | cut -c1-64) == "$want" ]] ||
    { echo 'Bundle digest mismatch' >&2; exit 1; }
[[ $(tar -xOzf "$file" opt/switch-driver/VERSION) == "$version" ]] ||
    { echo 'Bundle version mismatch' >&2; exit 1; }
printf '%s\n' "$root/dist/$file"
