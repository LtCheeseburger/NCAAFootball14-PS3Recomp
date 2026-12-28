"""Post-lift hotfixes to the generated PPU C (build/gen/ppu). Idempotent.

Generated code is disposable, so behaviour changes to the title's own code are
applied here, by function, with the reason, and re-applied after every lift.

1. func_00ED5F10 (EA frontend command-buffer segment open): when the two flag
   bytes copied from the arena allocator (set to 01 01 by LoopCore's render
   descriptor) are both set, it opens a segment as current + 0x28000 bytes
   (func_00ED5A04 is the constant 0xA000 words) regardless of the arena's real
   end. The frontend arena is the 0x24000-byte block preallocated at boot, so a
   segment that starts late runs past it and overwrites the next allocation (a
   permanent listener at 0x198E7980 -> NULL calls, job stall). Take the bounded
   path instead: end = [ctx+8], the arena's real end; EA's callback then wraps.

2. func_00F0EB90, func_00F0ECD8, func_00F0F0EC (LoopRender: start a shader patch
   job): wait for the slot's last job before its control block is cleared, not
   after. See slot_wait below. NCAA_SLOT_WAIT=0 restores the game's own order.

3. func_0061AF98 (which parts of the field a camera draws): RSX_GRASS=on also draws
   the 3D grass for the cameras of a match. See match_grass below.
"""
import glob, os, re, sys

GEN = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'build', 'gen', 'ppu')
MARK = '/* ncaa14-hotfix */'

def patch_function(src, fname, fn, mark=MARK):
    m = re.search(r'^void %s\(ppu_context\* ctx\) \{.*?^\}' % fname, src, re.S | re.M)
    if not m:
        return src, False
    body = m.group(0)
    if mark in body:
        return src, True
    nb = fn(body)
    if nb == body:
        raise SystemExit(f'hotfix for {fname} did not apply')
    return src[:m.start()] + nb + src[m.end():], True

def bounded_segment(body):
    # Both flag tests branch to loc_00ED5FF8 (bounded end) when a byte is 0; make them unconditional.
    return body.replace('if (((ctx->cr >> 29) & 1)) goto loc_00ED5FF8;',
                        'if (1) goto loc_00ED5FF8; ' + MARK)

def frontend_arena_size(body):
    # func_005D044C allocates the frontend command arena with a hard-coded 0x24000
    # (lis 2; ori 0x4000), while LoopCore's frontend render descriptor asks for
    # 0x60000. NCAA_FE_ARENA=<hex bytes> overrides the size at run time (experiment).
    old = ('ctx->gpr[3] = (int64_t)(int32_t)((uint32_t)0x2 << 16);\n'
           '        ctx->gpr[3] = ctx->gpr[3] | 0x4000;\n'
           '        ctx->lr = 0x005D0898; func_00F37058(ctx);')
    nl = '\r\n' if '\r\n' in body else '\n'
    old = old.replace('\n', nl)
    new = ('ctx->gpr[3] = (int64_t)(int32_t)((uint32_t)0x2 << 16);' + nl +
           '        ctx->gpr[3] = ctx->gpr[3] | 0x4000; ' + MARK + nl +
           '        { const char* fe = getenv("NCAA_FE_ARENA"); if (fe) ctx->gpr[3] = strtoul(fe, 0, 16); }' + nl +
           '        ctx->lr = 0x005D0898; func_00F37058(ctx);')
    return body.replace(old, new)

