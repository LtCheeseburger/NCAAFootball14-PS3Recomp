"""Run real SPU handoff fixtures on Windows, including high-LS fallback dispatch."""
import os, subprocess, re
from pathlib import Path
root = Path(__file__).resolve().parents[1]
spu = root / 'external/ps3recomp/runtime/spu'
out = root / 'build/spu-handoff'
out.mkdir(parents=True, exist_ok=True)
cc = (os.environ.get('CC') or (r'C:\msys64\ucrt64\bin\gcc.exe' if os.path.exists(r'C:\msys64\ucrt64\bin\gcc.exe') else __import__('shutil').which('gcc')))
source = (spu/'tests/test_spu_interpreter_handoff.c').read_text()
source = source.replace('../spu_helpers.h', 'spu_helpers.h').replace('../spu_interp.h', 'spu_interp.h')
# Keep the real runtime; only provide the unused renderer's diagnostic flag.
source += '\nvolatile int g_gcm_handoff_seen;\n'
source = source.replace('    spu_begin_image(77);', r'''    if (!strcmp(mode, "residency")) {
        extern void spu_overlay_register_region_reloc(uint32_t,uint32_t,uint32_t,int);
        extern void spu_overlay_note_get(spu_context*,uint32_t,const uint8_t*,uint32_t);
        for (unsigned i = 0; i < 52; i++) {
            const uint32_t base = 0x10000 + i * 0x100;
            spu_begin_image(1000+i); spu_register_function(0xB0,helper);
            spu_overlay_register_region_reloc(0x1000000+i*0x100,0x100,0x80,1000+i);
            spu_overlay_note_get(&ctx,0x1000000+i*0x100,ctx.ls+base,0x100);
        }
        for (unsigned i = 0; i < 52; i++) {
            assert(spu_lifted_lookup(&ctx,0x10030+i*0x100) == helper);
            assert(ctx.reloc_delta == (int32_t)(0x10000+i*0x100-0x80));
        }
        puts("52 resident plugins PASS"); return 0;
    }
    spu_begin_image(77);''', 1)
units = ['spu_channels.c','spu_drain.c','spu_lockstep.c','spu_coherency.c',
         'spu_workload.c','spurs_policy.c','spurs_job.c','spu_tsp_weak.c',
         'spu_vm_pagemap.c','spurs_policy_blob_weak.c','spu_interp.c']
env = {k:v for k,v in os.environ.items() if not k.startswith(('SPU_','SPURS_','YDKJ_','LBP_','GH3_'))}
for high in (False, True):
    fixture = source
    if high:
        fixture = fixture.replace('ctx.policy_mode = 1;', 'ctx.policy_mode = 0;')
        fixture = re.sub(r'0x40([0-9A-Fa-f]{2})(?![0-9A-Fa-f])', r'0x180\1', fixture)
    path = out / ('high.c' if high else 'normal.c')
    path.write_text(fixture)
    binary = path.with_suffix('.exe')
    cmd = [cc, '-std=gnu17','-O1','-UNDEBUG','-I'+str(root/'external/ps3recomp/include'),
           '-I'+str(spu),'-I'+str(root/'external/ps3recomp/runtime/platform'),str(path),
           *[str(spu/u) for u in units],str(root/'external/ps3recomp/runtime/platform/win32_compat.c'),
           '-pthread','-lm','-o',str(binary)]
    subprocess.run(cmd, check=True)
    for mode in ('top', 'top-zero', 'nested-return', 'nested-return-unlifted', 'nested-calls', 'residency'):
        if high and mode == 'top-zero': continue  # non-policy jobs return to manager at LS 0
        run = subprocess.run([str(binary),mode],env={**env,'SPU_INTERP_UNLIFTED':'1'},
                             capture_output=True,text=True,timeout=15,cwd=out)
        print(('high' if high else 'normal'),mode,run.returncode,run.stdout.strip())
        if run.returncode:
            print(run.stderr[-4000:])
            raise SystemExit(1)
print('SPU runtime handoff regressions: all passed')



