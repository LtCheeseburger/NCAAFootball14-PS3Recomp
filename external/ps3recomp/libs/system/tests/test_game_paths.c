/* gcc -std=gnu17 -I include libs/system/tests/test_game_paths.c -Wl,--gc-sections -o test_game_paths
 * (macOS: clang, and -Wl,-dead_strip) */
#include "../cellGame.c"
#include <assert.h>
#include <unistd.h>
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
const char* ppu_vfs_root = ".";

int main(void)
{
    const char* temp = getenv("TEMP");
    char root[300];
    snprintf(root, sizeof(root), "%s/ps3recomp-game-paths-XXXXXX", temp ? temp : "/tmp");
    assert(mkdtemp(root));
    vm_base = calloc(1, 65536); assert(vm_base);
    cellGame_set_content_path(root);
    memcpy(vm_base + 0x100, "TEST00000", 10);
    assert(cellGameDataCheck(3, (void*)0x100, (void*)0x200) == CELL_GAME_RET_NONE);
    assert(cellGameCreateGameData((void*)0x300, (void*)0x400, (void*)0x500) == CELL_OK);
    assert(strcmp((char*)vm_base + 0x400, "/dev_hdd0/game/TEST00000") == 0);
    assert(strcmp((char*)vm_base + 0x500, "/dev_hdd0/game/TEST00000/USRDIR") == 0);
    assert(cellGameDataCheck(3, (void*)0x100, NULL) == CELL_OK);
    char host[600];
    snprintf(host, sizeof(host), "%s/TEST00000/USRDIR", root);
    assert(dir_exists(host)); assert(rmdir(host) == 0);
    snprintf(host, sizeof(host), "%s/TEST00000", root);
    assert(rmdir(host) == 0);
    /* A host path may be longer than a guest's 128 characters. Cut off there, the folder was never found, and the title took every start for its first. */
    char deep[500];
    snprintf(deep, sizeof(deep), "%s/%0120d", root, 7);
    cellGame_set_content_path(deep);
    assert(cellGameDataCheck(3, (void*)0x100, (void*)0x200) == CELL_GAME_RET_NONE);
    assert(cellGameCreateGameData((void*)0x300, (void*)0x400, (void*)0x500) == CELL_OK);
    assert(cellGameDataCheck(3, (void*)0x100, NULL) == CELL_OK);
    snprintf(host, sizeof(host), "%s/TEST00000/USRDIR", deep);
    assert(dir_exists(host)); assert(rmdir(host) == 0);
    snprintf(host, sizeof(host), "%s/TEST00000", deep);
    assert(rmdir(host) == 0); assert(rmdir(deep) == 0); assert(rmdir(root) == 0);
    free(vm_base);
    puts("Game creation returns guest paths and creates host directories");
}