def dbg_f0f0ec(body):
    # Debug probe (NCAA_DBG_F0F0EC=<n>): at the head of LoopRender's append-or-flush
    # loop, print the staging object (r30), the chunk descriptor (r31), the chunk size
    # (r29 = [r31+0xC]), used [r30+0xA8] and limit [r30+0xA4] for the first n passes
    # where the chunk does not fit (used + chunk > limit, i.e. a flush).
    nl = '\r\n' if '\r\n' in body else '\n'
    old = 'loc_00F0F128:' + nl + '        ctx->gpr[29] = vm_read32(ctx->gpr[31] + 0xC);'
    new = ('loc_00F0F128:' + nl + '        ctx->gpr[29] = vm_read32(ctx->gpr[31] + 0xC); ' + MARK + nl +
           '        { static long n = -1, cap = 0; if (n < 0) { const char* e = getenv("NCAA_DBG_F0F0EC"); cap = e ? atol(e) : 0; n = 0; }' + nl +
           '          if (cap && vm_read32(ctx->gpr[30] + 0xA8) + (uint32_t)ctx->gpr[29] > vm_read32(ctx->gpr[30] + 0xA4) && ++n <= cap) fprintf(stderr, "[F0F0EC] n=%ld r30=%08X r31=%08X chunk=%X used=%X limit=%X base=%08X\\n", n,' + nl +
           '            (uint32_t)ctx->gpr[30], (uint32_t)ctx->gpr[31], (uint32_t)ctx->gpr[29], vm_read32(ctx->gpr[30] + 0xA8), vm_read32(ctx->gpr[30] + 0xA4), vm_read32(ctx->gpr[30] + 0x90)); }')
    return body.replace(old, new)

def dbg_5c31f0(body):
    # Debug probe (NCAA_DBG_5C31F0=1): func_005C31F0 is the only caller of the
    # frontend frame end (func_00F241C8 -> func_00F24028: ctx slot 10 + ctx swap).
    # It runs it only if [obj+8] != 0 and byte [[obj+0x24]+0x44] != 0. Log the
    # inputs whenever they change, plus every 2000th call.
    nl = '\r\n' if '\r\n' in body else '\n'
    old = 'ctx->gpr[31] = ctx->gpr[3] | 0x0;' + nl + '        ctx->gpr[3] = vm_read32(ctx->gpr[31] + 0x8);'
    new = (old + ' ' + MARK + nl +
           '        { static int on = -1; static long n = 0; static uint32_t lk = 0xFFFFFFFFu;' + nl +
           '          if (on < 0) on = getenv("NCAA_DBG_5C31F0") ? 1 : 0;' + nl +
           '          if (on) { uint32_t o = (uint32_t)ctx->gpr[31], a8 = vm_read32(o + 8), a24 = vm_read32(o + 0x24);' + nl +
           '            uint32_t g44 = a24 ? vm_read32(a24 + 0x44) : 0, gb = g44 ? vm_read8(g44) : 0xEE;' + nl +
           '            uint32_t k = a8 ^ (gb << 24) ^ o; n++;' + nl +
           '            if (k != lk || n % 2000 == 0) { lk = k; fprintf(stderr, "[5C31F0] n=%ld tid=%llu obj=%08X [+8]=%08X [+24]=%08X [..+44]=%08X gate=%02X b4=%08X lr=%08X\\n",' + nl +
           '              n, (unsigned long long)ctx->thread_id, o, a8, a24, g44, gb, a8 ? vm_read32(a8 + 0xB4) : 0, (uint32_t)ctx->gpr[0]); } } }')
    return body.replace(old, new)

def match_grass(body):
    # Halfword 0x18 of the camera's record holds 0x0101 in cutscenes and 0x0100 in a match; the low byte is the
    # strips of 3D grass. The renderer leaves them out when the camera is higher than 5 yards (rsx_grass.h), where
    # they show as rows and cut into the ring under a player, so this adds them to huddles and close-ups.
    # Without RSX_GRASS=on nothing changes. 0061B098 is where every path through the function ends.
    nl = '\r\n' if '\r\n' in body else '\n'
    old = nl + 'loc_0061B098:' + nl
    if body.count(old) != 1:
        raise SystemExit('match grass: %d places' % body.count(old))
    return body.replace(old, old +
           '        { static int on = -1; ' + MARK + nl +
           '          if (on < 0) { const char* e = getenv("RSX_GRASS"); on = e && ((e[0] == \'1\' && !e[1]) || ((e[0] | 32) == \'o\' && (e[1] | 32) == \'n\' && !e[2])); }' + nl +
           '          if (on && vm_read16(ctx->gpr[31] + 0x18) == 0x0100) vm_write16(ctx->gpr[31] + 0x18, 0x0101); }' + nl)

