#!/bin/sh
# Xiaomi AI Speaker - Autostart hook via factory miio_mpkg extension
(
    # Wait for networking and sound services to initialize
    sleep 8
    if [ -x /data/gemini/service.sh ]; then
        /data/gemini/service.sh start >/dev/null 2>&1
    fi
) &

# Execute original Xiaomi Bluetooth Mesh daemon
exec /usr/bin/mibt_mesh "$@"
