/* SPDX-License-Identifier: GPL-2.0-or-later
 * The C library's device "usb:" over FatFs. See usbdev.h. One lock for all. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/iosupport.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>

#include "usbdev.h"
#include "usbdisk.h"
#include "fatfs/ff.h"

/* (no drive: looked for again after this long, or when usb:hs says so) */
#define AGAIN_NS 3000000000ull

static Mutex g_lock;
static FATFS g_fs;
static bool g_mounted, g_tried, g_slow;
static u64 g_tried_at;
static UsbmsLog g_log;

static Result open_usb_hs(Service* out) { return smGetService(out, "usb:hs"); }

DWORD get_fattime(void) {
    const time_t now = time(NULL);
    struct tm t;
    if (now <= 0 || !gmtime_r(&now, &t) || t.tm_year < 80) return (DWORD)(2026 - 1980) << 25 | 1 << 21 | 1 << 16;
    return (DWORD)(t.tm_year - 80) << 25 | (DWORD)(t.tm_mon + 1) << 21 | (DWORD)t.tm_mday << 16 |
           (DWORD)t.tm_hour << 11 | (DWORD)t.tm_min << 5 | (DWORD)(t.tm_sec / 2);
}

static time_t unix_time(WORD date, WORD clock) {
    struct tm t = {0};
    if (!date) return 0;
    t.tm_year = (date >> 9) + 80, t.tm_mon = ((date >> 5) & 15) - 1, t.tm_mday = date & 31;
    t.tm_hour = clock >> 11, t.tm_min = (clock >> 5) & 63, t.tm_sec = (clock & 31) * 2;
    return mktime(&t);
}

static int error_of(FRESULT fr) {
    switch (fr) {
    case FR_OK: return 0;
    case FR_NO_FILE: case FR_NO_PATH: return ENOENT;
    case FR_INVALID_NAME: case FR_INVALID_PARAMETER: return EINVAL;
    case FR_DENIED: return EACCES;
    case FR_EXIST: return EEXIST;
    case FR_INVALID_OBJECT: return EBADF;
    case FR_WRITE_PROTECTED: return EROFS;
    case FR_NOT_READY: case FR_INVALID_DRIVE: case FR_NOT_ENABLED: case FR_NO_FILESYSTEM: return ENODEV;
    case FR_LOCKED: return EBUSY;
    case FR_NOT_ENOUGH_CORE: return ENOMEM;
    case FR_TOO_MANY_OPEN_FILES: return EMFILE;
    default: return EIO;
    }
}

static void let_go(void) {
    if (g_mounted) f_unmount("");
    g_mounted = false;
    usbdisk_close();
}

/* The drive opened and mounted, if it is not: 0, or the errno. */
static int ready(void) {
    if (g_mounted) {
        if (!usbdisk_changed() && usbdisk_ready()) return 0;
        if (usbdisk_there()) return 0;      /* (something else was plugged in or out) */
        let_go();
        g_tried = false;
    }
    if (g_tried && armTicksToNs(armGetSystemTick() - g_tried_at) < AGAIN_NS) return ENODEV;
    /* 4 x 64 KiB a command; at the form known to work (4 x 4 KiB) once that one failed. */
    int rc = usbdisk_open(open_usb_hs, g_log, g_slow ? 0x1000 : 0x10000, 4);
    if (rc == -1 && !g_slow) {
        rc = usbdisk_open(open_usb_hs, g_log, 0x1000, 4);
        if (!rc) g_slow = true;
    }
    FRESULT fr = FR_OK;
    if (!rc) {
        fr = f_mount(&g_fs, "", 1);
        g_mounted = fr == FR_OK;
        if (!g_mounted) usbdisk_close();
    }
    g_tried = true, g_tried_at = armGetSystemTick();
    if (g_log) {
        char line[200];
        if (g_mounted)
            snprintf(line, sizeof(line), "USB drive: %s, %.1f GB, clusters of %u KB", g_fs.fs_type == FS_EXFAT ? "exFAT" : "FAT32",
                     (double)(g_fs.n_fatent - 2) * g_fs.csize * usbdisk_info()->block_size / 1e9,
                     g_fs.csize * usbdisk_info()->block_size / 1024);
        else if (fr != FR_OK)
            snprintf(line, sizeof(line), "USB drive: can't be read (FatFs %d): FAT32 and exFAT are", fr);
        else
            snprintf(line, sizeof(line), "USB drive: %s", usbdisk_error());
        g_log(line);
    }
    return g_mounted ? 0 : ENODEV;
}

/* "usb:/a/b" -> "/a/b" */
static const char* inside(const char* path) {
    const char* at = strchr(path, ':');
    at = at ? at + 1 : path;
    return *at ? at : "/";
}

#define ENTER(failure)                  \
    mutexLock(&g_lock);                 \
    int error = ready();                \
    if (error) {                        \
        mutexUnlock(&g_lock);           \
        r->_errno = error;              \
        return failure;                 \
    }
#define LEAVE(good, failure)            \
    mutexUnlock(&g_lock);               \
    if (!error) return good;            \
    r->_errno = error;                  \
    return failure;

