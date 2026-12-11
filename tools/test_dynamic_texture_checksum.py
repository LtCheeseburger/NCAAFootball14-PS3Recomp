"""Compile the production texture-cache checksum and exercise sparse glyph edits."""
import os, subprocess
from pathlib import Path
root=Path(__file__).resolve().parents[1]
out=root/'build/texture-checksum';out.mkdir(exist_ok=True)
p=Path(os.environ.get('RSX_TEST_BACKEND',str(root/'external/ps3recomp/libs/video/rsx_d3d12_backend.c')))
s=p.read_text();start=s.index('static u32 tex_csum(');end=s.index('/* The DXGI format',start)
source=r'''#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <stdio.h>
typedef uint8_t u8; typedef uint32_t u32; typedef uint64_t u64;
'''+s[start:end]+r'''
int main(void) {
 static unsigned char atlas[256*256*4];
 memset(atlas,0,sizeof atlas);
 u32 sparse=tex_csum(atlas,sizeof atlas), initial=tex_csum_fmt(atlas,sizeof atlas,0xA5);
 /* A blue-channel coverage texel for a glyph, between the old x=0/64/... samples. */
 atlas[4*19+3]=255;
 assert(tex_csum(atlas,sizeof atlas)==sparse);
 assert(tex_csum_fmt(atlas,sizeof atlas,0xA5)!=initial);
 u32 previous=tex_csum_fmt(atlas,sizeof atlas,0xA5);
 atlas[4*(129*256+31)+3]=128;
 assert(tex_csum(atlas,sizeof atlas)==sparse);
 assert(tex_csum_fmt(atlas,sizeof atlas,0xA5)!=previous);
 /* Existing one/two-channel atlases retain full coverage. */
 for(int fmt=0x81;fmt<=0x8B;fmt+=10) {
  memset(atlas,0,sizeof atlas);u32 before=tex_csum_fmt(atlas,sizeof atlas,fmt);
  atlas[71]=1;assert(tex_csum_fmt(atlas,sizeof atlas,fmt)!=before);
 }
 /* Larger/static-format inputs retain the existing sparse result. */
 assert(tex_csum_fmt(atlas,sizeof atlas,0x86)==tex_csum(atlas,sizeof atlas));
 assert(tex_csum_fmt(atlas,sizeof atlas,0x85)==tex_csum(atlas,sizeof atlas));
 puts("dynamic ARGB glyph coverage PASS");
}
'''
(out/'test.c').write_text(source)
subprocess.run([(os.environ.get('CC') or (r'C:\msys64\ucrt64\bin\gcc.exe' if os.path.exists(r'C:\msys64\ucrt64\bin\gcc.exe') else __import__('shutil').which('gcc'))),'-std=c11','-O2','-UNDEBUG',str(out/'test.c'),'-o',str(out/'test.exe')],check=True)
subprocess.run([str(out/'test.exe')],check=True)

