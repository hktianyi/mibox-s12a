/*
 * libdirac_fix.c - LD_PRELOAD Shim for Dirac Hardware EQ on Xiaomi AI Speaker (S12A)
 *
 * Automatically calls Dirac_initialize("/data/etc/diracmobile.config") when
 * loaded via LD_PRELOAD by aplay or other playback utilities, ensuring the
 * MediaTek/Dirac speaker compensation filter is properly initialized.
 */

#include <stdio.h>

extern int Dirac_initialize(const char *config_file);

__attribute__((constructor))
void init(void) {
    Dirac_initialize("/data/etc/diracmobile.config");
}
