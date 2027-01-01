"""Execute two freshly lifted PIC modules and observe their real drain boundary."""
import os, struct, subprocess, sys
from pathlib import Path
root=Path(__file__).resolve().parents[1]
spu=root/'external/ps3recomp/runtime/spu'
sys.path.insert(0,str(root/'external/ps3recomp/tools'))
from wrap_spu_elf import wrap
lifter=Path(os.environ.get('SPU_TEST_LIFTER',root/'external/ps3recomp/tools/spu_lifter.py'))
lift_env={**os.environ,'PYTHONPATH':str(root/'external/ps3recomp/tools')}
out=root/'build/pic-return'; out.mkdir(parents=True, exist_ok=True)
for name,words in [('a',[0x24004080,0x24FF8081,0x1CF80081,0x35200180,0x1C004A14,0x3400C080,0x1C080081,0x35000000]),('b',[0x1C00450A,0x35000000])]:
    raw=bytes(0x30)+b''.join(struct.pack('>I',w) for w in words)
    elf=out/(name+'.elf'); elf.write_bytes(wrap(raw,base=0x80,entry=0xB0))
    subprocess.run([sys.executable,str(lifter),'--auto-functions',str(elf),
                    '--base','0x80','--return-entries','--reloc','--merge-chunks',
                    '--symbol-prefix','pic_'+name+'_','-o',str(out/name)],check=True,capture_output=True,env=lift_env)
base=(spu/'tests/test_spu_interpreter_handoff.c').read_text().replace('../spu_helpers.h','spu_helpers.h').replace('../spu_interp.h','spu_interp.h')
(out/'base_fixture.h').write_text(base)
fixture=r'''
#define main unused_fixture_main
#include "base_fixture.h"
#undef main
volatile int g_gcm_handoff_seen;
extern void pic_a_spu_recomp_register(void), pic_b_spu_recomp_register(void);
extern void spu_overlay_register_region_reloc(uint32_t,uint32_t,uint32_t,int);
extern void spu_overlay_note_get(spu_context*,uint32_t,const uint8_t*,uint32_t);
extern void __real_spu_drain_call(spu_context*,uint32_t);
static int observed;
void __wrap_spu_drain_call(spu_context* c,uint32_t ret) {
    /* Observe the ABI argument; the real runtime still owns all dispatch. */
    assert(ret == 0x10040); observed++;
    __real_spu_drain_call(c,ret);
}
static void start(spu_context* c) { c->pc=0x10030; g_spu_trampoline_fn=spu_indirect_branch; }
int main(void) {
    spu_context_init(&ctx,0); ctx.image_id=77;ctx.policy_mode=1;ctx.status=SPU_STATUS_RUNNING;
    spu_begin_image(77);spu_register_function(0x240,finish);
    spu_begin_image(901);pic_a_spu_recomp_register();
    spu_begin_image(902);pic_b_spu_recomp_register();
    spu_overlay_register_region_reloc(0x1000000,0x100,0x80,901);
    spu_overlay_register_region_reloc(0x1001000,0x100,0x80,902);
    spu_overlay_note_get(&ctx,0x1000000,ctx.ls+0x10000,0x100);
    spu_overlay_note_get(&ctx,0x1001000,ctx.ls+0x20000,0x100);
    ctx.gpr[0]=spu_link(0x240);ctx.gpr[1]._u32[0]=0x3F000;ctx.gpr[3]._u32[0]=0x20030;
    assert(spu_run_with_halt(start,&ctx)==1);
    assert(observed==1 && ctx.gpr[10]._u32[0]==1 && ctx.gpr[20]._u32[0]==1 && ctx.gpr[11]._u32[0]==1);
    puts("Cross-placement lifted PIC call: PASS");return 0;
}
'''
(out/'fixture.c').write_text(fixture)
units=['spu_channels.c','spu_drain.c','spu_lockstep.c','spu_coherency.c','spu_workload.c','spurs_policy.c','spurs_job.c','spu_tsp_weak.c','spu_vm_pagemap.c','spurs_policy_blob_weak.c','spu_interp.c']
cc=(os.environ.get('CC') or (r'C:\msys64\ucrt64\bin\gcc.exe' if os.path.exists(r'C:\msys64\ucrt64\bin\gcc.exe') else __import__('shutil').which('gcc')))
cmd=[cc,'-std=gnu17','-O1','-UNDEBUG','-I'+str(root/'external/ps3recomp/include'),'-I'+str(spu),'-I'+str(root/'external/ps3recomp/runtime/platform'),str(out/'fixture.c')]
cmd += [str(p) for n in ('a','b') for p in (out/n).glob('*.c')]
cmd += [str(spu/u) for u in units]+[str(root/'external/ps3recomp/runtime/platform/win32_compat.c'),'-pthread','-lm','-Wl,--wrap=spu_drain_call','-o',str(out/'test.exe')]
subprocess.run(cmd,check=True)
env={k:v for k,v in os.environ.items() if not k.startswith(('SPU_','SPURS_','YDKJ_','LBP_','GH3_'))}
subprocess.run([str(out/'test.exe')],check=True,env=env,timeout=15,cwd=out)

