/* A host that shows the save lists (host_ui.h): the save the player chose is the one that is loaded, written over or deleted,
 * and leaving a list or saying No changes nothing. Without a host the first save is taken, as before.
 *
 * clang -std=gnu17 -I include libs/system/tests/test_savedata_host.c
 *   -ffunction-sections -Wl,--gc-sections -o test_savedata_host
 * Run it in an empty folder: it leaves "ht" and "ht_deleted" there. */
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

enum { SETLIST = 0x100, SETBUF = 0x200, PREFIX = 0x300, NAME = 0x340, FIXEDLIST = 0x400, NEWDATA = 0x380, NEWNAME = 0x3A0, FOCUS = 0x3C0,
       WORDS = 0x600, BUF = 0x1000, LIST_CB = 0x800, STAT_CB = 0x900, FIXED_CB = 0xA00 };
static u32 focus_pos, offer_new, quiet;
static s32 stat_result;
static unsigned stat_calls;
static char used[32];

static void guest_callback(u32 opd, u64 cb, u64 get, u64 set, u64 a, u64 b, u64 c, u64 d, u64 e)
{
    (void)a; (void)b; (void)c; (void)d; (void)e;
    if (opd == LIST_CB) {
        const u32 given = vm_read32(get + 4);
        memcpy(vm_base + FIXEDLIST, vm_base + vm_read32(get + 8), given * 48);
        vm_write32(set, focus_pos); vm_write32(set + 4, FOCUS);
        vm_write32(set + 8, given); vm_write32(set + 12, FIXEDLIST);
        if (offer_new) { vm_write32(NEWDATA, offer_new - 1); vm_write32(NEWDATA + 4, NEWNAME); vm_write32(NEWDATA + 8, 0); vm_write32(set + 16, NEWDATA); }
        vm_write32(cb, 0);
    } else if (opd == FIXED_CB) {
        vm_write32(set, NAME); vm_write32(set + 8, quiet); vm_write32(cb, 0);
    } else {
        assert(opd == STAT_CB); stat_calls++;
        memcpy(used, vm_base + get + 32, 32);
        if (stat_result == CELL_SAVEDATA_CBRESULT_ERR_INVALID) vm_write32(cb + 12, WORDS);
        vm_write32(cb, (u32)stat_result);
    }
}

static int answers[8], n_answers, asked;
static struct { int kind, count, start; char text[200], row[8][64]; } q[8];
static int ask(const ps3_ui_question* in, ps3_ui_done done, void* arg)
{
    assert(!done && !arg && asked < 8);
    q[asked].kind = in->kind; q[asked].count = in->count; q[asked].start = in->start;
    snprintf(q[asked].text, sizeof q[0].text, "%s", in->text);
    for (int i = 0; i < in->count && i < 8; i++) snprintf(q[asked].row[i], 64, "%s", in->rows[i].title);
    const int a = asked < n_answers ? answers[asked] : in->kind == PS3_UI_OK ? 0 : PS3_UI_LEFT;
    asked++;
    return a;
}
static void save(const char* name, const char* sub, time_t when)
{
    char path[64]; snprintf(path, sizeof path, "ht/%s", name); ensure_dirs(path);
    CellSaveDataSystemFileParam p; memset(&p, 0, sizeof p);
    strcpy(p.title, "T"); strcpy(p.subTitle, sub);
    write_param_sfo(path, &p);
    snprintf(path, sizeof path, "ht/%s/PARAM.SFO", name);
    struct utimbuf t = { when, when }; assert(utime(path, &t) == 0);
}
static void will(int n, int a, int b, int c) { n_answers = n; answers[0] = a; answers[1] = b; answers[2] = c; asked = stat_calls = 0; used[0] = 0; memset(q, 0, sizeof q); }
static s32 list(int is_save)
{
    vm_write32(SETLIST, 0); vm_write32(SETLIST + 4, 0); vm_write32(SETLIST + 8, PREFIX);
    vm_write32(SETBUF, 8); vm_write32(SETBUF + 4, 0); vm_write32(SETBUF + 32, 8 * 48); vm_write32(SETBUF + 36, BUF);
    return is_save ? cellSaveDataListSave2(0, (void*)SETLIST, (void*)SETBUF, (void*)LIST_CB, (void*)STAT_CB, NULL, 0, NULL)
                   : cellSaveDataListLoad2(0, (void*)SETLIST, (void*)SETBUF, (void*)LIST_CB, (void*)STAT_CB, NULL, 0, NULL);
}
static s32 fixed(int is_save)
{
    return is_save ? cellSaveDataFixedSave2(0, (void*)SETLIST, (void*)SETBUF, (void*)FIXED_CB, (void*)STAT_CB, NULL, 0, NULL)
                   : cellSaveDataFixedLoad2(0, (void*)SETLIST, (void*)SETBUF, (void*)FIXED_CB, (void*)STAT_CB, NULL, 0, NULL);
}

