/*
 * stub.S - first code of the EDK2 "u-boot" item in the A733 boot package.
 *
 * Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * boot0 loads the package item to 0x4A000000 and BL31 (ATF) enters it in
 * AArch64 EL1h when its first word is an AArch64 `b` (BL31 sniffs word 0:
 * 0x14xxxxxx = 64-bit, 0xEAxxxxxx = 32-bit). Word 0 of the item branches
 * here, to item + 0x1000. The stub:
 *   1. prints "EDK2-STUB" on UART0 (0x02500000) as a progress marker,
 *   2. copies the unmodified EDK2 FD from item + 0x10000 to 0x41000000
 *      (the address the FD is built and validated for),
 *   3. jumps there with x0..x3 = 0 (no DTB; EDK2 uses its own memory map).
 * MMU and caches are off on entry from BL31, so a plain copy followed by an
 * I-cache invalidate is enough.
 *
 * The FD size is patched into fd_size by mkpackage.py.
 */
        .text
        .global _start
_start:
.Lstart:
        mov     x19, x0
        mov     x20, x1
        mov     x21, x2
        mov     x22, x3

        ldr     x9, =0x02500000         /* UART0 THR */
        adr     x10, msg
1:      ldrb    w11, [x10], #1
        cbz     w11, 3f
2:      ldr     w12, [x9, #0x14]        /* LSR */
        tbz     w12, #5, 2b             /* THRE */
        str     w11, [x9]
        b       1b
3:
.ifdef DUMP_HEADER
        /*
         * Diagnostic build only (as --defsym DUMP_HEADER=1): print the item
         * header words +0x30..+0xFF as hex, to find what boot0 wrote there
         * at run time (e.g. the DRAM parameters / size).
         */
        adr     x10, .Lstart
        sub     x10, x10, #0x1000
        mov     x13, #0x30
20:     tst     x13, #0xf
        b.ne    21f
        mov     w11, #'\n'
        bl      .Lputc
        mov     w11, #'+'
        bl      .Lputc
        mov     w14, w13                /* print the offset as 2 hex digits */
        mov     w15, #4
        bl      .Lhex
        mov     w11, #':'
        bl      .Lputc
21:     mov     w11, #' '
        bl      .Lputc
        ldr     w14, [x10, x13]
        mov     w15, #28
        bl      .Lhex
        add     x13, x13, #4
        cmp     x13, #0x100
        b.lo    20b
        mov     w11, #'\n'
        bl      .Lputc
.endif
        adr     x10, .Lstart            /* local label: resolved by the assembler (a
                                         * global would need a linker; it silently became +0) */
        sub     x10, x10, #0x1000       /* item base */
        add     x10, x10, #0x10000      /* FD in the item */
        ldr     x11, =0x41000000
        ldr     x12, fd_size

        /*
         * Cache maintenance by VA (works with the MMU off, VA == PA, and
         * reaches every level including the DSU L3). The previous owner of
         * the CPU (U-Boot in the RAM rehearsal) ran with caches on, so:
         *  - source: clean+invalidate, so RAM holds the item as loaded;
         *  - destination: invalidate WITHOUT write-back, so no stale line
         *    for 0x41000000.. can later shadow or overwrite the fresh copy.
         */
        mov     x13, x10
        add     x14, x10, x12
5:      dc      civac, x13
        add     x13, x13, #64
        cmp     x13, x14
        b.lo    5b
        mov     x13, x11
        add     x14, x11, x12
6:      dc      ivac, x13
        add     x13, x13, #64
        cmp     x13, x14
        b.lo    6b
        dsb     sy

        mov     x15, x11                /* keep dst for the final clean */
4:      ldp     x13, x14, [x10], #16
        stp     x13, x14, [x11], #16
        subs    x12, x12, #16
        b.gt    4b
        dsb     sy

        ldr     x12, fd_size
        mov     x13, x15
        add     x14, x15, x12
7:      dc      civac, x13
        add     x13, x13, #64
        cmp     x13, x14
        b.lo    7b
        dsb     sy
        ic      iallu
        dsb     sy
        isb

        ldr     x9, =0x02500000         /* "J" = copy done, jumping */
8:      ldr     w12, [x9, #0x14]
        tbz     w12, #5, 8b
        mov     w11, #'J'
        str     w11, [x9]

        /*
         * Start the SCP/arisc power-management co-processor the way vendor
         * U-Boot does (SMC 0x8000ff10, arg1 = DTB pointer, arg2/3 = 0).
         * BL31 copies the scp image boot0 left at 0x48100000 into SRAM and
         * waits for "arisc startup ready". Without it PSCI SYSTEM_OFF hangs.
         * The DTB is the one carried in this item (header +0x4f0 = offset,
         * the same field boot0 uses to find "the dtb for scp").
         */
        adr     x10, .Lstart
        sub     x10, x10, #0x1000       /* item base */
        ldr     w11, [x10, #0x4f0]      /* DTB offset in the item */
        cbz     w11, 9f                 /* no DTB: skip, as in Gate 2a */
        add     x1, x10, x11
        ldr     w0, =0x8000ff10
        mov     x2, xzr
        mov     x3, xzr
        smc     #0
        ldr     x9, =0x02500000         /* "A" = arisc start call returned */
10:     ldr     w12, [x9, #0x14]
        tbz     w12, #5, 10b
        mov     w11, #'A'
        str     w11, [x9]
9:
        /*
         * Without U-Boot nothing passes a DTB: boot0/BL31 leave x0 undefined.
         * x0 = 0 makes EDK2's PrePi skip the DTB (FdtCheckHeader fails) and
         * use its built-in memory PCDs. EDK2 never needs U-Boot's DTB: GRUB
         * loads the OS device tree itself.
         */
        mov     x0, xzr
        mov     x1, xzr
        mov     x2, xzr
        mov     x3, xzr
        ldr     x9, =0x41000000
        br      x9

.ifdef DUMP_HEADER
/* putc: w11 = char, x9 = UART base; clobbers w12 */
.Lputc: ldr     w12, [x9, #0x14]
        tbz     w12, #5, .Lputc
        str     w11, [x9]
        ret
/* hex: print w14 from bit w15 down to bit 0 in nibbles; clobbers w11, w12, w15, w16, x17 */
.Lhex:  mov     x17, x30
22:     lsr     w16, w14, w15
        and     w16, w16, #0xf
        cmp     w16, #10
        add     w11, w16, #'0'
        add     w12, w16, #('a' - 10)
        csel    w11, w11, w12, lo
        bl      .Lputc
        subs    w15, w15, #4
        b.ge    22b
        mov     x30, x17
        ret
.endif

        .balign 8
fd_size:
        .quad   0
msg:
        .asciz  "\r\nEDK2-STUB: copying FD to 0x41000000\r\n"
        .balign 8
        .ltorg
