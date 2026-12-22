#!/usr/bin/env bash
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd -P)
action=${1:-}
node=${2:-}
lab=${LAB:-clab-fabric}
[[ $node =~ ^(leaf|spine)[0-9]+$ && $lab =~ ^[a-zA-Z0-9][a-zA-Z0-9_.-]*$ ]] ||
    { echo 'Expected one leafN or spineN and a valid LAB container prefix' >&2; exit 2; }
shift 2
case "$action" in
    deploy) [[ ${1:-} == --shadow ]] || { echo 'Only --shadow deployment is supported.' >&2; exit 2; }; shift ;;
    upgrade) ;;
    status|stop|rollback) [[ $# == 0 ]] || exit 2 ;;
    *) exit 2 ;;
esac
[[ $# -le 1 ]] || exit 2
id=$(docker inspect --type container --format '{{if .State.Running}}{{.Id}}{{end}}' "$lab-$node")
[[ $id =~ ^[a-f0-9]{64}$ ]] || { echo 'VS node not running' >&2; exit 1; }
helper="$root/tools/lab/sd-node.sh"
args=("$action")
if [[ $action == deploy || $action == upgrade ]]; then
    file=${1:-${BUNDLE:-}}
    if [[ -z $file ]]; then file=$(bash "$root/scripts/bundle-path.sh"); fi
    [[ -f $file && -r $file ]] || { echo 'Missing or unreadable bundle.' >&2; exit 1; }
    [[ $file == /* ]] || file=$PWD/$file
    expected=${SD_BUNDLE_SHA:-$(awk 'NR==1 {print $1}' "$file.sha256")}
    [[ $expected =~ ^[a-f0-9]{64}$ && $(sha256sum < "$file" | cut -c1-64) == "$expected" ]] ||
        { echo 'Expected bundle checksum is missing or incorrect.' >&2; exit 1; }
    target=/tmp/sd-$(python3 -c 'import secrets; print(secrets.token_hex(12))').tar.gz
    trap 'docker exec "$id" rm -f -- "$target" || echo "Check temporary upload $target on $node" >&2' EXIT
    docker cp -L "$file" "$id:$target"
    args+=("$target" "$expected")
fi
docker exec -i "$id" bash -s -- "${args[@]}" <"$helper"
