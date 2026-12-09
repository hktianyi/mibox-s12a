#!/bin/sh
# ==============================================================================
# Xiaomi AI Speaker (LX06) - Dual-Engine AI Bridge Daemon Controller
# Supports: Google Gemini Live (via VPS) & Doubao Realtime Duplex (Domestic Direct)
# ==============================================================================

export PATH="/usr/sbin:/usr/bin:/sbin:/bin:$PATH"

CONF="/data/gemini/client.conf"
if [ -f "$CONF" ]; then
    . "$CONF"
fi

SERVER_HOST=${SERVER_HOST:-"192.168.192.213"}
SERVER_PORT=${SERVER_PORT:-9876}
TRIGGER_KEYWORDS_GEMINI=${TRIGGER_KEYWORDS_GEMINI:-${TRIGGER_KEYWORDS:-"启动双子座,开启双子座,召唤双子座"}}
TRIGGER_KEYWORDS_DOUBAO=${TRIGGER_KEYWORDS_DOUBAO:-"豆包豆包,启动豆包,召唤豆包"}
BIN="/data/gemini/bridge"
LOG="/tmp/bridge.log"
INIT_SCRIPT="/data/init.sh"
AUTOSTART_BEGIN="# >>> gemini-bridge autostart >>>"
AUTOSTART_END="# <<< gemini-bridge autostart <<<"

get_bridge_pid() {
    pidof bridge
}

get_doubao_pid() {
    pidof doubao_client
}

remove_autostart_block() {
    if [ -f "$INIT_SCRIPT" ]; then
        awk -v b="$AUTOSTART_BEGIN" -v e="$AUTOSTART_END" '
            $0 == b { skip = 1; next }
            $0 == e { skip = 0; next }
            !skip { print }
        ' "$INIT_SCRIPT" > "${INIT_SCRIPT}.tmp" && mv "${INIT_SCRIPT}.tmp" "$INIT_SCRIPT"
        chmod +x "$INIT_SCRIPT"
    fi
}

case "$1" in
    start)
        PID=$(get_bridge_pid)
        if [ -n "$PID" ]; then
            echo "Dual-Engine AI Bridge is already running (PID: $PID)."
            exit 0
        fi
        echo "Starting Dual-Engine AI Bridge..."
        echo "  - Engine 1 (Gemini Live): Gateway=$SERVER_HOST:$SERVER_PORT, Triggers=$TRIGGER_KEYWORDS_GEMINI"
        echo "  - Engine 2 (Doubao Realtime): Domestic Direct Connect, Triggers=$TRIGGER_KEYWORDS_DOUBAO"
        [ -p /tmp/mico-voip-audio.fifo ] || mkfifo -m 0666 /tmp/mico-voip-audio.fifo 2>/dev/null
        $BIN "$SERVER_HOST" "$SERVER_PORT" "$TRIGGER_KEYWORDS_GEMINI" "$TRIGGER_KEYWORDS_DOUBAO" > "$LOG" 2>&1 &
        sleep 1
        PID=$(get_bridge_pid)
        if [ -n "$PID" ]; then
            echo "Dual-Engine AI Bridge started successfully (PID: $PID)."
        else
            echo "Failed to start AI Bridge! Check $LOG:"
            cat "$LOG"
        fi
        ;;
    stop)
        echo "Stopping AI Bridge and Doubao client..."
        killall -15 bridge doubao_client 2>/dev/null
        sleep 1
        killall -9 bridge doubao_client 2>/dev/null
        # Cleanup audio and hardware state
        if [ -f /tmp/mico_aivs_lab/usock/speech.usock.bak ]; then
            rm -f /tmp/mico_aivs_lab/usock/speech.usock
            mv /tmp/mico_aivs_lab/usock/speech.usock.bak /tmp/mico_aivs_lab/usock/speech.usock
        fi
        ubus call pnshelper event_notify '{"src":3,"event":3}' >/dev/null 2>&1
        ubus call mediaplayer set_voip_status '{"voip_status":"stop"}' >/dev/null 2>&1
        ubus call mediaplayer set_player_quiet '{"quiet":false}' >/dev/null 2>&1
        if [ -w /sys/devices/i2c-0/0-003a/led_rgb ]; then
            i=0; while [ "$i" -lt 18 ]; do echo "$i 0x000000" > /sys/devices/i2c-0/0-003a/led_rgb; i=$((i+1)); done
        fi
        ubus call led shut_all >/dev/null 2>&1
        echo "AI Bridge stopped. Factory standby restored."
        ;;
    restart)
        $0 stop
        sleep 1
        $0 start
        ;;
    status)
        PID=$(get_bridge_pid)
        if [ -n "$PID" ]; then
            echo "AI Bridge daemon is RUNNING (PID: $PID)."
        else
            echo "AI Bridge daemon is STOPPED."
        fi
        DPID=$(get_doubao_pid)
        if [ -n "$DPID" ]; then
            echo "Doubao direct session is ACTIVE (PID: $DPID)."
        fi
        if [ -f "$INIT_SCRIPT" ] && grep -Fq "$AUTOSTART_BEGIN" "$INIT_SCRIPT"; then
            echo "Boot Autostart: ENABLED (via $INIT_SCRIPT)"
        else
            echo "Boot Autostart: DISABLED"
        fi
        if [ -n "$PID" ]; then
            echo "--- Recent Bridge Logs ---"
            tail -n 20 "$LOG" 2>/dev/null
        fi
        ;;
    enable-autostart)
        echo "Configuring persistent boot autostart via $INIT_SCRIPT..."
        if [ ! -f "$INIT_SCRIPT" ]; then
            echo "#!/bin/sh" > "$INIT_SCRIPT"
        fi
        # Replace existing block cleanly without touching other entries in /data/init.sh
        remove_autostart_block
        cat << 'EOF' >> "$INIT_SCRIPT"
# >>> gemini-bridge autostart >>>
(
    export PATH="/usr/sbin:/usr/bin:/sbin:/bin:$PATH"
    # Wait for core XiaoAi services and syslog to be ready (up to 90s)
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
# <<< gemini-bridge autostart <<<
EOF
        chmod +x "$INIT_SCRIPT"
        echo "Persistent boot autostart ENABLED successfully via $INIT_SCRIPT."
        ;;
    disable-autostart)
        remove_autostart_block
        echo "Persistent boot autostart DISABLED (removed block from $INIT_SCRIPT)."
        ;;
    *)
        echo "Usage: $0 {start|stop|restart|status|enable-autostart|disable-autostart}"
        exit 1
        ;;
esac
