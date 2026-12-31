/*
 * ps3recomp - Which pages of guest memory have been written
 *
 * A renderer that keeps the converted form of a mesh or texture has to know whether the guest bytes changed since. Reading
 * them all again every frame costs more than most drawing does. Here the pages are made read-only instead: the first write to
 * one faults, a handler notes it, makes the page writable again and lets the write go on.
 *
 * THE RULE FOR HOST CODE: a write by lifted code, or by any code of this process, is caught. One by the KERNEL is not: a
 * ReadFile, fread or recv straight into a read-only page fails, without a fault that a handler could see. Every such call on
 * guest memory therefore stands between
 *
 *     vm_host_write_begin(ptr, size);      ... the call ...      vm_host_write_end(ptr, size);
 *
 * and so does everything that sets the protection of guest pages (VirtualAlloc with MEM_COMMIT makes them writable, and writes
 * to them would go unseen). From begin to end none of the pages is made read-only, however long a slow disk takes.
 *
 * Windows only. Elsewhere vm_watch_start answers 0, and the callers go on comparing bytes.
 */
#ifndef PS3EMU_VM_WATCH_H
#define PS3EMU_VM_WATCH_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifdef _WIN32
/* Pointers, NULL until vm_watch_start: a program that uses vm.h but does not link vm_watch.c needs nothing. */
__declspec(selectany) void (*g_vm_host_write_begin)(void* host, size_t size) = NULL;
__declspec(selectany) void (*g_vm_host_write_end)(void* host, size_t size) = NULL;
static inline void vm_host_write_begin(void* host, size_t size) { if (g_vm_host_write_begin) g_vm_host_write_begin(host, size); }
static inline void vm_host_write_end(void* host, size_t size) { if (g_vm_host_write_end) g_vm_host_write_end(host, size); }
#else
static inline void vm_host_write_begin(void* host, size_t size) { (void)host; (void)size; }
static inline void vm_host_write_end(void* host, size_t size) { (void)host; (void)size; }
#endif

typedef struct { uint32_t first, last; } vm_watch_span;                  /* 4 KB guest pages, both included */
typedef struct { uint64_t epoch; uint32_t blocks, pages; } vm_watch_mark; /* the write counts when the bytes were last known */

/* Installs the handler. Call it after the handler that commits guest memory on first touch, and before guest code runs.
 * 0 = not available. Further calls only answer. */
int  vm_watch_start(void);
void vm_watch_tick(void);                /* about once a frame: the clock */

/* Makes the pages read-only. 0 = no: one of them is written too often, or by the kernel at this moment. The caller then reads
 * its bytes ONCE MORE, since they may have changed just before, and asks vm_watch_mark_now for the counts. */
int  vm_watch_protect(const vm_watch_span* s, int n);
int  vm_watch_mark_now(const vm_watch_span* s, int n, vm_watch_mark* m);  /* 0 = written since vm_watch_protect */
int  vm_watch_unwritten(const vm_watch_span* s, int n, vm_watch_mark* m); /* 1 = no page written since the mark */
int  vm_watch_epoch_same(const vm_watch_mark* m);                        /* 1 = no watched page anywhere was; needs no spans */

typedef struct { unsigned long long protects, pages, refused, faults, announced, commits; } vm_watch_counts;
void vm_watch_take_counts(vm_watch_counts* out);                         /* since the last call */

#ifdef __cplusplus
}
#endif
#endif
