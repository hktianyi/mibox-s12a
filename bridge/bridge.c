/*
 * Xiaomi AI Speaker (LX06 / S12A) - Dual-Engine AI Voice Bridge
 * Non-invasive event router and audio bridge.
 * Statically compiled for ARM Cortex-A53 (OpenWrt Linux 4.9).
 */

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <fcntl.h>
#include <errno.h>
#include <ctype.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/select.h>
#include <sys/wait.h>
#include <dirent.h>
#include <time.h>
#include <sys/time.h>

static unsigned long get_uptime_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (unsigned long)(tv.tv_sec * 1000 + tv.tv_usec / 1000);
}

#define VPS_IP "192.168.192.213"
#define VPS_PORT 9876

#define LOG_FILE "/var/log/messages"
#define VOIP_FIFO "/tmp/mico-voip-audio.fifo"
#define DIRAC_CONF "/data/etc/diracmobile.config"
#define DIRAC_SHIM "/data/gemini/libdirac_fix.so"
#define LED_COLOR_GEMINI 0x0050ff // Vibrant Sunset Amber / Golden Orange (Driver format: bit0-7 RED=255, bit8-15 GREEN=80, bit16-23 BLUE=0)

#define MAGIC "GM"
#define MSG_AUDIO_UPSTREAM   0x01
#define MSG_AUDIO_DOWNSTREAM 0x02
#define MSG_INTERRUPT        0x03
#define MSG_START_SESSION    0x04
#define MSG_SESSION_READY    0x05
#define MSG_SESSION_TIMEOUT  0x06
#define MSG_STOP_SESSION     0x07
#define MSG_PING             0x08
#define MSG_PONG             0x09

#define MAX_TRIGGERS         32
#define TRIGGER_LEN          64

static char g_gemini_triggers[MAX_TRIGGERS][TRIGGER_LEN];
static int g_num_gemini_triggers = 0;

static char g_doubao_triggers[MAX_TRIGGERS][TRIGGER_LEN];
static int g_num_doubao_triggers = 0;

static volatile sig_atomic_t g_running = 1;
static int g_in_session = 0;
static pid_t g_aplay_pid = -1;
static int g_aplay_pipe[2] = {-1, -1};

static void sig_handler(int sig) {
    g_running = 0;
}

static void exec_cmd(const char *cmd) {
    system(cmd);
}

static const char *detect_led_rgb_path(int *num_leds) {
    // LX06 (AW20054, 18 RGB LEDs: 0..17)
    if (access("/sys/devices/i2c-0/0-003a/led_rgb", W_OK) == 0) {
        *num_leds = 18;
        return "/sys/devices/i2c-0/0-003a/led_rgb";
    }
    // LX06 alternate BOM (ET6037, 18 RGB LEDs: 0..17)
    if (access("/sys/devices/i2c-0/0-0023/led_rgb", W_OK) == 0) {
        *num_leds = 18;
        return "/sys/devices/i2c-0/0-0023/led_rgb";
    }
    // S12A fallback (IS31FL3236A, 12 RGB LEDs: 0..11)
    if (access("/sys/devices/i2c-1/1-003c/led_rgb", W_OK) == 0) {
        *num_leds = 12;
        return "/sys/devices/i2c-1/1-003c/led_rgb";
    }
    *num_leds = 0;
    return NULL;
}

static void set_led_ring(uint32_t color) {
    exec_cmd("ubus call led shut_all >/dev/null 2>&1");
    int num_leds = 0;
    const char *led_path = detect_led_rgb_path(&num_leds);
    if (!led_path) return;
    int fd = open(led_path, O_WRONLY);
    if (fd >= 0) {
        char buf[32];
        for (int i = 0; i < num_leds; i++) {
            int len = snprintf(buf, sizeof(buf), "%d 0x%06x\n", i, color & 0xFFFFFF);
            write(fd, buf, len);
        }
        close(fd);
    }
}

static void shut_led_ring(void) {
    int num_leds = 0;
    const char *led_path = detect_led_rgb_path(&num_leds);
    if (led_path) {
        int fd = open(led_path, O_WRONLY);
        if (fd >= 0) {
            char buf[32];
            for (int i = 0; i < num_leds; i++) {
                int len = snprintf(buf, sizeof(buf), "%d 0x000000\n", i);
                write(fd, buf, len);
            }
            close(fd);
        }
    }
    exec_cmd("ubus call led shut_all >/dev/null 2>&1");
}

