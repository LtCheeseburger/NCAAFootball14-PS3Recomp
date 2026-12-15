"""Briefly sample native x64 thread PCs and CPU time; resolve via local PDB.
No guest writes or code injection. Each context read suspends just one thread,
with ResumeThread in a finally block. Run against this repo's ncaa14.exe only.
"""
import argparse, collections, ctypes as C, json, time
from ctypes import wintypes as W
from pathlib import Path
p=argparse.ArgumentParser();p.add_argument('pid',type=int);p.add_argument('--seconds',type=float,default=15);p.add_argument('--out',required=True)
p.add_argument('--exe',help='the ncaa14.exe to profile (default build/game/ncaa14.exe); its PDB must sit beside it or in --pdb')
p.add_argument('--pdb',help='directory holding ncaa14.pdb');a=p.parse_args()
k=C.WinDLL('kernel32',use_last_error=True);d=C.WinDLL('dbghelp',use_last_error=True)
def api(lib,name,args,result):
 f=getattr(lib,name);f.argtypes=args;f.restype=result;return f
op=api(k,'OpenProcess',[W.DWORD,W.BOOL,W.DWORD],W.HANDLE)
close=api(k,'CloseHandle',[W.HANDLE],W.BOOL)
h=op(0x410,False,a.pid)
if not h:raise C.WinError(C.get_last_error())
query=api(k,'QueryFullProcessImageNameW',[W.HANDLE,W.DWORD,W.LPWSTR,C.POINTER(W.DWORD)],W.BOOL)
name=C.create_unicode_buffer(32768);n=W.DWORD(len(name));assert query(h,0,name,C.byref(n))
expected=Path(a.exe) if a.exe else Path(__file__).resolve().parents[1]/'build/game/ncaa14.exe'
if expected.name.lower()!='ncaa14.exe':raise RuntimeError('--exe must name an ncaa14.exe')
if Path(name.value).resolve()!=expected.resolve():raise RuntimeError('Refusing to profile another executable: '+name.value)
class TE(C.Structure):_fields_=[('size',W.DWORD),('usage',W.DWORD),('tid',W.DWORD),('pid',W.DWORD),('base',W.LONG),('delta',W.LONG),('flags',W.DWORD)]
snap=api(k,'CreateToolhelp32Snapshot',[W.DWORD,W.DWORD],W.HANDLE)(4,0)
first=api(k,'Thread32First',[W.HANDLE,C.POINTER(TE)],W.BOOL);nxt=api(k,'Thread32Next',[W.HANDLE,C.POINTER(TE)],W.BOOL)
ot=api(k,'OpenThread',[W.DWORD,W.BOOL,W.DWORD],W.HANDLE)
suspend=api(k,'SuspendThread',[W.HANDLE],W.DWORD);resume=api(k,'ResumeThread',[W.HANDLE],W.DWORD)
getctx=api(k,'GetThreadContext',[W.HANDLE,C.c_void_p],W.BOOL)
times=api(k,'GetThreadTimes',[W.HANDLE,*[C.POINTER(C.c_uint64)]*4],W.BOOL)
def cpu(th):
 values=[C.c_uint64() for _ in range(4)]
 return (values[2].value+values[3].value)/1e7 if times(th,*[C.byref(v) for v in values]) else 0
threads={};e=TE();e.size=C.sizeof(e);ok=first(snap,C.byref(e))
while ok:
 if e.pid==a.pid:
  th=ot(0x4A,False,e.tid) # 0x40 query, 0x8 context, 0x2 suspend
  if th:threads[e.tid]=(th,cpu(th))
 ok=nxt(snap,C.byref(e))
close(snap)
buf=C.create_string_buffer(1248);addr=(C.addressof(buf)+15)&~15
counts=collections.Counter();start=time.monotonic();rounds=0
try:
 while time.monotonic()-start<a.seconds:
  for tid,(th,_) in threads.items():
   C.memset(addr,0,1232);C.c_uint32.from_address(addr+48).value=0x100001 # CONTEXT_CONTROL
   if suspend(th)==0xFFFFFFFF:continue
   try:
    if getctx(th,addr):counts[(tid,C.c_uint64.from_address(addr+248).value)]+=1
   finally:resume(th)
  rounds+=1;time.sleep(0.01)
finally:
 cpus={tid:cpu(th)-base for tid,(th,base) in threads.items()}
 for th,_ in threads.values():close(th)
class SI(C.Structure):
 _fields_=[('SizeOfStruct',W.ULONG),('TypeIndex',W.ULONG),('Reserved',C.c_uint64*2),('Index',W.ULONG),('Size',W.ULONG),('ModBase',C.c_uint64),('Flags',W.ULONG),('Value',C.c_uint64),('Address',C.c_uint64),('Register',W.ULONG),('Scope',W.ULONG),('Tag',W.ULONG),('NameLen',W.ULONG),('MaxNameLen',W.ULONG),('Name',C.c_char*1024)]
api(d,'SymSetOptions',[W.DWORD],W.DWORD)(0x10|0x2|0x4) # lines, undecorate, deferred
init=api(d,'SymInitializeW',[W.HANDLE,W.LPCWSTR,W.BOOL],W.BOOL)
resolved=bool(init(h,';'.join(x for x in (a.pdb,str(expected.parent)) if x),True))
lookup=api(d,'SymFromAddr',[W.HANDLE,C.c_uint64,C.POINTER(C.c_uint64),C.POINTER(SI)],W.BOOL)
def sym(pc):
 s=SI();s.SizeOfStruct=88;s.MaxNameLen=1024;disp=C.c_uint64()
 if resolved and lookup(h,pc,C.byref(disp),C.byref(s)):return bytes(s.Name).decode(errors='replace')
 return hex(pc)
rows=collections.Counter()
for (tid,pc),count in counts.items():rows[(tid,sym(pc))]+=count
result={'pid':a.pid,'seconds':time.monotonic()-start,'rounds':rounds,'symbols':resolved,'cpu_seconds':cpus,'samples':[{'tid':tid,'symbol':name,'count':count} for (tid,name),count in rows.most_common()]}
Path(a.out).write_text(json.dumps(result,indent=2))
for tid,t in sorted(cpus.items(),key=lambda i:-i[1])[:10]:
 print('thread',tid,'CPU seconds',round(t,3))
 for (rtid,name),count in rows.most_common():
  if rtid==tid and count>rounds*.015:print(' ',count,name)
api(d,'SymCleanup',[W.HANDLE],W.BOOL)(h);close(h)
