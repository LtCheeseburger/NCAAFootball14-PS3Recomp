/* What a List callback is given (listParam, order), and that OK_LAST from it
 * ends the call with CELL_OK and loads nothing.
 *
 * clang -std=gnu17 -I include libs/system/tests/test_savedata_list_details.c
 *   -o test_savedata_list_details
 * Run it in an empty folder: it leaves "lt" there. */
#include "../cellSaveData.c"
#undef NDEBUG
#include <assert.h>
#ifdef _WIN32
#include <sys/utime.h>
#define utime _utime
#define utimbuf _utimbuf
#else
#include <utime.h>
#endif
uint8_t* vm_base;
uint32_t ppu_vm_size;
int g_resv_store_active;
uint32_t g_ww_lo, g_ww_hi;
void ppu_resv_break_store(uint64_t ea) { (void)ea; }
void ps3_ww_report_inline(uint32_t a, uint64_t v, int w) { (void)a; (void)v; (void)w; }
int spu_coh_is_reserved(uint32_t a) { (void)a; return 0; }
void spu_coh_notify_write(uint32_t a) { (void)a; }
void spu_lockline_lock(void) {}
void spu_lockline_unlock(void) {}
ps3_guest_caller_fn g_ps3_guest_caller;
void ps3_hle_register_ctx(uint32_t n, const char* s, void (*f)(ppu_context*)) { (void)n; (void)s; (void)f; }

enum { SETLIST = 0x100, SETBUF = 0x200, PREFIX = 0x300, NAME = 0x340, FIXEDLIST = 0x380, BUF = 0x1000,
       LIST_CB = 0x800, STAT_CB = 0x900 };
static unsigned list_calls, stat_calls, num, given;
static s32 list_result;
static char seen[4][48], loaded[32];

static void guest_callback(u32 opd, u64 cb, u64 get, u64 set, u64 a, u64 b, u64 c, u64 d, u64 e)
{
    (void)a; (void)b; (void)c; (void)d; (void)e;
    if (opd == LIST_CB) {
        list_calls++; num = vm_read32(get); given = vm_read32(get + 4);
        for (u32 i = 0; i < given && i < 4; i++) memcpy(seen[i], vm_base + vm_read32(get + 8) + i * 48, 48);
        vm_write32(FIXEDLIST, 0);
        if (given) { memcpy(vm_base + NAME, seen[given - 1], 32); vm_write32(set + 8, 1); vm_write32(set + 12, NAME); }
        vm_write32(cb, (u32)list_result);
    } else {
        assert(opd == STAT_CB); stat_calls++;
        memcpy(loaded, vm_base + get + 32, 32);
        vm_write32(cb, 1);
    }
}
static void save(const char* name, const char* sub, const char* lparam, time_t when)
{
    char path[64]; snprintf(path, sizeof path, "lt/%s", name); ensure_dirs(path);
    CellSaveDataSystemFileParam p; memset(&p, 0, sizeof p);
    strcpy(p.title, "T"); strcpy(p.subTitle, sub); strcpy(p.listParam, lparam);
    write_param_sfo(path, &p);
    snprintf(path, sizeof path, "lt/%s/PARAM.SFO", name);
    struct utimbuf t = { when, when }; assert(utime(path, &t) == 0);
}
static s32 load(u32 type, u32 order, u32 max)
{
    vm_write32(SETLIST, type); vm_write32(SETLIST + 4, order); vm_write32(SETLIST + 8, PREFIX);
    vm_write32(SETBUF, max); vm_write32(SETBUF + 4, 0); vm_write32(SETBUF + 32, max * 48); vm_write32(SETBUF + 36, BUF);
    list_calls = stat_calls = 0; memset(seen, 0, sizeof seen); memset(loaded, 0, sizeof loaded);
    return cellSaveDataListLoad2(0, (void*)SETLIST, (void*)SETBUF, (void*)LIST_CB, (void*)STAT_CB, NULL, 0, NULL);
}
int main(void)
{
    strcpy(s_save_root, "lt");
    vm_base = calloc(1, 0x200000); assert(vm_base);
    assert(cellSaveData_set_scratch_region(0x100000, 0x20000) == CELL_OK);
    strcpy((char*)vm_base + PREFIX, "TEST");
    g_ps3_guest_caller = guest_callback;

    list_result = 1;                       /* no saves, and the title only looks */
    assert(load(0, 1, 4) == CELL_OK && list_calls == 1 && num == 0 && stat_calls == 0);
    list_result = 0;
    assert(load(0, 1, 4) == CELL_SAVEDATA_ERROR_NODATA);

    save("TEST_A", "beta", "ROSTER", 3000000); save("TEST_B", "gamma", "DYNASTY", 1000000);
    save("TEST_C", "alpha", "PROFILE", 2000000); save("OTHER", "x", "NO", 5);
    ensure_dirs("lt/TEST_EMPTY");          /* no PARAM.SFO: not a save */
    list_result = 1;
    assert(load(0, 1, 4) == CELL_OK && num == 3 && given == 3 && stat_calls == 0);
    assert(!strcmp(seen[0], "TEST_B") && !strcmp(seen[1], "TEST_C") && !strcmp(seen[2], "TEST_A"));
    assert(!strncmp(seen[0] + 32, "DYNASTY", 8) && !strncmp(seen[2] + 32, "ROSTER", 8));
    assert(load(0, 0, 4) == CELL_OK && !strcmp(seen[0], "TEST_A"));
    assert(load(1, 1, 4) == CELL_OK && !strcmp(seen[0], "TEST_C") && !strcmp(seen[2], "TEST_B"));
    assert(load(0, 0, 1) == CELL_OK && given == 1 && !strcmp(seen[0], "TEST_A"));   /* sorted, then cut */

    list_result = 0;                       /* a save the title picked is loaded */
    assert(load(0, 1, 4) == CELL_OK && stat_calls == 1 && !strcmp(loaded, "TEST_A"));
    puts("List detail checks passed");
}
