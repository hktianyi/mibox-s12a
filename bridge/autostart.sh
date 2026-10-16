#!/bin/sh
# Xiaomi AI Speaker - Autostart hook via factory miio_mpkg extension
(
    # Ensure Dropbear SSH is running even if early boot network race occurred
    if ! pidof dropbear >/dev/null 2>&1; then
        /etc/init.d/dropbear start >/dev/null 2>&1
    fi

    # Wait for networking, NTP sync, audio DSP, and factory services to fully stabilize (2 minutes)
    sleep 120
    if [ -x /data/gemini/service.sh ]; then
        /data/gemini/service.sh start >/dev/null 2>&1
    fi
) &

# Execute original Xiaomi Bluetooth Mesh daemon
exec /usr/bin/mibt_mesh "$@"

