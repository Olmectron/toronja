/* What source/usb needs of libnx, for the PC. */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef u32 Result; typedef int Mutex; typedef struct { int x; } Service;
static inline void mutexInit(Mutex* m) { *m = 0; }
static inline void mutexLock(Mutex* m) { if (*m) __builtin_trap(); *m = 1; }
static inline void mutexUnlock(Mutex* m) { *m = 0; }
static inline void svcSleepThread(u64 ns) { (void)ns; }
static inline Result smGetService(Service* s, const char* name) { (void)s, (void)name; return 0; }
extern u64 g_tick;
static inline u64 armGetSystemTick(void) { return g_tick; }
static inline u64 armTicksToNs(u64 t) { return t; }
