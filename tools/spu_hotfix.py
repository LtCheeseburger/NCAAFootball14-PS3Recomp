"""Hook the lifted SPU job kernel so idle workers can sleep (game/spu_idle.c).

usage: spu_hotfix.py <spu_dir>     the folder holding job_util_job_memcpy/

Idempotent. Stops the build if the kernel no longer looks as expected."""
import os, sys

PRE = 'job_util_job_memcpy_spu_func_'
path = os.path.join(sys.argv[1], 'job_util_job_memcpy', 'spu_recomp.c')
src = open(path, encoding='utf-8', newline='').read()
if 'ncaa_spu_idle' in src:
    print('[spu-hotfix] up to date'); sys.exit(0)
nl = '\r\n' if '\r\n' in src else '\n'
s = src.replace('\r\n', '\n')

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
          f'if (ctx->gpr[90]._u32[0] == 0) {{ ncaa_spu_idle(); SPU_DIRECT(ctx, 0x3F01C, {PRE}0003F01C); }} ncaa_spu_busy(0);')
# A job was taken.
body_edit('0003F088', 'if (ctx->gpr[115]._u32[0] != 0) {', 'ncaa_spu_busy(1); if (ctx->gpr[115]._u32[0] != 0) {')
# The kernel was told to stop.
body_edit('0003F130', 'ctx->gpr[3] = spu_il(0);', 'ncaa_spu_busy(0); ctx->gpr[3] = spu_il(0);')
first = s.index('\nvoid ' + PRE)
s = (s[:first] + '\n/* tools/spu_hotfix.py, game/spu_idle.c */\nextern void ncaa_spu_idle(void);\n'
     'extern void ncaa_spu_busy(int job);\n' + s[first:])
open(path, 'w', encoding='utf-8', newline='').write(s.replace('\n', nl))
print('[spu-hotfix] idle hooks in', path)
