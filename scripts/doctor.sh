#!/usr/bin/env bash
# Read-only local preflight. A missing kit or image should not hide build success.
set -euo pipefail
lab=0
for arg in "$@"; do
    case "$arg" in
        --full|--lite) SD_PROFILE=${arg#--} ;;
        --lab) lab=1 ;;
        --help|-h) echo 'Usage: ./sd doctor [--full|--lite] [--lab]'; exit 0 ;;
        *) echo "Unknown doctor option: $arg" >&2; exit 2 ;;
    esac
done
source "$(dirname "$0")/bootstrap/env.sh"
failed=0
check() {
    local label=$1
    shift
    if "$@" >/dev/null 2>&1; then
        printf '[ok] %s\n' "$label"
    else
        printf '[missing] %s\n' "$label" >&2
        failed=1
    fi
}
echo "Platform: $(uname -srmo)"
echo "Build: $SD_PROFILE at $SD_BUILD"
for cmd in git cmake ctest g++ python3; do check "$cmd" command -v "$cmd"; done
check 'UDP loopback IPv4 and IPv6' python3 -c '
import socket
for family,addr in ((socket.AF_INET,"127.0.0.1"),(socket.AF_INET6,"::1")):
    with socket.socket(family,socket.SOCK_DGRAM) as sock:
        sock.bind((addr,0))
'
check sd-exporter test -x "$SD_BUILD/sd-exporter"
check sd_unit_tests test -x "$SD_BUILD/sd_unit_tests"
if [[ $SD_PROFILE == full ]]; then
    verify_stack() { (cd "$SD_PREFIX" && sha256sum --quiet -c complete); }
    check "SWSS and VS dependencies (SAI $SAI_VERSION)" verify_stack
    check redis-server redis-server --version
    check redis-cli redis-cli --version
    check switch-driver "$SD_BUILD/switch-driver" --help
    check sd-appl-write test -x "$SD_BUILD/sd-appl-write"
    check sd-route-status python3 "$SD_ROOT/tools/route_status.py" --help
fi
if command -v gh >/dev/null; then
    gh --version | sed -n '1p'
else
    echo '[optional] GitHub CLI absent. Add --with-gh to install.sh if needed.'
fi
if (( lab )); then
    echo "Lab preflight only. No deployment."
    check 'containerlab CLI' command -v containerlab
    check 'Docker CLI' command -v docker
    check 'PyYAML' python3 -c 'import yaml'
    kit=${KIT:-$HOME/sonic-fabric-lab}
    base=${SD_VS_BASE:-docker-sonic-vs:202511}
    if [[ ! -x $kit/labctl || ! -r $kit/topology/fabric/fabric.clab.yml ]]; then
        echo "[pending] Set KIT to a provisioned Fabric Lab kit (checked $kit)."
    fi
    if ! timeout 10s docker info >/dev/null 2>&1; then
        echo '[pending] Start the WSL Docker integration or daemon and verify access with docker info.'
    elif ! timeout 10s docker image inspect "$base" >/dev/null 2>&1; then
        echo "[pending] Import your SONiC VS base image and set SD_VS_BASE (checked $base)."
    fi
fi
exit "$failed"
