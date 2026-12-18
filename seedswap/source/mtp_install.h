// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int where;
    char path[320];
    char name[160];
} UsbItem;

bool mtp_install_start(char *err, size_t errn);
void mtp_install_stop(void);
bool mtp_install_running(void);
bool mtp_install_busy(void);
bool mtp_install_take_changed(void);
int mtp_install_take(UsbItem *out, int max);
void mtp_install_ui_busy(bool busy);
void mtp_install_draw(void);

#ifdef __cplusplus
}
#endif
