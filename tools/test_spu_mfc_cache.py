"""Run the real MFC lookup-cache ownership fixture on native Windows."""
import os, subprocess
from pathlib import Path
root=Path(__file__).resolve().parents[1]
spu=root/'external/ps3recomp/runtime/spu'
out=root/'build/mfc-cache'
out.mkdir(parents=True, exist_ok=True)
s=(spu/'tests/test_spu_mfc_lookup_cache.c').read_text().replace('#include <sys/mman.h>','')
s=s.replace('#include "../../platform/win32_compat.h"','#include "'+(spu.parent/'platform/win32_compat.h').as_posix()+'"')
s=s.replace('mmap(NULL, sizeof(spu_context), PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0)','VirtualAlloc(NULL, sizeof(spu_context), MEM_RESERVE | MEM_COMMIT, PAGE_NOACCESS)')
s=s.replace('inaccessible != MAP_FAILED','inaccessible != NULL').replace('munmap(inaccessible, sizeof(spu_context)) == 0','VirtualFree(inaccessible, 0, MEM_RELEASE) != 0')
f=(spu/'tests/test_spu_mfc_slots.c').read_text()
for name in ['spu_channels.c','spu_lifted_job.h']:
 f=f.replace('#include "../'+name+'"','#include "'+(spu/name).as_posix()+'"')
(out/'test_spu_mfc_slots.c').write_text(f)
(out/'cache.c').write_text(s+'\nvolatile int g_gcm_handoff_seen;\n')
common=['spu_drain.c','spu_lockstep.c','spu_coherency.c','spu_workload.c','spurs_policy.c','spurs_job.c','spu_tsp_weak.c','spu_vm_pagemap.c','spurs_policy_blob_weak.c','spu_interp.c']
subprocess.run([(os.environ.get('CC') or (r'C:\msys64\ucrt64\bin\gcc.exe' if os.path.exists(r'C:\msys64\ucrt64\bin\gcc.exe') else __import__('shutil').which('gcc'))),'-std=gnu17','-O2','-UNDEBUG','-I'+str(root/'external/ps3recomp/include'),'-I'+str(spu),'-I'+str(spu.parent/'platform'),str(out/'cache.c'),*[str(spu/c) for c in common],str(spu.parent/'platform/win32_compat.c'),'-pthread','-lm','-o',str(out/'cache.exe')],check=True)
for flag in ['0','1']:
 r=subprocess.run([str(out/'cache.exe')],env={**os.environ,'SPU_MFC_LOOKUP_CACHE':flag},capture_output=True,text=True,timeout=30)
 print('cache',flag,r.stdout)
 if r.returncode:print(r.stderr);raise SystemExit(r.returncode)
