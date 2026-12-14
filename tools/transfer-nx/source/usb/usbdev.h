/* SPDX-License-Identifier: GPL-2.0-or-later
 * "usb:/": the USB drive plugged into the console, as a device of the C
 * library (open, mkdir, rename, opendir... work on it). FAT32 or exFAT. Opened
 * at the first use; one that is put in later, or changed, is found by itself. */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Adds the device. log may be NULL. */
void usbdev_start(void (*log)(const char* line));
/* Opens the drive if it is not. 0, or the errno. what (if not NULL) gets why. */
int usbdev_ready(const char** what);
/* Lets the drive go: it can be taken out, or used by another program. Files
 * still open on it fail from then on. */
void usbdev_stop(void);

#ifdef __cplusplus
}
#endif
