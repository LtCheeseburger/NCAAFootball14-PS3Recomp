import os
"""Exercise the real offline cellSearch HLE lifecycle and callback ABI."""
from pathlib import Path
import subprocess
root = Path(__file__).resolve().parents[1]
out = root / 'build/search-test'
out.mkdir(parents=True, exist_ok=True)
source = r'''#include "cellSearch.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
static uint8_t mem[0x10000];
static uint64_t saved[8];
static unsigned calls;
void vm_write32(uint64_t a, uint32_t v) { assert(a+4 <= sizeof mem); for(int i=0;i<4;i++) mem[a+i]=(uint8_t)(v>>(24-8*i)); }
static uint32_t rd(unsigned a) { return (mem[a]<<24)|(mem[a+1]<<16)|(mem[a+2]<<8)|mem[a+3]; }
void* sys_heap_malloc(uint32_t heap,uint32_t size) { assert(!heap && size==8); return (void*)(uintptr_t)0x1000; }
int32_t cellSysutilQueueGuestCallbackArgs(uint32_t cb,const uint64_t a[8]) { assert(cb==0x2000); for(int i=0;i<8;i++)saved[i]=a[i]; calls++; return 0; }
int main(void) {
 assert((uint32_t)cellSearchFinalize()==0x8002C806);
 assert((uint32_t)cellSearchInitialize(1,0,0x2000,3)==0x8002C804);
 assert((uint32_t)cellSearchInitialize(0,0,0,3)==0x8002C801);
 assert(!cellSearchInitialize(0,~0u,0x2000,3)); assert(!calls);
 assert((uint32_t)cellSearchInitialize(0,0,0x2000,3)==0x8002C805);
 assert((uint32_t)cellSearchStartContentSearch(1,2,1,0x100)==0x8002C802);
 ps3_search_tick(); assert(calls==1 && saved[0]==1 && !saved[1] && !saved[2] && saved[3]==3);
 ps3_search_tick(); assert(calls==1);
 assert((uint32_t)cellSearchStartContentSearch(0,2,1,0x100)==0x8002C801);
 assert(!cellSearchStartContentSearch(1,2,1,0x100)); unsigned id=rd(0x100); assert(id);
 assert(calls==1); assert((uint32_t)cellSearchFinalize()==0x8002C802);
 ps3_search_tick(); assert(calls==2 && saved[0]==5 && saved[2]==0x1000 && saved[3]==3);
 assert(rd(0x1000)==id && !rd(0x1004));
 assert((uint32_t)cellSearchEnd(id+1)==0x8002C80D); assert(!cellSearchEnd(id));
 assert(!cellSearchFinalize()); assert(calls==2); ps3_search_tick(); assert(calls==3 && saved[0]==2 && !saved[2]);
 assert(!cellSearchInitialize(0,0,0x2000,3)); ps3_search_tick(); assert(calls==4);
 puts("cellSearch lifecycle and deferred ABI PASS");
}
'''
fixture=out/'test.c'
fixture.write_text(source)
subprocess.run([(os.environ.get('CC') or (r'C:\msys64\ucrt64\bin\gcc.exe' if os.path.exists(r'C:\msys64\ucrt64\bin\gcc.exe') else __import__('shutil').which('gcc'))),'-std=c11','-UNDEBUG','-I'+str(root/'external/ps3recomp/include'),'-I'+str(root/'external/ps3recomp/libs/system'),str(fixture),str(root/'external/ps3recomp/libs/system/cellSearch.c'),'-o',str(out/'test.exe')],check=True)
subprocess.run([str(out/'test.exe')],check=True)
