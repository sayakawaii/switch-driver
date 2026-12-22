#!/usr/bin/env bash
# Configure a local development checkout. Never changes lab nodes or logs in.
set -euo pipefail
usage() {
    cat <<'HELP'
Usage: ./install.sh [--full | --lite] [--with-gh] [--lab] [options]
  --full      Build pinned SWSS + SAI VS, driver, exporters and tests (default)
  --lite      Portable unit + UDP tests and exporter, no switch-driver binary
  --with-gh   Install GitHub CLI if absent. Login stays interactive and optional.
  --lab       Add Docker and containerlab, preflight KIT and SD_VS_BASE only
  --no-apt    Use already installed system packages, no sudo
  --offline   No APT or network fetch, use cached dependencies or Git objects
  --no-test   Build only, skip CTest
  --dry-run   Print the plan without making changes
Defaults: Ubuntu 22.04 x86_64, WSL2 or native. Run from your normal account.
Environment: JOBS, SD_CACHE, SD_BUILD, SD_GIT_BASE, KIT, SD_VS_BASE.
HELP
}
profile=
export SD_WITH_GH=0 SD_LAB=0 SD_NO_APT=0 SD_OFFLINE=0 SD_DRY_RUN=0
action='test'
for arg in "$@"; do
    case "$arg" in
        --help|-h) usage; exit 0 ;;
        --lite|--full)
            [[ -z $profile || $profile == "${arg#--}" ]] || { usage >&2; exit 2; }
            profile=${arg#--} ;;
        --with-gh) SD_WITH_GH=1 ;;
        --lab) SD_LAB=1 ;;
        --no-apt) SD_NO_APT=1 ;;
        --offline) SD_NO_APT=1; SD_OFFLINE=1 ;;
        --no-test) action=build ;;
        --dry-run) SD_DRY_RUN=1 ;;
        *) echo "Unknown option: $arg" >&2; usage >&2; exit 2 ;;
    esac
done
export SD_PROFILE=${profile:-full}
if [[ $SD_LAB == 1 && $SD_PROFILE == lite ]]; then
    echo 'The lab profile requires a full driver build.' >&2
    exit 2
fi
source "$(dirname "$0")/scripts/bootstrap/env.sh"
printf 'Profile: %s | Jobs: %s | Build: %s\n' "$SD_PROFILE" "$JOBS" "$SD_BUILD"
if [[ $SD_PROFILE == full ]]; then
    printf 'VS SAI: %s (%s) | Cache: %s\n' "$SAI_VERSION" "$SAI_SHA" "$SD_CACHE"
fi
if [[ $SD_DRY_RUN == 1 ]]; then
    bash "$SD_ROOT/scripts/bootstrap/packages.sh"
    echo "Action: $action, then doctor"
    exit 0
fi
if [[ $SD_NO_APT == 0 ]]; then
    source /etc/os-release
    if [[ $ID != ubuntu || $VERSION_ID != 22.04 || $(uname -m) != x86_64 ]]; then
        echo "Automatic package installation targets Ubuntu 22.04 amd64. Use --no-apt with provisioned packages elsewhere." >&2
        exit 1
    fi
fi
if [[ $SD_ROOT = /mnt/[a-zA-Z]/* ]]; then
    echo 'Hint: a checkout under ~/projects on the WSL filesystem builds faster.'
fi
mkdir -p "$SD_ROOT/build"
log=$(mktemp "$SD_ROOT/build/install.XXXXXXXX.log")
echo "Installation log: $log"
trap 'echo "Failed, see $log. Rerun ./install.sh with the same options after fixing the cause." >&2' ERR
{
    bash "$SD_ROOT/scripts/bootstrap/packages.sh"
    if [[ $SD_PROFILE == full ]]; then bash "$SD_ROOT/scripts/bootstrap/deps.sh"; fi
    bash "$SD_ROOT/scripts/bootstrap/run.sh" "$action"
    echo "$SD_PROFILE" > "$SD_ROOT/build/.sd-profile"
    opts=()
    if [[ $SD_LAB == 1 ]]; then opts+=(--lab); fi
    bash "$SD_ROOT/scripts/doctor.sh" "${opts[@]}"
    if [[ $action == test ]]; then
        echo "Local $SD_PROFILE build and tests passed."
    else
        echo "Local $SD_PROFILE build complete. Tests were skipped."
    fi
} 2>&1 | tee -a "$log"
