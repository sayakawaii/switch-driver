#!/usr/bin/env bash
# supervisord "orchagent" program in docker-sonic-vs:sd. See Dockerfile for SD_MODE.
SD=/opt/switch-driver/bin/switch-driver
PROFILE=/usr/share/sonic/hwsku/sai.profile
LOG_DIR=/var/log/swss
mkdir -p "$LOG_DIR"

# Same switch MAC orchagent.sh passes with -m.
mac() {
    local m
    m=$(sonic-db-cli CONFIG_DB hget 'DEVICE_METADATA|localhost' mac)
    [ -n "$m" ] && [ "$m" != None ] || m=$(ip link show eth0 | awk '/ether/ {print $2}')
    echo "$m"
}

case "${SD_MODE:-off}" in
replace)
    trap '' SIGHUP
    exec "$SD" --mode replace --restore --route-audit-interval "${SD_AUDIT_INTERVAL:-5}" \
        --platform vs --sai-profile "$PROFILE" --mac "$(mac)" \
        --dump "$LOG_DIR/switch-driver.txt" --dump-json "$LOG_DIR/switch-driver.json"
    ;;
shadow)
    # Private libsaivs instance, no taps; output is compared with ASIC_DB by tools/compare/compare.py.
    "$SD" --mode shadow --platform vs --sai-profile "$PROFILE" --mac "$(mac)" \
        --dump-json "$LOG_DIR/switch-driver.json" >"$LOG_DIR/switch-driver.log" 2>&1 &
    exec /usr/bin/orchagent.sh
    ;;
*)
    exec /usr/bin/orchagent.sh
    ;;
esac
