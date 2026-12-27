#!/usr/bin/env python3
# padinject.py BTN[*N] ... : press buttons on a virtual Xbox pad (uinput, same USB ids as the real Series pad so SDL
# uses the same button layout). BTNs: a b x y start select up down left right; "sleep:S" waits. Run as root on the board.
# Test tool: not installed in the image. Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
import fcntl, os, struct, sys, time
EV_KEY, EV_ABS = 1, 3
B={'a':0x130,'b':0x131,'x':0x133,'y':0x134,'tl':0x136,'tr':0x137,'select':0x13a,'start':0x13b,'mode':0x13c,'thumbl':0x13d,'thumbr':0x13e}
HAT={'up':(17,-1),'down':(17,1),'left':(16,-1),'right':(16,1)}
AXES={0:(-32768,32767),1:(-32768,32767),2:(0,1023),3:(-32768,32767),4:(-32768,32767),5:(0,1023),16:(-1,1),17:(-1,1)}
ver=int(sys.argv[1],16) if sys.argv[1].startswith('0x') else 0x050f; args=[a for a in sys.argv[1:] if not a.startswith('0x')]
fd=os.open('/dev/uinput',os.O_WRONLY|os.O_NONBLOCK)
fcntl.ioctl(fd,0x40045564,EV_KEY); fcntl.ioctl(fd,0x40045564,EV_ABS)
for c in B.values(): fcntl.ioctl(fd,0x40045565,c)
for a in AXES: fcntl.ioctl(fd,0x40045567,a)                 # UI_SET_ABSBIT
mx=[0]*64; mn=[0]*64
for a,(lo,hi) in AXES.items(): mx[a]=hi; mn[a]=lo
os.write(fd,struct.pack('80sHHHHi',b'Microsoft Xbox Series S|X Controller',3,0x045e,0x0b12,ver,0)+struct.pack('64i',*mx)+struct.pack('64i',*mn)+b'\0'*(8*64))
fcntl.ioctl(fd,0x5501); time.sleep(2.5)
def ev(t,c,v): os.write(fd,struct.pack('llHHi',0,0,t,c,v))
for a in args:
    if a.startswith('sleep:'): time.sleep(float(a[6:])); continue
    k,_,n=a.partition('*')
    for _ in range(int(n or 1)):
        if k in HAT: ax,v=HAT[k]; ev(EV_ABS,ax,v); ev(0,0,0); time.sleep(0.08); ev(EV_ABS,ax,0); ev(0,0,0)
        else: ev(EV_KEY,B[k],1); ev(0,0,0); time.sleep(0.08); ev(EV_KEY,B[k],0); ev(0,0,0)
        time.sleep(0.2)
time.sleep(0.5); fcntl.ioctl(fd,0x5502); os.close(fd)
