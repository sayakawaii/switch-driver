# docker-sonic-vs with switch-driver in /opt/switch-driver.
# Build context: dist/switch-driver-bookworm.tar.gz plus this directory (scripts/dev.sh image-vs).
#
# SD_MODE (container env) picks who drives the ASIC:
#   replace  switch-driver runs as the "orchagent" program, syncd is idle (default)
#   shadow   stock orchagent + syncd, switch-driver watches next to them
#   off      stock image behaviour
ARG BASE=docker-sonic-vs:202511
FROM ${BASE}

ADD switch-driver-bookworm.tar.gz /
COPY sd-orchagent.sh sd-syncd.sh /usr/bin/
RUN chmod +x /usr/bin/sd-orchagent.sh /usr/bin/sd-syncd.sh \
 && sed -i -e 's#^command=/usr/bin/orchagent.sh$#command=/usr/bin/sd-orchagent.sh#' \
           -e 's#^command=/usr/bin/syncd_start.sh$#command=/usr/bin/sd-syncd.sh#' \
        /etc/supervisor/conf.d/supervisord.conf \
 && grep -q '^command=/usr/bin/sd-orchagent.sh$' /etc/supervisor/conf.d/supervisord.conf \
 && grep -q '^command=/usr/bin/sd-syncd.sh$' /etc/supervisor/conf.d/supervisord.conf \
 && /opt/switch-driver/bin/switch-driver --help 2>&1 | grep -q -- --mode

ENV SD_MODE=replace
