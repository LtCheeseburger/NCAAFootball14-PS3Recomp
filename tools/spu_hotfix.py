"""Hook the lifted SPU job kernel so idle workers can sleep (game/spu_idle.c).

usage: spu_hotfix.py <spu_dir>     the folder holding job_util_job_memcpy/

Idempotent. Stops the build if the kernel no longer looks as expected."""
import os, sys

PRE = 'job_util_job_memcpy_spu_func_'
path = os.path.join(sys.argv[1], 'job_util_job_memcpy', 'spu_recomp.c')
src = open(path, encoding='utf-8', newline='').read()
TAKEN = 'ncaa_spu_busy((int)(ctx->gpr[106]._u32[0] | 1u));'      # r106: the job's record
# r116: the addresses of the two job lists, the first of which tells the game's workers from the sound's. r113: "the table
# has changed". r114: "stop".
LAP = 'ncaa_spu_lap(ctx->gpr[116]._u32[0]);'                     # what December 25 to 27 called
REST = 'ncaa_spu_rest(ctx->gpr[116]._u32[0], ctx->gpr[116]._u32[1], ctx->gpr[113]._u32[0], ctx->gpr[114]._u32[0]);'
if TAKEN in src and REST in src:
    print('[spu-hotfix] up to date'); sys.exit(0)
nl = '\r\n' if '\r\n' in src else '\n'
s = src.replace('\r\n', '\n')
def rest(s):                    # the lap hook of December 28 in place of the one before
    for old, new in ((LAP, REST), ('extern void ncaa_spu_lap(uint32_t queue);',
                                   'extern void ncaa_spu_rest(uint32_t list0, uint32_t list1, uint32_t changed, uint32_t stop);')):
        if s.count(old) != 1: sys.exit(f'[spu-hotfix] {old!r} not found once')
        s = s.replace(old, new)
    return s
def save(s, what):
    open(path, 'w', encoding='utf-8', newline='').write(rest(s).replace('\n', nl))
    print('[spu-hotfix]', what, path)
if TAKEN in s:                  # put in on December 27: the workers polled
    save(s, 'lap hook brought up to date in'); sys.exit(0)
if 'ncaa_spu_lap' in s:        # put in before December 27: did not say which job
    if s.count('ncaa_spu_busy(1);') != 1: sys.exit('[spu-hotfix] the job hook was not found once')
    save(s.replace('ncaa_spu_busy(1);', TAKEN), 'hooks brought up to date in'); sys.exit(0)
if 'ncaa_spu_idle' in s:       # put in before December 25: did not say which queue the worker serves
    for old, new in (('extern void ncaa_spu_idle(void);', 'extern void ncaa_spu_lap(uint32_t queue);'),
                     ('ncaa_spu_idle();', LAP), ('ncaa_spu_busy(1);', TAKEN)):
        if s.count(old) != 1: sys.exit(f'[spu-hotfix] {old!r} not found once')
        s = s.replace(old, new)
    save(s, 'hooks brought up to date in'); sys.exit(0)

def body_edit(fn, old, new):
    global s
    head = f'void {PRE}{fn}(spu_context* ctx) {{\n'
    if s.count(head) != 1:
        sys.exit(f'[spu-hotfix] {fn} not found once')
    i = s.index(head) + len(head); j = s.index('\n}', i)
    b = s[i:j]
    if b.count(old) != 1:
        sys.exit(f'[spu-hotfix] {fn} has changed: {old!r} not found once')
    s = s[:i] + b.replace(old, new) + s[j:]

# End of a lap: r90 == 0 means no other policy module wants this SPU, go round again.
body_edit('0003F120',
          f'if (ctx->gpr[90]._u32[0] == 0) {{ SPU_DIRECT(ctx, 0x3F01C, {PRE}0003F01C); }}',
          f'if (ctx->gpr[90]._u32[0] == 0) {{ {LAP} SPU_DIRECT(ctx, 0x3F01C, {PRE}0003F01C); }} ncaa_spu_busy(0);')
# A job was taken.
body_edit('0003F088', 'if (ctx->gpr[115]._u32[0] != 0) {', TAKEN + ' if (ctx->gpr[115]._u32[0] != 0) {')
# The kernel was told to stop.
body_edit('0003F130', 'ctx->gpr[3] = spu_il(0);', 'ncaa_spu_busy(0); ctx->gpr[3] = spu_il(0);')
first = s.index('\nvoid ' + PRE)
s = (s[:first] + '\n/* tools/spu_hotfix.py, game/spu_idle.c */\nextern void ncaa_spu_lap(uint32_t queue);\n'
     'extern void ncaa_spu_busy(int job);\n' + s[first:])
save(s, 'idle hooks in')
