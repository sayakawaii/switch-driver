#!/usr/bin/env bash
# supervisord "syncd" program in docker-sonic-vs:sd. In replace mode switch-driver
# loads libsaivs itself, so syncd stays idle; start.sh still needs the program RUNNING.
if [ "${SD_MODE:-replace}" = replace ]; then
    exec sleep infinity
fi
exec /usr/bin/syncd_start.sh