int main(void)
{
    strcpy(s_save_root, "ht");
    vm_base = calloc(1, 0x200000); assert(vm_base);
    assert(cellSaveData_set_scratch_region(0x100000, 0x20000) == CELL_OK);
    strcpy((char*)vm_base + PREFIX, "TEST"); strcpy((char*)vm_base + FOCUS, "TEST_B"); strcpy((char*)vm_base + NEWNAME, "TEST_NEW");
    strcpy((char*)vm_base + WORDS, "Made by another user.");
    g_ps3_guest_caller = guest_callback;
    save("TEST_A", "newest", 3000000); save("TEST_B", "oldest", 1000000); save("TEST_C", "middle", 2000000);
    stat_result = 1;                                        /* the title looks at the chosen save and stops there */

    will(0, 0, 0, 0);                                       /* no host: the first one, without a word */
    assert(list(0) == CELL_OK && !strcmp(used, "TEST_A") && asked == 0);

    ps3_ui_ask = ask;
    will(1, 1, 0, 0);                                       /* sorted by name, latest first, as the title asked */
    const s32 got = list(0);
    assert(got == CELL_OK && asked == 1 && q[0].kind == PS3_UI_LIST && q[0].count == 3);
    assert(!strcmp(q[0].row[0], "newest") && !strcmp(q[0].row[1], "middle") && !strcmp(q[0].row[2], "oldest") && !strcmp(used, "TEST_C"));
    focus_pos = CELL_SAVEDATA_FOCUSPOS_DIRNAME; will(0, 0, 0, 0); list(0); assert(q[0].start == 2);
    focus_pos = CELL_SAVEDATA_FOCUSPOS_LISTTAIL; will(0, 0, 0, 0); list(0); assert(q[0].start == 2);
    focus_pos = CELL_SAVEDATA_FOCUSPOS_LATEST; will(0, 0, 0, 0); list(0); assert(q[0].start == 0);
    focus_pos = CELL_SAVEDATA_FOCUSPOS_OLDEST; will(0, 0, 0, 0); list(0); assert(q[0].start == 2);
    focus_pos = CELL_SAVEDATA_FOCUSPOS_LISTHEAD;
    will(1, PS3_UI_LEFT, 0, 0);                             /* leaves the list: nothing is loaded */
    assert(list(0) == 1 && stat_calls == 0);

    /* Saving over a save asks, starts on No, and No goes back to the list. */
    will(3, 1, 1, PS3_UI_LEFT);
    assert(list(1) == 1 && stat_calls == 0 && asked == 3 && q[1].kind == PS3_UI_YESNO && q[1].start == 1 && !strcmp(q[1].text, "Save over \"middle\"?"));
    assert(q[2].kind == PS3_UI_LIST && q[2].start == 1);
    will(2, 1, 0, 0);
    assert(list(1) == CELL_OK && !strcmp(used, "TEST_C"));
    offer_new = 1;                                          /* a new one at the top: no question */
    will(1, 0, 0, 0);
    assert(list(1) == CELL_OK && asked == 1 && q[0].count == 4 && !strcmp(q[0].row[0], "New save") && !strcmp(used, "TEST_NEW"));
    offer_new = 2; will(1, 3, 0, 0);                        /* and at the end */
    assert(list(1) == CELL_OK && !strcmp(q[0].row[3], "New save") && !strcmp(used, "TEST_NEW"));
    offer_new = 0;

    /* A save the title named itself. */
    strcpy((char*)vm_base + NAME, "TEST_B");
    quiet = 1; will(0, 0, 0, 0); assert(fixed(0) == CELL_OK && asked == 0 && !strcmp(used, "TEST_B"));
    quiet = 0; will(1, 1, 0, 0); assert(fixed(0) == 1 && !strcmp(q[0].text, "Load \"oldest\"?") && stat_calls == 0);
    will(1, 1, 0, 0); assert(fixed(1) == 1 && !strcmp(q[0].text, "Save over \"oldest\"?") && stat_calls == 0);
    will(1, 0, 0, 0); assert(fixed(1) == CELL_OK && !strcmp(used, "TEST_B"));
    strcpy((char*)vm_base + NAME, "TEST_X"); will(1, 1, 0, 0); assert(fixed(1) == 1 && !strcmp(q[0].text, "Save this data?"));

    /* What the title says about a save reaches the player. */
    strcpy((char*)vm_base + NAME, "TEST_B"); quiet = 1;
    stat_result = CELL_SAVEDATA_CBRESULT_ERR_BROKEN; will(0, 0, 0, 0);
    assert(fixed(0) < 0 && asked == 1 && q[0].kind == PS3_UI_OK && !strcmp(q[0].text, "This save is damaged."));
    stat_result = CELL_SAVEDATA_CBRESULT_ERR_INVALID; will(0, 0, 0, 0);
    assert(fixed(0) < 0 && !strcmp(q[0].text, "Made by another user."));

    /* The list for deleting: No keeps the save, Yes takes this one and no other. */
    will(3, 0, 1, PS3_UI_LEFT);
    assert(cellSaveDataDelete2(0) == CELL_OK && asked == 3 && !strncmp(q[1].text, "Delete \"", 8) && dir_has_save("ht/TEST_A") && dir_has_save("ht/TEST_B") && dir_has_save("ht/TEST_C"));
    will(3, 0, 0, PS3_UI_LEFT); cellSaveDataDelete2(0);
    assert(q[2].count == 2 && dir_has_save("ht/TEST_A") + dir_has_save("ht/TEST_B") + dir_has_save("ht/TEST_C") == 2);
    ps3_ui_ask = NULL;
    assert(cellSaveDataDelete2(0) == CELL_OK && dir_has_save("ht/TEST_A") + dir_has_save("ht/TEST_B") + dir_has_save("ht/TEST_C") == 2);
    puts("Save lists shown by the host: checks passed");
}
