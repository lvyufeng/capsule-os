"""Run in phase11 after compiling gpt/test.c as gpt/test.so."""
import os,struct,ctypes,zlib
from pathlib import Path
f=ctypes.CDLL('./gpt/test.so').run
f.argtypes=[ctypes.c_int,ctypes.c_uint,ctypes.c_uint64]
for b in (512,4096):
 for case,expect in [('ok',2),('padded',2),('badbackup',-12),('overlap',-10),('range',-9),('hdr',-4),('crc',-7),('diff',-8),('lba',-6)]:
  fd=os.memfd_create('test')
  os.ftruncate(fd,1024*b)
  for i in [0,1]:
   a=bytearray(16384)
   for j,(lo,hi) in enumerate([(60,80),(79 if case=='overlap' else 81,1024 if case=='range' else 99)]):
    a[j*128]=1
    struct.pack_into('<QQ',a,j*128+32,lo,hi)
   if i and case=='diff':a[16]=1
   pos=1023-16384//b if i else 2
   h=bytearray(struct.pack('<8sIIIIQQQQ16sQIII',b'EFI PART',65536,92,0,0,1023 if i else 1,1 if i else 1023,40,980,b'X'*16,200 if case=='lba' or (i and case=='badbackup') else pos,32 if case=='padded' else 128,128,zlib.crc32(a[:4096] if case=='padded' else a)))
   struct.pack_into('<I',h,16,zlib.crc32(h))
   if i and case=='hdr':h[16]^=1
   if i and case=='crc':a[1]^=1
   os.pwrite(fd,h,(1023 if i else 1)*b)
   os.pwrite(fd,a,pos*b)
  result=f(fd,b,1024*b)
  assert result==expect,(b,case,result)
  os.close(fd)
print('PASS 18 GPT cases')
