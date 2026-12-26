#!/usr/bin/env python3
# make-fallback-edid.py OUT : write the 256-byte display description the retro image falls back to when a screen
# answers the identification (EDID) read with nothing. It describes a plain 1920x1080 60 Hz HDMI screen with stereo
# PCM sound: one base block plus one CTA-861 extension (video codes 16, 4, 31; basic audio; HDMI vendor block).
# Without the HDMI vendor block the A733 display driver treats the screen as DVI and sends no sound.
# Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
import sys

def with_checksum(block):
    return bytes(block) + bytes([(-sum(block)) & 0xFF])

base = [0, 255, 255, 255, 255, 255, 255, 0,          # header
        0x05, 0x09, 0x33, 0xA7, 1, 0, 0, 0,          # maker "AHI", product A733, serial 1
        1, 36, 1, 3,                                 # week 1 of 2026, EDID 1.3
        0x80, 16, 9, 0x78, 0x0A,                     # digital, 16:9, gamma 2.2, RGB, preferred timing first
        0xEE, 0x91, 0xA3, 0x54, 0x4C, 0x99, 0x26, 0x0F, 0x50, 0x54,   # sRGB colour points
        0, 0, 0] + [1, 1] * 8                        # no established or standard timings
base += [0x02, 0x3A, 0x80, 0x18, 0x71, 0x38, 0x2D, 0x40, 0x58, 0x2C, 0x45, 0x00, 0xA0, 0x5A, 0, 0, 0, 0x1E]  # 1080p60
base += [0, 0, 0, 0xFC, 0] + list(b'A733 HDMI\n   ')                                  # name
base += [0, 0, 0, 0xFD, 0, 0x32, 0x4B, 0x1E, 0x51, 0x11, 0, 0x0A] + [0x20] * 6        # 50-75 Hz, 30-81 kHz, 170 MHz
base += [0, 0, 0, 0x10, 0] + [0] * 13                                                # unused
base += [1]                                                                          # one extension follows
cta = [0x02, 0x03, 22, 0x41,                         # CTA-861 rev 3, basic audio, 1 native timing
       0x43, 0x90, 0x04, 0x1F,                       # video: 1080p60 (native), 720p60, 1080p50
       0x23, 0x09, 0x07, 0x07,                       # audio: PCM, 2 channels, 32/44.1/48 kHz, 16/20/24 bit
       0x83, 0x01, 0, 0,                             # speakers: front left and right
       0x65, 0x03, 0x0C, 0x00, 0x10, 0x00]           # HDMI vendor block
cta += [0] * (127 - len(cta))
assert len(base) == 127 and len(cta) == 127
open(sys.argv[1], 'wb').write(with_checksum(base) + with_checksum(cta))
