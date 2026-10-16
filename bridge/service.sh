#!/bin/sh
# ==============================================================================
# Xiaomi AI Speaker (S12A) - Gemini Bridge Daemon Controller
# ==============================================================================

CONF="/data/gemini/client.conf"
if [ -f "$CONF" ]; then
    . "$CONF"
fi

SERVER_HOST=${SERVER_HOST:-"192.168.192.213"}
SERVER_PORT=${SERVER_PORT:-9876}
TRIGGER_KEYWORDS=${TRIGGER_KEYWORDS:-"启动双子座,开启双子座,召唤双子座"}
BIN="/data/gemini/bridge"
LOG="/tmp/bridge.log"

get_bridge_pid() {
    pidof bridge
}

case "$1" in
    start)
        PID=$(get_bridge_pid)
        if [ -n "$PID" ]; then
            echo "Gemini Bridge is already running (PID: $PID)."
            exit 0
        fi
        echo "Starting Gemini Bridge (Server: $SERVER_HOST:$SERVER_PORT, Triggers: $TRIGGER_KEYWORDS)..."
        $BIN "$SERVER_HOST" "$SERVER_PORT" "$TRIGGER_KEYWORDS" > "$LOG" 2>&1 &
        sleep 1
        PID=$(get_bridge_pid)
        if [ -n "$PID" ]; then
            echo "Gemini Bridge started successfully (PID: $PID)."
        else
            echo "Failed to start Gemini Bridge! Check $LOG:"
            cat "$LOG"
        fi
        ;;
    stop)
        echo "Stopping Gemini Bridge..."
        killall -15 bridge 2>/dev/null
        sleep 1
        killall -9 bridge 2>/dev/null
        # Cleanup any remaining socket or audio state
        if [ -f /tmp/mico_aivs_lab/usock/speech.usock.bak ]; then
            rm -f /tmp/mico_aivs_lab/usock/speech.usock
            mv /tmp/mico_aivs_lab/usock/speech.usock.bak /tmp/mico_aivs_lab/usock/speech.usock
        fi
        ubus call pnshelper event_notify '{"src":3,"event":3}' >/dev/null 2>&1
        ubus call mediaplayer set_player_quiet '{"quiet":false}' >/dev/null 2>&1
        ubus call led shut_all >/dev/null 2>&1
        echo "Gemini Bridge stopped. Factory standby restored."
        ;;
    restart)
        $0 stop
        sleep 1
        $0 start
        ;;
    status)
        PID=$(get_bridge_pid)
        if [ -n "$PID" ]; then
            echo "Gemini Bridge is RUNNING (PID: $PID)."
        else
            echo "Gemini Bridge is STOPPED."
        fi
        if [ -f /data/miio_mpkg/bin/mibt_mesh ]; then
            echo "Boot Autostart: ENABLED (starts automatically on device reboot)"
        else
            echo "Boot Autostart: DISABLED"
        fi
        if [ -n "$PID" ]; then
            echo "--- Recent Bridge Logs ---"
            tail -n 20 "$LOG" 2>/dev/null
        fi
        ;;
    enable-autostart)
        echo "Configuring persistent boot autostart..."
        echo 1 > /data/ssh_en
        echo 1 > /data/.ssh_en
        mkdir -p /data/miio_mpkg/bin
        cat << 'EOF' > /data/miio_mpkg/bin/mibt_mesh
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

exec /usr/bin/mibt_mesh "$@"
EOF
        chmod +x /data/miio_mpkg/bin/mibt_mesh
        echo "Persistent boot autostart ENABLED successfully (2 min boot delay)."
        ;;
    disable-autostart)
        rm -f /data/miio_mpkg/bin/mibt_mesh
        echo "Persistent boot autostart DISABLED."
        ;;
    *)
        echo "Usage: $0 {start|stop|restart|status|enable-autostart|disable-autostart}"
        exit 1
        ;;
esac

