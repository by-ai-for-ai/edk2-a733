#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Log in on an A733 board's serial console and run commands, printing the output.
Secrets passed with --secret-file are substituted for {SECRET} and masked as *** in everything printed.
Usage: a733-serial-run.py -d DEV [-u user -p pass] [--secret-file F] 'cmd1' 'cmd2' ..."""
import argparse, os, sys, termios, time, select

def opentty(dev, baud=termios.B115200):
    fd = os.open(dev, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    a = termios.tcgetattr(fd)
    a[0] = 0; a[1] = 0; a[3] = 0
    a[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
    a[4] = a[5] = baud
    termios.tcsetattr(fd, termios.TCSANOW, a); termios.tcflush(fd, termios.TCIOFLUSH)
    return fd

def read_until(fd, pats, timeout):
    buf = b''; end = time.time() + timeout
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.2)
        if r:
            try: buf += os.read(fd, 4096)
            except BlockingIOError: pass
            for p in pats:
                if p in buf: return buf, p
    return buf, None

ap = argparse.ArgumentParser(); ap.add_argument('-d', required=True); ap.add_argument('-u', default='orangepi')
ap.add_argument('-p', default='orangepi'); ap.add_argument('--secret-file'); ap.add_argument('--timeout', type=float, default=60)
ap.add_argument('cmds', nargs='*'); a = ap.parse_args()
secret = open(a.secret_file).read().strip() if a.secret_file else None
mask = lambda b: (b.decode('utf-8', 'replace').replace(secret, '***') if secret else b.decode('utf-8', 'replace'))
fd = opentty(a.d)
w = lambda s: os.write(fd, s.encode())
w('\r'); buf, p = read_until(fd, [b'login:', b'$ ', b'# ', b'__P__ '], 8)
if p == b'login:':
    w(a.u + '\r'); read_until(fd, [b'assword'], 8); w(a.p + '\r'); buf, p = read_until(fd, [b'$ ', b'# ', b'incorrect'], 20)
    if p == b'incorrect': sys.exit('login failed')
if p is None: print(mask(buf)); sys.exit('no shell prompt on the console')
w("stty -echo; set +o history; bind 'set enable-bracketed-paste off' 2>/dev/null; PS1='_''_P__ '\r"); time.sleep(1.5); read_until(fd, [b'__P__ '], 3)
for c in a.cmds:
    c = c.replace('{SECRET}', secret) if secret else c
    w(c + '\r'); out, p = read_until(fd, [b'__P__ '], a.timeout)
    print('$', mask(c.encode())); print(mask(out.replace(b'__P__ ', b'')).strip())
w('stty echo; set -o history\r')
