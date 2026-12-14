/* SPDX-License-Identifier: GPL-2.0-or-later
 * The USB drive's device (source/usb) against a drive that is an image file:
 * usb_test <image> <work folder>. What it wrote is then looked at by run.sh
 * with fsck. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/iosupport.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include "../source/usb/usbdev.h"
#include "../source/usb/usbms_hs.h"
#include "../source/usb/fatfs/ff.h"

u64 g_tick;
static const devoptab_t* D;
int AddDevice(const devoptab_t* device) { D = device; return 0; }

/* ---- the drive: usbms_hs.h's calls, answering SCSI from the image ---- */
static int img = -1, plugged = 1, changed, attached, writes, fail_in = -1, biggest;
static u64 image_size;
static u8 in_buf[0x41000], out_buf[0x41000], csw[13];
static u32 expect, data_max;
static u8 pending[31];
static bool have_out;
static UsbmsLog logger;

void hs_set_log(UsbmsLog log) { logger = log; }
void hs_logf(const char* f, ...) { (void)f; }
int hs_open(UsbmsOpenService s, u32 w) { (void)s, (void)w; return 0; }
void hs_close(void) { attached = 0; }
void hs_detach(void) { attached = 0; }
int hs_changed(void) { const int c = changed; changed = 0; return c; }
int hs_attach(u32 data, HsDrive* d) {
    if (!plugged) return -2;
    memset(d, 0, sizeof(*d));
    data_max = data, attached = 1, have_out = false;
    return 0;
}
static u32 be32(const u8* p) { return (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
int hs_send(const void* data, u32 size) {
    if (!attached || !plugged || size != 31 || have_out) return -1;
    memcpy(pending, data, 31);
    const u8* c = pending + 15;
    memcpy(&expect, pending + 8, 4);
    memset(csw, 0, 13), memcpy(csw, "USBS", 4), memcpy(csw + 4, pending + 4, 4);
    const u64 at = (u64)be32(c + 2) * 512, n = (u64)(c[7] << 8 | c[8]) * 512;
    switch (c[0]) {
    case 0x12: memset(in_buf, ' ', 36); memcpy(in_buf + 8, "TEST", 4); break;
    case 0x00: case 0x35: break;
    case 0x03: memset(in_buf, 0, 18), in_buf[2] = 4; break;
    case 0x25: { const u32 last = (u32)(image_size / 512 - 1); u8 r[8] = {last >> 24, last >> 16, last >> 8, last, 0, 0, 2, 0}; memcpy(in_buf, r, 8); break; }
    case 0x28: if (n != expect || pread(img, in_buf, n, at) != (ssize_t)n) return -1; break;
    case 0x2a: if (n != expect || pending[12]) abort();
        writes++, have_out = true;
        if ((int)n > biggest) biggest = (int)n;
        if (fail_in > 0 && --fail_in == 0) { plugged = 0, changed = 1; return -1; }
        break;
    default: printf("unknown command %02x\n", c[0]); abort();
    }
    return 0;
}
int hs_receive(u32 urb, u32 urbs, u32* got) { if (!plugged) return -1; *got = urb * urbs; if (*got != expect || *got > data_max) abort(); return 0; }
int hs_receive_csw(u8* to) { if (!plugged || have_out) return -1; memcpy(to, csw, 13); return 0; }
const u8* hs_in_data(void) { return in_buf; }
u8* hs_out_data(void) { return out_buf; }
int hs_send_data(u32 urb, u32 urbs) {
    const u32 n = urb * urbs;
    if (!plugged) return -1;
    if (n != expect || n > data_max || !have_out) abort();
    have_out = false;
    return pwrite(img, out_buf, n, (u64)be32(pending + 17) * 512) == (ssize_t)n ? 0 : -1;
}

/* ---- */
static struct _reent R;
static int bad;
#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s (errno %d)\n", __LINE__, #x, R._errno); bad++; } } while (0)
static void say(const char* line) { printf("  [%s]\n", line); }

static u32 noise;
static void fill(u8* p, size_t n) { for (size_t i = 0; i < n; i++) noise = noise * 1664525u + 1013904223u, p[i] = noise >> 24; }

/* As DoPut does it: made, given its size, written in blocks, closed, renamed. */
static int put(const char* to, const char* keep, u64 size, size_t block, int reserve) {
    char part[300];
    snprintf(part, sizeof part, "%s.ttpart", to);
    u8 f[sizeof(FIL)];
    if (D->open_r(&R, f, part, O_WRONLY | O_CREAT | O_TRUNC, 0666)) return -1;
    if (reserve && size && D->ftruncate_r(&R, f, (off_t)size)) { const int e = R._errno; D->close_r(&R, f); D->unlink_r(&R, part); R._errno = e; return -1; }
    FILE* copy = keep ? fopen(keep, "wb") : NULL;
    u8* b = malloc(block);
    int rc = 0;
    for (u64 at = 0; at < size && !rc;) {
        const size_t n = size - at < block ? (size_t)(size - at) : block;
        fill(b, n);
        for (size_t done = 0; done < n;) {
            const ssize_t w = D->write_r(&R, f, (char*)b + done, n - done);
            if (w <= 0) { rc = -1; break; }
            done += (size_t)w;
        }
        if (copy) fwrite(b, 1, n, copy);
        at += n;
    }
    free(b);
    if (copy) fclose(copy);
    if (D->close_r(&R, f)) rc = -1;
    if (rc) return -1;
    D->unlink_r(&R, to);
    return D->rename_r(&R, part, to);
}

static int same(const char* path, const char* keep) {
    u8 f[sizeof(FIL)];
    if (D->open_r(&R, f, path, O_RDONLY, 0)) return 0;
    FILE* c = fopen(keep, "rb");
    static char a[200000], b[200000];
    int ok = 1;
    for (;;) {
        const ssize_t n = D->read_r(&R, f, a, sizeof a);
        const size_t m = fread(b, 1, sizeof b, c);
        if (n < 0 || (size_t)n != m || memcmp(a, b, m)) { ok = 0; break; }
        if (!n) break;
    }
    fclose(c);
    D->close_r(&R, f);
    return ok;
}

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    img = open(argv[1], O_RDWR);
    image_size = (u64)lseek(img, 0, SEEK_END);
    char keep[400];
#define KEEP(n) (snprintf(keep, sizeof keep, "%s/%s", argv[2], n), keep)
    struct stat st;
    struct statvfs v;
    usbdev_start(say);

    plugged = 0;
    CHECK(D->stat_r(&R, "usb:/", &st) == -1 && R._errno == ENODEV);
    plugged = 1;
    CHECK(D->stat_r(&R, "usb:/", &st) == -1);       /* (not looked for again at once) */
    g_tick += 4000000000ull;
    CHECK(D->stat_r(&R, "usb:/", &st) == 0 && S_ISDIR(st.st_mode));
    CHECK(D->statvfs_r(&R, "usb:/", &v) == 0);
    const u64 room = (u64)v.f_bavail * v.f_frsize;
    const bool exfat = strstr(argv[1], "exfat") != NULL;
    printf("  %s: %.0f MB free, clusters of %lu\n", argv[1], room / 1e6, v.f_frsize);

    CHECK(D->mkdir_r(&R, "usb:/Games", 0777) == 0);
    CHECK(D->mkdir_r(&R, "usb:/Games", 0777) == -1 && R._errno == EEXIST);
    CHECK(put("usb:/Games/Big one (\xc3\xb1, \xe6\x97\xa5\xe6\x9c\xac).nsp", KEEP("big"), 90000123, 1 << 20, 1) == 0);
    CHECK(put("usb:/Games/empty.txt", KEEP("empty"), 0, 4096, 1) == 0);
    CHECK(put("usb:/Games/one.txt", KEEP("one"), 1, 4096, 1) == 0);
    CHECK(put("usb:/Games/odd.bin", KEEP("odd"), 1234567, 7777, 0) == 0);
    CHECK(put("usb:/Games/odd.bin", KEEP("odd"), 2234567, 65536 + 13, 1) == 0);      /* (in place of the one there) */
    CHECK(biggest >= (int)(v.f_frsize < 0x10000 ? v.f_frsize : 0x10000));
    CHECK(same("usb:/Games/Big one (\xc3\xb1, \xe6\x97\xa5\xe6\x9c\xac).nsp", KEEP("big")));
    CHECK(same("usb:/Games/odd.bin", KEEP("odd")));
    CHECK(same("usb:/Games/one.txt", KEEP("one")));
    CHECK(D->stat_r(&R, "usb:/Games/odd.bin", &st) == 0 && st.st_size == 2234567 && st.st_mtime > 1700000000);

    /* holes: every other file of many taken out, then one that fits in no single run */
    for (int i = 0; i < 40; i++) {
        char name[60];
        snprintf(name, sizeof name, "usb:/Games/h%02d", i);
        CHECK(put(name, NULL, room / 50, 1 << 20, 1) == 0);
    }
    for (int i = 0; i < 40; i += 2) {
        char name[60];
        snprintf(name, sizeof name, "usb:/Games/h%02d", i);
        CHECK(D->unlink_r(&R, name) == 0);
    }
    CHECK(D->statvfs_r(&R, "usb:/", &v) == 0);
    const u64 left = (u64)v.f_bavail * v.f_frsize;
    CHECK(put("usb:/Games/pieces.xci", KEEP("pieces"), left * 2 / 3 + 5, 1 << 20, 1) == 0);
    CHECK(same("usb:/Games/pieces.xci", KEEP("pieces")));
    CHECK(same("usb:/Games/Big one (\xc3\xb1, \xe6\x97\xa5\xe6\x9c\xac).nsp", KEEP("big")));

    /* too much: said before anything is written, and nothing is lost by it */
    CHECK(D->statvfs_r(&R, "usb:/", &v) == 0);
    CHECK(put("usb:/Games/much.nsp", NULL, (u64)v.f_bavail * v.f_frsize + 1, 1 << 20, 1) == -1 && R._errno == ENOSPC);
    const u64 was = v.f_bavail;
    CHECK(D->statvfs_r(&R, "usb:/", &v) == 0 && v.f_bavail == was);
    CHECK(put("usb:/Games/much.nsp", NULL, 6000000000ull, 1 << 20, 1) == -1 && R._errno == (exfat ? ENOSPC : EFBIG));
    CHECK(put("usb:/Games/grown.nsp", NULL, (u64)v.f_bavail * v.f_frsize + 1, 1 << 20, 0) == -1 && R._errno == ENOSPC);
    CHECK(D->unlink_r(&R, "usb:/Games/grown.nsp.ttpart") == 0);

    /* folders and names */
    CHECK(D->rmdir_r(&R, "usb:/Games") == -1 && R._errno == ENOTEMPTY);
    CHECK(D->unlink_r(&R, "usb:/Games") == -1 && R._errno == EISDIR);
    CHECK(D->mkdir_r(&R, "usb:/Games/sub", 0777) == 0);
    CHECK(D->rename_r(&R, "usb:/Games/one.txt", "usb:/Games/sub/uno.txt") == 0);
    CHECK(D->rename_r(&R, "usb:/Games/nothing", "usb:/Games/x") == -1 && R._errno == ENOENT);
    CHECK(D->mkdir_r(&R, "usb:/gone", 0777) == 0 && D->rmdir_r(&R, "usb:/gone") == 0);
    u8 dir[sizeof(DIR)];
    DIR_ITER it = {0, dir};
    char name[800];
    int seen = 0;
    CHECK(D->diropen_r(&R, &it, "usb:/Games") == &it);
    while (D->dirnext_r(&R, &it, name, &st) == 0) seen++;
    CHECK(R._errno == ENOENT && D->dirclose_r(&R, &it) == 0);
    CHECK(seen == 20 + 5);      /* h, big, empty, odd, pieces, sub */
    printf("  %d entries, %d writes of up to %d KB\n", seen, writes, biggest / 1024);

    /* pulled out in the middle of a file, and put back */
    fail_in = 12;
    CHECK(put("usb:/Games/cut.nsp", NULL, 4000000, 1 << 20, 1) == -1);
    CHECK(D->stat_r(&R, "usb:/Games", &st) == -1 && R._errno == ENODEV);
    plugged = 1, changed = 1, g_tick += 4000000000ull;
    CHECK(D->stat_r(&R, "usb:/Games", &st) == 0);
    CHECK(D->stat_r(&R, "usb:/Games/cut.nsp", &st) == -1 && R._errno == ENOENT);
    CHECK(put("usb:/Games/after.nsp", KEEP("after"), 3000000, 1 << 20, 1) == 0);
    CHECK(same("usb:/Games/after.nsp", KEEP("after")));
    usbdev_stop();
    printf(bad ? "%d FAILED\n" : "all right\n", bad);
    return bad != 0;
}
