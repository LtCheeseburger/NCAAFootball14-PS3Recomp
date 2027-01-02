"""Compile the production texture-cache checksum and exercise sparse glyph edits."""
import os, subprocess
from pathlib import Path
root=Path(__file__).resolve().parents[1]
out=root/'build/texture-checksum';out.mkdir(parents=True, exist_ok=True)
p=Path(os.environ.get('RSX_TEST_BACKEND',str(root/'external/ps3recomp/libs/video/rsx_d3d12_backend.c')))
s=p.read_text(encoding='utf-8');start=s.index('static u32 tex_csum(');end=s.index('/* The DXGI format',start)
c=s.index('static u32 vp_tex_chain_csum(');chain=s[s.index('static int tex_csum_word('):s.index('\n}\n',c)+3]
v=(root/'external/ps3recomp/libs/video/rsx_vertex_fetch.c').read_text(encoding='utf-8')
a=v.index('static inline u64 mix64(');hashes=v[a:v.index('\n}\n',v.index('u64 rsx_bytes_hash(',a))+3]
OLD=os.environ.get('TEX_CSUM_WORD')=='1'      # the old way does not see the change of an opaque picture
source=f'#define OLD {int(OLD)}\n'+r'''#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <stdio.h>
typedef uint8_t u8; typedef uint32_t u32; typedef uint64_t u64;
typedef struct { u32 offset; struct { u32 face_bytes; } tl; } rsx_tex_level;
'''+hashes+s[start:end]+chain+r'''
/* What a texture's slot keeps, and one check of it: vp_upload_tex_slot. */
static u32 kept, part[4], turn;
static const rsx_tex_level lv[2]={{0,{512*512}},{512*512,{128*128/8}}};       /* a large level and a small one */
static void keep(const u8*p,u32 fmt){kept=vp_tex_chain_csum(p,fmt,lv,2,1,0,-1);for(int i=0;i<4;i++)part[i]=vp_tex_chain_csum(p,fmt,lv,2,1,0,i);}
static int same(const u8*p,u32 fmt){const u32 t=turn++&3;return vp_tex_chain_csum(p,fmt,lv,2,1,0,(int)t)==part[t]&&vp_tex_chain_csum(p,fmt,lv,2,1,0,-1)==kept;}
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
 /* Checks that take turns. Replaced as a whole: noticed at once, whichever turn it is. One sample: within four checks.
  * The small level: at once. A linear texture, which text is drawn into, has no turns. */
 static unsigned char tex[512*512+128*128/8];
 const u32 step=512*512/1024;
 for(int f=0;f<2;f++) { const u32 fmt=f?0x85:0x88;                              /* swizzled ARGB, DXT5 */
  for(int t=0;t<4;t++) {
   for(u32 i=0;i<sizeof tex;i++)tex[i]=(u8)(i*7+i/251);
   keep(tex,fmt);turn=(u32)t;
   for(int i=0;i<8;i++)assert(same(tex,fmt));
   for(u32 i=0;i<512*512;i++)tex[i]^=0x55;
   assert(!same(tex,fmt));keep(tex,fmt);
   tex[step*501]^=1;int n=0;while(n<4&&same(tex,fmt))n++;assert(n<4);keep(tex,fmt);
   tex[512*512+77]^=1;assert(!same(tex,fmt));
  } }
 /* Two pictures without transparency: in DXT5 they differ only in the second half of each block. */
 for(int t=0;t<4;t++) {
  for(u32 i=0;i<sizeof tex;i+=16) { memset(tex+i,0,16);tex[i]=tex[i+1]=0xFF;memset(tex+i+8,(int)(i/16*3+1),8); }
  memset(tex+512*512,0,sizeof tex-512*512);keep(tex,0x88);turn=(u32)t;
  for(u32 i=0;i<512*512;i+=16)memset(tex+i+8,(int)(i/16*5+2),8);
  assert(same(tex,0x88)==OLD);
 }
 puts("opaque DXT5 pictures PASS");
 for(int k=0;k<4;k++) { memset(tex,0,sizeof tex);keep(tex,0xA5);tex[step*(500u+(u32)k)]^=1;assert(!same(tex,0xA5)); }
 puts("checks that take turns PASS");
}
'''
(out/'test.c').write_text(source)
subprocess.run([(os.environ.get('CC') or (r'C:\msys64\ucrt64\bin\gcc.exe' if os.path.exists(r'C:\msys64\ucrt64\bin\gcc.exe') else __import__('shutil').which('gcc'))),'-std=c11','-O2','-UNDEBUG',str(out/'test.c'),'-o',str(out/'test.exe')],check=True)
subprocess.run([str(out/'test.exe')],check=True)

