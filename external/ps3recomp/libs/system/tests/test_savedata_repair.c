/* A save records the CRC of its files; a damaged one gives way to its newest good
 * backup; one backup per day outlives the count.
 *
 * gcc -std=gnu17 -I include libs/system/tests/test_savedata_repair.c
 *   -ffunction-sections -Wl,--gc-sections -o test_savedata_repair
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
#  include <sys/utime.h>
#  define UTIME(p, t) do { struct _utimbuf u = {t, t}; assert(_utime(p, &u) == 0); } while (0)
#else
#  include <utime.h>
#  define SETENV(k, v) setenv(k, v, 1)
#  define UTIME(p, t) do { struct utimbuf u = {t, t}; assert(utime(p, &u) == 0); } while (0)
#endif

static void put(const char* dir, const char* name, const char* data)
{
    char p[128];
    ensure_dirs(dir); snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE* f = fopen(p, "wb"); assert(f); fputs(data, f); fclose(f);
}
static int is(const char* path, const char* want)
{
    char buf[64];
    FILE* f = fopen(path, "rb");
    if (!f) return 0;
    buf[fread(buf, 1, sizeof buf - 1, f)] = 0; fclose(f);
    return !strcmp(buf, want);
}
/* A finished save, as commit_save leaves it, written an hour ago. */
static void make(const char* dir, const char* data)
{
    char p[128]; time_t old = time(NULL) - 3600;
    static const char* const files[] = {"PARAM.SFO", "DATA", "PARAM.PFD"};
    put(dir, "PARAM.SFO", "TITLE=x\n"); put(dir, "DATA", data); put(dir, "PARAM.PFD", "DATA\n");
    assert(write_sums(dir) && write_sums(dir));                 /* a second time replaces the lines */
    for (int i = 0; i < 3; i++) { snprintf(p, sizeof p, "%s/%s", dir, files[i]); UTIME(p, old); }
}
static void damage(const char* file, const char* data)          /* the date stays: nobody wrote it */
{
    FILE* f = fopen(file, "wb"); assert(f); fputs(data, f); fclose(f);
    UTIME(file, time(NULL) - 3600);
}
static u32 kept(const char* root, const char* name) { save_name n[64]; return list_names(root, name, 1, n, 64); }

int main(void)
{
    char p[160];
    strcpy(s_save_root, "st");
    make("st/A", "good");
    assert(pfd_has("st/A", "DATA") && !pfd_has("st/A", "PARAM.SFO"));
    u64 size; put("st", "crc", "123456789"); assert(file_crc("st/crc", &size) == 0xCBF43926u && size == 9);
    assert(!save_damaged("st/A"));

    /* damaged, with a damaged backup and a good one below it */
    make("st_backup/A.200-0", "bad"); damage("st_backup/A.200-0/DATA", "xxx");
    make("st_backup/A.100-0", "older"); make("st_backup/A.99-7", "oldest");
    damage("st/A/DATA", "gooX");
    assert(save_damaged("st/A"));
    repair_saves();
    assert(is("st/A/DATA", "older") && !save_damaged("st/A") && kept("st_deleted", "A.") == 1);
    assert(is("st_backup/A.100-0/DATA", "older") && !dir_exists("st_new/A"));
    repair_saves(); assert(kept("st_deleted", "A.") == 1);       /* once is enough */

    /* a missing file, a file cut short, and zeros where PARAM.SFO was */
    make("st/A", "good"); remove("st/A/DATA"); assert(save_damaged("st/A"));
    make("st/A", "good"); damage("st/A/DATA", "go"); assert(save_damaged("st/A"));
    make("st/A", "good"); { FILE* f = fopen("st/A/PARAM.SFO", "wb"); for (int i = 0; i < 8; i++) fputc(0, f); fclose(f); }
    assert(save_damaged("st/A")); repair_saves(); assert(is("st/A/DATA", "older"));

    /* edited on purpose: the file is newer than PARAM.PFD */
    make("st/B", "game"); make("st_backup/B.100-0", "old"); put("st/B", "DATA", "edit");
    assert(!save_damaged("st/B")); repair_saves(); assert(is("st/B/DATA", "edit"));
    /* no sums (an older build, RPCS3), and nothing to put in its place */
    put("st/C", "PARAM.SFO", "TITLE=x\n"); put("st/C", "DATA", "c"); assert(!save_damaged("st/C"));
    make("st/D", "d"); remove("st/D/DATA"); repair_saves(); assert(dir_has_save("st/D") && !kept("st_deleted", "D."));

    /* 3 versions, and the last one of each of 4 days */
    SETENV("PS3_SAVEDATA_BACKUPS", "3"); SETENV("PS3_SAVEDATA_DAYS", "4");
    time_t noon = time(NULL); struct tm d = *localtime(&noon); d.tm_hour = 12; d.tm_min = d.tm_sec = 0; noon = mktime(&d);
    for (int day = 0; day < 6; day++)
        for (int i = 0; i < 5; i++) { snprintf(p, sizeof p, "st_backup/E.%lld-%d", (long long)noon - day * 86400LL, i); put(p, "PARAM.SFO", "x"); }
    put("st_backup/E.mine", "PARAM.SFO", "x");
    prune_backups("E");
    for (int day = 0; day < 6; day++)
        for (int i = 0; i < 5; i++) {
            snprintf(p, sizeof p, "st_backup/E.%lld-%d", (long long)noon - day * 86400LL, i);
            assert(dir_exists(p) == (day == 0 ? i >= 2 : day < 4 && i == 4));
        }
    assert(dir_exists("st_backup/E.mine"));
    SETENV("PS3_SAVEDATA_BACKUPS", "0"); SETENV("PS3_SAVEDATA_DAYS", "0");
    prune_backups("E"); assert(kept("st_backup", "E.") == 1);
    assert(free_size_kb() > 0);
    puts("PASS");
    return 0;
}
