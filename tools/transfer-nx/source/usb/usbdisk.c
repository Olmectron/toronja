/* SPDX-License-Identifier: GPL-2.0-or-later
 * SCSI over Bulk-Only Transport, the partition and FatFs's disk. See usbdisk.h. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "usbdisk.h"
#include "fatfs/ff.h"
#include "fatfs/diskio.h"

#define CSW_SIGNATURE 0x53425355u

static UsbDisk g_info;
static char g_error[160];
static u32 g_tag = 1;
static bool g_ready;

static void fail(const char* text) {
    snprintf(g_error, sizeof(g_error), "%s", text);
    hs_logf("usb: %s", text);
}

static void wr32be(u8* p, u32 v) { p[0] = v >> 24, p[1] = v >> 16, p[2] = v >> 8, p[3] = v; }
static u32 rd32be(const u8* p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static u32 rd32le(const u8* p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
static u64 rd64le(const u8* p) { return rd32le(p) | (u64)rd32le(p + 4) << 32; }

/* The data phase of one command: len bytes as urbs of one size. The largest
 * number of bytes not over len (nor over the form) that can go in one. */
static u32 phase(u32 len, u32* urb, u32* urbs) {
    for (u32 size = g_info.urb_size; size >= HS_PAGE; size /= 2) {
        u32 n = len / size;
        if (!n) continue;
        if (n > g_info.urbs) n = g_info.urbs;
        *urb = size, *urbs = n;
        return size * n;
    }
    *urb = len, *urbs = 1;      /* (less than a page) */
    return len;
}

typedef enum { NONE, IN, OUT } Way;

/* One command: CBW, data, CSW. len is 0, or what phase() gave. Returns the CSW
 * status (0 good, 1 failed), or -1 for a transport failure. */
static int command(const u8* cdb, u8 cdb_len, Way way, u32 len, void* in, const void* out) {
    u8 cbw[HS_CBW_LEN] = {0x55, 0x53, 0x42, 0x43};
    const u32 tag = g_tag++;
    memcpy(cbw + 4, &tag, 4);
    memcpy(cbw + 8, &len, 4);
    cbw[12] = way == IN ? 0x80 : 0;
    cbw[14] = cdb_len;
    memcpy(cbw + 15, cdb, cdb_len);
    u32 urb = 0, urbs = 0;
    if (len && phase(len, &urb, &urbs) != len) return -1;
    if (hs_send(cbw, sizeof(cbw))) return -1;
    if (len && way == IN) {
        u32 got = 0;
        if (hs_receive(urb, urbs, &got) || got != len) return -1;
        memcpy(in, hs_in_data(), len);
    } else if (len) {
        memcpy(hs_out_data(), out, len);
        if (hs_send_data(urb, urbs)) return -1;
    }
    u8 csw[HS_CSW_LEN];
    if (hs_receive_csw(csw)) return -1;
    if (rd32le(csw) != CSW_SIGNATURE || rd32le(csw + 4) != tag || csw[12] > 1) {
        fail("bad CSW (phase error)");
        return -1;
    }
    /* (a drive that took less than it was sent, and says all is well) */
    if (csw[12] == 0 && way == OUT && rd32le(csw + 8)) return 1;
    return csw[12];
}

/* Why the last command failed: the sense key, -1 when it can't be read. */
static int request_sense(void) {
    const u8 cdb[6] = {0x03, 0, 0, 0, 18, 0};
    u8 sense[18] = {0};
    if (command(cdb, 6, IN, 18, sense, NULL) != 0) return -1;
    hs_logf("usb: sense key=%x asc=%02x ascq=%02x", sense[2] & 15, sense[12], sense[13]);
    return sense[2] & 15;
}

