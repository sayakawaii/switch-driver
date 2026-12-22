#!/bin/sh
set -eu
db=${SD_DB_CONFIG:-/var/run/redis/sonic-db/database_config.json}
case "${1:-shadow}" in
    version) cat /opt/switch-driver/VERSION; exec switch-driver --sai-version ;;
    shadow)
        test -r "$db" || { echo 'Mount a readable SONiC DB config and Redis socket' >&2; exit 2; }
        set -- --mode shadow --db-config "$db" --platform vs --dump-json /state/switch-driver.json
        if [ -n "${SD_SAI_PROFILE:-}" ]; then set -- "$@" --sai-profile "$SD_SAI_PROFILE"; fi
        if [ -n "${SD_MAC:-}" ]; then set -- "$@" --mac "$SD_MAC"; fi
        exec switch-driver "$@" ;;
    netstream|dropmon) exec sd-exporter "$1" --db-config "$db" ;;
    status) shift; exec sd-route-status "$@" ;;
    *) echo 'Expected shadow, version, netstream, dropmon or status' >&2; exit 2 ;;
esac
