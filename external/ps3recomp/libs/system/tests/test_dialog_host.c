/* A host that shows the questions (host_ui.h): the title hears what the player answered, once, and only if it still waits.
 *
 * clang -std=gnu17 -I include -o test_dialog_host -Wl,-dead_strip -pthread
 *   libs/system/tests/test_dialog_host.c libs/system/cellSysutil.c */
#include "../cellMsgDialog.c"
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
void np_psnr_pump(void) {}
void ps3_np_eula_tick(void) {}
void ps3_search_tick(void) {}
int ps3_savedata_busy(void) { return 0; }
const char* cellGame_get_title_id(void) { return "TEST00001"; }
/* cellSysutil.c takes these from outside; here the header has them inline. */
void write8_(uint64_t a, uint8_t v) __asm__("vm_write8");
void write8_(uint64_t a, uint8_t v) { vm_base[a] = v; }
void write32_(uint64_t a, uint32_t v) __asm__("vm_write32");
void write32_(uint64_t a, uint32_t v) { for (int i = 0; i < 4; i++) vm_base[a + i] = (uint8_t)(v >> (24 - 8 * i)); }

static unsigned calls, asked, closed;
static s32 result;
static void callback(u32 opd, u64 r, u64 user, u64 c, u64 d, u64 e, u64 f, u64 g, u64 h)
{
    (void)c; (void)d; (void)e; (void)f; (void)g; (void)h;
    assert(opd == 0x100 && user == 0x1234);
    calls++; result = (s32)r;
}

static ps3_ui_question q;
static char text[64];
static ps3_ui_done done;
static void* arg;
static int ask(const ps3_ui_question* in, ps3_ui_done d, void* a)
{
    asked++; q = *in; snprintf(text, sizeof text, "%s", in->text); done = d; arg = a;
    return PS3_UI_CLOSED;
}
static void take_down(void) { closed++; }

static void open_it(u32 type)
{
    calls = asked = closed = 0; result = 99;
    assert(cellMsgDialogOpen2(type, (void*)0x200, (void*)0x100, (void*)0x1234, NULL) == CELL_OK);
}
static void hear(unsigned n, s32 r)
{
    cellSysutilCheckCallback();
    assert(calls == n && (!n || result == r));
}

int main(void)
{
    vm_base = calloc(1, 65536); assert(vm_base);
    strcpy((char*)vm_base + 0x200, "Delete it?");
    g_ps3_guest_caller = callback;
    ps3_ui_ask = ask; ps3_ui_close = take_down;

    const u32 yesno = CELL_MSGDIALOG_TYPE_BUTTON_TYPE_YESNO, ok = CELL_MSGDIALOG_TYPE_BUTTON_TYPE_OK;
    open_it(yesno);
    assert(asked == 1 && q.kind == PS3_UI_YESNO && !strcmp(text, "Delete it?") && q.start == 0 && q.can_leave);
    hear(0, 0);                                              /* nobody has answered yet */
    done(1, arg); hear(1, CELL_MSGDIALOG_BUTTON_NO); hear(1, CELL_MSGDIALOG_BUTTON_NO);
    done(0, arg); hear(1, CELL_MSGDIALOG_BUTTON_NO);         /* a second answer reaches nobody */

    open_it(yesno | CELL_MSGDIALOG_TYPE_DEFAULT_CURSOR_NO | CELL_MSGDIALOG_TYPE_DISABLE_CANCEL_ON);
    assert(q.start == 1 && !q.can_leave);
    done(0, arg); hear(1, CELL_MSGDIALOG_BUTTON_YES);

    open_it(yesno);
    done(PS3_UI_LEFT, arg); hear(1, CELL_MSGDIALOG_BUTTON_ESCAPE);

    open_it(ok);
    assert(q.kind == PS3_UI_OK);
    done(0, arg); hear(1, CELL_MSGDIALOG_BUTTON_OK);

    /* The title takes it down first: the window goes, and the player's late answer is not reported. */
    open_it(yesno);
    assert(cellMsgDialogAbort() == CELL_OK && closed == 1);
    done(0, arg); hear(0, 0);
    open_it(yesno);
    ps3_ui_done old = done; void* old_arg = arg;
    assert(cellMsgDialogClose(0) == CELL_OK && closed == 1);
    old(0, old_arg); hear(1, CELL_MSGDIALOG_BUTTON_NONE);

    /* The answer to one question is none to the next. */
    open_it(yesno); old = done; old_arg = arg;
    open_it(yesno); assert(closed == 1);
    old(0, old_arg); hear(0, 0);
    done(1, arg); hear(1, CELL_MSGDIALOG_BUTTON_NO);

    /* No buttons: shown, and nobody waits for an answer. Progress bars stay as they were. */
    open_it(CELL_MSGDIALOG_TYPE_BUTTON_TYPE_NONE);
    assert(asked == 1 && q.kind == PS3_UI_NOTICE && !done);
    assert(cellMsgDialogAbort() == CELL_OK);
    open_it(CELL_MSGDIALOG_TYPE_PROGRESSBAR_SINGLE);
    assert(asked == 0);
    assert(cellMsgDialogAbort() == CELL_OK);
    puts("Dialogs shown by the host: checks passed");
}