/* count blocks at lba, read into in or written from out. */
static int move_blocks(u32 lba, u32 count, Way way, u8* in, const u8* out) {
    const u32 bs = g_info.block_size;
    if (!bs || (u64)lba + count > g_info.block_count) {
        fail("blocks past the drive's end");
        return -1;
    }
    while (count) {
        const u64 left = (u64)count * bs;
        u32 urb, urbs;
        const u32 bytes = phase(left > 0x40000000 ? 0x40000000 : (u32)left, &urb, &urbs);
        const u32 n = bytes / bs;
        u8 cdb[10] = {way == IN ? 0x28 : 0x2a, 0};
        wr32be(cdb + 2, lba);
        cdb[7] = (u8)(n >> 8), cdb[8] = (u8)n;
        int rc = command(cdb, 10, way, bytes, in, out);
        if (rc == 1) {      /* once more, after the drive said why */
            const int key = request_sense();
            if (key == 7) {
                fail("the drive is write protected");
                return -1;
            }
            rc = command(cdb, 10, way, bytes, in, out);
        }
        if (rc) {
            fail(rc < 0 ? "the USB transfer failed" : way == IN ? "the drive refused a read" : "the drive refused a write");
            if (rc < 0) g_ready = false;
            return -1;
        }
        lba += n, count -= n;
        if (way == IN) in += bytes;
        else out += bytes;
    }
    return 0;
}

static int read_blocks(u32 lba, u32 count, u8* to) { return move_blocks(lba, count, IN, to, NULL); }

/* ---- FatFs's disk ---- */

DSTATUS disk_initialize(BYTE pdrv) { return pdrv == 0 && g_ready ? 0 : STA_NOINIT; }
DSTATUS disk_status(BYTE pdrv) { return pdrv == 0 && g_ready ? 0 : STA_NOINIT; }

DRESULT disk_read(BYTE pdrv, BYTE* buff, LBA_t sector, UINT count) {
    if (pdrv || !g_ready) return RES_NOTRDY;
    const u64 lba = (u64)sector + g_info.partition_lba;
    if (lba + count > g_info.block_count) return RES_PARERR;
    return read_blocks((u32)lba, count, buff) ? RES_ERROR : RES_OK;
}

DRESULT disk_write(BYTE pdrv, const BYTE* buff, LBA_t sector, UINT count) {
    if (pdrv || !g_ready) return RES_NOTRDY;
    const u64 lba = (u64)sector + g_info.partition_lba;
    if (lba + count > g_info.block_count) return RES_PARERR;
    return move_blocks((u32)lba, count, OUT, NULL, buff) ? RES_ERROR : RES_OK;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void* buff) {
    if (pdrv || !g_ready) return RES_NOTRDY;
    switch (cmd) {
    case CTRL_SYNC: {       /* SYNCHRONIZE CACHE(10); a drive without one refuses it, and has nothing to sync */
        const u8 cdb[10] = {0x35, 0};
        const int rc = command(cdb, 10, NONE, 0, NULL, NULL);
        if (rc == 1) {
            const int key = request_sense();
            return key == 5 ? RES_OK : RES_ERROR;
        }
        if (rc) g_ready = false;
        return rc ? RES_ERROR : RES_OK;
    }
    case GET_SECTOR_SIZE: *(WORD*)buff = (WORD)g_info.block_size; return RES_OK;
    case GET_SECTOR_COUNT: *(LBA_t*)buff = g_info.block_count - g_info.partition_lba; return RES_OK;
    case GET_BLOCK_SIZE: *(DWORD*)buff = 1; return RES_OK;
    default: return RES_PARERR;
    }
}

/* ---- the drive ---- */

static bool is_boot_sector(const u8* b) {
    if (b[510] != 0x55 || b[511] != 0xaa) return memcmp(b + 3, "EXFAT   ", 8) == 0;
    return memcmp(b + 3, "EXFAT   ", 8) == 0 || memcmp(b + 0x36, "FAT", 3) == 0 ||
           memcmp(b + 0x52, "FAT32", 5) == 0;
}

/* The volume's first block: the disk itself, the first FAT/exFAT partition
 * of an MBR, or the first partition of a GPT. */
