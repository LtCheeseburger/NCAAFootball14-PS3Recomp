/* A save is staged: it replaces the old one only when it is complete, and the
 * old one is kept in savedata_backup.
 *
 * gcc -std=gnu17 -I include libs/system/tests/test_savedata_staged.c
 *   -ffunction-sections -Wl,--gc-sections -o test_savedata_staged
 * Run it in an empty folder: it leaves "st" and its neighbours there. */
#include "../cellSaveData.c"
#undef NDEBUG
#include <assert.h>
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

#ifdef _WIN32
#  define SETENV(k, v) _putenv_s(k, v)
#else
#  define SETENV(k, v) setenv(k, v, 1)
#endif

enum { SETBUF = 0x200, DATA = 0x400, NAME = 0x700, PARAM = 0x1000, STAT_CB = 0x800, FILE_CB = 0x900 };
static int calls, fail_at, seen_new;   /* the title writes A and B; fail_at: the callback that gives up */
static char live_seen[8];

static char* text(const char* path)
{
    static char buf[64];
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    buf[fread(buf, 1, sizeof buf - 1, f)] = 0;
    fclose(f);
    return buf;
}
static int is(const char* path, const char* want) { char* t = text(path); return t && !strcmp(t, want); }

static void guest_callback(u32 opd, u64 cb, u64 get, u64 set, u64 a, u64 b, u64 c, u64 d, u64 e)
{
    (void)a; (void)b; (void)c; (void)d; (void)e;
    if (opd == STAT_CB) {
        calls = 0; seen_new = (int)vm_read32(get + 4);
        vm_write32(set, PARAM);
        vm_write32(cb, 0);
        return;
    }
    assert(opd == FILE_CB);
    if (++calls == fail_at) { vm_write32(cb, (u32)CELL_SAVEDATA_CBRESULT_ERR_FAILURE); return; }
    if (calls == 3) { vm_write32(cb, 1); return; }                      /* OK_LAST */
    if (calls == 2) { char* t = text("st/TEST/A"); snprintf(live_seen, sizeof live_seen, "%s", t ? t : "-"); }
    strcpy((char*)vm_base + NAME, calls == 1 ? "A" : "B");
    vm_write32(set, CELL_SAVEDATA_FILEOP_WRITE); vm_write32(set + 8, CELL_SAVEDATA_FILETYPE_NORMALFILE);
    vm_write32(set + 28, NAME); vm_write32(set + 32, 0);
    vm_write32(set + 36, 4); vm_write32(set + 40, 4); vm_write32(set + 44, DATA);
    vm_write32(cb, 0);
}
static s32 save(const char* data, int stop)
{
    memcpy(vm_base + DATA, data, 4); fail_at = stop;
    return cellSaveDataAutoSave2(0, "TEST", 0, (void*)SETBUF, (void*)STAT_CB, (void*)FILE_CB, 0, NULL);
}
static u32 backups(save_name* out) { return list_names("st_backup", "TEST.", 1, out, 16); }
static void put(const char* dir, const char* name, const char* data)
{
    char p[128];
    ensure_dirs(dir); snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE* f = fopen(p, "wb"); assert(f); fputs(data, f); fclose(f);
}

int main(void)
{
    save_name names[16]; char path[128];
    strcpy(s_save_root, "st");
    vm_base = calloc(1, 0x200000); assert(vm_base);
    assert(cellSaveData_set_scratch_region(0x100000, 0x20000) == CELL_OK);
    vm_write32(SETBUF, 16); vm_write32(SETBUF + 4, 16);
    strcpy((char*)vm_base + PARAM, "TITLE");
    g_ps3_guest_caller = guest_callback;

    assert(save("one1", 0) == CELL_OK && seen_new == 1);                /* the first save: nothing to keep */
    assert(dir_has_save("st/TEST") && is("st/TEST/A", "one1") && is("st/TEST/B", "one1"));
    assert(backups(names) == 0 && !dir_exists("st_new/TEST") && !dir_exists("st_new/TEST.ready"));

    SETENV("PS3_SAVEDATA_BACKUPS", "3");
    assert(save("two2", 0) == CELL_OK && seen_new == 0);                /* the old save becomes the backup */
    assert(!strcmp(live_seen, "one1"));                                 /* and stays in place while the new one is written */
    assert(is("st/TEST/A", "two2") && is("st/TEST/B", "two2") && backups(names) == 1);
    snprintf(path, sizeof path, "st_backup/%s/B", names[0]); assert(is(path, "one1"));
    snprintf(path, sizeof path, "st_backup/%s", names[0]); assert(dir_has_save(path));

    assert(save("bad!", 2) == CELL_SAVEDATA_ERROR_CBRESULT);            /* the title gives up after file A */
    assert(is("st/TEST/A", "two2") && is("st/TEST/B", "two2"));
    assert(backups(names) == 1 && !dir_exists("st_new/TEST"));

    put("st_new/TEST", "A", "half"); put("st_new/TEST", "JUNK", "half"); /* the program stopped while it wrote */
    assert(save("thr3", 0) == CELL_OK && is("st/TEST/A", "thr3") && !text("st/TEST/JUNK"));

    assert(rename("st/TEST", "st_new/TEST.ready") == 0);                /* it stopped between the two moves */
    put("st_new/OTHER.ready", "A", "old!"); put("st/OTHER", "A", "new!");
    recover_saves();
    assert(is("st/TEST/A", "thr3") && !dir_exists("st_new/TEST.ready"));
    assert(is("st/OTHER/A", "new!") && !dir_exists("st_new/OTHER.ready"));

    char data[5];
    for (int i = 4; i <= 8; i++) { snprintf(data, sizeof data, "no.%d", i); assert(save(data, 0) == CELL_OK); }
    assert(is("st/TEST/A", "no.8") && backups(names) == 3);             /* the newest three stay: 5, 6 and 7 */
    int seen = 0;
    for (int i = 0; i < 3; i++) {
        snprintf(path, sizeof path, "st_backup/%s/A", names[i]);
        char* t = text(path); assert(t && !strncmp(t, "no.", 3)); seen |= 1 << (t[3] - '0');
    }
    assert(seen == (1 << 5 | 1 << 6 | 1 << 7));
#ifdef _WIN32
    /* another program keeps the folder of the save open: it cannot be moved */
    HANDLE h = CreateFileA("st/TEST", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, NULL);
    assert(h != INVALID_HANDLE_VALUE);
    assert(save("lock", 0) == CELL_OK && is("st/TEST/A", "lock") && is("st/TEST/B", "lock"));
    assert(backups(names) == 3 && !dir_exists("st_new/TEST.ready"));
    CloseHandle(h);
#endif
    SETENV("PS3_SAVEDATA_BACKUPS", "0");
    assert(save("last", 0) == CELL_OK && is("st/TEST/A", "last") && backups(names) == 0);
    puts("PASS");
    return 0;
}
