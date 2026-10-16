#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>

int main(int argc, char **argv) {
    int fd = open("/sys/devices/i2c-1/1-003c/led_rgb", O_WRONLY);
    if (fd < 0) {
        perror("open");
        return 1;
    }
    char buf[32];
    // 0x0050ff: RED=255, GREEN=80, BLUE=0
    for (int i = 0; i < 12; i++) {
        int len = snprintf(buf, sizeof(buf), "%d 0x0050ff\n", i);
        write(fd, buf, len);
    }
    close(fd);
    printf("Set all 12 LEDs to Golden Orange (0x0050ff) successfully!\n");
    return 0;
}
