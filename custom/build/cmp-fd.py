# cmp-fd.py PUBLISHED_FD OUR_FD: patch the entry branch into our FD and count the bytes that differ.
import struct, hashlib, sys
if len(sys.argv) != 3: raise SystemExit('usage: cmp-fd.py PUBLISHED_FD OUR_FD')
rel=open(sys.argv[1],'rb').read()
fd=bytearray(open(sys.argv[2],'rb').read())
N=struct.pack('<II',0xd2804a0a,0xd370bd4a); i=fd.find(N,0x40000)
b=0x14000000|((i-4)>>2)&0x3FFFFFF; fd[4:8]=struct.pack('<I',b)
d=[k for k in range(len(rel)) if rel[k]!=fd[k]]
print('entry',hex(i),'word1 %08x'%b,'differing bytes',len(d),'sizes',len(fd),len(rel))
if d:
    runs=[];s=p=d[0]
    for k in d[1:]:
        if k-p>64: runs.append((s,p)); s=k
        p=k
    runs.append((s,p)); print('runs',len(runs),[(hex(a),hex(c)) for a,c in runs[:14]])
print('sha released',hashlib.sha256(rel).hexdigest()[:16],'ours',hashlib.sha256(fd).hexdigest()[:16])
