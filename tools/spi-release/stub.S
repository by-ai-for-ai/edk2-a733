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
 *   3. starts the SCP co-processor (SMC 0x8000ff10),
 *   4. asks BL31 to enter the FD at EL2 (SMC 0x8000ff40), so EDK2 and the OS
 *      it starts run at EL2 and Linux can use KVM; if BL31 returns from that
 *      call, it jumps to the FD at EL1 as before. x0..x3 = 0 either way
 *      (no DTB; EDK2 uses its own memory map). STUB_DEFSYM=STAY_EL1=1 builds
 *      the old EL1-only stub.
 * MMU and caches are off on entry from BL31, so a plain copy followed by an
 * I-cache invalidate is enough.
 *
 * The FD size is patched into fd_size by mkpackage.py.
 */
        .text
        .global _start
.ifdef DUMP_HEADER
        .set    DIAG_HELPERS, 1
.endif
.ifdef VERIFY_FD
        .set    DIAG_HELPERS, 1
.endif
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

        /*
         * Choose the FD source. Something in the vendor boot chain overwrites
         * 2 KB of this item at 0x4A1FF000 (FD +0x1EF000) after boot0 copied it
         * there (measured 2026-12-08 with the VERIFY_FD build: item FD sum
         * differs on every boot, the staged copy matches). boot0 keeps the
         * whole package staged at 0x42E00000 (A7A SD boot0, from its
         * disassembly); use the FD from there when its checksum verifies,
         * otherwise fall back to the item exactly as before. Only this one
         * known address is tried: the stub has no exception vectors.
         */
        ldr     x13, =0x42E00000
        ldr     w14, [x13, #0x10]
        ldr     w16, =0x89119800        /* package magic at +0x10 */
        cmp     w14, w16
        b.ne    .Lsrc_item
        ldr     x14, item_off
        add     x13, x13, x14
        add     x13, x13, #0x10000      /* FD inside the staged u-boot item */
        mov     x14, x13
        add     x16, x13, x12
50:     dc      civac, x14
        add     x14, x14, #64
        cmp     x14, x16
        b.lo    50b
        dsb     sy
        mov     x14, xzr
        mov     w16, wzr
51:     ldr     w17, [x13, x14]
        add     w16, w16, w17
        add     x14, x14, #4
        cmp     x14, x12
        b.lo    51b
        ldr     w17, fd_sum
        cmp     w16, w17
        b.ne    .Lsrc_item
        mov     x10, x13                /* staged copy verified: copy from it */
        adr     x8, msg_staged
        b       .Lsrc_done
.Lsrc_item:
        adr     x8, msg_item
.Lsrc_done:
        ldr     x9, =0x02500000         /* x10 = source, x11 = dst, x12 = fd_size: keep them */
52:     ldrb    w15, [x8], #1
        cbz     w15, 54f
53:     ldr     w16, [x9, #0x14]
        tbz     w16, #5, 53b
        str     w15, [x9]
        b       52b
54:
        mov     x13, x11
        add     x14, x11, x12
6:      dc      ivac, x13
        add     x13, x13, #64
        cmp     x13, x14
        b.lo    6b
        dsb     sy

.ifdef VERIFY_FD
        mov     x4, x10                 /* chosen source; helpers never touch x4-x7 */
        mov     x6, x11                 /* dst */
        adr     x5, .Lstart
        sub     x5, x5, #0x1000
        add     x5, x5, #0x10000        /* the FD in the item */
        mov     x10, x5                 /* V0: item FD checksum vs fd_sum */
        mov     w18, #'0'
        bl      .Lsumfd
        ldr     x10, =0x42E00000        /* V4: staged FD checksum vs fd_sum */
        ldr     x13, item_off
        add     x10, x10, x13
        add     x10, x10, #0x10000
        mov     x7, x10
        mov     w18, #'4'
        bl      .Lsumfd
        mov     x10, x5                 /* V3: item FD vs staged FD */
        mov     x11, x7
        mov     w18, #'3'
        bl      .Lcmpab
        cmn     x25, #1                 /* V6: first 16 bytes of the item at the first damaged word */
        b.eq    60f
        mov     w18, #'6'
        bl      .Ltag
        add     x13, x5, x25
        ldr     w14, [x13]
        bl      .Lhex8
        ldr     w14, [x13, #4]
        bl      .Lhex8
        ldr     w14, [x13, #8]
        bl      .Lhex8
        ldr     w14, [x13, #12]
        bl      .Lhex8
60:     mov     x10, x4
        mov     x11, x6
        ldr     x12, fd_size
.endif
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

.ifdef VERIFY_FD
        mov     w18, #'1'               /* V1: copy vs item, right after the copy */
        bl      .Lcmpfd
        ldr     x10, =0x41000000        /* V5: checksum of the copy (must equal fd_sum) */
        mov     w18, #'5'
        bl      .Lsumfd
.endif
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
.ifdef VERIFY_FD
        mov     w18, #'2'               /* V2: copy vs item, after the arisc start SMC returned */
        bl      .Lcmpfd
.endif
9:
        /*
         * Without U-Boot nothing passes a DTB: boot0/BL31 leave x0 undefined.
         * x0 = 0 makes EDK2's PrePi skip the DTB (FdtCheckHeader fails) and
         * use its built-in memory PCDs. EDK2 never needs U-Boot's DTB: GRUB
         * loads the OS device tree itself.
         */
.ifndef STAY_EL1
        /*
         * Enter EDK2 at EL2 instead of EL1, so the OS it starts gets EL2 too (KVM). The vendor BL31 (TF-A v2.5,
         * sunxi SiP service) has a "run OS" call for this, next to the EL1 one U-Boot uses (0x8000ff04):
         * SMC32 0x8000ff40, x1 = entry (32-bit), x2 = x0 at the entry, x3 = 1 for AArch64. BL31 builds the
         * non-secure context with SPSR 0x3c9 (EL2h, DAIF masked) and erets there; it does not return.
         * Present in the BL31 of the Orange Pi Zero 3W / Zero 4 images (v2.5 7dddb263a) and Radxa's Cubie A7A
         * image (v2.5 5fc237a6a). If it does return (another BL31 without the call), carry on at EL1 as before.
         */
        ldr     x9, =0x02500000         /* "2" = asking BL31 for EL2 */
11:     ldr     w12, [x9, #0x14]
        tbz     w12, #5, 11b
        mov     w11, #'2'
        str     w11, [x9]
        ldr     w0, =0x8000ff40
        ldr     x1, =0x41000000
        mov     x2, xzr
        mov     x3, #1
        smc     #0
.endif
        mov     x0, xzr
        mov     x1, xzr
        mov     x2, xzr
        mov     x3, xzr
        ldr     x9, =0x41000000
        br      x9

.ifdef DIAG_HELPERS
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

.ifdef VERIFY_FD
/* .Ltag: print "\r\nV<w18>:" ; clobbers w11, w12 */
.Ltag:  mov     x28, x30
        ldr     x9, =0x02500000
        mov     w11, #'\r'
        bl      .Lputc
        mov     w11, #'\n'
        bl      .Lputc
        mov     w11, #'V'
        bl      .Lputc
        mov     w11, w18
        bl      .Lputc
        mov     w11, #':'
        bl      .Lputc
        mov     x30, x28
        ret
/* .Lhex8: print ' ' then w14 as 8 hex digits */
.Lhex8: mov     x28, x30
        mov     w11, #' '
        bl      .Lputc
        mov     w15, #28
        bl      .Lhex
        mov     x30, x28
        ret
/* .Lsumfd: x10 = FD in the item; prints "V0: <sum> <expected>" */
.Lsumfd:
        mov     x24, x30
        ldr     x12, fd_size
        mov     x13, xzr
        mov     w14, wzr
40:     ldr     w16, [x10, x13]
        add     w14, w14, w16
        add     x13, x13, #4
        cmp     x13, x12
        b.lo    40b
        mov     w23, w14
        bl      .Ltag
        mov     w14, w23
        bl      .Lhex8
        ldr     w14, fd_sum
        bl      .Lhex8
        mov     x30, x24
        ret
/* .Lcmpab: compare x10.. with x11.. over fd_size (8-byte words); prints like .Lcmpfd */
.Lcmpab:
        mov     x24, x30
        b       .Lcmpcore
/* .Lcmpfd: compare 0x41000000.. with the FD in the item (8-byte words);
 * prints "V<n>: <first-diff-offset> <last-diff-offset> <diff-word-count>" (ffffffff 0 0 = identical) */
.Lcmpfd:
        mov     x24, x30
        adr     x10, .Lstart
        sub     x10, x10, #0x1000
        add     x10, x10, #0x10000
        ldr     x11, =0x41000000
.Lcmpcore:
        ldr     x12, fd_size
        mov     x13, xzr
        mov     x25, #-1
        mov     x26, xzr
        mov     x27, xzr
30:     ldr     x14, [x10, x13]
        ldr     x16, [x11, x13]
        cmp     x14, x16
        b.eq    31f
        cmn     x25, #1
        csel    x25, x13, x25, eq
        mov     x26, x13
        add     x27, x27, #1
31:     add     x13, x13, #8
        cmp     x13, x12
        b.lo    30b
        bl      .Ltag
        mov     w14, w25
        bl      .Lhex8
        mov     w14, w26
        bl      .Lhex8
        mov     w14, w27
        bl      .Lhex8
        mov     x30, x24
        ret
.endif
        .balign 8
        .ascii  "FDSUM\0\0\0"             /* mkpackage patches the two quads below */
fd_sum:
        .quad   0
item_off:
        .quad   0
msg_staged:
        .asciz  "EDK2-STUB: FD from the staged package (checksum OK)\r\n"
msg_item:
        .asciz  "EDK2-STUB: FD from the item\r\n"
        .balign 8
fd_size:
        .quad   0
msg:
        .asciz  "\r\nEDK2-STUB: copying FD to 0x41000000\r\n"
        .balign 8
        .ltorg