static void stop_aplay() {
    if (g_aplay_pipe[1] != -1) {
        close(g_aplay_pipe[1]);
        g_aplay_pipe[1] = -1;
    }
    if (g_aplay_pid > 0) {
        kill(g_aplay_pid, SIGTERM);
        waitpid(g_aplay_pid, NULL, WNOHANG);
        g_aplay_pid = -1;
    }
}

static void drain_aplay() {
    if (g_aplay_pipe[1] != -1) {
        close(g_aplay_pipe[1]);
        g_aplay_pipe[1] = -1;
    }
    if (g_aplay_pid > 0) {
        for (int i = 0; i < 20; i++) {
            int status;
            pid_t p = waitpid(g_aplay_pid, &status, WNOHANG);
            if (p > 0) {
                g_aplay_pid = -1;
                return;
            }
            usleep(50000);
        }
        kill(g_aplay_pid, SIGTERM);
        waitpid(g_aplay_pid, NULL, 0);
        g_aplay_pid = -1;
    }
}

static void start_aplay() {
    stop_aplay();
    if (pipe(g_aplay_pipe) < 0) {
        perror("pipe aplay");
        return;
    }
    pid_t pid = fork();
    if (pid == 0) {
        // Child process
        close(g_aplay_pipe[1]);
        dup2(g_aplay_pipe[0], STDIN_FILENO);
        close(g_aplay_pipe[0]);
        // Only load Dirac EQ shim on models with Dirac config (S12A); LX06 uses TAS5805m/DTS without Dirac
        if (access(DIRAC_CONF, R_OK) == 0 && access(DIRAC_SHIM, R_OK) == 0) {
            setenv("LD_PRELOAD", DIRAC_SHIM, 1);
        }
        // Use notify ALSA device with 100ms start delay (fits cleanly inside LX06 160ms dmixer buffer)
        execl("/usr/bin/aplay", "aplay", "-D", "notify", "-r", "24000", "-f", "S16_LE", "-c", "1", "-t", "raw", "-B", "500000", "-R", "100000", "-q", (char *)NULL);
        exit(1);
    } else if (pid > 0) {
        close(g_aplay_pipe[0]);
        g_aplay_pipe[0] = -1;
        g_aplay_pid = pid;
    }
}

static int send_tcp_packet(int fd, uint8_t type, const uint8_t *data, uint32_t len) {
    uint8_t hdr[7];
    hdr[0] = 'G';
    hdr[1] = 'M';
    hdr[2] = type;
    hdr[3] = (len >> 24) & 0xFF;
    hdr[4] = (len >> 16) & 0xFF;
    hdr[5] = (len >> 8) & 0xFF;
    hdr[6] = len & 0xFF;

    ssize_t w = write(fd, hdr, 7);
    if (w != 7) return -1;
    if (len > 0 && data) {
        uint32_t sent = 0;
        while (sent < len) {
            ssize_t n = write(fd, data + sent, len - sent);
            if (n <= 0) return -1;
            sent += n;
        }
    }
    return 0;
}

static int read_exact(int fd, uint8_t *buf, size_t n) {
    size_t total = 0;
    while (total < n) {
        ssize_t r = read(fd, buf + total, n - total);
        if (r <= 0) return -1;
        total += r;
    }
    return 0;
}

static int ensure_and_open_voip_fifo(void) {
    // mipns-xiaomi only opens VOIP_FIFO for writing (never creates it); ensure FIFO exists first
    if (mkfifo(VOIP_FIFO, 0666) < 0 && errno != EEXIST) {
        perror("[Bridge] mkfifo " VOIP_FIFO " failed");
        return -1;
    }
    chmod(VOIP_FIFO, 0666);

    int fd = open(VOIP_FIFO, O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        perror("[Bridge] open " VOIP_FIFO " failed");
        return -1;
    }

    // Drain any stale/leftover audio in FIFO from previous session
    uint8_t drain_tmp[2048];
    while (read(fd, drain_tmp, sizeof(drain_tmp)) > 0);
    return fd;
}

static void start_voip_capture() {
    // Reverse engineered mipns-xiaomi event_notify:
    // src=3, event=5 triggers event 7 in pnshelper.fifo, which sets mipns voip_mode=2.
    // In voip_mode=2, mipns-xiaomi continuously streams 16kHz AEC microphone PCM to /tmp/mico-voip-audio.fifo.
    exec_cmd("ubus call pnshelper event_notify '{\"src\":3,\"event\":5}' >/dev/null 2>&1");
}