static int find_partition(u32* lba) {
    const u32 bs = g_info.block_size;
    u8* b = malloc(bs * 2 > 0x2000 ? bs * 2 : 0x2000);
    if (!b) return -1;
    int rc = -1;
    if (read_blocks(0, 1, b)) goto out;
    if (is_boot_sector(b)) {
        *lba = 0, rc = 0;
        goto out;
    }
    if (b[510] != 0x55 || b[511] != 0xaa) goto out;
    for (int i = 0; i < 4; i++) {
        const u8* e = b + 446 + 16 * i;
        const u8 type = e[4];
        const u32 start = rd32le(e + 8);
        if (type == 0xee) {   /* GPT */
            if (read_blocks(1, 1, b)) goto out;
            if (memcmp(b, "EFI PART", 8)) goto out;
            const u64 entries = rd64le(b + 72);
            const u32 count = rd32le(b + 80), size = rd32le(b + 84);
            if (size < 128 || size > bs || entries > 0xffffffffu) goto out;
            for (u32 k = 0; k < count && k < 128; k++) {
                const u64 at = entries * bs + (u64)k * size;
                if (read_blocks((u32)(at / bs), 1, b)) goto out;
                const u8* g = b + at % bs;
                static const u8 zero[16];
                if (!memcmp(g, zero, 16)) continue;
                const u64 first = rd64le(g + 32);
                if (first > 0xffffffffu) goto out;
                *lba = (u32)first, rc = 0;
                goto out;
            }
            goto out;
        }
        if (start && (type == 0x07 || type == 0x0b || type == 0x0c || type == 0x0e ||
                      type == 0x06 || type == 0x04 || type == 0x01)) {
            *lba = start, rc = 0;
            goto out;
        }
    }
out:
    free(b);
    return rc;
}

static int test_ready(void) {
    const u8 cdb[6] = {0x00, 0, 0, 0, 0, 0};
    return command(cdb, 6, NONE, 0, NULL, NULL);
}

int usbdisk_open(UsbmsOpenService open_service, UsbmsLog log, u32 urb_size, u32 urbs) {
    g_error[0] = 0;
    hs_set_log(log);
    if (hs_open(open_service, 3000)) {
        fail("usb:hs could not be opened (in use?)");
        return -1;
    }
    HsDrive d;
    memset(&g_info, 0, sizeof(g_info));
    const int hs = hs_attach(urb_size * urbs, &d);
    if (hs) {
        fail(hs == -2 ? "no USB drive" : "the USB drive could not be taken");
        usbdisk_close();
        return hs == -2 ? -2 : -1;
    }
    g_info.urb_size = urb_size, g_info.urbs = urbs;

    u8 inquiry[36];
    const u8 cdb_inquiry[6] = {0x12, 0, 0, 0, 36, 0};
    if (command(cdb_inquiry, 6, IN, 36, inquiry, NULL) != 0) {
        fail("INQUIRY failed");
        goto bad;
    }
    memcpy(g_info.vendor, inquiry + 8, 8);
    memcpy(g_info.product, inquiry + 16, 16);
    int ready = -1;     /* (a drive may need a moment after power-up) */
    for (int i = 0; i < 20 && ready != 0; i++) {
        ready = test_ready();
        if (ready < 0) break;
        if (ready) request_sense(), svcSleepThread(250000000ull);
    }
    if (ready != 0) {
        fail("the drive did not become ready");
        goto bad;
    }
    u8 capacity[8];
    const u8 cdb_capacity[10] = {0x25, 0};
    if (command(cdb_capacity, 10, IN, 8, capacity, NULL) != 0) {
        fail("READ CAPACITY failed");
        goto bad;
    }
    const u32 last = rd32be(capacity);
    g_info.block_size = rd32be(capacity + 4);
    g_info.block_count = last == 0xffffffffu ? 0xffffffffu : last + 1;
    if (g_info.block_size != 512 && g_info.block_size != 4096) {
        fail("unsupported block size");
        goto bad;
    }
    if (find_partition(&g_info.partition_lba)) {
        fail("no FAT32 or exFAT partition found");
        goto bad;
    }
    hs_logf("usb: %.8s %.16s, %u blocks of %u, the volume at %u, %ux%u", g_info.vendor, g_info.product,
            g_info.block_count, g_info.block_size, g_info.partition_lba, urbs, urb_size);
    g_ready = true;
    hs_changed();       /* (what taking the drive itself signalled) */
    return 0;
bad:
    usbdisk_close();
    return -1;
}

int usbdisk_ready(void) { return g_ready; }

int usbdisk_there(void) {
    if (!g_ready) return 0;
    if (test_ready() != 0 && (request_sense() < 0 || test_ready() != 0)) g_ready = false;
    return g_ready;
}

int usbdisk_changed(void) { return hs_changed(); }

void usbdisk_close(void) {
    g_ready = false;
    hs_close();
}

const UsbDisk* usbdisk_info(void) { return &g_info; }
const char* usbdisk_error(void) { return g_error; }
