/* SPDX-License-Identifier: GPL-2.0-or-later
 * A USB drive as blocks: SCSI over Bulk-Only Transport on usb:hs, the
 * partition, and FatFs's disk calls. From nx2-flow's usbms, with WRITE(10)
 * and SYNCHRONIZE CACHE(10) added. Not locked: usbdev.c is the one user. */
#pragma once

#include <switch.h>
#include "usbms_hs.h"

typedef struct {
    u32 block_size, block_count;
    u32 partition_lba;      /* where the volume starts */
    u32 urb_size, urbs;     /* the largest data phase: urbs x urb_size */
    char vendor[9], product[17];
} UsbDisk;

/* Opens usb:hs, takes the drive with a data phase of urbs x urb_size and finds
 * its partition. 0, or -1 (-2: no drive is there). */
int usbdisk_open(UsbmsOpenService open_service, UsbmsLog log, u32 urb_size, u32 urbs);
/* 1 until a transfer failed (nothing is asked of the drive). */
int usbdisk_ready(void);
/* 1 when the drive answers now. */
int usbdisk_there(void);
/* 1 when a drive was put in or taken out since the last call. */
int usbdisk_changed(void);
void usbdisk_close(void);
const UsbDisk* usbdisk_info(void);
const char* usbdisk_error(void);