static int dev_open(struct _reent* r, void* file, const char* path, int flags, int mode) {
    (void)mode;
    ENTER(-1)
    BYTE how = (flags & O_ACCMODE) == O_RDONLY ? FA_READ : (flags & O_ACCMODE) == O_WRONLY ? FA_WRITE : FA_READ | FA_WRITE;
    if ((flags & O_CREAT) && (flags & O_EXCL)) how |= FA_CREATE_NEW;
    else if ((flags & O_CREAT) && (flags & O_TRUNC)) how |= FA_CREATE_ALWAYS;
    else if (flags & O_CREAT) how |= FA_OPEN_ALWAYS;
    FIL* f = file;
    error = error_of(f_open(f, inside(path), how));
    if (!error && (flags & O_TRUNC) && !(flags & O_CREAT)) error = error_of(f_truncate(f));
    if (!error && (flags & O_APPEND)) error = error_of(f_lseek(f, f_size(f)));
    LEAVE(0, -1)
}

/* (an open file's calls don't look for a drive: FatFs knows a file of one that is gone) */
static int dev_close(struct _reent* r, void* file) {
    mutexLock(&g_lock);
    int error = error_of(f_close(file));
    LEAVE(0, -1)
}

static ssize_t dev_write(struct _reent* r, void* file, const char* from, size_t size) {
    UINT done = 0;
    const UINT want = size < 0x40000000 ? (UINT)size : 0x40000000;
    mutexLock(&g_lock);
    int error = error_of(f_write(file, from, want, &done));
    if (!error && want && !done) error = ENOSPC;
    LEAVE((ssize_t)done, -1)
}

static ssize_t dev_read(struct _reent* r, void* file, char* to, size_t size) {
    UINT done = 0;
    mutexLock(&g_lock);
    int error = error_of(f_read(file, to, size < 0x40000000 ? (UINT)size : 0x40000000, &done));
    LEAVE((ssize_t)done, -1)
}

static off_t dev_seek(struct _reent* r, void* file, off_t at, int from) {
    FIL* f = file;
    mutexLock(&g_lock);
    int error = 0;
    if (from == SEEK_CUR) at += (off_t)f_tell(f);
    else if (from == SEEK_END) at += (off_t)f_size(f);
    /* (never past the end: FatFs would make the file longer. ftruncate is for that) */
    if (at < 0 || (FSIZE_t)at > f_size(f)) error = EINVAL;
    else error = error_of(f_lseek(f, (FSIZE_t)at));
    LEAVE(at, -1)
}

static int dev_fstat(struct _reent* r, void* file, struct stat* st) {
    (void)r;
    memset(st, 0, sizeof(*st));
    st->st_mode = S_IFREG | 0666, st->st_nlink = 1;
    st->st_size = (off_t)f_size((FIL*)file);
    st->st_blksize = 0x20000;
    return 0;
}

static void fill(struct stat* st, const FILINFO* info) {
    memset(st, 0, sizeof(*st));
    st->st_mode = info->fattrib & AM_DIR ? S_IFDIR | 0777 : S_IFREG | 0666;
    st->st_nlink = 1;
    st->st_size = info->fattrib & AM_DIR ? 0 : (off_t)info->fsize;
    st->st_mtime = st->st_ctime = st->st_atime = unix_time(info->fdate, info->ftime);
}

static int dev_stat(struct _reent* r, const char* path, struct stat* st) {
    const char* at = inside(path);
    ENTER(-1)
    FILINFO info = {.fattrib = AM_DIR};
    if (at[strspn(at, "/")]) error = error_of(f_stat(at, &info));     /* (FatFs has no entry for the root) */
    if (!error) fill(st, &info);
    LEAVE(0, -1)
}

static int dev_unlink(struct _reent* r, const char* path) {
    ENTER(-1)
    FILINFO info;
    error = error_of(f_stat(inside(path), &info));
    if (!error && (info.fattrib & AM_DIR)) error = EISDIR;
    if (!error) error = error_of(f_unlink(inside(path)));
    LEAVE(0, -1)
}

static int dev_rmdir(struct _reent* r, const char* path) {
    ENTER(-1)
    FILINFO info;
    error = error_of(f_stat(inside(path), &info));
    if (!error && !(info.fattrib & AM_DIR)) error = ENOTDIR;
    if (!error) {
        const FRESULT fr = f_unlink(inside(path));
        error = fr == FR_DENIED ? ENOTEMPTY : error_of(fr);
    }
    LEAVE(0, -1)
}

static int dev_rename(struct _reent* r, const char* from, const char* to) {
    ENTER(-1)
    error = error_of(f_rename(inside(from), inside(to)));
    LEAVE(0, -1)
}

static int dev_mkdir(struct _reent* r, const char* path, int mode) {
    (void)mode;
    ENTER(-1)
    error = error_of(f_mkdir(inside(path)));
    LEAVE(0, -1)
}

static DIR_ITER* dev_diropen(struct _reent* r, DIR_ITER* state, const char* path) {
    ENTER(NULL)
    error = error_of(f_opendir(state->dirStruct, inside(path)));
    LEAVE(state, NULL)
}

