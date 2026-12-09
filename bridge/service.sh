#!/bin/sh
# ==============================================================================
# Xiaomi AI Speaker (S12A / LX06) - Dual-Engine AI Bridge Daemon Controller
# Supports: Google Gemini Live (via VPS) & Doubao Realtime Duplex (Domestic Direct)
# ==============================================================================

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

get_bridge_pid() {
    pidof bridge
}

get_doubao_pid() {
    pidof doubao_client
}

get_mesh_bin() {
    WIFI_CHIP=$(micocfg_wifi_chip 2>/dev/null)
    case "$WIFI_CHIP" in
        8733bs|8723ds|8821cs)
            echo "mibt_mesh_rtl"
            ;;
        *)
            echo "mibt_mesh"
            ;;
    esac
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
        MESH_BIN=$(get_mesh_bin)
        if [ -f "/data/miio_mpkg/bin/$MESH_BIN" ]; then
            echo "Boot Autostart: ENABLED (hook: /data/miio_mpkg/bin/$MESH_BIN)"
        else
            echo "Boot Autostart: DISABLED"
        fi
        if [ -n "$PID" ]; then
            echo "--- Recent Bridge Logs ---"
            tail -n 20 "$LOG" 2>/dev/null
        fi
        ;;
    enable-autostart)
        MESH_BIN=$(get_mesh_bin)
        echo "Configuring persistent boot autostart (hook: /data/miio_mpkg/bin/$MESH_BIN)..."
        echo 1 > /data/ssh_en
        echo 1 > /data/.ssh_en
        mkdir -p /data/miio_mpkg/bin
        cat << EOF > "/data/miio_mpkg/bin/$MESH_BIN"
#!/bin/sh
# Xiaomi AI Speaker (LX06 / S12A) - Autostart hook via factory miio_mpkg extension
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

exec /usr/bin/$MESH_BIN "\$@"
EOF
        chmod +x "/data/miio_mpkg/bin/$MESH_BIN"
        echo "Persistent boot autostart ENABLED successfully (2 min boot delay)."
        ;;
    disable-autostart)
        rm -f /data/miio_mpkg/bin/mibt_mesh /data/miio_mpkg/bin/mibt_mesh_rtl
        echo "Persistent boot autostart DISABLED."
        ;;
    *)
        echo "Usage: $0 {start|stop|restart|status|enable-autostart|disable-autostart}"
        exit 1
        ;;
esac
