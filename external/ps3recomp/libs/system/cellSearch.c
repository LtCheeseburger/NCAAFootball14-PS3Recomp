/* Offline XMB media search: an empty library, with asynchronous completion.
 * Event/argument layouts follow RPCS3's cellSearch module and PS3 ABI.
 * This searches user media, not the title's files or soundtrack assets. */
#include "cellSearch.h"
#include "cellSysutil.h"
#include "sysPrxForUser.h"
#include <stdint.h>
#include <stdio.h>
#ifdef _WIN32
#include <windows.h>
static SRWLOCK lock = SRWLOCK_INIT;
#define LOCK() AcquireSRWLockExclusive(&lock)
#define UNLOCK() ReleaseSRWLockExclusive(&lock)
#else
#include <pthread.h>
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
#define LOCK() pthread_mutex_lock(&lock)
#define UNLOCK() pthread_mutex_unlock(&lock)
#endif
extern void vm_write32(uint64_t, uint32_t);
#define ERR(n) ((s32)(0x8002C800u + (n)))
enum { OFF, INITIALIZING, IDLE, SEARCHING, FINALIZING };
static u32 state, cb, user, next_id, active_id, result_ea;
static s32 state_error(void) {
    return state == OFF ? ERR(6) : state == FINALIZING ? ERR(7) : ERR(2);
}
s32 cellSearchInitialize(u32 mode, u32 container, u32 callback, u32 userdata) {
    (void)container;
    if (mode != 0) return ERR(4);
    if (!callback) return ERR(1);
    LOCK();
    if (state != OFF) { UNLOCK(); return ERR(5); }
    cb = callback; user = userdata; state = INITIALIZING;
    UNLOCK();
    printf("[cellSearch] initialize cb=%08X (empty offline media library)\n", callback);
    return 0;
}
s32 cellSearchFinalize(void) {
    LOCK();
    if (state != IDLE) { s32 e = state_error(); UNLOCK(); return e; }
    state = FINALIZING; UNLOCK(); return 0;
}
s32 cellSearchStartContentSearch(u32 type, u32 key, u32 order, u32 out) {
    if (!out) return ERR(1);
    vm_write32(out, 0);
    if (type < 1 || type > 3 || key < 1 || key > 10 || order < 1 || order > 2) return ERR(1);
    LOCK();
    if (state != IDLE || active_id) { s32 e = state_error(); UNLOCK(); return e; }
    if (!result_ea) result_ea = (u32)(uintptr_t)sys_heap_malloc(0, 8);
    if (!result_ea) { UNLOCK(); return ERR(3); }
    if (++next_id == 0) ++next_id;
    active_id = next_id;
    vm_write32(out, active_id);
    vm_write32(result_ea, active_id); vm_write32(result_ea + 4, 0);
    state = SEARCHING; UNLOCK(); return 0;
}
s32 cellSearchEnd(u32 id) {
    if (!id) return ERR(13);
    LOCK();
    if (state != IDLE) { s32 e = state_error(); UNLOCK(); return e; }
    if (id != active_id) { UNLOCK(); return ERR(13); }
    active_id = 0; UNLOCK(); return 0;
}
void ps3_search_tick(void) {
    LOCK();
    u32 event = state == INITIALIZING ? 1 : state == FINALIZING ? 2 : state == SEARCHING ? 5 : 0;
    if (!event) { UNLOCK(); return; }
    const u64 args[8] = {event, 0, event == 5 ? result_ea : 0, user, 0, 0, 0, 0};
    if (cellSysutilQueueGuestCallbackArgs(cb, args) == 0) {
        state = event == 2 ? OFF : IDLE;
        if (event == 2) active_id = 0;
        printf("[cellSearch] queued completion event=%u result=0\n", event);
    }
    UNLOCK();
}
