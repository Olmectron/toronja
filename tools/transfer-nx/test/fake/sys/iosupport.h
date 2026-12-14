/* newlib's device table, for the PC. */
#pragma once
#include <sys/types.h>
#include <sys/stat.h>
struct _reent { int _errno; };
typedef struct { int device; void* dirStruct; } DIR_ITER;
struct statvfs;
typedef struct {
    const char* name;
    size_t structSize;
    int (*open_r)(struct _reent*, void*, const char*, int, int);
    int (*close_r)(struct _reent*, void*);
    ssize_t (*write_r)(struct _reent*, void*, const char*, size_t);
    ssize_t (*read_r)(struct _reent*, void*, char*, size_t);
    off_t (*seek_r)(struct _reent*, void*, off_t, int);
    int (*fstat_r)(struct _reent*, void*, struct stat*);
    int (*stat_r)(struct _reent*, const char*, struct stat*);
    int (*lstat_r)(struct _reent*, const char*, struct stat*);
    int (*unlink_r)(struct _reent*, const char*);
    int (*rename_r)(struct _reent*, const char*, const char*);
    int (*mkdir_r)(struct _reent*, const char*, int);
    size_t dirStateSize;
    DIR_ITER* (*diropen_r)(struct _reent*, DIR_ITER*, const char*);
    int (*dirreset_r)(struct _reent*, DIR_ITER*);
    int (*dirnext_r)(struct _reent*, DIR_ITER*, char*, struct stat*);
    int (*dirclose_r)(struct _reent*, DIR_ITER*);
    int (*statvfs_r)(struct _reent*, const char*, struct statvfs*);
    int (*ftruncate_r)(struct _reent*, void*, off_t);
    int (*fsync_r)(struct _reent*, void*);
    int (*rmdir_r)(struct _reent*, const char*);
} devoptab_t;
int AddDevice(const devoptab_t* device);
