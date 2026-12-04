#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""a733-console: capture an A733 board's boot console when you don't know the baud rate.

Allwinner boot0 does not always print at 115200 (an Orange Pi 4 Pro printed at ~56000
while its DRAM/clock setup was misbehaving), so a fixed-rate capture can show garbage.
boot0 prints the same banner on every power-on, so this tool:

  1. listens at one candidate rate until a burst of bytes arrives (a boot),
  2. scores the burst (fraction of printable ASCII/CR/LF),
  3. if it is not clean, switches to the next candidate rate and waits for the next
     power cycle; once a rate scores >= --lock, it stays there and logs everything.

Any rate is set through termios2 (BOTHER), so non-standard rates like 56000 work if the
USB-UART can generate them (CP2102 snaps to its nearest supported rate).

Usage:  a733-console.py [-d /dev/ttyUSB0] [-o boot.log] [--rates 115200,56000,...]
Power-cycle the board each time it says "waiting for a boot".
"""
import argparse, array, fcntl, os, sys, termios, time

TCGETS2, TCSETS2 = 0x802C542A, 0x402C542B
BOTHER, CBAUD = 0o010000, 0o010017
DEFAULT_RATES = [115200, 56000, 57600, 1500000, 921600, 230400, 38400, 19200, 9600]


def set_rate(fd, baud):
    t = array.array('i', [0] * 64)
    fcntl.ioctl(fd, TCGETS2, t)
    t[0] = t[1] = t[3] = 0                                   # raw: iflag, oflag, lflag
    t[2] = (t[2] & ~(CBAUD | termios.PARENB | termios.CSTOPB | termios.CSIZE)) \
        | BOTHER | termios.CS8 | termios.CREAD | termios.CLOCAL
    t[9] = t[10] = baud                                      # c_ispeed, c_ospeed
    fcntl.ioctl(fd, TCSETS2, t)
    fcntl.ioctl(fd, TCGETS2, t)
    termios.tcflush(fd, termios.TCIFLUSH)
    return t[9]


def score(buf):
    if not buf:
        return 0.0
    good = sum(1 for c in buf if 32 <= c < 127 or c in (9, 10, 13))
    return good / len(buf)


def read_burst(fd, quiet=1.5, first_timeout=None):
    """Wait for bytes, then read until the line has been quiet for `quiet` seconds."""
    buf = bytearray()
    start = time.time()
    last = None
    while True:
        try:
            d = os.read(fd, 4096)
        except BlockingIOError:
            d = b''
        now = time.time()
        if d:
            buf += d
            last = now
        elif last and now - last > quiet:
            return bytes(buf)
        elif not last and first_timeout and now - start > first_timeout:
            return b''
        else:
            time.sleep(0.02)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('-d', '--device', default='/dev/ttyUSB0')
    ap.add_argument('-o', '--out', default='boot-console.log')
    ap.add_argument('--rates', default=','.join(map(str, DEFAULT_RATES)))
    ap.add_argument('--lock', type=float, default=0.95, help='printable fraction that locks a rate')
    ap.add_argument('--min-bytes', type=int, default=64, help='ignore bursts smaller than this (plug noise)')
    a = ap.parse_args()

    rates = [int(r) for r in a.rates.split(',') if r]
    fd = os.open(a.device, os.O_RDONLY | os.O_NOCTTY | os.O_NONBLOCK)
    out = open(a.out, 'ab')
    i, locked = 0, None
    while locked is None:
        actual = set_rate(fd, rates[i])
        print(f'[a733-console] {rates[i]} baud (adapter: {actual}) - waiting for a boot, power-cycle the board',
              flush=True)
        burst = read_burst(fd)
        if len(burst) < a.min_bytes:
            print(f'[a733-console] {len(burst)} bytes - too short, ignoring', flush=True)
            continue
        s = score(burst)
        out.write(f'\n=== {time.ctime()} rate {rates[i]} score {s:.2f}\n'.encode() + burst)
        out.flush()
        print(f'[a733-console] {len(burst)} bytes, {s:.0%} printable', flush=True)
        if s >= a.lock:
            locked = rates[i]
            sys.stdout.write(burst.decode('ascii', 'replace'))
        else:
            i = (i + 1) % len(rates)
    print(f'\n[a733-console] LOCKED at {locked} baud; logging to {a.out} (Ctrl-C to stop)', flush=True)
    while True:
        burst = read_burst(fd, quiet=0.3)
        if burst:
            out.write(burst)
            out.flush()
            sys.stdout.write(burst.decode('ascii', 'replace'))
            sys.stdout.flush()


if __name__ == '__main__':
    try:
        main()
    except KeyboardInterrupt:
        pass
