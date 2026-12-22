#!/usr/bin/env bash
# Source from an interactive shell or one of the driver helpers.
SD_ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
# shellcheck source=sonic.lock
source "$SD_ROOT/scripts/bootstrap/sonic.lock"
if [[ -z ${SD_PROFILE:-} && -r $SD_ROOT/build/.sd-profile ]]; then
    SD_PROFILE=$(<"$SD_ROOT/build/.sd-profile")
fi
SD_PROFILE=${SD_PROFILE:-full}
case "$SD_PROFILE" in
    full|lite) ;;
    *) echo "SD_PROFILE must be full or lite" >&2; return 2 ;;
esac
SD_CACHE=${SD_CACHE:-${XDG_CACHE_HOME:-$HOME/.cache}/switch-driver}
SD_BUILD=${SD_BUILD:-"$SD_ROOT/build/wsl-$SD_PROFILE"}
if [[ -z ${JOBS:-} ]]; then
    # C++ compilation uses considerable RAM. Leave room for Windows and Redis.
    JOBS=$(awk '/^MemAvailable:/ {j=int($2/1400000); print (j<1?1:(j>4?4:j)); exit}' /proc/meminfo)
    if (( JOBS > $(nproc) )); then JOBS=$(nproc); fi
fi
if [[ ! $JOBS =~ ^[1-9][0-9]*$ ]]; then echo "Invalid JOBS" >&2; return 2; fi
SD_KEY="$(sha256sum "$SD_ROOT/scripts/bootstrap/sonic.lock" | cut -c1-16)-$(uname -m)"
SD_PREFIX=$SD_CACHE/$SD_KEY
export SD_CACHE SD_KEY SD_BUILD SD_ROOT SD_PROFILE SD_PREFIX JOBS
if [[ $SD_PROFILE == full ]]; then
    export PATH="$SD_CACHE/bin:$PATH"
    export LD_LIBRARY_PATH="$SD_PREFIX/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
    export CPLUS_INCLUDE_PATH="$SD_PREFIX/include:/usr/include/libnl3${CPLUS_INCLUDE_PATH:+:$CPLUS_INCLUDE_PATH}"
    export CMAKE_PREFIX_PATH="$SD_PREFIX${CMAKE_PREFIX_PATH:+:$CMAKE_PREFIX_PATH}"
fi
