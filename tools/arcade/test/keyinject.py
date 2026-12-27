#!/usr/bin/env python3
# keyinject.py KEY[*N] ... : press keys on a virtual keyboard (uinput). KEYs: up down left right enter esc x tab f1; "sleep:S" waits.
# Test tool: not installed in the image. Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
import fcntl, os, struct, sys, time
K={'up':103,'down':108,'left':105,'right':106,'enter':28,'esc':1,'x':45,'tab':15,'f1':59,'backspace':14}
fd=os.open('/dev/uinput',os.O_WRONLY|os.O_NONBLOCK)
fcntl.ioctl(fd,0x40045564,1)                       # UI_SET_EVBIT EV_KEY
for c in K.values(): fcntl.ioctl(fd,0x40045565,c)  # UI_SET_KEYBIT
os.write(fd,struct.pack('80sHHHHi',b'a733-test-keyboard',3,0x1,0x1,1,0)+b'\0'*(4*64*4))
fcntl.ioctl(fd,0x5501)                             # UI_DEV_CREATE
time.sleep(1.5)
def ev(t,c,v): os.write(fd,struct.pack('llHHi',0,0,t,c,v))
for a in sys.argv[1:]:
    if a.startswith('sleep:'): time.sleep(float(a[6:])); continue
    k,_,n=a.partition('*')
    for _ in range(int(n or 1)):
        ev(1,K[k],1); ev(0,0,0); time.sleep(0.06); ev(1,K[k],0); ev(0,0,0); time.sleep(0.12)
time.sleep(0.5); fcntl.ioctl(fd,0x5502); os.close(fd)
