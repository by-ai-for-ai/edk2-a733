import struct, hashlib, sys
rel=open('kit/edk2-a733-spi-v0.6.7/ORANGEPI4PRO_EFI.fd','rb').read()
fd=bytearray(open(sys.argv[1],'rb').read())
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