def vt_guard(site):
    # LoopRender's render-object walks call a vtable slot on each object; once
    # in-game an object's vtable pointed into the GCM ring and the run ended.
    # Route the call through ncaa_vt_guard (game/main.cpp): skip + log a call
    # whose vtable or target lies outside the image.
    def fn(body):
        old = 'ctx->lr = 0x%s; if (1) { ps3_indirect_call(ctx);' % site
        new = ('ctx->lr = 0x%s; { int ncaa_vt_guard(void*, uint32_t); if (!ncaa_vt_guard(ctx, 0x%s)) goto vtg_%s; } '
               'if (1) { ps3_indirect_call(ctx);' % (site, site, site))
        if old not in body:
            return body
        body = body.replace(old, new + ' ' + MARK, 1)
        # land after the call's DRAIN_TRAMPOLINE: the next statement
        i = body.index(new)
        j = body.index('DRAIN_TRAMPOLINE(ctx); }', i) + len('DRAIN_TRAMPOLINE(ctx); }')
        return body[:j] + ' vtg_%s: ;' % site + body[j:]
    return fn

SLOT_WAIT = """/* ncaa14-hotfix-slot-wait: tools/ppu_hotfix.py, slot_wait. ctl = the shader patch controller. */
static void ncaa_slot_wait(ppu_context* ctx, uint32_t ctl) {
    PPU_MM_SNAP
    static int on = -1; if (on < 0) { const char* e = getenv("NCAA_SLOT_WAIT"); on = !(e && e[0] == '0'); }
    if (!on) return;
    const uint32_t frame = vm_read32(ctl + 0x88), n = vm_read32(ctl + 0x124);
    const uint32_t job = vm_read32(vm_read32(vm_read32(ctl + 0x104) + frame * 16) + n * 4);
    const uint32_t slot = vm_read32(vm_read32(ctl + 0x114) + frame * 16) + n * 16;
    const int late = vm_read32(slot) != 0;   /* the last job has not read its finish word: without the wait it is lost now */
    uint64_t r[13]; memcpy(r, ctx->gpr, sizeof r);
    const uint64_t lr = ctx->lr, ctr = ctx->ctr; const uint32_t cr = ctx->cr, xer = ctx->xer;
    ctx->gpr[3] = job;                        /* the job's own wait: returns at once when it has finished */
    ctx->ctr = vm_read32(vm_read32(vm_read32(job) + 0x20));
    ps3_indirect_call(ctx); DRAIN_TRAMPOLINE(ctx);
    memcpy(ctx->gpr, r, sizeof r); ctx->lr = lr; ctx->ctr = ctr; ctx->cr = cr; ctx->xer = xer;
    if (late) { static int told; if (told < 20 && ++told) fprintf(stderr, "[slot-wait] frame slot %u.%u: waited for a shader patch job that had not read its finish word\\n", frame, n); }
}

"""

def slot_wait(ctl, *before):
    # Each shader patch job polls a 16-byte block {finish, start, put, -} every 100 us and ends when finish is
    # set. The blocks belong to two frames in turn. The game clears a block and only then waits for the job that
    # used it two frames ago, so a job that is held up for longer than a frame (a busy computer) loses its finish
    # word, polls for good, and LoopRender waits for it for good: the freeze of 26 December. A console's SPUs are
    # never held up. The added wait is the game's own, moved to before the clear; the one after it then has
    # nothing left to wait for. The job never needs anything that comes after this point: its finish word was set
    # when its frame ended (func_00F0EA34).
    def fn(body):
        nl = '\r\n' if '\r\n' in body else '\n'
        for old in before:
            old = old.replace('\n', nl)
            if body.count(old) != 1:
                raise SystemExit('slot wait: %d places for %r' % (body.count(old), old))
            lead = old[:len(old) - len(old.lstrip())]
            body = body.replace(old, lead + 'ncaa_slot_wait(ctx, (uint32_t)ctx->gpr[%d]); /* ncaa14-hotfix-slot-wait */' % ctl + nl + old)
        return body
    return fn

def clear(block, zero):
    return ('        vm_write32(ctx->gpr[%d] + 0x4, ctx->gpr[%d]);\n' % (block, zero) +
            '        vm_write32(ctx->gpr[%d] + 0x8, ctx->gpr[%d]);\n' % (block, zero) +
            '        vm_write32(ctx->gpr[%d] + 0x0, ctx->gpr[%d]);' % (block, zero))

