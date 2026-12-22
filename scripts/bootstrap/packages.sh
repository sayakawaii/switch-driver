#!/usr/bin/env bash
# Package installation is the only step that needs sudo.
set -euo pipefail
source "$(dirname "$0")/env.sh"
: "${SD_WITH_GH:=0}" "${SD_LAB:=0}" "${SD_NO_APT:=0}" "${SD_DRY_RUN:=0}"
packages=(git ca-certificates build-essential cmake pkg-config libgtest-dev
          nlohmann-json3-dev python3 python3-yaml util-linux)
require_tool() {
    command -v "$1" >/dev/null || { echo "Missing $1. Install $2 or enable APT on Ubuntu 22.04." >&2; exit 1; }
}
if [[ $SD_PROFILE == full ]]; then
    packages+=(autoconf autoconf-archive automake libtool dh-exec
               libboost-dev libboost-serialization-dev libhiredis-dev libzmq3-dev uuid-dev
               libnl-3-dev libnl-genl-3-dev libnl-route-3-dev libnl-nf-3-dev
               libpcap-dev libgmock-dev doxygen graphviz perl libxml-simple-perl
               python3-dev python3-distutils redis-tools iproute2)
fi
if [[ $SD_WITH_GH == 1 || $SD_LAB == 1 ]]; then packages+=(curl); fi
if [[ $SD_LAB == 1 ]]; then
    packages+=(iputils-ping)
    command -v docker >/dev/null || packages+=(docker.io docker-buildx)
fi
if [[ $SD_DRY_RUN == 1 ]]; then
    if [[ $SD_NO_APT == 1 ]]; then echo 'APT disabled.'
    else printf 'APT (missing packages only): %s\n' "${packages[*]}"; fi
    [[ $SD_WITH_GH == 0 ]] || echo 'Optional GitHub CLI via signed official repository'
    [[ $SD_LAB == 0 ]] || echo 'Optional Docker and checksum-verified containerlab, no deployment'
    exit 0
fi
root=()
if (( EUID )); then root=(sudo); fi
apt() { "${root[@]}" apt-get -o Acquire::Retries=3 "$@"; }
download() {
    curl --fail --silent --show-error --location --retry 3 --connect-timeout 20 \
        --proto '=https' --proto-redir '=https' --output "$1" "$2"
    echo "$3  $1" | sha256sum -c -
}
if [[ $SD_NO_APT == 0 ]]; then
    missing=()
    for p in "${packages[@]}"; do
        [[ $(dpkg-query -W -f='${Status}' "$p" 2>/dev/null || :) == 'install ok installed' ]] || missing+=("$p")
    done
    if (( ${#missing[@]} )); then
        apt update
        apt install -y --no-install-recommends "${missing[@]}"
    fi
    tmp=$(mktemp -d)
    trap 'rm -rf -- "$tmp"' EXIT
    if [[ $SD_WITH_GH == 1 ]] && ! command -v gh >/dev/null; then
        # https://github.com/cli/cli/blob/trunk/docs/install_linux.md
        keyring=/etc/apt/keyrings/githubcli-archive-keyring.gpg
        list=/etc/apt/sources.list.d/github-cli.list
        download "$tmp/key.gpg" https://cli.github.com/packages/githubcli-archive-keyring.gpg \
            6084d5d7bd8e288441e0e94fc6275570895da18e6751f70f057485dc2d1a811b
        echo "deb [arch=amd64 signed-by=$keyring] https://cli.github.com/packages stable main" >"$tmp/gh.list"
        if [[ -f $list ]] && ! cmp -s "$tmp/gh.list" "$list"; then
            echo "Existing $list differs. Check the GitHub CLI source before rerunning." >&2
            exit 1
        fi
        "${root[@]}" install -D -m 0644 "$tmp/key.gpg" "$keyring"
        "${root[@]}" install -D -m 0644 "$tmp/gh.list" "$list"
        apt update
        apt install -y --no-install-recommends gh
    fi
    if [[ $SD_LAB == 1 ]] && ! command -v containerlab >/dev/null; then
        # https://github.com/srl-labs/containerlab/releases/tag/v0.83.0
        download "$tmp/containerlab.deb" \
            https://github.com/srl-labs/containerlab/releases/download/v0.83.0/containerlab_0.83.0_linux_amd64.deb \
            679bce04e29f9f96784b6415d04675bb57ab52ffac3a63277f6157ee3635b998
        apt install -y --no-install-recommends "$tmp/containerlab.deb"
    fi
fi
if [[ $SD_PROFILE == full ]]; then
    if ! command -v redis-server >/dev/null && command -v redis-check-rdb >/dev/null; then
        # Jammy's redis-server package links to the same redis-tools binary.
        # Keep the alias private and avoid starting a system Redis service.
        mkdir -p "$SD_CACHE/bin"
        ln -s "$(command -v redis-check-rdb)" "$SD_CACHE/bin/redis-server"
    fi
    require_tool redis-server redis-tools
    require_tool redis-cli redis-tools
    redis-server --version | grep 'Redis server'
    redis-cli --version
fi
if [[ $SD_WITH_GH == 1 ]]; then
    require_tool gh gh
    gh --version
    echo 'Optional login: GH_BROWSER=/bin/true gh auth login --hostname github.com --web --git-protocol https'
    echo 'Open https://github.com/login/device in Windows and type the code shown in WSL.'
fi
if [[ $SD_LAB == 1 ]]; then
    require_tool docker docker.io
    require_tool containerlab containerlab
    docker --version
    command -v containerlab
fi
