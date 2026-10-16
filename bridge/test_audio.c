#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>

#define SOCK_AIVS "/tmp/mico_aivs_lab/usock/speech.usock"
#define SOCK_AIVS_BAK "/tmp/mico_aivs_lab/usock/speech.usock.testbak"
#define SOCK_MIPNS "/tmp/mipns/usock/speech.usock"

static void send_to_mipns(const uint8_t *pkt, size_t len) {
    int ms = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (ms < 0) return;
    struct sockaddr_un maddr;
    memset(&maddr, 0, sizeof(maddr));
    maddr.sun_family = AF_UNIX;
    strncpy(maddr.sun_path, SOCK_MIPNS, sizeof(maddr.sun_path) - 1);
    sendto(ms, pkt, len, 0, (struct sockaddr *)&maddr, sizeof(maddr));
    close(ms);
}

int main() {
    printf("1. Moving original socket...\n");
    rename(SOCK_AIVS, SOCK_AIVS_BAK);

    int s = socket(AF_UNIX, SOCK_DGRAM, 0);
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, SOCK_AIVS, sizeof(addr.sun_path) - 1);
    if (bind(s, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind failed");
        rename(SOCK_AIVS_BAK, SOCK_AIVS);
        return 1;
    }
    printf("2. Bound to %s successfully!\n", SOCK_AIVS);

    // expect_speech packet
    const uint8_t expect_pkt[] = {
        0x08, 0x02, 0x1a, 0x0a, 0x08, 0x03, 0x22, 0x06, 0x08, 0xe0, 0xd4, 0x03, 0x10, 0x01
    };
    // stream_prepare_response packet
    const uint8_t prepare_resp_pkt[] = {
        0x08, 0x02, 0x1a, 0x06, 0x08, 0x01, 0x12, 0x02, 0x08, 0x01
    };

    send_to_mipns(expect_pkt, sizeof(expect_pkt));
    printf("3. Sent expect_speech packet to mipns.\n");

    // Listen for incoming packets for 4 seconds
    fd_set rset;
    struct timeval tv;
    char buf[4096];
    int count = 0;
    for (int i = 0; i < 40; i++) {
        FD_ZERO(&rset);
        FD_SET(s, &rset);
        tv.tv_sec = 0;
        tv.tv_usec = 100000; // 100ms
        int r = select(s + 1, &rset, NULL, NULL, &tv);
        if (r > 0 && FD_ISSET(s, &rset)) {
            ssize_t n = recv(s, buf, sizeof(buf), 0);
            if (n > 0) {
                count++;
                printf("Packet #%d (len=%zd): byte0=0x%02x byte1=0x%02x byte2=0x%02x\n",
                       count, n, (uint8_t)buf[0], n > 1 ? (uint8_t)buf[1] : 0, n > 2 ? (uint8_t)buf[2] : 0);
                
                // If it looks like stream_prepare_request or any upward message, respond with prepare_response!
                send_to_mipns(prepare_resp_pkt, sizeof(prepare_resp_pkt));
            }
        }
    }

    printf("Total audio packets received: %d\n", count);
    close(s);
    unlink(SOCK_AIVS);
    rename(SOCK_AIVS_BAK, SOCK_AIVS);
    printf("4. Restored original socket.\n");
    return 0;
}