static void stop_voip_capture() {
    // src=3, event=3 triggers event 3 in pnshelper.fifo, which sets mipns voip_mode=0 and closes fifo.
    exec_cmd("ubus call pnshelper event_notify '{\"src\":3,\"event\":3}' >/dev/null 2>&1");
}

static void restore_standby_state(int graceful) {
    if (graceful) {
        drain_aplay();
    } else {
        stop_aplay();
    }
    stop_voip_capture();
    // Restore mediaplayer VoIP status and quiet mode
    exec_cmd("ubus call mediaplayer set_voip_status '{\"voip_status\":\"stop\"}' >/dev/null 2>&1");
    exec_cmd("ubus call mediaplayer set_player_quiet '{\"quiet\":false}' >/dev/null 2>&1");
    // Turn off LED ring
    shut_led_ring();
    g_in_session = 0;
}

static int connect_to_server(const char *host, int port) {
    int tcp_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (tcp_fd < 0) return -1;

    int flag = 1;
    setsockopt(tcp_fd, IPPROTO_TCP, TCP_NODELAY, (char *)&flag, sizeof(int));

    struct sockaddr_in serv_addr;
    memset(&serv_addr, 0, sizeof(serv_addr));
    serv_addr.sin_family = AF_INET;
    serv_addr.sin_port = htons(port);

    // Try direct IPv4 parsing first (zero external library dependency)
    if (inet_pton(AF_INET, host, &serv_addr.sin_addr) > 0) {
        if (connect(tcp_fd, (struct sockaddr *)&serv_addr, sizeof(serv_addr)) == 0) {
            return tcp_fd;
        }
    } else {
        // Fallback to hostname resolution
        struct hostent *he = gethostbyname(host);
        if (he && he->h_addr_list && he->h_addr_list[0]) {
            memcpy(&serv_addr.sin_addr, he->h_addr_list[0], he->h_length);
            if (connect(tcp_fd, (struct sockaddr *)&serv_addr, sizeof(serv_addr)) == 0) {
                return tcp_fd;
            }
        }
    }

    close(tcp_fd);
    return -1;
}