# Before the frame's first job the game also rewrites the last block through the command buffer, so wait above that.
SLOT_WAITS = [('func_00F0EB90', slot_wait(31, '        ctx->gpr[5] = vm_read32(ctx->gpr[31] + 0x9C);\n        ctx->gpr[3] = vm_read32(ctx->gpr[3] + 0xB48);')),
              ('func_00F0ECD8', slot_wait(31, clear(25, 3), clear(25, 8))),
              ('func_00F0F0EC', slot_wait(30, clear(27, 3), clear(27, 7)))]

FIXES = [('func_00ED5F10', bounded_segment), ('func_005D044C', frontend_arena_size), ('func_00F0F0EC', dbg_f0f0ec),
         ('func_005C31F0', dbg_5c31f0), ('func_0061AF98', match_grass),
         ('func_006FE7FC', vt_guard('006FE858')), ('func_006FE91C', vt_guard('006FE964')),
         ('func_006FE980', vt_guard('006FE9C8'))]

# Vector-store watch hook: vm_raw_st16 (generated header) bypasses PPU_WVAL /
# PPU_WWATCH. Report through ppu_vec_st_watch (runtime, ppu_loader.cpp) while a
# watch env var is set. Editing the header rebuilds every lifted source.
HDR = os.path.join(GEN, 'ppu_recomp.h')
hs = open(HDR, encoding='utf-8', errors='surrogateescape', newline='').read()
if 'ppu_vec_st_watch' not in hs:
    nl = '\r\n' if '\r\n' in hs else '\n'
    old = 'static inline void vm_raw_st16(uint64_t ea, const void* src) {'
    new = ('extern int g_vec_watch; void ppu_vec_st_watch(uint64_t ea, const void* src);' + nl +
           old + nl + '    if (__builtin_expect(g_vec_watch, 0)) ppu_vec_st_watch(ea, src); /* ncaa14-hotfix */')
    if hs.count(old) != 1:
        raise SystemExit('vm_raw_st16 not found in ppu_recomp.h')
    open(HDR, 'w', encoding='utf-8', errors='surrogateescape', newline='').write(hs.replace(old, new))
    print('[hotfix] vm_raw_st16 vector-store watch hook in ppu_recomp.h')

done = set()
slot_waits_done = False
for path in sorted(glob.glob(os.path.join(GEN, 'ppu_recomp_*.cpp'))):
    src = open(path, encoding='utf-8', errors='surrogateescape', newline='').read()
    changed = False
    for fname, fn in FIXES:
        if fname in done or ('void %s(' % fname) not in src:
            continue
        new, found = patch_function(src, fname, fn)
        if found:
            done.add(fname)
            if new != src:
                src, changed = new, True
                print(f'[hotfix] {fname} in {os.path.basename(path)}')
    if 'void func_00F0EB90(' in src:        # the three slot waits are in one source, with their helper
        for fname, fn in SLOT_WAITS:
            new, found = patch_function(src, fname, fn, '/* ncaa14-hotfix-slot-wait */')
            if not found:
                raise SystemExit(f'{fname} is not beside func_00F0EB90')
            if new != src:
                src, changed = new, True
                print(f'[hotfix] slot wait: {fname} in {os.path.basename(path)}')
        if 'static void ncaa_slot_wait(' not in src:
            i = src.index('void func_00F0EB90(ppu_context* ctx) {')
            src = src[:i] + SLOT_WAIT.replace('\n', '\r\n' if '\r\n' in src else '\n') + src[i:]
        slot_waits_done = True
    if changed:
        open(path, 'w', encoding='utf-8', errors='surrogateescape', newline='').write(src)
    if len(done) == len(FIXES) and slot_waits_done:
        break   # every target found: skip reading the remaining (~40 MB each) sources
missing = [f for f, _ in FIXES if f not in done] + ([] if slot_waits_done else [f for f, _ in SLOT_WAITS])
if missing:
    raise SystemExit('hotfix targets not found: ' + ', '.join(missing))
print('[hotfix] ok')