static int dev_dirreset(struct _reent* r, DIR_ITER* state) {
    mutexLock(&g_lock);
    int error = error_of(f_rewinddir(state->dirStruct));
    LEAVE(0, -1)
}

static int dev_dirnext(struct _reent* r, DIR_ITER* state, char* name, struct stat* st) {
    FILINFO info;
    mutexLock(&g_lock);
    int error = error_of(f_readdir(state->dirStruct, &info));
    if (!error && !info.fname[0]) error = ENOENT;       /* (the end) */
    if (!error) {
        strcpy(name, info.fname);
        if (st) fill(st, &info);
    }
    LEAVE(0, -1)
}

static int dev_dirclose(struct _reent* r, DIR_ITER* state) {
    (void)r;
    mutexLock(&g_lock);
    f_closedir(state->dirStruct);
    mutexUnlock(&g_lock);
    return 0;
}

static int dev_statvfs(struct _reent* r, const char* path, struct statvfs* out) {
    (void)path;
    ENTER(-1)
    DWORD free_clusters = 0;
    FATFS* fs = NULL;
    error = error_of(f_getfree("", &free_clusters, &fs));
    if (!error) {
        memset(out, 0, sizeof(*out));
        out->f_bsize = out->f_frsize = (unsigned long)fs->csize * usbdisk_info()->block_size;
        out->f_blocks = fs->n_fatent - 2;
        out->f_bfree = out->f_bavail = free_clusters;
        out->f_namemax = 255;
    }
    LEAVE(0, -1)
}

/* A file given its length. An empty one gets all its clusters at once, in one
 * piece when there is a free run that long, so that what follows only writes
 * data (exFAT; f_expand's search on FAT32 can run over the volume's end, so
 * there the clusters are chained one by one). The place in the file stays. */
static int dev_ftruncate(struct _reent* r, void* file, off_t length) {
    FIL* f = file;
    mutexLock(&g_lock);
    int error = 0;
    const FSIZE_t now = f_size(f), place = f_tell(f), want = (FSIZE_t)length;
    if (length < 0) {
        error = EINVAL;
    } else if (g_fs.fs_type != FS_EXFAT && (u64)length > 0xffffffffull) {
        error = EFBIG;
    } else if (want < now) {
        error = error_of(f_lseek(f, want));
        if (!error) error = error_of(f_truncate(f));
        if (!error && place < want) error = error_of(f_lseek(f, place));
    } else if (want > now) {
        DWORD free_clusters = 0;
        FATFS* fs = NULL;
        error = error_of(f_getfree("", &free_clusters, &fs));
        if (!error) {
            const u64 cluster = (u64)fs->csize * usbdisk_info()->block_size;
            const u64 more = (want + cluster - 1) / cluster - (now + cluster - 1) / cluster;
            if (more > free_clusters) error = ENOSPC;
        }
        if (!error) {
            FRESULT fr = now || g_fs.fs_type != FS_EXFAT ? FR_DENIED : f_expand(f, want, 1);
            if (fr == FR_DENIED) {              /* (no free run that long, or a file with something in it) */
                fr = f_lseek(f, want);
                if (fr == FR_OK && f_size(f) != want) {
                    error = ENOSPC;
                    if (f_lseek(f, now) == FR_OK) f_truncate(f);
                }
            }
            if (!error) error = error_of(fr);
            if (!error) error = error_of(f_lseek(f, place));
        }
    }
    LEAVE(0, -1)
}

static int dev_fsync(struct _reent* r, void* file) {
    mutexLock(&g_lock);
    int error = error_of(f_sync(file));
    LEAVE(0, -1)
}

static const devoptab_t g_device = {
    .name = "usb",
    .structSize = sizeof(FIL),
    .open_r = dev_open,
    .close_r = dev_close,
    .write_r = dev_write,
    .read_r = dev_read,
    .seek_r = dev_seek,
    .fstat_r = dev_fstat,
    .stat_r = dev_stat,
    .lstat_r = dev_stat,
    .unlink_r = dev_unlink,
    .rename_r = dev_rename,
    .mkdir_r = dev_mkdir,
    .dirStateSize = sizeof(DIR),
    .diropen_r = dev_diropen,
    .dirreset_r = dev_dirreset,
    .dirnext_r = dev_dirnext,
    .dirclose_r = dev_dirclose,
    .statvfs_r = dev_statvfs,
    .ftruncate_r = dev_ftruncate,
    .fsync_r = dev_fsync,
    .rmdir_r = dev_rmdir,
};

void usbdev_start(void (*log)(const char* line)) {
    mutexInit(&g_lock);
    g_log = log;
    AddDevice(&g_device);
}

int usbdev_ready(const char** what) {
    mutexLock(&g_lock);
    const int error = ready();
    if (what) *what = error ? (*usbdisk_error() ? usbdisk_error() : "the drive can't be read: FAT32 and exFAT are") : "";
    mutexUnlock(&g_lock);
    return error;
}

void usbdev_stop(void) {
    mutexLock(&g_lock);
    let_go();
    g_tried = false;
    mutexUnlock(&g_lock);
}