static void run_gemini_session(const char *vps_ip, int vps_port) {
    printf("[Bridge] Entering Gemini session...\n");
    fflush(stdout);
    g_in_session = 1;

    // 1. Tell mediaplayer VoIP is active (suppresses XiaoAi TTS playback) and stop current audio
    exec_cmd("ubus call mediaplayer set_voip_status '{\"voip_status\":\"start\"}' >/dev/null 2>&1");
    exec_cmd("ubus call mediaplayer player_play_operation '{\"action\":\"stop\"}' >/dev/null 2>&1");
    exec_cmd("ubus call mediaplayer set_player_quiet '{\"quiet\":true}' >/dev/null 2>&1");

    // 2. Light up LED ring in Gemini golden amber / sunset orange
    set_led_ring(LED_COLOR_GEMINI);

    // 3. Create and open VoIP audio FIFO BEFORE activating mipns-xiaomi capture,
    // so mipns-xiaomi's non-blocking O_WRONLY open immediately finds an attached reader
    int fifo_fd = ensure_and_open_voip_fifo();
    if (fifo_fd < 0) {
        restore_standby_state(0);
        return;
    }

    // 4. Activate hardware VoIP microphone stream
    start_voip_capture();

    // 5. Connect to VPS Gateway
    printf("[Bridge] Connecting to VPS Gateway at %s:%d...\n", vps_ip, vps_port);
    fflush(stdout);
    int tcp_fd = connect_to_server(vps_ip, vps_port);
    if (tcp_fd < 0) {
        perror("[Bridge] Connect to VPS Gateway failed");
        close(fifo_fd);
        restore_standby_state(0);
        return;
    }

    // 6. Send START_SESSION
    send_tcp_packet(tcp_fd, MSG_START_SESSION, NULL, 0);

    // 7. Start ALSA player process
    start_aplay();

    printf("[Bridge] Live session established! Relaying full-duplex VoIP audio...\n");
    fflush(stdout);

    uint8_t pcm_buf[1280]; // 40ms of 16kHz S16_LE mono PCM (640 samples * 2 bytes)
    uint8_t tcp_buf[16384];
    uint32_t up_frames = 0;
    uint32_t down_chunks = 0;
    unsigned long session_start_ms = get_uptime_ms();
    unsigned long last_up_frame_ms = session_start_ms;
    int led_reasserted = 0;
    int xiaoai_stopped = 0;

    while (g_running && g_in_session) {
        fd_set rset;
        FD_ZERO(&rset);
        if (fifo_fd >= 0) FD_SET(fifo_fd, &rset);
        FD_SET(tcp_fd, &rset);
        int maxfd = (fifo_fd > tcp_fd) ? fifo_fd : tcp_fd;

        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 100000; // 100ms select timeout

        int ret = select(maxfd + 1, &rset, NULL, NULL, &tv);
        if (ret < 0) {
            if (errno == EINTR) continue;
            break;
        }

        // XiaoAi cloud fallback TTS arrives ~1.0s after wakeup; intercept and stop it again at t=1.0s
        if (!xiaoai_stopped && (get_uptime_ms() - session_start_ms >= 1000)) {
            exec_cmd("ubus call mediaplayer player_play_operation '{\"action\":\"stop\"}' >/dev/null 2>&1");
            xiaoai_stopped = 1;
        }

        // Re-assert golden amber LED at t=1000ms and t=2200ms (after XiaoAi's shut_led at ~1.6s fires)
        if (led_reasserted == 0 && (get_uptime_ms() - session_start_ms >= 1000)) {
            set_led_ring(LED_COLOR_GEMINI);
            led_reasserted = 1;
        } else if (led_reasserted == 1 && (get_uptime_ms() - session_start_ms >= 2200)) {
            set_led_ring(LED_COLOR_GEMINI);
            led_reasserted = 2;
        }

        // Microphone hardware stream watchdog:
        // Normally, mipns-xiaomi produces 16kHz PCM frames every 20-40ms.
        // If >= 500ms elapses without receiving a frame (e.g. XiaoAi AIVS reset voip_mode),
        // immediately re-assert voip capture and reopen FIFO if stalled.
        unsigned long now_ms = get_uptime_ms();
        if (now_ms - last_up_frame_ms >= 500) {
            if (now_ms - last_up_frame_ms >= 1000) {
                if (fifo_fd >= 0) close(fifo_fd);
                fifo_fd = ensure_and_open_voip_fifo();
            }
            start_voip_capture();
            last_up_frame_ms = now_ms;
        }

        // Upstream audio from VoIP FIFO -> drain completely and forward to VPS as raw 16kHz PCM
        if (fifo_fd >= 0 && FD_ISSET(fifo_fd, &rset)) {
            while (1) {
                ssize_t n = read(fifo_fd, pcm_buf, sizeof(pcm_buf));
                if (n > 0) {
                    last_up_frame_ms = get_uptime_ms();
                    up_frames++;
                    if (up_frames == 1 || up_frames % 50 == 0) {
                        printf("[Bridge] Upstream PCM audio active (%u frames, size %zd)\n", up_frames, n);
                        fflush(stdout);
                    }
                    send_tcp_packet(tcp_fd, MSG_AUDIO_UPSTREAM, pcm_buf, (uint32_t)n);
                } else if (n < 0) {
                    if (errno == EAGAIN || errno == EWOULDBLOCK) {
                        break; // Data drained
                    }
                    // Error reading FIFO, reopen
                    close(fifo_fd);
                    fifo_fd = open(VOIP_FIFO, O_RDWR | O_NONBLOCK);
                    break;
                } else {
                    // EOF encountered, close and reopen with O_RDWR
                    close(fifo_fd);
                    fifo_fd = open(VOIP_FIFO, O_RDWR | O_NONBLOCK);
                    break;
                }
            }
        }

        // Downstream data from VPS -> speaker
        if (FD_ISSET(tcp_fd, &rset)) {
            uint8_t hdr[7];
            if (read_exact(tcp_fd, hdr, 7) < 0) {
                printf("[Bridge] VPS connection closed.\n");
                fflush(stdout);
                break;
            }
            if (hdr[0] != 'G' || hdr[1] != 'M') {
                printf("[Bridge] Corrupted frame from VPS.\n");
                fflush(stdout);
                break;
            }
            uint8_t type = hdr[2];
            uint32_t len = ((uint32_t)hdr[3] << 24) | ((uint32_t)hdr[4] << 16) |
                           ((uint32_t)hdr[5] << 8) | (uint32_t)hdr[6];

            if (type == MSG_AUDIO_DOWNSTREAM) {
                down_chunks++;
                if (down_chunks % 50 == 1) {
                    printf("[Bridge] Downstream audio active (%u chunks, size %u)\n", down_chunks, len);
                    fflush(stdout);
                }
                uint32_t remaining = len;
                while (remaining > 0) {
                    uint32_t to_read = remaining > sizeof(tcp_buf) ? sizeof(tcp_buf) : remaining;
                    if (read_exact(tcp_fd, tcp_buf, to_read) < 0) break;
                    remaining -= to_read;
                    if (g_aplay_pipe[1] != -1) {
                        write(g_aplay_pipe[1], tcp_buf, to_read);
                    }
                }
            } else if (type == MSG_INTERRUPT) {
                printf("[Bridge] >>> Barge-in detected! Silencing playback instantly.\n");
                fflush(stdout);
                start_aplay(); // Restart aplay to instantly clear audio buffers
            } else if (type == MSG_SESSION_TIMEOUT) {
                printf("[Bridge] Silence timeout expired. Returning to standby.\n");
                fflush(stdout);
                break;
            } else {
                // Drain unknown payload
                uint32_t rem = len;
                while (rem > 0) {
                    uint32_t tr = rem > sizeof(tcp_buf) ? sizeof(tcp_buf) : rem;
                    if (read_exact(tcp_fd, tcp_buf, tr) < 0) break;
                    rem -= tr;
                }
            }
        }
    }

    if (fifo_fd >= 0) close(fifo_fd);
    close(tcp_fd);
    restore_standby_state(1);
    printf("[Bridge] Exited Gemini session. Factory standby restored.\n");
    fflush(stdout);
}

