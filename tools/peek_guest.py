"""Read-only guest memory inspection for this repo's running ncaa14 process."""
import ctypes as c, struct, sys
from pathlib import Path
from ctypes import wintypes as w
k=c.WinDLL('kernel32',use_last_error=True)
class MBI(c.Structure):
 _fields_=[('BaseAddress',c.c_void_p),('AllocationBase',c.c_void_p),('AllocationProtect',w.DWORD),('RegionSize',c.c_size_t),('State',w.DWORD),('Protect',w.DWORD),('Type',w.DWORD)]
k.OpenProcess.argtypes=[w.DWORD,w.BOOL,w.DWORD]; k.OpenProcess.restype=w.HANDLE
k.VirtualQueryEx.argtypes=[w.HANDLE,c.c_void_p,c.POINTER(MBI),c.c_size_t];k.VirtualQueryEx.restype=c.c_size_t
k.ReadProcessMemory.argtypes=[w.HANDLE,c.c_void_p,c.c_void_p,c.c_size_t,c.POINTER(c.c_size_t)];k.ReadProcessMemory.restype=w.BOOL
h=k.OpenProcess(0x410,False,int(sys.argv[1]));assert h,c.get_last_error()
def read(addr,n):
 b=c.create_string_buffer(n);got=c.c_size_t()
 if not k.ReadProcessMemory(h,c.c_void_p(addr),b,n,c.byref(got)):return None
 return b.raw[:got.value]
alloc={};addr=0
while addr<0x7FFFFFFF0000:
 m=MBI()
 if not k.VirtualQueryEx(h,c.c_void_p(addr),c.byref(m),c.sizeof(m)):break
 if m.AllocationBase:alloc[m.AllocationBase]=alloc.get(m.AllocationBase,0)+m.RegionSize
 nxt=(m.BaseAddress or 0)+m.RegionSize
 if nxt<=addr:break
 addr=nxt
elf=Path('inputs/EBOOT.ELF').read_bytes();phoff=struct.unpack_from('>Q',elf,32)[0];ents,nph=struct.unpack_from('>HH',elf,54)
for i in range(nph):
 typ,flags,off,va,pa,fs,ms,al=struct.unpack_from('>IIQQQQQQ',elf,phoff+i*ents)
 if typ==1 and fs>=32:break
vm=None
for base,size in alloc.items():
 if size>=0x100010000 and read(base+va,32)==elf[off:off+32]:vm=base;break
assert vm is not None,'guest VM not found'
print('vm_base=%016X'%vm)
for arg in sys.argv[2:]:
 if arg.startswith('stack:'):
  sp=int(arg[6:],16)
  for i in range(24):
   b=read(vm+sp,32)
   if not b:break
   back,unused,lr,extra=struct.unpack('>4Q',b)
   print('frame',i,'sp=%08X back=%08X lr=%08X'%(sp,back,lr))
   if not sp<back<=0xFFFFFFFF:break
   sp=back
 else:
  a,_,n=arg.partition(':');a=int(a,16);n=int(n or '40',16);b=read(vm+a,n)
  print('EA=%08X'%a,'unreadable' if b is None else ' '.join('%08X'%v for v in struct.unpack('>%dI'%(len(b)//4),b[:len(b)//4*4])))
k.CloseHandle.argtypes=[w.HANDLE];k.CloseHandle(h)
