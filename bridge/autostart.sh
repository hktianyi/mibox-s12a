#!/bin/sh
# Xiaomi AI Speaker (LX06 open-xiaoai patch) - Autostart snippet for /data/init.sh
(
    export PATH="/usr/sbin:/usr/bin:/sbin:/bin:$PATH"
    i=0
    while [ "$i" -lt 90 ]; do
        if pidof mipns-xiaomi >/dev/null 2>&1 && pidof pns_ubus_helper >/dev/null 2>&1 && pidof mico_aivs_lab >/dev/null 2>&1 && [ -f /var/log/messages ]; then
            break
        fi
        sleep 2
        i=$((i + 2))
    done
    sleep 5
    if [ -x /data/gemini/service.sh ]; then
        /data/gemini/service.sh start >/dev/null 2>&1
    fi
) &