static void run_doubao_session(void) {
    printf("[Bridge] Entering Doubao direct session (/data/gemini/doubao_client)...\n");
    fflush(stdout);
    g_in_session = 1;

    if (access("/data/gemini/doubao_client", X_OK) != 0) {
        printf("[Bridge] Error: /data/gemini/doubao_client not found or not executable!\n");
        g_in_session = 0;
        return;
    }

    // Execute standalone Doubao client (handles its own WSS, VoIP FIFO, aplay, and LED)
    int ret = system("/data/gemini/doubao_client -conf /data/gemini/client.conf");
    printf("[Bridge] Doubao session exited (return code: %d).\n", ret);
    fflush(stdout);

    restore_standby_state(0);
    printf("[Bridge] Exited Doubao session. Factory standby restored.\n");
    fflush(stdout);
}

static void parse_triggers_string(const char *str, char triggers[MAX_TRIGGERS][TRIGGER_LEN], int *num_triggers, const char *label) {
    *num_triggers = 0;
    if (!str || !*str) {
        return;
    }
    char buf[512];
    strncpy(buf, str, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    char *saveptr = NULL;
    char *token = strtok_r(buf, ",\n\r", &saveptr);
    while (token && *num_triggers < MAX_TRIGGERS) {
        while (*token == ' ' || *token == '\t') token++;
        char *end = token + strlen(token) - 1;
        while (end >= token && (*end == ' ' || *end == '\t')) {
            *end = '\0';
            end--;
        }
        if (strlen(token) > 0) {
            strncpy(triggers[*num_triggers], token, TRIGGER_LEN - 1);
            triggers[*num_triggers][TRIGGER_LEN - 1] = '\0';
            (*num_triggers)++;
        }
        token = strtok_r(NULL, ",\n\r", &saveptr);
    }
    printf("[Bridge] Active %s trigger keywords (%d configured):\n", label, *num_triggers);
    for (int i = 0; i < *num_triggers; i++) {
        printf("  - %s\n", triggers[i]);
    }
    fflush(stdout);
}

static int match_trigger(const char *asr, char triggers[MAX_TRIGGERS][TRIGGER_LEN], int count) {
    for (int i = 0; i < count; i++) {
        if (triggers[i][0] != '\0' && strstr(asr, triggers[i])) {
            return 1;
        }
    }
    return 0;
}

static void monitor_log_and_loop(const char *vps_ip, int vps_port) {
    // Use low-level POSIX open and lseek (syscalls 5 and 19) to completely avoid glibc statx (syscall 397)
    int fd = open(LOG_FILE, O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        perror("open " LOG_FILE);
        return;
    }
    // Seek to current end of log file
    off_t last_pos = lseek(fd, 0, SEEK_END);
    if (last_pos < 0) last_pos = 0;

    printf("[Bridge] Monitoring /var/log/messages for trigger phrases...\n");
    fflush(stdout);

    char line_buf[2048];
    int line_len = 0;
    char read_buf[1024];

    while (g_running) {
        ssize_t n = read(fd, read_buf, sizeof(read_buf));
        if (n > 0) {
            last_pos += n;
            for (ssize_t i = 0; i < n; i++) {
                char c = read_buf[i];
                if (c == '\n' || line_len >= (int)sizeof(line_buf) - 1) {
                    line_buf[line_len] = '\0';
                    // Check for ASR final transcript log
                    if (strstr(line_buf, "speech_recognizer.asr=") && strstr(line_buf, ".final=true")) {
                        char *p = strstr(line_buf, "speech_recognizer.asr=");
                        p += strlen("speech_recognizer.asr=");
                        char *comma = strchr(p, ',');
                        if (comma) *comma = '\0';

                        printf("[Bridge] Observed ASR: %s\n", p);
                        fflush(stdout);

                        // Match Gemini triggers
                        if (match_trigger(p, g_gemini_triggers, g_num_gemini_triggers)) {
                            printf("[Bridge] >>> GEMINI TRIGGER MATCHED! '%s'\n", p);
                            fflush(stdout);
                            run_gemini_session(vps_ip, vps_port);
                            // Fast-forward to current end of log after session
                            last_pos = lseek(fd, 0, SEEK_END);
                            line_len = 0;
                        }
                        // Match Doubao triggers
                        else if (match_trigger(p, g_doubao_triggers, g_num_doubao_triggers)) {
                            printf("[Bridge] >>> DOUBAO TRIGGER MATCHED! '%s'\n", p);
                            fflush(stdout);
                            run_doubao_session();
                            // Fast-forward to current end of log after session
                            last_pos = lseek(fd, 0, SEEK_END);
                            line_len = 0;
                        }
                    }
                    line_len = 0;
                } else {
                    line_buf[line_len++] = c;
                }
            }
        } else {
            // Detect log truncation or rotation by easy_logcut
            off_t end_pos = lseek(fd, 0, SEEK_END);
            if (end_pos < last_pos) {
                printf("[Bridge] Log truncated/rotated (last_pos=%ld, end_pos=%ld). Reopening...\n", (long)last_pos, (long)end_pos);
                fflush(stdout);
                close(fd);
                fd = open(LOG_FILE, O_RDONLY | O_NONBLOCK);
                if (fd < 0) {
                    usleep(500000);
                    continue;
                }
                last_pos = 0;
                line_len = 0;
            } else {
                lseek(fd, last_pos, SEEK_SET);
            }
            usleep(100000); // 100ms polling
        }
    }
    if (fd >= 0) close(fd);
}

int main(int argc, char *argv[]) {
    setlinebuf(stdout);
    setlinebuf(stderr);

    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);

    const char *vps_ip = (argc > 1) ? argv[1] : "192.168.192.213";
    int vps_port = (argc > 2) ? atoi(argv[2]) : 9876;
    const char *triggers_gemini_str = (argc > 3) ? argv[3] : "启动双子座,开启双子座,召唤双子座";
    const char *triggers_doubao_str = (argc > 4) ? argv[4] : "豆包豆包,启动豆包,召唤豆包";

    printf("====================================================\n");
    printf(" Xiaomi AI Speaker LX06 -> Dual-Engine AI Bridge v3.1\n");
    printf(" Engine 1: Google Gemini Live (via VPS %s:%d)\n", vps_ip, vps_port);
    printf(" Engine 2: Doubao Realtime Duplex (Domestic Direct Connect)\n");
    printf("====================================================\n");
    fflush(stdout);

    parse_triggers_string(triggers_gemini_str, g_gemini_triggers, &g_num_gemini_triggers, "Gemini");
    parse_triggers_string(triggers_doubao_str, g_doubao_triggers, &g_num_doubao_triggers, "Doubao");

    monitor_log_and_loop(vps_ip, vps_port);

    if (g_in_session) {
        restore_standby_state(0);
    }
    return 0;
}

